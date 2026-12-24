// CSS values as element.style keeps them: what makes no sense ("NaNpx", a
// width without a unit) is not taken, colours come back as rgb(), and a
// shorthand answers for its parts (margin for marginTop). Only for the
// properties scripts set and read; any other value is taken as it is.

const NAMED = ("aliceblue f0f8ff antiquewhite faebd7 aqua 00ffff aquamarine 7fffd4 azure f0ffff beige f5f5dc bisque ffe4c4 black 000000 " +
    "blanchedalmond ffebcd blue 0000ff blueviolet 8a2be2 brown a52a2a burlywood deb887 cadetblue 5f9ea0 chartreuse 7fff00 chocolate d2691e " +
    "coral ff7f50 cornflowerblue 6495ed cornsilk fff8dc crimson dc143c cyan 00ffff darkblue 00008b darkcyan 008b8b darkgoldenrod b8860b " +
    "darkgray a9a9a9 darkgreen 006400 darkgrey a9a9a9 darkkhaki bdb76b darkmagenta 8b008b darkolivegreen 556b2f darkorange ff8c00 " +
    "darkorchid 9932cc darkred 8b0000 darksalmon e9967a darkseagreen 8fbc8f darkslateblue 483d8b darkslategray 2f4f4f darkslategrey 2f4f4f " +
    "darkturquoise 00ced1 darkviolet 9400d3 deeppink ff1493 deepskyblue 00bfff dimgray 696969 dimgrey 696969 dodgerblue 1e90ff " +
    "firebrick b22222 floralwhite fffaf0 forestgreen 228b22 fuchsia ff00ff gainsboro dcdcdc ghostwhite f8f8ff gold ffd700 goldenrod daa520 " +
    "gray 808080 green 008000 greenyellow adff2f grey 808080 honeydew f0fff0 hotpink ff69b4 indianred cd5c5c indigo 4b0082 ivory fffff0 " +
    "khaki f0e68c lavender e6e6fa lavenderblush fff0f5 lawngreen 7cfc00 lemonchiffon fffacd lightblue add8e6 lightcoral f08080 " +
    "lightcyan e0ffff lightgoldenrodyellow fafad2 lightgray d3d3d3 lightgreen 90ee90 lightgrey d3d3d3 lightpink ffb6c1 lightsalmon ffa07a " +
    "lightseagreen 20b2aa lightskyblue 87cefa lightslategray 778899 lightslategrey 778899 lightsteelblue b0c4de lightyellow ffffe0 " +
    "lime 00ff00 limegreen 32cd32 linen faf0e6 magenta ff00ff maroon 800000 mediumaquamarine 66cdaa mediumblue 0000cd mediumorchid ba55d3 " +
    "mediumpurple 9370db mediumseagreen 3cb371 mediumslateblue 7b68ee mediumspringgreen 00fa9a mediumturquoise 48d1cc mediumvioletred c71585 " +
    "midnightblue 191970 mintcream f5fffa mistyrose ffe4e1 moccasin ffe4b5 navajowhite ffdead navy 000080 oldlace fdf5e6 olive 808000 " +
    "olivedrab 6b8e23 orange ffa500 orangered ff4500 orchid da70d6 palegoldenrod eee8aa palegreen 98fb98 paleturquoise afeeee " +
    "palevioletred db7093 papayawhip ffefd5 peachpuff ffdab9 peru cd853f pink ffc0cb plum dda0dd powderblue b0e0e6 purple 800080 " +
    "rebeccapurple 663399 red ff0000 rosybrown bc8f8f royalblue 4169e1 saddlebrown 8b4513 salmon fa8072 sandybrown f4a460 seagreen 2e8b57 " +
    "seashell fff5ee sienna a0522d silver c0c0c0 skyblue 87ceeb slateblue 6a5acd slategray 708090 slategrey 708090 snow fffafa " +
    "springgreen 00ff7f steelblue 4682b4 tan d2b48c teal 008080 thistle d8bfd8 tomato ff6347 turquoise 40e0d0 violet ee82ee wheat f5deb3 " +
    "white ffffff whitesmoke f5f5f5 yellow ffff00 yellowgreen 9acd32").split(" ");
export const COLORS = new Map();
for (let i = 0; i < NAMED.length; i += 2) COLORS.set(NAMED[i], NAMED[i + 1]);
const OTHER_COLORS = new Set(("currentcolor transparent accentcolor accentcolortext activetext buttonborder buttonface buttontext canvas canvastext " +
    "field fieldtext graytext highlight highlighttext linktext mark marktext selecteditem selecteditemtext visitedtext").split(" "));
const GLOBAL = new Set(["inherit", "initial", "unset", "revert", "revert-layer"]);

const DYNAMIC = /(^|[^\w-])(var|env|attr)\(/i;

function rgb(r, g, b, a = 1) {
    const [x, y, z] = [r, g, b].map(v => Math.round(Math.min(255, Math.max(0, v))));
    a = Math.round(Math.min(1, Math.max(0, a)) * 1000) / 1000;
    return a === 1 ? `rgb(${x}, ${y}, ${z})` : `rgba(${x}, ${y}, ${z}, ${a})`;
}

// A colour as CSSOM writes it, or null.
export function color(value) {
    const v = value.trim().toLowerCase();
    if (COLORS.has(v) || OTHER_COLORS.has(v)) return v;
    const hex = /^#([\da-f]{3,4}|[\da-f]{6}|[\da-f]{8})$/.exec(v)?.[1];
    if (hex) {
        const all = hex.length < 6 ? [...hex].map(c => c + c) : hex.match(/../g);
        const [r, g, b, a = 255] = all.map(x => parseInt(x, 16));
        return rgb(r, g, b, a / 255);
    }
    const call = /^(rgb|hsl)a?\((.*)\)$/.exec(v);
    if (!call) return /^(hwb|lab|lch|oklab|oklch|color|color-mix|light-dark)\(.+\)$/.test(v) ? v : null;
    const parts = call[2].split(/[\s,\/]+/).filter(Boolean);
    if (parts.length < 3 || parts.length > 4 || parts.some(p => !/^(none|[-+]?(\d*\.)?\d+(e[-+]?\d+)?(%|deg|rad|turn|grad)?)$/.test(p))) return /calc\(/.test(v) ? v : null;
    const number = (p, whole) => (p === "none" ? 0 : p.endsWith("%") ? (parseFloat(p) / 100) * whole : parseFloat(p));
    const alpha = parts[3] === undefined ? 1 : number(parts[3], 1);
    if (call[1] === "rgb") return rgb(...parts.slice(0, 3).map(p => number(p, 255)), alpha);
    const turn = parts[0].endsWith("turn") ? 360 : parts[0].endsWith("rad") ? (parts[0].endsWith("grad") ? 0.9 : 180 / Math.PI) : 1;
    const hue = (((parseFloat(parts[0]) || 0) * turn) % 360 + 360) % 360;
    const [s, l] = parts.slice(1, 3).map(p => Math.min(1, Math.max(0, parseFloat(p) / 100 || 0)));
    const f = n => {
        const k = (n + hue / 30) % 12;
        return 255 * (l - s * Math.min(l, 1 - l) * Math.max(-1, Math.min(k - 3, 9 - k, 1)));
    };
    return rgb(f(0), f(8), f(4), alpha);
}

// "1px solid rgba(0, 0, 0, .5)" in its parts.
export function words(value) {
    const out = [];
    let depth = 0, quote = "", word = "";
    for (const c of value) {
        if (quote) {
            if (c === quote) quote = "";
        } else if (c === "\"" || c === "'") quote = c;
        else if (c === "(") depth++;
        else if (c === ")") depth--;
        if (/\s/.test(c) && !depth && !quote) {
            if (word) out.push(word);
            word = "";
        } else word += c;
    }
    if (word) out.push(word);
    return out;
}

const UNITS = /^([-+]?(?:\d+\.?\d*|\.\d+)(?:e[-+]?\d+)?)(px|em|rem|%|vw|vh|vmin|vmax|[sld]v(?:w|h|min|max|i|b)|vi|vb|ex|ch|cap|ic|lh|rlh|cm|mm|q|in|pt|pc|cq(?:w|h|i|b|min|max))$/i;
const plain = n => String(Number(n)).replace(/^(-?)\./, "$10.");
const SIZES = new Set(("auto none normal min-content max-content fit-content stretch -webkit-fill-available -moz-available -webkit-min-content " +
    "-webkit-max-content -webkit-fit-content content thin medium thick smaller larger xx-small x-small small large x-large xx-large xxx-large " +
    "math").split(" "));
function length(word) {
    const unit = UNITS.exec(word);
    if (unit) return plain(unit[1]) + unit[2].toLowerCase();
    if (/^[-+]?0*\.?0+$/.test(word)) return "0px";
    if (SIZES.has(word.toLowerCase())) return word.toLowerCase();
    return /^(calc|min|max|clamp|fit-content|anchor|anchor-size|round|mod|rem|abs)\(.+\)$/i.test(word) ? word : null;
}
const lengths = (most, unitless = false) => value => {
    const all = words(value).map(word => (unitless && /^[-+]?(\d*\.)?\d+$/.test(word) ? plain(word) : length(word)));
    return all.length && all.length <= most && all.every(v => v !== null) ? all.join(" ") : null;
};
const oneOf = text => {
    const all = new Set(text.split(" "));
    return value => (all.has(value.toLowerCase()) ? value.toLowerCase() : null);
};
const pairOf = text => {
    const one = oneOf(text);
    return value => {
        const all = words(value).map(one);
        return all.length && all.length <= 2 && !all.includes(null) ? (all[0] === all[1] ? all[0] : all.join(" ")) : null;
    };
};
const number = value => (/^[-+]?(\d*\.)?\d+(e[-+]?\d+)?$/i.test(value) ? plain(value) : /^(calc|min|max|clamp)\(/i.test(value) ? value : null);
const orPercent = value => (/^[-+]?(\d*\.)?\d+%$/.test(value) ? String(parseFloat(value) / 100) : number(value));

const RULES = new Map();
const rule = (names, test) => names.split(" ").forEach(name => RULES.set(name, test));
rule("width height min-width min-height max-width max-height top right bottom left inset-block-start inset-block-end inset-inline-start " +
    "inset-inline-end margin-top margin-right margin-bottom margin-left padding-top padding-right padding-bottom padding-left " +
    "margin-block-start margin-block-end margin-inline-start margin-inline-end padding-block-start padding-block-end padding-inline-start " +
    "padding-inline-end font-size letter-spacing word-spacing flex-basis row-gap column-gap border-top-width border-right-width " +
    "border-bottom-width border-left-width outline-width outline-offset text-underline-offset text-decoration-thickness column-width " +
    "block-size inline-size", lengths(1));
rule("margin padding inset border-width", lengths(4));
rule("gap margin-block margin-inline padding-block padding-inline inset-block inset-inline border-spacing " +
    "border-top-left-radius border-top-right-radius border-bottom-left-radius border-bottom-right-radius", lengths(2));
rule("line-height tab-size", lengths(1, true));
rule("color background-color border-top-color border-right-color border-bottom-color border-left-color outline-color text-decoration-color " +
    "caret-color column-rule-color", color);
rule("border-color", value => {
    const all = words(value).map(color);
    return all.length && all.length <= 4 && !all.includes(null) ? all.join(" ") : null;
});
rule("opacity", orPercent);
const quoted = value => value.replace(/url\(\s*([^"')\s][^)\s]*)\s*\)/gi, 'url("$1")');
rule("background-image", quoted);
rule("font-family", value => value.replace(/'([^'"]*)'/g, '"$1"'));
rule("flex-grow flex-shrink", number);
rule("z-index", value => (/^[-+]?\d+$/.test(value) ? plain(value) : /^auto$/i.test(value) ? "auto" : null));
rule("order", value => (/^[-+]?\d+$/.test(value) ? plain(value) : null));
rule("font-weight", value => (/^(normal|bold|bolder|lighter)$/i.test(value) ? value.toLowerCase() : /^\d+(\.\d+)?$/.test(value) && value >= 1 && value <= 1000 ? plain(value) : null));
rule("display", value => {
    value = value.toLowerCase().replace(/^-webkit-(inline-)?(flex|box)$/, (_, inline = "", kind) => (kind === "flex" ? inline + "flex" : `-webkit-${inline}box`));
    return /^(none|contents|(block|inline|run-in)( (flow|flow-root|table|flex|grid|ruby))?|flow|flow-root|table|flex|grid|ruby|list-item|(block|inline) .*list-item|inline-(block|table|flex|grid)|table-(row|cell|column|caption|row-group|header-group|footer-group|column-group)|ruby-(base|text|base-container|text-container)|math|-webkit-(inline-)?box)$/.test(value) ? value : null;
});
rule("visibility", oneOf("visible hidden collapse"));
rule("position", oneOf("static relative absolute fixed sticky -webkit-sticky"));
rule("float", oneOf("left right none inline-start inline-end"));
rule("clear", oneOf("left right both none inline-start inline-end"));
rule("text-align", oneOf("left right center justify start end match-parent -webkit-center -webkit-left -webkit-right -internal-center"));
rule("overflow-x overflow-y", oneOf("visible hidden clip scroll auto overlay"));
rule("overflow", pairOf("visible hidden clip scroll auto overlay"));
rule("box-sizing", oneOf("content-box border-box"));
rule("flex-direction", oneOf("row row-reverse column column-reverse"));
rule("flex-wrap", oneOf("nowrap wrap wrap-reverse"));
rule("text-transform", oneOf("none capitalize uppercase lowercase full-width full-size-kana math-auto"));
rule("font-style", value => (/^(normal|italic|oblique( [-+.\d]+(deg|rad|turn|grad))?)$/i.test(value) ? value.toLowerCase() : null));
rule("pointer-events", oneOf("auto none visiblepainted visiblefill visiblestroke visible painted fill stroke bounding-box all"));
const LINE = "none hidden dotted dashed solid double groove ridge inset outset";
rule("border-top-style border-right-style border-bottom-style border-left-style", oneOf(LINE));

// What the property takes from `value`, or null: not a value of it.
export function valueOf(name, value) {
    value = value.trim();
    if (!value || name.startsWith("--")) return value || null;
    if (DYNAMIC.test(value)) return value;
    if (GLOBAL.has(value.toLowerCase())) return value.toLowerCase();
    if (/(^|[\s(,])(NaN|undefined|null|Infinity)(px|em|rem|%|deg|s|ms|vh|vw|\b)/.test(value) || /;|![^\s"')]*$/.test(value.replace(/"[^"]*"|'[^']*'|\([^)]*\)/g, ""))) return null;
    const test = RULES.get(name);
    return test ? test(value) : value;
}
export const known = name => RULES.has(name);

// -------------------------------------------------------------- shorthands --

const SIDES = ["top", "right", "bottom", "left"];
const PARTS = new Map(); // shorthand -> [longhand, ...]
const PARENTS = new Map(); // longhand -> [shorthand, ...]
const READERS = new Map(); // shorthand -> value -> { longhand: value }
function shorthand(name, parts, read) {
    PARTS.set(name, parts);
    READERS.set(name, read);
    for (const part of parts) PARENTS.set(part, [...(PARENTS.get(part) ?? []), name]);
}
const box = parts => value => {
    const all = words(value);
    const [top, right = top, bottom = top, left = right] = all;
    return Object.fromEntries(parts.map((part, i) => [part, [top, right, bottom, left][i]]));
};
for (const name of ["margin", "padding"]) shorthand(name, SIDES.map(s => `${name}-${s}`), box(SIDES.map(s => `${name}-${s}`)));
shorthand("inset", SIDES, box(SIDES));
for (const kind of ["width", "style", "color"]) shorthand("border-" + kind, SIDES.map(s => `border-${s}-${kind}`), box(SIDES.map(s => `border-${s}-${kind}`)));
const CORNERS = ["top-left", "top-right", "bottom-right", "bottom-left"].map(c => `border-${c}-radius`);
shorthand("border-radius", CORNERS, value => {
    const [across, down] = value.split("/").map(part => box(CORNERS)(part));
    return down ? Object.fromEntries(CORNERS.map(c => [c, `${across[c]} ${down[c]}`])) : across;
});
const line = value => {
    const out = { width: "medium", style: "none", color: "currentcolor" };
    for (const word of words(value)) {
        if (length(word) !== null && !/^(none|auto|normal)$/i.test(word)) out.width = length(word);
        else if (LINE.split(" ").includes(word.toLowerCase())) out.style = word.toLowerCase();
        else if (color(word)) out.color = color(word);
    }
    return out;
};
const lineParts = side => ["width", "style", "color"].map(kind => `border-${side}-${kind}`);
for (const side of SIDES)
    shorthand("border-" + side, lineParts(side), value => {
        const l = line(value);
        return { [`border-${side}-width`]: l.width, [`border-${side}-style`]: l.style, [`border-${side}-color`]: l.color };
    });
shorthand("border", [...SIDES.flatMap(lineParts), "border-width", "border-style", "border-color"], value => {
    const l = line(value);
    return Object.fromEntries([...SIDES.flatMap(side => ["width", "style", "color"].map(kind => [`border-${side}-${kind}`, l[kind]])),
        ...["width", "style", "color"].map(kind => ["border-" + kind, l[kind]])]);
});
shorthand("outline", ["outline-width", "outline-style", "outline-color"], value => {
    const l = line(value);
    return { "outline-width": l.width, "outline-style": l.style, "outline-color": l.color };
});
shorthand("overflow", ["overflow-x", "overflow-y"], value => {
    const [x, y = x] = words(value);
    return { "overflow-x": x, "overflow-y": y };
});
shorthand("gap", ["row-gap", "column-gap"], value => {
    const [row, column = row] = words(value);
    return { "row-gap": row, "column-gap": column };
});
shorthand("background", ["background-color", "background-image"], value => {
    const all = words(value);
    return {
        "background-color": all.map(color).find(Boolean) ?? "initial",
        "background-image": quoted(all.find(word => /^(url|image-set|(-webkit-)?(repeating-)?(linear|radial|conic)-gradient)\(/i.test(word)) ?? "none"),
    };
});
shorthand("flex", ["flex-grow", "flex-shrink", "flex-basis"], value => {
    if (/^none$/i.test(value)) return { "flex-grow": "0", "flex-shrink": "0", "flex-basis": "auto" };
    if (/^auto$/i.test(value)) return { "flex-grow": "1", "flex-shrink": "1", "flex-basis": "auto" };
    const all = words(value), numbers = all.filter(word => number(word) !== null);
    return { "flex-grow": numbers[0] ?? "1", "flex-shrink": numbers[1] ?? "1", "flex-basis": all.find(word => number(word) === null) ?? "0%" };
});

export const partsOf = name => PARTS.get(name) ?? [];
export const shorthandsOf = name => PARENTS.get(name) ?? [];
// The part's value in its shorthand's.
export const readPart = (short, value, part) => (GLOBAL.has(value) || DYNAMIC.test(value) ? (GLOBAL.has(value) ? value : "") : READERS.get(short)(value)[part] ?? "");
// A shorthand put together from its parts, where they were set one by one.
export function join(short, values) {
    if (values.some(v => !v)) return "";
    if (values.every(v => v === values[0]) && short !== "background" && !short.startsWith("flex")) return values[0];
    if (values.length !== 4 || short === "border-radius") return "";
    const [top, right, bottom, left] = values;
    return right !== left ? values.join(" ") : top !== bottom ? `${top} ${right} ${bottom}` : `${top} ${right}`;
}

// Names with a prefix that are the plain property's (webkitTransform).
const PREFIXED = /^-webkit-(transform(-origin|-style)?|transition(-.+)?|animation(-.+)?|border-radius|border-(top|bottom)-(left|right)-radius|box-shadow|box-sizing|flex(-.+)?|align-.+|justify-content|order|filter|opacity|perspective(-origin)?|backface-visibility|background-(size|origin|clip)|column-.+|columns|user-select|clip-path|mask(-.+)?|appearance|hyphens)$/;
export const plainName = name => PREFIXED.exec(name)?.[1] ?? name;

// CSS.supports: what the card view draws.
const DRAWN = new Set(("align-content align-items align-self all animation animation-name aspect-ratio background background-attachment " +
    "background-clip background-image background-origin background-position background-repeat background-size border border-bottom border-collapse " +
    "border-left border-radius border-right border-style border-top box-shadow break-inside caption-side column-count columns contain container " +
    "container-name container-type content counter-increment counter-reset counter-set cursor direction empty-cells filter flex flex-flow font " +
    "font-family font-feature-settings font-variant grid grid-area grid-auto-columns grid-auto-flow grid-auto-rows grid-column grid-row grid-gap " +
    "grid-template grid-template-areas grid-template-columns grid-template-rows hyphens justify-content justify-items justify-self line-break " +
    "list-style list-style-position list-style-type object-fit object-position outline outline-style overflow-wrap place-content place-items " +
    "place-self quotes table-layout text-decoration text-decoration-line text-decoration-style text-indent text-shadow transform transform-origin " +
    "transition user-select vertical-align white-space word-break word-wrap").split(" "));
export function supports(name, value) {
    name = plainName(String(name).trim().toLowerCase());
    if (name.startsWith("--")) return value !== "";
    if (!RULES.has(name) && !DRAWN.has(name)) return false;
    return valueOf(name, String(value)) !== null;
}
