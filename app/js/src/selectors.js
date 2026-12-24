// querySelector and the like: css-select as linkedom has it, but over plain
// lists of children, keeping the selectors it has read (scripts ask for the
// same ones again and again), and with the error browsers give for one that
// makes no sense.
import * as linkedom from "linkedom";
import { compile } from "css-select";
import { pseudos } from "../node_modules/css-select/dist/pseudo-selectors/pseudos.js";
import { END, NEXT } from "../node_modules/linkedom/esm/shared/symbols.js";
import { childrenOf, elementsOf, inHtml } from "./tree.js";

const { Document, DocumentFragment, Element, HTMLElement, NodeList } = linkedom;

const siblingsOf = el => (el.parentNode ? elementsOf(el.parentNode) : [el]);
const existsOne = (test, nodes) => nodes.some(el => el.nodeType === 1 && (test(el) || existsOne(test, elementsOf(el))));
const findAll = (test, nodes) => nodes.flatMap(el => [...(test(el) ? [el] : []), ...findAll(test, elementsOf(el))]);
const findOne = (test, nodes) => {
    for (const el of nodes) {
        if (test(el)) return el;
        const inside = findOne(test, elementsOf(el));
        if (inside) return inside;
    }
    return null;
};
const adapter = {
    isTag: node => node.nodeType === 1,
    existsOne, findAll, findOne,
    getAttributeValue: (el, name) => el.getAttribute(name) ?? undefined,
    hasAttrib: (el, name) => el.hasAttribute(name),
    getChildren: node => childrenOf(node).filter(child => child.nodeType !== 8),
    getName: el => (el instanceof HTMLElement || !inHtml(el) ? el.localName : el.localName.toLowerCase()),
    getParent: el => (el.parentNode?.nodeType === 1 ? el.parentNode : null),
    getSiblings: siblingsOf,
    prevElementSibling: el => {
        const all = siblingsOf(el);
        return all[all.indexOf(el) - 1] ?? null;
    },
    getText: node => node.textContent,
    removeSubsets: nodes => nodes.filter((node, i) => nodes.indexOf(node) === i && !nodes.some(other => other !== node && other.contains(node))),
};

// (css-select's takes spaces for nothing.)
pseudos.empty = el => !childrenOf(el).some(node => node.nodeType === 1 || (node.nodeType === 3 && node.data));
const PSEUDO_ELEMENT = /::[-\w]|:(before|after|first-l)/;

const kept = new Map(); // selector -> test
function testFor(element, selector) {
    selector = String(selector);
    const html = inHtml(element);
    const scoped = selector.includes(":scope");
    const known = html && !scoped && kept.get(selector);
    if (known) return known;
    let test;
    try {
        if (!selector.trim()) throw new Error("empty");
        // Pseudo-elements are no elements: allowed, and never found.
        const real = PSEUDO_ELEMENT.test(selector) ? selector.split(/,(?![^(]*\))/).filter(s => !PSEUDO_ELEMENT.test(s)).join(",") : selector;
        test = !real ? () => false : compile(real, { context: scoped ? element : undefined, xmlMode: !html, adapter, cacheResults: false });
    } catch (e) {
        throw new DOMException(`'${selector}' is not a valid selector.`, "SyntaxError");
    }
    if (html && !scoped) {
        if (kept.size >= 500) kept.clear();
        kept.set(selector, test);
    }
    return test;
}

const methods = {
    querySelector(selector) {
        const test = testFor(this, selector);
        const end = this[END];
        for (let next = this[NEXT]; next !== end; next = next[NEXT]) if (next.nodeType === 1 && test(next)) return next;
        return null;
    },
    querySelectorAll(selector) {
        const test = testFor(this, selector);
        const end = this[END];
        const found = new NodeList();
        for (let next = this[NEXT]; next !== end; next = next[NEXT]) if (next.nodeType === 1 && test(next)) found.push(next);
        return found;
    },
};
for (const proto of [Element.prototype, Document.prototype, DocumentFragment.prototype])
    for (const [name, value] of Object.entries(methods)) Object.defineProperty(proto, name, { value, writable: true, configurable: true });
Object.assign(Element.prototype, {
    matches(selector) { return testFor(this, selector)(this); },
    closest(selector) {
        const test = testFor(this, selector);
        for (let el = this; el && el.nodeType === 1; el = el.parentNode) if (test(el)) return el;
        return null;
    },
});
