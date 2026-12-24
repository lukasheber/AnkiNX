// HTML in and out as browsers do it: innerHTML, outerHTML, insertAdjacentHTML
// and DOMParser read markup with the app's HTML5 parser (native.parseHtml),
// and what they give back is written as the HTML Standard says (&nbsp;,
// checked="", no "/>"): templates look for such things in it.
import * as linkedom from "linkedom";
import { Attr } from "../node_modules/linkedom/esm/interface/attr.js";
import { Comment } from "../node_modules/linkedom/esm/interface/comment.js";
import { Text } from "../node_modules/linkedom/esm/interface/text.js";
import { CONTENT, END, NEXT, PREV, VALUE } from "../node_modules/linkedom/esm/shared/symbols.js";
import { native } from "./native.js";
import { document } from "./dom.js";
import { attributesOf, childrenOf, inHtml, linkAttribute, named } from "./tree.js";

const { Element, SVGElement } = linkedom;
const SVG = "http://www.w3.org/2000/svg";

const override = (proto, all) => {
    for (const [name, d] of Object.entries(Object.getOwnPropertyDescriptors(all))) Object.defineProperty(proto, name, { ...d, enumerable: false });
};

// ----------------------------------------------------------------- reading --

// Puts what native.parseHtml found at the end of `parent`, which nothing knows
// of yet: the nodes are linked without telling anyone.
function build(found, parent, owner) {
    let i = 0;
    const append = (to, node) => {
        const end = to[END], previous = end[PREV];
        node.parentNode = to;
        previous[NEXT] = node;
        node[PREV] = previous;
        const last = node[END] ?? node;
        last[NEXT] = end;
        end[PREV] = last;
    };
    const stack = [parent];
    while (i < found.length) {
        const to = stack[stack.length - 1];
        switch (found[i++]) {
            case 0:
                stack.pop();
                break;
            case 1: {
                const name = found[i++], svg = found[i++] === 1;
                const element = svg ? owner.createElementNS(SVG, name) : owner.createElement(name);
                for (let n = found[i++]; n > 0; n--) {
                    const attribute = new Attr(owner, found[i++], found[i++]);
                    linkAttribute(element, attribute);
                    named(element, attribute.name, attribute[VALUE]);
                }
                append(to, element);
                stack.push(!svg && name === "template" ? element.content : element);
                break;
            }
            case 3:
                append(to, new Text(owner, found[i++]));
                break;
            case 8:
                append(to, new Comment(owner, found[i++]));
                break;
            case 10:
                append(to, owner.createDocumentType(found[i++], found[i++], found[i++]));
                break;
        }
    }
}

// Markup as a fragment, read as if it were inside `context`.
export function parseInto(context, html) {
    const owner = context.ownerDocument;
    const fragment = owner.createDocumentFragment();
    if (context instanceof SVGElement && context.localName !== "foreignObject") {
        const inside = owner.createDocumentFragment();
        build(native.parseHtml(`<svg>${html}</svg>`, "div"), inside, owner);
        for (const node of childrenOf(childrenOf(inside)[0])) fragment.appendChild(node);
        fragment.append(...childrenOf(inside).slice(1));
    } else build(native.parseHtml(html, context.localName || "body"), fragment, owner);
    return fragment;
}

const text = html => (html === null ? "" : String(html));
const xml = Object.getOwnPropertyDescriptor(Element.prototype, "innerHTML").set;
function setInner(node, context, html) {
    if (!inHtml(context)) return xml.call(node, text(html));
    const fragment = parseInto(context, text(html));
    const target = node.localName === "template" && node[CONTENT] ? node.content : node;
    target.replaceChildren();
    target.insertBefore(fragment, null);
}
override(Element.prototype, {
    get innerHTML() { return writeInner(this); },
    set innerHTML(html) { setInner(this, this, html); },
    get outerHTML() { return writeOuter(this); },
    set outerHTML(html) {
        const parent = this.parentNode;
        if (!parent) return;
        if (parent.nodeType === 9) throw new DOMException("Failed to set the 'outerHTML' property on 'Element': This element's parent is of type '#document', which is not an element node.", "NoModificationAllowedError");
        parent.replaceChild(parseInto(parent.nodeType === 1 ? parent : document.body, text(html)), this);
    },
    insertAdjacentHTML(position, html) {
        const place = String(position).toLowerCase();
        const outside = place === "beforebegin" || place === "afterend";
        if (outside && !this.parentNode)
            throw new DOMException("Failed to execute 'insertAdjacentHTML' on 'Element': The element has no parent.", "NoModificationAllowedError");
        const context = !outside ? this : this.parentNode.nodeType === 1 ? this.parentNode : document.body;
        this.insertAdjacentElement(place, parseInto(context.localName === "html" ? document.body : context, String(html)));
    },
});
override(linkedom.ShadowRoot.prototype, {
    get innerHTML() { return writeInner(this); },
    set innerHTML(html) { setInner(this, this.host ?? document.body, html); },
});

// A page of its own, from its markup.
const HTMLDocument = Object.getPrototypeOf(document).constructor;
export function parsePage(html) {
    const page = new HTMLDocument();
    build(native.parseHtml(String(html), ""), page, page);
    return page;
}
const parseXml = linkedom.DOMParser.prototype.parseFromString;
linkedom.DOMParser.prototype.parseFromString = function (markup, type) {
    if (String(type).toLowerCase() === "text/html") return parsePage(markup);
    return parseXml.call(this, String(markup), type);
};

// ----------------------------------------------------------------- writing --

const VOID = new Set("area base basefont bgsound br col embed frame hr img input keygen link meta param source track wbr".split(" "));
const RAW = new Set("script style xmp iframe noembed noframes plaintext noscript".split(" "));
const ESCAPES = { "&": "&amp;", "<": "&lt;", ">": "&gt;", "\"": "&quot;", "\u00a0": "&nbsp;" };
// (most have nothing to escape, and looking is quicker than replacing)
const escaper = chars => {
    const any = new RegExp(`[${chars}]`), all = new RegExp(`[${chars}]`, "g");
    return s => (any.test(s) ? s.replace(all, c => ESCAPES[c]) : s);
};
export const escapeText = escaper("&<>\u00a0");
export const escapeAttribute = escaper("&\"\u00a0");
const isRaw = node => node && node.nodeType === 1 && RAW.has(node.localName) && !(node instanceof SVGElement);

// What is in a node; a <template>'s is in its content.
const contentOf = node => childrenOf(node.localName === "template" && node[CONTENT] ? node.content : node);

// Goes through nodes and all that is in them, in the order they are written.
// `one` writes a node, and gives back what goes after its content (then that
// comes too). A loop, as pages may be thousands of elements deep.
function walk(nodes, one, about) {
    const todo = nodes.map(node => [node, about]).reverse(); // the next one last
    while (todo.length) {
        const next = todo.pop();
        if (typeof next === "string") {
            one(next);
            continue;
        }
        const after = one(...next);
        if (!after) continue;
        todo.push(after.end);
        const inside = contentOf(next[0]);
        for (let i = inside.length - 1; i >= 0; i--) todo.push([inside[i], after.about]);
    }
}

function write(nodes) {
    const out = [];
    walk(nodes, node => {
        if (typeof node === "string") {
            out.push(node);
            return;
        }
        switch (node.nodeType) {
            case 1: {
                const tag = node.localName;
                out.push("<", tag);
                for (const attribute of attributesOf(node)) out.push(" ", attribute.name, "=\"", escapeAttribute(attribute[VALUE]), "\"");
                out.push(">");
                return VOID.has(tag) && !(node instanceof SVGElement) ? undefined : { end: `</${tag}>` };
            }
            case 3:
                out.push(isRaw(node.parentNode) ? node.data : escapeText(node.data));
                return;
            case 4:
                out.push(`<![CDATA[${node.data}]]>`);
                return;
            case 8:
                out.push("<!--", node.data, "-->");
                return;
            case 10:
                out.push("<!DOCTYPE ", node.name, ">");
        }
    });
    return out.join("");
}
const writeInner = node => (inHtml(node) ? write(contentOf(node)) : childrenOf(node).map(child => toXml(child)).join(""));
const writeOuter = node => (inHtml(node) ? write([node]) : toXml(node));

// XML, for XMLSerializer (an <svg> to be made a picture of, most often).
const XML_ESCAPES = { "&": "&amp;", "<": "&lt;", ">": "&gt;", "\"": "&quot;", "\t": "&#9;", "\n": "&#10;", "\r": "&#13;" };
export function toXml(root) {
    const out = [];
    walk(root.nodeType === 9 || root.nodeType === 11 ? childrenOf(root) : [root], (node, outer) => {
        if (typeof node === "string") {
            out.push(node);
            return;
        }
        switch (node.nodeType) {
            case 1: {
                const own = inHtml(node) || node instanceof SVGElement ? node.namespaceURI : "";
                const tag = node.localName;
                out.push("<", tag);
                if (own && own !== outer && !node.hasAttribute("xmlns")) out.push(` xmlns="${own}"`);
                for (const a of attributesOf(node)) out.push(` ${a.name}="${a[VALUE].replace(/[&<>"\t\n\r]/g, c => XML_ESCAPES[c])}"`);
                if (contentOf(node).length) {
                    out.push(">");
                    return { end: `</${tag}>`, about: own };
                }
                out.push(own !== "http://www.w3.org/1999/xhtml" ? "/>" : VOID.has(tag) ? " />" : `></${tag}>`);
                return;
            }
            case 3:
                out.push(node.data.replace(/[&<>]/g, c => XML_ESCAPES[c]));
                return;
            case 4:
                out.push(`<![CDATA[${node.data}]]>`);
                return;
            case 8:
                out.push(`<!--${node.data}-->`);
                return;
            case 10:
                out.push(`<!DOCTYPE ${node.name}>`);
        }
    }, "");
    return out.join("");
}
