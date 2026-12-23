//! Card maths without MathJax.
//!
//! Anki cards write maths as `\(...\)` (inline) and `\[...\]` (display), and
//! Anki's reviewer typesets them with MathJax (JavaScript). Here each formula
//! is converted to Typst with MiTeX, laid out by Typst, and written as an SVG
//! into a cache folder; the card HTML gets an `<img>` in its place, sized in
//! `em` so it follows the surrounding text, and lowered by its depth
//! so it sits on the text baseline. The app draws SVGs already (lunasvg).

use std::collections::hash_map::DefaultHasher;
use std::hash::Hash;
use std::hash::Hasher;
use std::path::PathBuf;
use std::sync::LazyLock;

use mitex::CommandSpec;
use mitex::JsonCommandSpec;
use regex::Captures;
use regex::Regex;
use typst::diag::FileError;
use typst::diag::FileResult;
use typst::foundations::Bytes;
use typst::foundations::Datetime;
use typst::foundations::Duration;
use typst::introspection::Tag;
use typst::layout::Abs;
use typst::layout::Frame;
use typst::layout::FrameItem;
use typst::math::EquationElem;
use typst::syntax::FileId;
use typst::syntax::RootedPath;
use typst::syntax::Source;
use typst::syntax::VirtualPath;
use typst::syntax::VirtualRoot;
use typst::text::Font;
use typst::text::FontBook;
use typst::utils::LazyHash;
use typst::Library;
use typst::LibraryExt;
use typst::World;
use typst_layout::PagedDocument;

/// Bump when the output changes, to invalidate cached SVGs.
const RENDER_VERSION: u32 = 5;
/// The colour formulas are typeset in, for what follows the text's: written as
/// `currentColor` in the SVG, which the app draws in the colour of the text
/// around it. (No formula sets this one itself: `\color{black}` stays black.)
const INK: &str = "#010203";
/// Typst text size for rendering. Large, so the SVG's intrinsic size is big
/// enough for a sharp raster; the HTML scales it back with `em` sizes.
const FONT_PT: f64 = 40.0;
/// Space around the formula so glyph ink isn't clipped. (Lines are sized by
/// glyph bounds, not Typst's default cap-height-to-baseline, for the same
/// reason: tall inline formulas were cropped.)
const MARGIN_PT: f64 = 2.0;

static FONTS: [&[u8]; 2] = [
    include_bytes!("../assets/fonts/NewCMMath-Regular.otf"),
    include_bytes!("../assets/fonts/NewCM10-Regular.otf"),
];
static MITEX_FILES: [(&str, &str); 4] = [
    ("mitex/mod.typ", include_str!("../assets/mitex/mod.typ")),
    ("mitex/prelude.typ", include_str!("../assets/mitex/prelude.typ")),
    ("mitex/extra.typ", include_str!("../assets/mitex/extra.typ")),
    ("mitex/latex/standard.typ", include_str!("../assets/mitex/latex/standard.typ")),
];

/// The LaTeX commands MiTeX converts, as those files define them (its own
/// table is of an older version; see assets/mitex/README.md).
static COMMANDS: LazyLock<CommandSpec> = LazyLock::new(|| {
    let table = include_str!("../assets/mitex/commands.json");
    let commands = serde_json::from_str(table).expect("a table of commands (command_table_is_current)");
    JsonCommandSpec { commands }.into()
});

fn file_id(path: &str) -> FileId {
    FileId::new(RootedPath::new(VirtualRoot::Project, VirtualPath::new(path).expect("valid path")))
}

/// The Typst "world": the fonts, MiTeX's definitions and one main file.
struct MathWorld {
    library: LazyHash<Library>,
    book: LazyHash<FontBook>,
    fonts: Vec<Font>,
    main: Source,
}

impl World for MathWorld {
    fn library(&self) -> &LazyHash<Library> {
        &self.library
    }
    fn book(&self) -> &LazyHash<FontBook> {
        &self.book
    }
    fn main(&self) -> FileId {
        self.main.id()
    }
    fn source(&self, id: FileId) -> FileResult<Source> {
        if id == self.main.id() {
            return Ok(self.main.clone());
        }
        MITEX_FILES
            .iter()
            .find(|(path, _)| id == file_id(path))
            .map(|(_, text)| Source::new(id, text.to_string()))
            .ok_or(FileError::AccessDenied)
    }
    fn file(&self, _id: FileId) -> FileResult<Bytes> {
        Err(FileError::AccessDenied)
    }
    fn font(&self, index: usize) -> Option<Font> {
        self.fonts.get(index).cloned()
    }
    fn today(&self, _offset: Option<Duration>) -> Option<Datetime> {
        None
    }
}

/// A rendered formula, sizes in `em` of the surrounding text.
struct Rendered {
    file: PathBuf,
    width: f64,
    height: f64,
    /// How far the image extends below the text baseline.
    depth: f64,
}

pub struct MathRenderer {
    world: MathWorld,
    cache: PathBuf,
}

impl MathRenderer {
    pub fn new(cache: PathBuf) -> Self {
        let fonts: Vec<Font> = FONTS.iter().flat_map(|data| Font::iter(Bytes::new(*data))).collect();
        let book = FontBook::from_fonts(&fonts);
        MathRenderer {
            world: MathWorld {
                library: LazyHash::new(Library::default()),
                book: LazyHash::new(book),
                fonts,
                main: Source::detached(""),
            },
            cache,
        }
    }

    /// Replace `\(...\)` and `\[...\]` in a card side's text with images (not
    /// in its scripts, code or attributes, as MathJax). Formulas
    /// that fail to convert are left as they are, as MathJax shows its input.
    pub fn render_html(&mut self, html: &str) -> String {
        if !html.contains("\\(") && !html.contains("\\[") {
            return html.to_string();
        }
        // (the same places in both: only ASCII letters change)
        let lower = html.to_ascii_lowercase();
        let mut out = String::with_capacity(html.len());
        let mut copied = 0;
        let mut at = 0;
        while let Some(found) = html[at..].find(['<', '\\']) {
            at += found;
            if html.as_bytes()[at] == b'<' {
                at = after_element(&lower, at);
                continue;
            }
            let (close, display) = match html.as_bytes().get(at + 1) {
                Some(b'(') => ("\\)", false),
                Some(b'[') => ("\\]", true),
                _ => {
                    at += 1;
                    continue;
                }
            };
            let body = at + 2;
            let Some(end) = formula_end(&lower, body, close) else {
                at = body;
                continue;
            };
            let latex = latex_text(&html[body..end]);
            if let Some(r) = self.render(&latex, display) {
                out.push_str(&html[copied..at]);
                out.push_str(&image_html(&r, display, &latex));
                copied = end + close.len();
            }
            at = end + close.len();
        }
        out.push_str(&html[copied..]);
        out
    }

    fn render(&mut self, latex: &str, display: bool) -> Option<Rendered> {
        let mut hasher = DefaultHasher::new();
        (RENDER_VERSION, latex, display).hash(&mut hasher);
        let key = format!("{:016x}", hasher.finish());
        let file = self.cache.join(format!("{key}.svg"));
        let meta = self.cache.join(format!("{key}.size"));
        // Cached: "width height depth" in em.
        if let Ok(text) = std::fs::read_to_string(&meta) {
            let n: Vec<f64> = text.split_whitespace().filter_map(|v| v.parse().ok()).collect();
            if n.len() == 3 && file.exists() {
                return Some(Rendered { file, width: n[0], height: n[1], depth: n[2] });
            }
        }

        let code = mitex::convert_math(&prepared(latex), Some(COMMANDS.clone())).ok()?;
        self.world.main = Source::new(
            file_id("main.typ"),
            format!(
                "#import \"mitex/mod.typ\": mitex-scope\n\
                 #set page(width: auto, height: auto, margin: {MARGIN_PT}pt, fill: none)\n\
                 #set text(size: {FONT_PT}pt, fill: rgb(\"{INK}\"), top-edge: \"bounds\", bottom-edge: \"bounds\")\n\
                 #math.equation(block: {display}, eval(\"$\" + {code:?} + \"$\", scope: mitex-scope))\n"
            ),
        );
        let document = typst::compile::<PagedDocument>(&self.world).output.ok()?;
        // Keep Typst's memoization cache from growing across many cards.
        comemo::evict(10);
        let page = document.pages().first()?;
        let size = page.frame.size();
        let baseline = equation_baseline(&page.frame).unwrap_or(size.y - Abs::pt(MARGIN_PT));
        let svg = typst_svg::svg(page, &Default::default()).replace(INK, "currentColor");

        let em = |abs: Abs| abs.to_pt() / FONT_PT;
        let rendered = Rendered {
            file,
            width: em(size.x),
            height: em(size.y),
            depth: em(size.y - baseline),
        };
        std::fs::create_dir_all(&self.cache).ok()?;
        std::fs::write(&rendered.file, svg).ok()?;
        std::fs::write(
            &meta,
            format!("{} {} {}", rendered.width, rendered.height, rendered.depth),
        )
        .ok()?;
        Some(rendered)
    }
}

/// The formula with what MiTeX can't read rewritten: mhchem's commands, the
/// space asked for after a line break (`\\[4pt]`) and TeX's own way to ask for
/// some (`\hskip 1em`), whose lengths it would print; colours by any name CSS
/// has; and `\def`.
fn prepared(latex: &str) -> String {
    const LENGTH: &str = r"-?[\d.]+\s*(?:em|ex|pt|px|cm|mm|in|mu|pc)";
    static BREAK: LazyLock<Regex> =
        LazyLock::new(|| Regex::new(&format!(r"\\\\(\*|\s*\[\s*{LENGTH}\s*\])")).unwrap());
    static SKIP: LazyLock<Regex> =
        LazyLock::new(|| Regex::new(&format!(r"\\(?:hskip|mskip|kern|mkern)\s*({LENGTH})")).unwrap());
    static COLOR: LazyLock<Regex> =
        LazyLock::new(|| Regex::new(r"\\(color|textcolor|colorbox)\s*\{([^{}]*)\}").unwrap());
    static BBOX: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"\\bbox\s*\[([^\[\]]*)\]").unwrap());
    static DEF: LazyLock<Regex> =
        LazyLock::new(|| Regex::new(r"\\def\s*(\\[A-Za-z]+)\s*((?:#\d)*)\s*\{").unwrap());

    let hex = |name: &str| {
        let color = name.trim().parse::<svgtypes::Color>().ok()?;
        Some(format!("{:02X}{:02X}{:02X}", color.red, color.green, color.blue))
    };
    let latex = crate::mhchem::expand(latex);
    let latex = BREAK.replace_all(&latex, r"\\ ");
    let latex = SKIP.replace_all(&latex, r"\hspace{$1}");
    let latex = COLOR.replace_all(&latex, |c: &Captures| match hex(&c[2]) {
        Some(color) => format!(r"\{}[HTML]{{{color}}}", &c[1]),
        None => c[0].to_string(),
    });
    let latex = BBOX.replace_all(&latex, |c: &Captures| match c[1].split(',').find_map(hex) {
        Some(color) => format!(r"\colorbox[HTML]{{{color}}}"),
        None if c[1].contains("border") => r"\boxed".to_string(),
        None => r"\bbox".to_string(),
    });
    DEF.replace_all(&latex, |c: &Captures| match c[2].matches('#').count() {
        0 => format!(r"\newcommand{{{}}}{{", &c[1]),
        n => format!(r"\newcommand{{{}}}[{n}]{{", &c[1]),
    })
    .into_owned()
}

/// The baseline of the equation on the page, in page coordinates: an inline
/// equation's start tag stands on it. (A formula made of a single piece, such
/// as a root or `x^2`, has no frame of its own to ask.)
fn equation_baseline(frame: &Frame) -> Option<Abs> {
    let mut found = None;
    for (pos, item) in frame.items() {
        match item {
            FrameItem::Tag(Tag::Start(elem, _)) if elem.is::<EquationElem>() => found = Some(pos.y),
            FrameItem::Group(group) => {
                if let Some(y) = equation_baseline(&group.frame) {
                    found = Some(pos.y + y);
                }
            }
            _ => {}
        }
    }
    found
}

/// Elements whose text is not the card's (MathJax's skipHtmlTags).
const NOT_TEXT: [&str; 8] = ["script", "noscript", "style", "textarea", "pre", "code", "annotation", "annotation-xml"];
/// Elements a formula may contain: line breaks, and formatting the editor
/// leaves in one. At any other its opening `\(` was only text.
const IN_FORMULA: [&str; 17] = [
    "br", "wbr", "b", "strong", "i", "em", "u", "s", "span", "font", "sub", "sup", "small", "big", "mark", "a", "img",
];

/// The name of the tag at `at` (a `<`), if it is one: as in browsers, only
/// before a letter or `/`. "" for comments and the like.
fn tag_name(lower: &str, at: usize) -> Option<&str> {
    let rest = &lower[at + 1..];
    let rest = rest.strip_prefix('/').unwrap_or(rest);
    if rest.starts_with(['!', '?']) {
        return Some("");
    }
    if !rest.starts_with(|c: char| c.is_ascii_lowercase()) {
        return None;
    }
    let end = rest.find(|c: char| c.is_ascii_whitespace() || c == '>' || c == '/').unwrap_or(rest.len());
    Some(&rest[..end])
}

/// The end of the tag or comment at `at`. (A `>` in a quoted value is text.)
fn tag_end(lower: &str, at: usize) -> usize {
    if lower[at..].starts_with("<!--") {
        return lower[at + 4..].find("-->").map_or(lower.len(), |i| at + 4 + i + 3);
    }
    let mut quote = None;
    let mut value = false; // after a `=`
    for (i, c) in lower[at..].bytes().enumerate() {
        match (quote, c) {
            (Some(q), _) => {
                if c == q {
                    quote = None;
                }
            }
            (None, b'>') => return at + i + 1,
            (None, b'"' | b'\'') if value => quote = Some(c),
            _ => {}
        }
        value = c == b'=' || (value && c.is_ascii_whitespace());
    }
    lower.len()
}

/// Where to read on after the `<` at `at`: past the tag, or past the whole
/// element if its content isn't text.
fn after_element(lower: &str, at: usize) -> usize {
    let Some(name) = tag_name(lower, at) else {
        return at + 1;
    };
    let mut end = tag_end(lower, at);
    if lower[at..].starts_with("</") || !NOT_TEXT.contains(&name) {
        return end;
    }
    while let Some(i) = lower[end..].find("</") {
        end += i;
        if tag_name(lower, end) == Some(name) {
            return tag_end(lower, end);
        }
        end += 2;
    }
    lower.len()
}

/// Where the formula whose text starts at `at` ends (its `close`).
fn formula_end(lower: &str, mut at: usize, close: &str) -> Option<usize> {
    while let Some(found) = lower[at..].find(['<', '\\']) {
        at += found;
        if lower[at..].starts_with(close) {
            return Some(at);
        }
        if lower.as_bytes()[at] == b'\\' {
            at += 1;
            continue;
        }
        at = match tag_name(lower, at) {
            None => at + 1,
            Some(name) if name.is_empty() || IN_FORMULA.contains(&name) => tag_end(lower, at),
            Some(_) => return None,
        };
    }
    None
}

/// The TeX source as MathJax reads it from the card's HTML: tags dropped
/// (line breaks become spaces) and entities decoded.
fn latex_text(html: &str) -> String {
    let mut text = String::with_capacity(html.len());
    let mut in_tag = false;
    let mut chars = html.chars().peekable();
    while let Some(c) = chars.next() {
        match c {
            // As in browsers, `<` opens a tag only before a letter, `/`, `!`
            // or `?`: a bare `<=>` (an mhchem arrow) is text.
            '<' if !in_tag && chars.peek().is_some_and(|n| n.is_ascii_alphabetic() || "/!?".contains(*n)) => {
                in_tag = true
            }
            '>' if in_tag => {
                in_tag = false;
                text.push(' ');
            }
            _ if !in_tag => text.push(c),
            _ => {}
        }
    }
    text.replace("&nbsp;", " ")
        .replace("&lt;", "<")
        .replace("&gt;", ">")
        .replace("&quot;", "\"")
        .replace("&#39;", "'")
        .replace("&amp;", "&")
}

fn image_html(r: &Rendered, display: bool, latex: &str) -> String {
    let alt = latex.replace('&', "&amp;").replace('"', "&quot;").replace('<', "&lt;");
    let img = format!(
        // Lowered by the formula's depth, its baseline sits on the text's.
        // (Lengths need patches/litehtml/0006. On its own line there is no
        // text to match.)
        "<img class=\"ankinx-math\" data-ankinx-ink=\"\" src=\"{}\" alt=\"{alt}\" \
         style=\"width: {:.3}em; height: {:.3}em; vertical-align: -{:.3}em\">",
        r.file.display(),
        r.width,
        r.height,
        if display { 0.0 } else { r.depth }
    );
    if display {
        format!("<div class=\"ankinx-math-display\" style=\"text-align: center; margin: 0.5em 0\">{img}</div>")
    } else {
        img
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn renders_inline_and_display_maths() {
        let dir = tempfile::tempdir().unwrap();
        let mut renderer = MathRenderer::new(dir.path().to_path_buf());
        let html = r"Solve \(x^2 &lt; 4\) and \[\frac{a}{b}\] then \(x";
        let out = renderer.render_html(html);
        assert_eq!(out.matches("class=\"ankinx-math\"").count(), 2, "{out}");
        assert!(out.contains("ankinx-math-display"), "{out}");
        assert!(out.starts_with("Solve <img"), "{out}");
        // An unclosed delimiter is left as text, as MathJax does.
        assert!(out.ends_with(r" then \(x"), "{out}");
        let svgs = std::fs::read_dir(dir.path())
            .unwrap()
            .filter(|e| e.as_ref().unwrap().path().extension().unwrap() == "svg")
            .count();
        assert_eq!(svgs, 2);
        // Second render comes from the cache, identical.
        assert_eq!(renderer.render_html(html), out);
        // Inline maths sits on the baseline: some depth, less than its height.
        let style = out.split("vertical-align: -").nth(1).unwrap();
        let depth: f64 = style.split("em").next().unwrap().parse().unwrap();
        assert!(depth > 0.0 && depth < 1.0, "{depth}");
    }

    /// Only the card's text has formulas, as MathJax has it: templates' scripts
    /// are full of regular expressions that look like one.
    #[test]
    fn only_text_is_maths() {
        let dir = tempfile::tempdir().unwrap();
        let mut renderer = MathRenderer::new(dir.path().to_path_buf());
        for same in [
            r#"<script>s = s.replace(/ ?([^ >]+?)\[(.+?)\]/g, "<ruby>$1</ruby>").replace(/\(.*?\)/g, "")</script>"#,
            r"<SCRIPT type='text/x'>if (a<b) x = /\(a\)/</SCRIPT >",
            r#"<style>a::before { content: "\(x\)" }</style>"#,
            r"<pre class=c>grep '\(a\)'</pre><code>\[b\]</code><textarea>\(c\)</textarea>",
            r#"<a title="a > \(b\)" onclick="go(/\(c\)/)">x</a>"#,
            r"<!-- \(a\) <b> -->",
            r"<script>/\(a\)/",
            // Opened in one paragraph, closed in another.
            r"<div>\(a</div><div>b\)</div>",
            r"\(a<script>'\)'</script>",
        ] {
            assert_eq!(renderer.render_html(same), same);
        }
        let out = renderer.render_html(
            r"<script>/\(a\)/</script>1 < 2 \(x\) <b>\(y<br>+<i>z</i>\)</b> <div>\( oops</div><p>\[w\]</p>",
        );
        assert!(out.starts_with(r"<script>/\(a\)/</script>1 < 2 <img"), "{out}");
        assert_eq!(out.matches("class=\"ankinx-math\"").count(), 3, "{out}");
        assert!(out.contains(r"<div>\( oops</div><p><div class="), "{out}");
    }

    /// Inline formulas taller than a text line (an integral with limits) must
    /// not be cut to the line's height: the line is sized by glyph bounds.
    #[test]
    fn tall_inline_maths_is_not_cropped() {
        let dir = tempfile::tempdir().unwrap();
        let mut renderer = MathRenderer::new(dir.path().to_path_buf());
        let tall = renderer.render(r"\int_0^\infty e^{-x^2}dx", false).unwrap();
        let flat = renderer.render(r"a + b", false).unwrap();
        assert!(tall.height > flat.height * 1.4, "tall {} vs flat {}", tall.height, flat.height);
        assert!(tall.depth > 0.2, "limits reach below the baseline: {}", tall.depth);
    }

    /// Every formula stands on the text's line, alone or beside others.
    #[test]
    fn formulas_stand_on_the_baseline() {
        let dir = tempfile::tempdir().unwrap();
        let mut renderer = MathRenderer::new(dir.path().to_path_buf());
        let mut depth = |latex: &str| renderer.render(latex, false).unwrap().depth;
        // Letters without a tail: only the margin is below the line.
        let margin = MARGIN_PT / FONT_PT;
        for flat in ["x", "x^2", r"\hat{x}"] {
            assert!((depth(flat) - margin).abs() < 0.02, "{flat}: {}", depth(flat));
        }
        // The same thing, with something flat beside it.
        for deep in [r"\sqrt{2}", r"\frac{a}{b}", "g", r"\int_0^1", r"\begin{matrix}a\\b\end{matrix}", r"\left(\frac{a}{b}\right)"] {
            let (alone, beside) = (depth(deep), depth(&format!("{deep}+x")));
            assert!(alone > margin + 0.03 && (alone - beside).abs() < 0.01, "{deep}: {alone} alone, {beside} beside");
        }
    }

    /// The formula takes the text's colour; what it colours itself doesn't.
    #[test]
    fn formulas_have_the_texts_colour() {
        let dir = tempfile::tempdir().unwrap();
        let mut renderer = MathRenderer::new(dir.path().to_path_buf());
        let mut svg = |latex: &str| std::fs::read_to_string(renderer.render(latex, false).unwrap().file).unwrap();
        let plain = svg(r"\frac{a}{\sqrt{b}}");
        assert!(plain.contains("fill=\"currentColor\"") && plain.contains("stroke=\"currentColor\""), "{plain}");
        assert!(!plain.contains("fill=\"#0"), "{plain}");
        let red = svg(r"a + \color{red}{b}");
        assert!(red.contains("currentColor") && red.contains("fill=\"#ff"), "{red}");
    }

    /// commands.json is what the definitions say (WRITE_COMMANDS=1 writes it).
    #[test]
    fn command_table_is_current() {
        use typst::introspection::Introspector;
        let dir = tempfile::tempdir().unwrap();
        let mut renderer = MathRenderer::new(dir.path().to_path_buf());
        renderer.world.main = Source::new(
            file_id("main.typ"),
            "#import \"mitex/mod.typ\": packages\n#metadata(packages.map(p => p.spec.commands).sum()) <table>".into(),
        );
        let document = typst::compile::<PagedDocument>(&renderer.world).output.unwrap();
        let label = typst::foundations::Label::new(typst::utils::PicoStr::intern("table")).unwrap();
        let found = document.introspector().query_label(label).unwrap().clone();
        let value = found.into_packed::<typst::introspection::MetadataElem>().unwrap().value.clone();
        let table: std::collections::BTreeMap<String, serde_json::Value> =
            serde_json::from_value(serde_json::to_value(value).unwrap()).unwrap();
        let lines: Vec<String> =
            table.iter().map(|(name, item)| format!("{}: {item}", serde_json::to_string(name).unwrap())).collect();
        let text = format!("{{\n{}\n}}\n", lines.join(",\n"));
        let path = concat!(env!("CARGO_MANIFEST_DIR"), "/assets/mitex/commands.json");
        if std::env::var_os("WRITE_COMMANDS").is_some() {
            std::fs::write(path, text).unwrap();
        } else {
            assert!(std::fs::read_to_string(path).unwrap() == text, "make commands.json again: assets/mitex/README.md");
        }
    }

    /// What is rewritten before MiTeX reads it.
    #[test]
    fn prepared_for_mitex() {
        for (latex, expected) in [
            (r"a\\[4pt] b\\[-1.5 em]c\\*d", r"a\\  b\\ c\\ d"),
            (r"a\\[b]", r"a\\[b]"),
            (r"\hskip 1em\kern-2pt x\mkern18mu", r"\hspace{1em}\hspace{-2pt} x\hspace{18mu}"),
            (r"\color{DarkGreen}{x}\textcolor{#0f0}{y}", r"\color[HTML]{006400}{x}\textcolor[HTML]{00FF00}{y}"),
            (r"\color[rgb]{0,1,0} x \color{nonsense} y", r"\color[rgb]{0,1,0} x \color{nonsense} y"),
            (r"\bbox[5px, yellow]{x}\bbox[border: 1px solid]{y}\bbox[3pt]{z}", r"\colorbox[HTML]{FFFF00}{x}\boxed{y}\bbox{z}"),
            (r"\def\R{\mathbb{R}}\def\f#1#2{#1}", r"\newcommand{\R}{\mathbb{R}}\newcommand{\f}[2]{#1}"),
        ] {
            assert_eq!(prepared(latex), expected);
        }
    }

    /// The formula's size in `em`: (width, height).
    fn size(renderer: &mut MathRenderer, latex: &str) -> (f64, f64) {
        let r = renderer.render(latex, true).unwrap_or_else(|| panic!("{latex}"));
        (r.width, r.height)
    }

    /// Tables and the like are laid out, not only drawn somehow.
    #[test]
    fn layouts() {
        let dir = tempfile::tempdir().unwrap();
        let mut renderer = MathRenderer::new(dir.path().to_path_buf());
        let mut size = |latex: &str| size(&mut renderer, latex);
        // The columns of `cases` and the equations of `align` are set apart.
        let one = size(r"\begin{cases}a\\b\end{cases}").0;
        assert!(size(r"\begin{cases}a & x\\b & y\end{cases}").0 > one + 1.3);
        assert!(size(r"\begin{align}a&=b&c&=d\end{align}").0 > size(r"\begin{alignat}{2}a&=b&c&=d\end{alignat}").0 + 1.3);
        // A row is a row, with and without others; its lines take room only outside.
        let row = size(r"\begin{array}{cc|c}1&2&3\end{array}");
        assert!(row.0 > 2.0 && row.1 < 1.5, "{row:?}");
        let table = size(r"\begin{array}{c|c}p&q\\\hline r&s\end{array}");
        let framed = size(r"\begin{array}{|c|c|}\hline p&q\\\hline r&s\\\hline\end{array}");
        assert!(framed.0 > table.0 + 0.6 && framed.0 < table.0 + 1.2, "{table:?} {framed:?}");
        assert!(framed.1 > table.1 && framed.1 < table.1 + 1.0, "{table:?} {framed:?}");
        // `\atop` puts one above the other.
        assert!(size(r"{abc \atop def}").0 < size("abcdef").0 * 0.7);
        // Arrows are as long as their text, which may be under them too.
        assert!(size(r"\xrightarrow{abcdefghi}").0 > size(r"\xrightarrow{a}").0 + 1.5);
        assert!(size(r"\xrightarrow[b]{a}").1 > size(r"\xrightarrow{a}").1 + 0.3);
        // Bars grow with what they enclose.
        assert!(size(r"\left\lVert\frac{a}{b}\right\rVert").1 > size(r"\frac{a}{b}").1 - 0.1);
        // Within the text a table's cells are the text's size, not a fraction's.
        let mut inline = |latex: &str| renderer.render(latex, false).unwrap().width;
        assert!(inline(r"\begin{matrix}abcdef\\x\end{matrix}") > inline("abcdef") - 0.1);
        assert!(inline(r"\begin{smallmatrix}abcdef\\x\end{smallmatrix}") < inline("abcdef") - 0.5);
    }

    /// Colours by any of CSS's names, and backgrounds.
    #[test]
    fn colours() {
        let dir = tempfile::tempdir().unwrap();
        let mut renderer = MathRenderer::new(dir.path().to_path_buf());
        let mut svg = |latex: &str| std::fs::read_to_string(renderer.render(latex, false).unwrap().file).unwrap();
        for (latex, color) in [
            (r"\color{red}{b}", "#ff0000"),
            (r"{\color{darkviolet} b}", "#9400d3"),
            (r"\textcolor{#f80}{b}", "#ff8800"),
            (r"\color[RGB]{1,20,255}{b}", "#0114ff"),
            (r"\bbox[lightblue]{b}", "#add8e6"),
            (r"\colorbox{yellow}{$b$}", "#ffff00"),
        ] {
            let drawn = svg(latex);
            assert!(drawn.contains(&format!("fill=\"{color}\"")), "{latex}: {drawn}");
        }
        let boxed = svg(r"\boxed{b}");
        assert!(boxed.contains("stroke=\"currentColor\""), "{boxed}");
    }

    /// Every command and environment there is a definition for is drawn: none
    /// names something Typst doesn't have (any more).
    #[test]
    fn every_command_renders() {
        use mitex::ArgPattern;
        use mitex::ArgShape;
        use mitex::CommandSpecItem;
        let dir = tempfile::tempdir().unwrap();
        let mut renderer = MathRenderer::new(dir.path().to_path_buf());
        let terms = |pattern: &ArgPattern| match pattern {
            ArgPattern::None | ArgPattern::Greedy => 0,
            ArgPattern::FixedLenTerm { len } => *len as usize,
            ArgPattern::RangeLenTerm { min, .. } => *min as usize,
            ArgPattern::Glob { pattern } => pattern.0.matches('t').count(),
        };
        let mut failed = Vec::new();
        // (LaTeX documents' own: MathJax has none of these)
        let documents = [
            "bottomrule", "cite", "figure", "includegraphics", "item", "midrule", "table", "tabular", "textwidth", "toprule",
        ];
        for (name, item) in COMMANDS.items().filter(|(name, _)| !documents.contains(name)) {
            let latex = match item {
                CommandSpecItem::Cmd(cmd) => match &cmd.args {
                    ArgShape::Right { pattern } => format!("\\{name}{} y", "{x}".repeat(terms(pattern))),
                    ArgShape::Left1 => format!("\\sum\\{name}_a^b"),
                    ArgShape::InfixGreedy => format!("{{a \\{name} b}}"),
                },
                CommandSpecItem::Env(env) => {
                    format!("\\begin{{{name}}}{} a & b \\\\ c & d \\end{{{name}}}", "{c}".repeat(terms(&env.args)))
                }
            };
            if renderer.render(&latex, false).is_none() {
                let why = match mitex::convert_math(&prepared(&latex), Some(COMMANDS.clone())) {
                    Err(e) => e,
                    Ok(code) => format!("{code} {:?}", typst::compile::<PagedDocument>(&renderer.world).output.err().map(|e| e[0].message.clone())),
                };
                failed.push(format!("{latex}   {why}"));
            }
        }
        failed.sort();
        assert!(failed.is_empty(), "{} fail:\n{}", failed.len(), failed.join("\n"));
    }

    /// mhchem, which MiTeX lacks, is expanded first.
    #[test]
    fn renders_chemistry() {
        let dir = tempfile::tempdir().unwrap();
        let mut renderer = MathRenderer::new(dir.path().to_path_buf());
        for latex in [r"\ce{2H2 + O2 -> 2H2O}", r"\ce{N2 + 3H2 <=>[Fe] 2NH3}", r"\ce{SO4^2- + Ba^2+ -> BaSO4 v}",
            r"\ce{CuSO4*5H2O}", r"\pu{25 kJ/mol}", r"\ce{CaCO3 ->[\Delta][high heat] CaO + CO2 ^}", r"\ce{HC#C-CH=O}",
            r"\ce{^{227}_{90}Th+}", r"\ce{A <=>[{[Ag+]}] B}", r"\ce{A <--> 1/2 B}", r"\ce{A\bond{...}B}",
            r"\ce{NO2^.}", r"\ce{{Gluconic acid} + X_{$x$}}", r"\pu{1.2e-3 mol*L-1}", r"\pu{25 °C}", r"\pu{5 µm}", r"\pu{25%}"]
        {
            assert!(renderer.render(latex, false).is_some(), "{latex}");
        }
    }

    /// A panic closes the app on the console: malformed formulas are left as
    /// text, never that. FUZZ=60000 (a minute) tries more of them.
    #[test]
    fn malformed_maths_never_panics() {
        let dir = tempfile::tempdir().unwrap();
        let mut renderer = MathRenderer::new(dir.path().to_path_buf());
        // (panicked in MiTeX: switch/patches/mitex-parser.patch)
        for latex in [r"x^\over", r"a_ \atop b", r"a+b^\choose c", r"\frac{a}{b}_\brace", r"{&^\limits", r"x^{\over}"] {
            renderer.render(latex, false);
        }
        assert!(renderer.render(r"{a \over b}^{c \over d}", false).is_some());

        let n: u64 = std::env::var("FUZZ").ok().and_then(|v| v.parse().ok()).unwrap_or(500);
        const T: &[&str] = &[
            "\\frac", "{", "}", "{a}", "{b}", "^", "_", "x", "2", "\\sqrt", "[3]", "[", "]", "\\left(", "\\right)",
            "\\left", "\\right", "\\begin{matrix}", "\\end{matrix}", "&", "\\\\", "\\begin{cases}", "\\end{cases}",
            "\\begin{aligned}", "\\end{aligned}", "\\begin{array}{cc}", "\\begin{array}", "\\end{array}", "\\text{",
            "\\text{hi}", "\\mathrm{", "\\ce{", "\\ce{H2O}", "\\ce{->[", "\\ce{(", "\\ce{SO4^2-}", "\\pu{",
            "\\pu{25 kJ/mol}", "\\int", "\\limits", "\\sum", "\\alpha", "\\unknown", "\\", "$", "#", "\"", "'", "%",
            "~", "\\,", "\\color{red}", "\\color", "\\overset{a}{b}", "\\underbrace{x}", "\\operatorname{f}", "é",
            "漢", "😀", " ", "\n", "/", "|", "\\|", "\\{", "\\}", "<", ">", "\\displaystyle", "\\newcommand{\\a}{b}",
            "\\a", "\\def\\b#1{#1}", "\\b{c}", "\\hline", "\\tag{1}", "\\label{x}", "\\ref{x}", "\\over", "\\atop",
            "\\choose", "\\binom{n}{k}", "\\binom", "\\vec", "\\hat{", "\\not", "\\not=", "\\middle|",
            "\\begin{foo}", "\\end{foo}", "\\begin", "\\end", "1e999", "\\hspace{1em}", "\\rule{1em}{1em}",
            "\\kern", "\\raise", "\\verb|x|", "@", "`", "*", "//", "/*", "\\u{0}", "\u{0}", "\u{202e}",
        ];
        let mut seed = 0x1234_5678_9abc_def1u64;
        let mut next = move || {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            seed
        };
        for _ in 0..n {
            let len = 1 + next() % 12;
            let latex: String = (0..len).map(|_| T[(next() % T.len() as u64) as usize]).collect();
            let display = next() % 2 == 0;
            let render = std::panic::AssertUnwindSafe(|| renderer.render(&latex, display).is_some());
            assert!(std::panic::catch_unwind(render).is_ok(), "{latex:?}");
        }
    }

    #[test]
    fn latex_text_strips_html() {
        assert_eq!(latex_text("a &lt; b<br>c&amp;d"), "a < b c&d");
        assert_eq!(latex_text(r"\ce{A <=> B} <b>x</b>"), r"\ce{A <=> B}  x ");
    }
}
