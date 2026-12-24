// The body as HTML for litehtml: the DOM with control state written into
// attributes (checked boxes, typed values, selected options), each element
// tagged data-ankinx-node="<serial>" (taps, controller focus and layout
// answers come back by serial) and, when it has click handlers,
// data-ankinx-click (the reviewer offers it to the controller).
import { native } from "./native.js";
import { document } from "./dom.js";
import { mediaPath } from "./media.js";
import { hasListener } from "./events.js";
import { checkedness, inputType, inputValue, inputValueDirty, selectedness, textareaDirty, textareaValue } from "./forms.js";
import { canvasImage } from "./canvas.js";
import { attributesOf as attributeNodes, childrenOf } from "./tree.js";
import { escapeAttribute, escapeText } from "./markup.js";

const serials = new WeakMap();
let nextSerial = 1;
let bySerial = new Map();

export function serialOf(node) {
    let serial = serials.get(node);
    if (!serial) serials.set(node, (serial = nextSerial++));
    return serial;
}
// The element with this serial in the last serialisation.
export function nodeBySerial(serial) { return bySerial.get(serial) || null; }

const VOID = new Set("area base basefont bgsound br col embed frame hr img input keygen link meta param source track wbr".split(" "));
const RAW = new Set("script style xmp iframe noembed noframes plaintext noscript".split(" "));
const CLICK = ["click", "mousedown", "mouseup", "pointerdown", "pointerup", "touchstart", "touchend"];
// The HTML parser lowercases tag names; SVG's are case-sensitive.
const SVG_TAGS = Object.fromEntries(("altGlyph altGlyphDef altGlyphItem animateColor animateMotion animateTransform " +
    "clipPath feBlend feColorMatrix feComponentTransfer feComposite feConvolveMatrix feDiffuseLighting " +
    "feDisplacementMap feDistantLight feDropShadow feFlood feFuncA feFuncB feFuncG feFuncR feGaussianBlur " +
    "feImage feMerge feMergeNode feMorphology feOffset fePointLight feSpecularLighting feSpotLight feTile " +
    "feTurbulence foreignObject glyphRef linearGradient radialGradient textPath").split(" ").map(n => [n.toLowerCase(), n]));

function attributesOf(el) {
    const attrs = [];
    for (const { name, value } of attributeNodes(el)) attrs.push({ name, value });
    const set = (name, value) => {
        const i = attrs.findIndex(a => a.name === name);
        if (value === null) {
            if (i >= 0) attrs.splice(i, 1);
        } else if (i >= 0) attrs[i].value = value;
        else attrs.push({ name, value });
    };
    if (el.localName === "input") {
        const type = inputType(el);
        if (type === "checkbox" || type === "radio") set("checked", checkedness(el) ? "" : null);
        else if (inputValueDirty(el)) set("value", inputValue(el));
    } else if (el.localName === "option") set("selected", selectedness(el) ? "" : null);
    return attrs;
}

// A node and all that is in it. Not recursive: pages may be hundreds of
// elements deep, and the console's stack is small.
function write(out, root, svg) {
    const todo = [root], inSvgs = [svg]; // the last one is next; end tags are strings
    const add = (node, isSvg) => {
        const children = childrenOf(node);
        for (let i = children.length - 1; i >= 0; i--) todo.push(children[i]), inSvgs.push(isSvg);
    };
    while (todo.length) {
        const node = todo.pop(), isSvg = inSvgs.pop();
        if (typeof node === "string") out.push(node);
        else writeOne(out, node, isSvg, add, end => { todo.push(end); inSvgs.push(false); });
    }
}

function writeOne(out, node, svg, add, after) {
    switch (node.nodeType) {
        case 3:
            out.push(node.parentNode && node.parentNode.nodeType === 1 && RAW.has(node.parentNode.localName) ? node.data : escapeText(node.data));
            return;
        case 4:
            out.push(`<![CDATA[${node.data}]]>`);
            return;
        case 8:
            return;
        case 11:
            add(node, svg);
            return;
        case 1:
            break;
        default:
            return;
    }
    let tag = node.localName;
    if (tag === "template") return; // inert
    const inSvg = svg || tag === "svg";
    if (inSvg) tag = SVG_TAGS[tag] || tag;
    const serial = serialOf(node);
    bySerial.set(serial, node);
    if (tag === "canvas" && !inSvg) {
        // An image of what its context drew (canvas.js), the canvas's size.
        const image = canvasImage(node);
        out.push("<img");
        for (const { name, value } of attributesOf(node))
            if (name !== "width" && name !== "height" && name !== "src") out.push(" ", name, "=\"", escapeAttribute(value), "\"");
        out.push(" width=\"", String(image.width), "\" height=\"", String(image.height), "\" src=\"", escapeAttribute(image.src), "\"");
        out.push(" data-ankinx-node=\"", String(serial), "\"");
        if (hasListener(node, CLICK)) out.push(" data-ankinx-click=\"\"");
        out.push(">");
        return;
    }
    out.push("<", tag);
    const attributes = attributesOf(node);
    for (const { name, value } of attributes) out.push(" ", name, "=\"", escapeAttribute(value), "\"");
    out.push(" data-ankinx-node=\"", String(serial), "\"");
    if (tag !== "body" && tag !== "html" && hasListener(node, CLICK, attributes)) out.push(" data-ankinx-click=\"\"");
    out.push(">");
    if (VOID.has(tag)) return;
    after(`</${tag}>`);
    if (tag === "script") {} // megabytes of it on some cards, and never shown
    else if (tag === "textarea" && textareaDirty(node)) out.push(escapeText(textareaValue(node)));
    else add(node, inSvg && tag !== "foreignObject");
}

// The start tags of the page and its body, as they are now: scripts put
// classes, data-theme and styles there for their CSS to go by.
export function pageTags() {
    const out = [];
    for (const el of [document.documentElement, document.body]) {
        bySerial.set(serialOf(el), el);
        out.push("<", el.localName);
        for (const { name, value } of attributesOf(el)) out.push(" ", name, "=\"", escapeAttribute(value), "\"");
        out.push(" data-ankinx-node=\"", String(serialOf(el)), "\">");
    }
    return out.join("");
}

// The body's content, as the card view lays it out.
export function serializeBody() {
    bySerial = new Map();
    const out = [];
    for (const child of childrenOf(document.body)) write(out, child, false);
    return out.join("");
}

// CSS scripts added to <head>: <style> elements and stylesheet links to
// media files (the card's own CSS is the reviewer's).
export function extraCss() {
    const parts = [];
    for (const el of document.head.querySelectorAll("style, link")) {
        if (el.localName === "style") parts.push(el.textContent);
        else if ((el.getAttribute("rel") || "").toLowerCase().split(/\s+/).includes("stylesheet")) {
            const path = mediaPath(el.getAttribute("href") || "");
            const css = path && native.readMedia(path);
            if (css) parts.push(css);
        }
    }
    return parts.join("\n");
}
