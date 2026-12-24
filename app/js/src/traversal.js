// Ranges, tree walkers and node iterators as in the DOM Standard. linkedom's
// know neither positions inside text nor filters, and lose their place.
import * as linkedom from "linkedom";
import { define, document } from "./dom.js";

const isText = node => node.nodeType === 3 || node.nodeType === 4 || node.nodeType === 8;
const lengthOf = node => (isText(node) ? node.data.length : node.nodeType === 10 ? 0 : node.childNodes.length);
const indexOf = node => Array.prototype.indexOf.call(node.parentNode.childNodes, node);
const rootOf = node => {
    while (node.parentNode) node = node.parentNode;
    return node;
};
function following(node, root) {
    for (; node && node !== root; node = node.parentNode) if (node.nextSibling) return node.nextSibling;
    return null;
}
const nextIn = (node, root) => node.firstChild || following(node, root);

// Where a position in the tree is from another: -1 before, 0 the same, 1 after.
function compare(nodeA, offsetA, nodeB, offsetB) {
    if (nodeA === nodeB) return Math.sign(offsetA - offsetB);
    const path = node => {
        const out = [node];
        while (node.parentNode) out.unshift((node = node.parentNode));
        return out;
    };
    const a = path(nodeA), b = path(nodeB);
    let i = 0;
    while (i < a.length && i < b.length && a[i] === b[i]) i++;
    if (i === a.length) return offsetA <= indexOf(b[i]) ? -1 : 1; // A holds B
    if (i === b.length) return indexOf(a[i]) < offsetB ? -1 : 1;
    return indexOf(a[i]) < indexOf(b[i]) ? -1 : 1;
}

// ------------------------------------------------------------------ ranges --

const wrong = (message, name) => new DOMException(message, name);

class Range {
    #start = [document, 0];
    #end = [document, 0];

    get startContainer() { return this.#start[0]; }
    get startOffset() { return this.#start[1]; }
    get endContainer() { return this.#end[0]; }
    get endOffset() { return this.#end[1]; }
    get collapsed() { return this.#start[0] === this.#end[0] && this.#start[1] === this.#end[1]; }
    get commonAncestorContainer() {
        let node = this.#start[0];
        while (node && !node.contains(this.#end[0])) node = node.parentNode;
        return node;
    }

    #point(node, offset) {
        if (!node || !node.nodeType) throw new TypeError("parameter 1 is not of type 'Node'.");
        offset = Math.trunc(Number(offset)) || 0;
        if (offset < 0 || offset > lengthOf(node)) throw wrong(`The offset ${offset} is larger than the node's length (${lengthOf(node)}).`, "IndexSizeError");
        return [node, offset];
    }
    #beside(node, after) {
        if (!node?.parentNode) throw wrong("the given Node has no parent.", "InvalidNodeTypeError");
        return [node.parentNode, indexOf(node) + (after ? 1 : 0)];
    }
    #setStart(point) {
        this.#start = point;
        if (rootOf(point[0]) !== rootOf(this.#end[0]) || compare(...point, ...this.#end) > 0) this.#end = point;
    }
    #setEnd(point) {
        this.#end = point;
        if (rootOf(point[0]) !== rootOf(this.#start[0]) || compare(...point, ...this.#start) < 0) this.#start = point;
    }
    setStart(node, offset) { this.#setStart(this.#point(node, offset)); }
    setEnd(node, offset) { this.#setEnd(this.#point(node, offset)); }
    setStartBefore(node) { this.#setStart(this.#beside(node, false)); }
    setStartAfter(node) { this.#setStart(this.#beside(node, true)); }
    setEndBefore(node) { this.#setEnd(this.#beside(node, false)); }
    setEndAfter(node) { this.#setEnd(this.#beside(node, true)); }
    selectNode(node) {
        this.#start = this.#beside(node, false);
        this.#end = this.#beside(node, true);
    }
    selectNodeContents(node) {
        this.#start = this.#point(node, 0);
        this.#end = [node, lengthOf(node)];
    }
    collapse(toStart = false) {
        if (toStart) this.#end = this.#start;
        else this.#start = this.#end;
    }
    cloneRange() {
        const range = new Range();
        range.#start = this.#start;
        range.#end = this.#end;
        return range;
    }
    detach() {}

    compareBoundaryPoints(how, other) {
        const [mine, its] = [[this.#start, other.#start], [this.#end, other.#start], [this.#end, other.#end], [this.#start, other.#end]][how] ?? [];
        if (!mine) throw wrong("The comparison method provided is not supported.", "NotSupportedError");
        if (rootOf(mine[0]) !== rootOf(its[0])) throw wrong("The source range is in a different document than this range.", "WrongDocumentError");
        return compare(...mine, ...its);
    }
    comparePoint(node, offset) {
        const point = this.#point(node, offset);
        if (compare(...point, ...this.#start) < 0) return -1;
        return compare(...point, ...this.#end) > 0 ? 1 : 0;
    }
    isPointInRange(node, offset) { return rootOf(node) === rootOf(this.#start[0]) && this.comparePoint(node, offset) === 0; }
    intersectsNode(node) {
        if (rootOf(node) !== rootOf(this.#start[0])) return false;
        if (!node.parentNode) return true;
        const at = indexOf(node);
        return compare(node.parentNode, at, ...this.#end) < 0 && compare(node.parentNode, at + 1, ...this.#start) > 0;
    }
    #holds(node) {
        return compare(node, 0, ...this.#start) > 0 && compare(node, lengthOf(node), ...this.#end) < 0;
    }

    // Copies what is inside into a fragment, or moves it there ("extract"), or
    // takes it away ("delete").
    #contents(how) {
        const [startNode, startOffset] = this.#start;
        const [endNode, endOffset] = this.#end;
        const fragment = how === "delete" ? null : (startNode.ownerDocument || document).createDocumentFragment();
        if (this.collapsed) return fragment;
        const part = (node, from, to) => {
            if (fragment) {
                const copy = node.cloneNode(false);
                copy.data = node.data.slice(from, to);
                fragment.appendChild(copy);
            }
            if (how !== "clone") node.data = node.data.slice(0, from) + node.data.slice(to);
        };
        if (startNode === endNode && isText(startNode)) {
            part(startNode, startOffset, endOffset);
            this.collapse(true);
            return fragment;
        }
        const common = this.commonAncestorContainer;
        const childOf = node => {
            while (node.parentNode !== common) node = node.parentNode;
            return node;
        };
        const first = startNode === common ? null : childOf(startNode);
        const last = endNode === common ? null : childOf(endNode);
        const inside = Array.from(common.childNodes).filter(node => node !== first && node !== last && this.#holds(node));
        // (where the range is once its contents are gone)
        const left = first ? [common, indexOf(first) + 1] : this.#start;
        // An element only partly inside is copied without the rest of it.
        const partly = (node, from, to) => {
            if (isText(node)) return part(node, from?.[1] ?? 0, to?.[1] ?? node.data.length);
            const range = new Range();
            range.#start = from ?? [node, 0];
            range.#end = to ?? [node, lengthOf(node)];
            const contents = range.#contents(how);
            if (!fragment) return;
            const copy = node.cloneNode(false);
            copy.appendChild(contents);
            fragment.appendChild(copy);
        };
        if (first) partly(first, this.#start, null);
        for (const node of inside) {
            if (how === "clone") fragment.appendChild(node.cloneNode(true));
            else if (how === "extract") fragment.appendChild(node);
            else node.remove();
        }
        if (last) partly(last, null, this.#end);
        if (how !== "clone") this.#start = this.#end = left;
        return fragment;
    }
    cloneContents() { return this.#contents("clone"); }
    extractContents() { return this.#contents("extract"); }
    deleteContents() { this.#contents("delete"); }
    insertNode(node) {
        const [container, offset] = this.#start;
        if (container.nodeType === 8 || (container.nodeType === 3 && !container.parentNode) || node === container)
            throw wrong("This range can't have a node put into it.", "HierarchyRequestError");
        const collapsed = this.collapsed;
        let before = container.nodeType === 3 ? container : container.childNodes[offset] ?? null;
        const parent = before ? before.parentNode : container;
        if (container.nodeType === 3) {
            const rest = container.splitText(offset);
            if (this.#end[0] === container && !collapsed) this.#end = [rest, this.#end[1] - offset];
            before = rest;
        }
        if (node === before) before = node.nextSibling;
        const added = node.nodeType === 11 ? node.childNodes.length : 1;
        if (node.nodeType !== 11) node.remove?.();
        parent.insertBefore(node, before);
        const at = before ? indexOf(before) : parent.childNodes.length;
        if (collapsed) this.#end = [parent, at];
        else if (this.#end[0] === parent && container === parent) this.#end = [parent, Math.min(this.#end[1] + added, parent.childNodes.length)];
    }
    surroundContents(parent) {
        for (const [node] of [this.#start, this.#end]) {
            const element = isText(node) ? node.parentNode : node;
            if (element !== (isText(this.commonAncestorContainer) ? this.commonAncestorContainer.parentNode : this.commonAncestorContainer))
                throw wrong("The Range has partially selected a non-Text node.", "InvalidStateError");
        }
        const contents = this.extractContents();
        parent.replaceChildren();
        this.insertNode(parent);
        parent.appendChild(contents);
        this.selectNode(parent);
    }
    createContextualFragment(html) {
        const template = document.createElement("template");
        template.innerHTML = String(html);
        for (const script of template.content.querySelectorAll("script")) script.replaceWith(script.cloneNode(true)); // (these run)
        return document.adoptNode(template.content);
    }

    #texts(use) {
        const [startNode, startOffset] = this.#start;
        const [endNode, endOffset] = this.#end;
        const root = rootOf(startNode);
        let node = isText(startNode) ? startNode : startNode.childNodes[startOffset] ?? following(startNode, root);
        for (; node; node = nextIn(node, root)) {
            if (compare(node, 0, endNode, endOffset) >= 0 && node !== endNode) return;
            if (node.nodeType === 3 || node.nodeType === 4)
                use(node, node === startNode ? startOffset : 0, node === endNode ? endOffset : node.data.length);
            if (node === endNode && isText(node)) return;
        }
    }
    toString() {
        let out = "";
        this.#texts((node, from, to) => { out += node.data.slice(from, to); });
        return out;
    }
    // Where words are inside an element isn't known: the boxes of the elements
    // that hold the text.
    getClientRects() {
        const elements = new Set();
        this.#texts((node, from, to) => { if (to > from && node.parentNode.nodeType === 1) elements.add(node.parentNode); });
        if (!elements.size) {
            const [container, offset] = this.#start;
            const node = isText(container) ? container.parentNode : container.childNodes[offset] ?? container;
            elements.add(node.nodeType === 1 ? node : node.parentNode);
        }
        const rects = [...elements].filter(node => node?.nodeType === 1).flatMap(node => [...node.getClientRects()]);
        rects.item = i => rects[i] || null;
        return rects;
    }
    getBoundingClientRect() {
        const rects = this.getClientRects();
        if (!rects.length) return new DOMRect(0, 0, 0, 0);
        const left = Math.min(...rects.map(r => r.left)), top = Math.min(...rects.map(r => r.top));
        return new DOMRect(left, top, Math.max(...rects.map(r => r.right)) - left, Math.max(...rects.map(r => r.bottom)) - top);
    }
}
["START_TO_START", "START_TO_END", "END_TO_END", "END_TO_START"].forEach((name, value) => {
    Range[name] = value;
    Range.prototype[name] = value;
});
define("Range", Range);

// ----------------------------------------------------------- walkers --

const [ACCEPT, REJECT, SKIP] = [1, 2, 3];
define("NodeFilter", {
    FILTER_ACCEPT: ACCEPT, FILTER_REJECT: REJECT, FILTER_SKIP: SKIP,
    SHOW_ALL: 0xFFFFFFFF, SHOW_ELEMENT: 1, SHOW_ATTRIBUTE: 2, SHOW_TEXT: 4, SHOW_CDATA_SECTION: 8,
    SHOW_PROCESSING_INSTRUCTION: 0x40, SHOW_COMMENT: 0x80, SHOW_DOCUMENT: 0x100, SHOW_DOCUMENT_TYPE: 0x200, SHOW_DOCUMENT_FRAGMENT: 0x400,
});
class Traversal {
    constructor(root, whatToShow, filter) {
        if (!root?.nodeType) throw new TypeError("parameter 1 is not of type 'Node'.");
        this.root = root;
        this.whatToShow = whatToShow >>> 0;
        this.filter = filter ?? null;
    }
    _test(node) {
        if (!((1 << (node.nodeType - 1)) & this.whatToShow)) return SKIP;
        if (!this.filter) return ACCEPT;
        const answer = typeof this.filter === "function" ? this.filter(node) : this.filter.acceptNode(node);
        return answer === true ? ACCEPT : Number(answer);
    }
}

class TreeWalker extends Traversal {
    constructor(...args) {
        super(...args);
        this.currentNode = this.root;
    }
    #go(node) {
        if (node) this.currentNode = node;
        return node;
    }
    parentNode() {
        let node = this.currentNode;
        while (node && node !== this.root) {
            node = node.parentNode;
            if (node && this._test(node) === ACCEPT) return this.#go(node);
        }
        return null;
    }
    #child(first, next) {
        let node = this.currentNode[first];
        while (node) {
            const answer = this._test(node);
            if (answer === ACCEPT) return this.#go(node);
            if (answer === SKIP && node[first]) {
                node = node[first];
                continue;
            }
            while (node && !node[next]) {
                const parent = node.parentNode;
                if (!parent || parent === this.root || parent === this.currentNode) return null;
                node = parent;
            }
            node = node?.[next];
        }
        return null;
    }
    firstChild() { return this.#child("firstChild", "nextSibling"); }
    lastChild() { return this.#child("lastChild", "previousSibling"); }
    #sibling(first, next) {
        let node = this.currentNode;
        if (node === this.root) return null;
        for (;;) {
            let sibling = node[next];
            while (sibling) {
                node = sibling;
                const answer = this._test(node);
                if (answer === ACCEPT) return this.#go(node);
                sibling = answer === REJECT ? node[next] : node[first] || node[next];
            }
            node = node.parentNode;
            if (!node || node === this.root || this._test(node) === ACCEPT) return null;
        }
    }
    nextSibling() { return this.#sibling("firstChild", "nextSibling"); }
    previousSibling() { return this.#sibling("lastChild", "previousSibling"); }
    nextNode() {
        let node = this.currentNode;
        let answer = ACCEPT;
        for (;;) {
            node = (answer !== REJECT && node.firstChild) || following(node, this.root);
            if (!node) return null;
            answer = this._test(node);
            if (answer === ACCEPT) return this.#go(node);
        }
    }
    previousNode() {
        let node = this.currentNode;
        while (node !== this.root) {
            let sibling = node.previousSibling;
            while (sibling) {
                node = sibling;
                let answer = this._test(node);
                while (answer !== REJECT && node.lastChild) {
                    node = node.lastChild;
                    answer = this._test(node);
                }
                if (answer === ACCEPT) return this.#go(node);
                sibling = node.previousSibling;
            }
            if (node === this.root || !node.parentNode) return null;
            node = node.parentNode;
            if (this._test(node) === ACCEPT) return this.#go(node);
        }
        return null;
    }
}
define("TreeWalker", TreeWalker);

class NodeIterator extends Traversal {
    #at;
    #before = true;
    constructor(...args) {
        super(...args);
        this.#at = this.root;
    }
    get referenceNode() { return this.#at; }
    get pointerBeforeReferenceNode() { return this.#before; }
    #step(forward) {
        let node = this.#at;
        let before = this.#before;
        for (;;) {
            if (before === forward) before = !before;
            else if (forward) node = nextIn(node, this.root);
            else if (node === this.root) node = null;
            else if (node.previousSibling) {
                node = node.previousSibling;
                while (node.lastChild) node = node.lastChild;
            } else node = node.parentNode;
            if (!node) return null;
            if (this._test(node) === ACCEPT) break;
        }
        this.#at = node;
        this.#before = before;
        return node;
    }
    nextNode() { return this.#step(true); }
    previousNode() { return this.#step(false); }
    detach() {}
}
define("NodeIterator", NodeIterator);

const DP = linkedom.Document.prototype;
for (const proto of new Set([DP, Object.getPrototypeOf(document)])) {
    proto.createRange = () => new Range();
    proto.createTreeWalker = (root, whatToShow = 0xFFFFFFFF, filter = null) => new TreeWalker(root, whatToShow, filter);
    proto.createNodeIterator = (root, whatToShow = 0xFFFFFFFF, filter = null) => new NodeIterator(root, whatToShow, filter);
}

linkedom.Text.prototype.splitText = function (offset) {
    offset = Math.trunc(Number(offset)) || 0;
    if (offset < 0 || offset > this.data.length) throw wrong(`The offset ${offset} is larger than the Text node's length.`, "IndexSizeError");
    const rest = this.cloneNode();
    rest.data = this.data.slice(offset);
    this.data = this.data.slice(0, offset);
    this.parentNode?.insertBefore(rest, this.nextSibling);
    return rest;
};
