//! `\ce{...}` and `\pu{...}` (MathJax's mhchem extension, which Anki's MathJax
//! loads) turned into plain LaTeX before MiTeX, which has no mhchem. Covers
//! what chemistry cards commonly use: formulas with counts and charges,
//! coefficients, isotopes, states, reaction arrows (with text above and below),
//! bonds, hydrate dots and gas/precipitate symbols. Units in `\pu` are set
//! upright.

use std::borrow::Cow;

/// `latex` with every `\ce{...}` and `\pu{...}` expanded.
pub fn expand(latex: &str) -> Cow<'_, str> {
    if !latex.contains("\\ce") && !latex.contains("\\pu") {
        return Cow::Borrowed(latex);
    }
    let mut out = String::with_capacity(latex.len() * 2);
    let mut rest = latex;
    while let Some(at) = find_command(rest) {
        let (name, after) = (&rest[at + 1..at + 3], &rest[at + 3..]);
        let Some((arg, tail)) = braced(after.trim_start()) else {
            // (no braces: left as it is, the ones after it still count)
            out.push_str(&rest[..at + 3]);
            rest = after;
            continue;
        };
        out.push_str(&rest[..at]);
        out.push('{');
        out.push_str(&if name == "ce" { formula(arg) } else { units(arg) });
        out.push('}');
        rest = tail;
    }
    out.push_str(rest);
    Cow::Owned(out)
}

/// The next `\ce` or `\pu` that is a whole command name (not `\cedilla`).
fn find_command(s: &str) -> Option<usize> {
    let mut from = 0;
    while let Some(i) = s[from..].find('\\').map(|i| i + from) {
        let name = &s[i + 1..];
        if (name.starts_with("ce") || name.starts_with("pu"))
            && !name[2..].starts_with(|c: char| c.is_ascii_alphabetic())
        {
            return Some(i);
        }
        from = i + 1;
    }
    None
}

/// `{...}` at the start of `s` (nested braces kept): its content and what follows.
fn braced(s: &str) -> Option<(&str, &str)> {
    if !s.starts_with('{') {
        return None;
    }
    let mut depth = 0;
    for (i, c) in s.char_indices() {
        match c {
            '{' => depth += 1,
            '}' => {
                depth -= 1;
                if depth == 0 {
                    return Some((&s[1..i], &s[i + 1..]));
                }
            }
            _ => {}
        }
    }
    None
}

/// `[...]` at the start of `s` (nested brackets kept): its content and its length.
fn bracketed(s: &str) -> Option<(&str, usize)> {
    if !s.starts_with('[') {
        return None;
    }
    let mut depth = 0;
    for (i, c) in s.char_indices() {
        match c {
            '[' => depth += 1,
            ']' => {
                depth -= 1;
                if depth == 0 {
                    return Some((&s[1..i], i + 1));
                }
            }
            _ => {}
        }
    }
    None
}

/// The length of what `f` accepts at the start of `s`.
fn run(s: &str, f: impl Fn(char) -> bool) -> usize {
    s.find(|c| !f(c)).unwrap_or(s.len())
}

fn units(s: &str) -> String {
    let mut out = String::new();
    for (i, part) in s.split_whitespace().enumerate() {
        if i > 0 {
            out.push_str("\\ ");
        }
        let digits = part.trim_start_matches(['+', '-', '.']);
        if digits.starts_with(|c: char| c.is_ascii_digit()) {
            // 1.2e3: a power of ten; and a unit may follow with no space (25%).
            let number = part.len() - digits.len() + run(digits, |c| c.is_ascii_digit() || ".,/+-()".contains(c));
            out.push_str(&part[..number]);
            let mut rest = &part[number..];
            if let Some(power) = rest.strip_prefix(['e', 'E']) {
                let len = run(power, |c| c.is_ascii_digit() || c == '+' || c == '-');
                if power[..len].contains(|c: char| c.is_ascii_digit()) {
                    out.push_str(&format!("\\cdot 10^{{{}}}", &power[..len]));
                    rest = &power[len..];
                }
            }
            if !rest.is_empty() {
                out.push_str(&unit(rest));
            }
        } else {
            out.push_str(&unit(part));
        }
    }
    out
}

/// A unit set upright: `kJ/mol`, `m^2`, `mol-1` (a power without its `^`), `N*m`.
fn unit(s: &str) -> String {
    let mut out = String::from("\\mathrm{");
    let mut letter = false;
    let mut rest = s;
    while let Some(c) = rest.chars().next() {
        let bare = rest.strip_prefix('^').unwrap_or(rest);
        let power = run(bare, |c| c.is_ascii_digit() || c == '-' || c == '+');
        if letter && bare[..power].ends_with(|c: char| c.is_ascii_digit()) {
            out.push_str(&format!("^{{{}}}", &bare[..power]));
            rest = &bare[power..];
            letter = false;
            continue;
        }
        match c {
            '.' | '*' => out.push_str("\\cdot "),
            '%' if !out.ends_with('\\') => out.push_str("\\%"),
            _ => out.push(c),
        }
        letter = c.is_alphabetic();
        rest = &rest[c.len_utf8()..];
    }
    out.push('}');
    out
}

/// What is above or below a symbol, `^{2-}`, `_{n}`: words upright, a single
/// small letter (an unknown count) as in maths.
fn script(s: &str) -> String {
    if s.contains('\\') || s.contains('$') {
        return s.replace('$', "");
    }
    let mut out = String::new();
    let mut rest = s;
    while let Some(c) = rest.chars().next() {
        let len = run(rest, |c| c.is_ascii_alphabetic());
        if len > 1 || c.is_ascii_uppercase() {
            out.push_str(&format!("\\mathrm{{{}}}", &rest[..len]));
            rest = &rest[len..];
        } else {
            out.push_str(if c == '.' { "\\bullet " } else { &rest[..c.len_utf8()] });
            rest = &rest[c.len_utf8()..];
        }
    }
    out
}

/// Takes a `^` or `_` and what it raises or lowers off the start of `rest`.
fn taken<'a>(rest: &mut &'a str) -> &'a str {
    let s = &rest[1..];
    if let Some((inner, tail)) = braced(s) {
        *rest = tail;
        return inner;
    }
    // ^2- ^II _n ^. (up to the element after it: ^14C)
    let mut len = run(s, |c| c.is_ascii_digit() || c == '+' || c == '-');
    if len == 0 {
        len = run(s, |c| "IVX".contains(c));
    }
    if len == 0 && s.starts_with(|c: char| c.is_ascii_alphabetic() || c == '.' || c == '*') {
        len = 1;
    }
    *rest = &s[len..];
    &s[..len]
}

/// The reaction arrows, longest first: as they are, and with text on them.
const ARROWS: &[(&str, &str, &str)] = &[
    ("<=>>", "\\rightleftharpoons", "\\xrightleftharpoons"),
    ("<<=>", "\\rightleftharpoons", "\\xrightleftharpoons"),
    ("<-->", "\\rightleftarrows", "\\xrightleftharpoons"),
    ("<=>", "\\rightleftharpoons", "\\xrightleftharpoons"),
    ("⇌", "\\rightleftharpoons", "\\xrightleftharpoons"),
    ("<->", "\\leftrightarrow", "\\xleftrightarrow"),
    ("->", "\\rightarrow", "\\xrightarrow"),
    ("→", "\\rightarrow", "\\xrightarrow"),
    ("<-", "\\leftarrow", "\\xleftarrow"),
];

const BONDS: &[(&str, &str)] = &[
    ("-", "\\mathord{-}"), ("1", "\\mathord{-}"), ("=", "\\mathord{=}"), ("2", "\\mathord{=}"), ("#", "\\mathord{\\equiv}"), ("3", "\\mathord{\\equiv}"),
    ("...", "\\mathord{\\cdots}"), ("....", "\\mathord{\\cdots}"), ("->", "{\\rightarrow}"), ("<-", "{\\leftarrow}"), ("~", "\\mathord{\\sim}"),
];

fn formula(s: &str) -> String {
    terms(s, 0)
}

fn terms(s: &str, depth: usize) -> String {
    if depth > 8 {
        return s.to_string();
    }
    let s = s.trim();
    let mut rest = s;
    let mut out = String::new();
    // At the start of a term (coefficient position) rather than after a symbol.
    let mut term_start = true;
    while let Some(c) = rest.chars().next() {
        let after = &rest[c.len_utf8()..];
        // Arrows, with optional [above][below].
        if let Some((sign, plain, long)) = ARROWS.iter().find(|(sign, ..)| rest.starts_with(sign)) {
            rest = &rest[sign.len()..];
            if !out.is_empty() && !out.ends_with(' ') {
                out.push(' ');
            }
            let mut texts = Vec::new();
            while let Some((text, len)) = bracketed(rest).filter(|_| texts.len() < 2) {
                texts.push(terms(text, depth + 1));
                rest = &rest[len..];
            }
            match texts.as_slice() {
                [] => out.push_str(&format!("{plain} ")),
                [above] => out.push_str(&format!("{long}{{{above}}} ")),
                [above, below, ..] => out.push_str(&format!("{long}[{{{below}}}]{{{above}}} ")),
            }
            term_start = true;
            continue;
        }
        if c.is_whitespace() {
            let next = after.trim_start();
            // Gas and precipitate: " ^" and " v" standing alone.
            let sign = match next.chars().next() {
                Some('^') => "\\uparrow",
                Some('v') => "\\downarrow",
                _ => "",
            };
            if !sign.is_empty() && next[1..].chars().next().is_none_or(char::is_whitespace) {
                out.push_str(sign);
                rest = &next[1..];
                continue;
            }
            // (words are kept apart: "high temperature")
            let small = |c: char| c.is_ascii_lowercase();
            if s[..s.len() - rest.len()].ends_with(small) && next.starts_with(small) {
                out.push_str("\\ ");
            } else if !out.ends_with(' ') {
                out.push(' ');
            }
            term_start = true;
            rest = next;
            continue;
        }
        if term_start && (c == '+' || c == '-' || c == '=') {
            out.push(c);
            out.push(' ');
            rest = after;
            continue;
        }
        if c == '*' || c == '·' || (c == '.' && !term_start) {
            out.push_str("\\cdot ");
            term_start = true;
            rest = after;
            continue;
        }
        if c.is_ascii_digit() && term_start {
            // A coefficient (2, 1/2, 0.5).
            let len = run(rest, |c| c.is_ascii_digit() || c == '/' || c == '.');
            let number = &rest[..len];
            match number.split_once('/') {
                Some((a, b)) if !a.is_empty() && !b.is_empty() && !b.contains('/') => {
                    out.push_str(&format!("\\tfrac{{{a}}}{{{b}}}"))
                }
                _ => out.push_str(number),
            }
            rest = &rest[len..];
            term_start = false;
            continue;
        }
        // Maths of its own: $x$.
        if c == '$' {
            let len = after.find('$').unwrap_or(after.len());
            out.push_str(&format!("{{{}}}", &after[..len]));
            rest = after.get(len + 1..).unwrap_or("");
            term_start = false;
            continue;
        }
        if c == '\\' {
            let name = run(after, |c| c.is_ascii_alphabetic());
            if name == 0 {
                // \, or \\ or \{
                let len = after.chars().next().map_or(0, char::len_utf8);
                out.push_str(&rest[..1 + len]);
                rest = &after[len..];
                continue;
            }
            let command = &rest[..1 + name];
            rest = &after[name..];
            if let Some((bond, tail)) = braced(rest).filter(|_| command == "\\bond") {
                out.push_str(BONDS.iter().find(|(sign, _)| *sign == bond.trim()).map_or("\\mathord{-}", |(_, bond)| bond));
                rest = tail;
                continue;
            }
            // Any other with what it is given: \Delta, \text{...}
            out.push_str(command);
            while let Some((_, tail)) = braced(rest) {
                out.push_str(&rest[..rest.len() - tail.len()]);
                rest = tail;
            }
            if !out.ends_with('}') {
                out.push(' ');
            }
            term_start = false;
        } else if c == '{' {
            let Some((inner, tail)) = braced(rest) else {
                out.push(c);
                rest = after;
                continue;
            };
            // {Gluconic acid}: words, or else a group.
            let word = !inner.contains(['\\', '$'])
                && inner.as_bytes().windows(3).any(|w| w.iter().all(u8::is_ascii_lowercase));
            out.push_str(&if word { format!("\\text{{{inner}}}") } else { format!("{{{}}}", terms(inner, depth + 1)) });
            rest = tail;
            term_start = false;
        } else if c.is_ascii_uppercase() {
            let len = 1 + run(after, |c| c.is_ascii_lowercase());
            out.push_str(&format!("\\mathrm{{{}}}", &rest[..len]));
            rest = &rest[len..];
            term_start = false;
        } else if c.is_ascii_lowercase() {
            let len = run(rest, |c| c.is_ascii_lowercase());
            // An unknown count, nH2O or n H2O, is maths; pH, e- and words are not.
            let counted = rest[len..].trim_start().starts_with(|c: char| c.is_ascii_uppercase() || c == '(');
            let names = ["pH", "pOH", "pK", "pC", "iPr", "iBu"];
            if len == 1 && term_start && counted && !names.iter().any(|name| rest.starts_with(name)) {
                out.push(c);
            } else {
                out.push_str(&format!("\\mathrm{{{}}}", &rest[..len]));
            }
            rest = &rest[len..];
            term_start = false;
        } else if c == '(' || c == '[' {
            // A state, (aq) (s) (l) (g), upright; otherwise a group.
            if let Some(state) = ["(aq)", "(s)", "(l)", "(g)"].iter().find(|state| rest.starts_with(**state)) {
                out.push_str(&format!("\\mathrm{{{state}}}"));
                rest = &rest[state.len()..];
                term_start = false;
                continue;
            }
            out.push(c);
            rest = after;
            term_start = true;
            continue;
        } else if c == ')' || c == ']' {
            out.push(c);
            rest = after;
            term_start = false;
        } else if !(c == '^' || c == '_') {
            // Bonds, and anything else as it is.
            match c {
                '-' => out.push_str("\\mathord{-}"),
                '=' => out.push_str("\\mathord{=}"),
                '#' => out.push_str("\\mathord{\\equiv}"),
                _ => out.push(c),
            }
            rest = after;
            continue;
        }
        // Numbers before their element, one above the other: ^{227}_{90}Th.
        if c == '^' || c == '_' {
            let (mut above, mut below) = (String::new(), String::new());
            while rest.starts_with(['^', '_']) {
                let slot = if rest.starts_with('^') { &mut above } else { &mut below };
                *slot = script(taken(&mut rest));
            }
            out.push_str(&format!("\\prescript{{{above}}}{{{below}}}{{}}"));
            continue;
        }
        // After a symbol or group: a count, then a charge or the like.
        // (the count may come last: Fe^{III}2)
        let mut counted = false;
        while let Some(sign) = rest.chars().next().filter(|c| matches!(c, '^' | '_') || (c.is_ascii_digit() && !counted)) {
            if sign != '^' {
                counted = true;
            }
            if sign.is_ascii_digit() {
                let len = run(rest, |c| c.is_ascii_digit());
                out.push_str(&format!("_{{{}}}", &rest[..len]));
                rest = &rest[len..];
                continue;
            }
            out.push_str(&format!("{sign}{{{}}}", script(taken(&mut rest))));
        }
        // "Na+", "OH-", "e-", "[H+]": a sign stuck to the formula, then its end.
        if rest.starts_with(['+', '-'])
            && rest[1..].chars().next().is_none_or(|c| c.is_whitespace() || "})],;/".contains(c))
        {
            out.push_str(&format!("^{{{}}}", &rest[..1]));
            rest = &rest[1..];
        }
    }
    out.trim().to_string()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn formulas_counts_and_coefficients() {
        assert_eq!(
            expand(r"\ce{2H2 + O2 -> 2H2O}"),
            r"{2\mathrm{H}_{2} + \mathrm{O}_{2} \rightarrow 2\mathrm{H}_{2}\mathrm{O}}"
        );
    }

    #[test]
    fn charges_states_and_arrows() {
        assert_eq!(expand(r"\ce{SO4^2-}"), r"{\mathrm{S}\mathrm{O}_{4}^{2-}}");
        assert_eq!(expand(r"\ce{Fe^{3+}}"), r"{\mathrm{Fe}^{3+}}");
        assert_eq!(expand(r"\ce{Na+ + Cl- -> NaCl(s)}"),
            r"{\mathrm{Na}^{+} + \mathrm{Cl}^{-} \rightarrow \mathrm{Na}\mathrm{Cl}\mathrm{(s)}}");
        assert_eq!(expand(r"\ce{N2 + 3H2 <=>[Fe] 2NH3}"),
            r"{\mathrm{N}_{2} + 3\mathrm{H}_{2} \xrightleftharpoons{\mathrm{Fe}} 2\mathrm{N}\mathrm{H}_{3}}");
        assert_eq!(expand(r"\ce{Ca(OH)2}"), r"{\mathrm{Ca}(\mathrm{O}\mathrm{H})_{2}}");
    }

    /// From mhchem's manual, mostly.
    #[test]
    fn conditions_bonds_and_isotopes() {
        for (ce, expected) in [
            (r"CaCO3 ->[\Delta] CaO", r"\mathrm{Ca}\mathrm{C}\mathrm{O}_{3} \xrightarrow{\Delta} \mathrm{Ca}\mathrm{O}"),
            (r"A ->[H2O][high heat] B", r"\mathrm{A} \xrightarrow[{\mathrm{high}\ \mathrm{heat}}]{\mathrm{H}_{2}\mathrm{O}} \mathrm{B}"),
            (r"A ->[{[Ag+]}] B", r"\mathrm{A} \xrightarrow{{[\mathrm{Ag}^{+}]}} \mathrm{B}"),
            (r"HC#C-CH=O", r"\mathrm{H}\mathrm{C}\mathord{\equiv}\mathrm{C}\mathord{-}\mathrm{C}\mathrm{H}\mathord{=}\mathrm{O}"),
            (r"A\bond{...}B", r"\mathrm{A}\mathord{\cdots}\mathrm{B}"),
            (r"^{227}_{90}Th+", r"\prescript{227}{90}{}\mathrm{Th}^{+}"),
            (r"n + ^14C -> e-", r"\mathrm{n} + \prescript{14}{}{}\mathrm{C} \rightarrow \mathrm{e}^{-}"),
            (r"[H+][OH-]", r"[\mathrm{H}^{+}][\mathrm{O}\mathrm{H}^{-}]"),
            (r"Fe^IIFe^{III}2O4", r"\mathrm{Fe}^{\mathrm{II}}\mathrm{Fe}^{\mathrm{III}}_{2}\mathrm{O}_{4}"),
            (r"1/2 O2 + n H2O", r"\tfrac{1}{2} \mathrm{O}_{2} + n \mathrm{H}_{2}\mathrm{O}"),
            (r"pH = 7", r"\mathrm{p}\mathrm{H} = 7"),
            (r"{Gluconic acid} + X_{$x$}", r"\text{Gluconic acid} + \mathrm{X}_{x}"),
            (r"$K_a$ -> \alpha-D", r"{K_a} \rightarrow \alpha \mathord{-}\mathrm{D}"),
        ] {
            assert_eq!(formula(ce), expected, "{ce}");
        }
        for (pu, expected) in [
            ("1.2e-3 mol*L-1", r"1.2\cdot 10^{-3}\ \mathrm{mol\cdot L^{-1}}"),
            ("9.81 m s^-2", r"9.81\ \mathrm{m}\ \mathrm{s^{-2}}"),
            ("25%", r"25\mathrm{\%}"),
        ] {
            assert_eq!(units(pu), expected, "{pu}");
        }
    }

    #[test]
    fn hydrates_gases_and_units() {
        assert_eq!(expand(r"\ce{CuSO4*5H2O}"), r"{\mathrm{Cu}\mathrm{S}\mathrm{O}_{4}\cdot 5\mathrm{H}_{2}\mathrm{O}}");
        assert_eq!(expand(r"\ce{CO2 ^}"), r"{\mathrm{C}\mathrm{O}_{2}\uparrow}");
        assert_eq!(expand(r"x = \pu{25 kJ/mol}"), r"x = {25\ \mathrm{kJ/mol}}");
        // One without braces doesn't stop the next.
        assert_eq!(expand(r"\ce H, \ce{O2}"), r"\ce H, {\mathrm{O}_{2}}");
        // Other commands are left alone.
        assert_eq!(expand(r"\cedilla{c}"), r"\cedilla{c}");
    }
}
