// The tree as the DOM Standard has it, over linkedom's nodes: putting nodes in
// and taking them out (with the errors browsers give), attributes, class
// lists, collections that follow the tree (childNodes, children,
// getElementsBy...) and MutationObserver. linkedom's own are approximations:
// its collections stand still, so a loop that empties one never ends.
//
// linkedom keeps a document as one list in document order: [NEXT] and [PREV]
// link an element, its attributes, its children and its end ([END]).
import * as linkedom from "linkedom";
// (relative paths: not exported, and the same modules linkedom uses)
import { CONTENT, END, NEXT, PREV, PRIVATE, START, VALUE, MIME } from "../node_modules/linkedom/esm/shared/symbols.js";
import {
    attributeChangedCallback, connectedCallback, disconnectedCallback,
} from "../node_modules/linkedom/esm/interface/custom-element-registry.js";
import { Attr } from "../node_modules/linkedom/esm/interface/attr.js";
import { CharacterData } from "../node_modules/linkedom/esm/interface/character-data.js";
import { Text } from "../node_modules/linkedom/esm/interface/text.js";
import { ParentNode } from "../node_modules/linkedom/esm/mixin/parent-node.js";
import { TextElement } from "../node_modules/linkedom/esm/html/text-element.js";
import { define, document } from "./dom.js";
import { handlerAttributeChanged } from "./events.js";

const { Document, DocumentFragment, DocumentType, Element, HTMLElement, Node, NodeList, SVGElement } = linkedom;
const ELEMENT = 1, ATTRIBUTE = 2, TEXT = 3, FRAGMENT = 11, NODE_END = -1;

const fail = (message, name) => new DOMException(message, name);
const methods = (proto, all) => {
    for (const name of Reflect.ownKeys(all))
        Object.defineProperty(proto, name, { ...Object.getOwnPropertyDescriptor(all, name), enumerable: false });
};

// -------------------------------------------------- noticing what changes --

// Counts of changes: to the shape of any tree, to any attribute, and to the
// page itself (what is laid out).
let shape = 0, attributes = 0, page = 0;
export const pageVersion = () => page;

const isElement = node => node.nodeType === ELEMENT;
export const inHtml = node => (node.nodeType === 9 ? node : node.ownerDocument)[MIME].ignoreCase;
const lastOf = node => (isElement(node) ? node[END] : node);

function touched(node) {
    if (node.nodeType === 9 ? node === document : node.isConnected && node.ownerDocument === document) page++;
}

let observing = 0; // observers with something to observe
const registrations = new WeakMap(); // node -> [{ observer, options }]

function queueRecord(type, target, details) {
    if (!observing) return;
    const interested = new Map();
    for (let node = target; node; node = node.parentNode)
        for (const { observer, options } of registrations.get(node) ?? []) {
            if (node !== target && !options.subtree) continue;
            if (!options[type]) continue;
            if (type === "attributes" && options.attributeFilter && !options.attributeFilter.includes(details.attributeName)) continue;
            const wanted = type === "attributes" ? options.attributeOldValue : options.characterDataOldValue;
            interested.set(observer, interested.get(observer) || (type !== "childList" && !!wanted));
        }
    for (const [observer, wanted] of interested)
        observer._queue({
            type, target, addedNodes: list(details.addedNodes ?? []), removedNodes: list(details.removedNodes ?? []),
            previousSibling: details.previousSibling ?? null, nextSibling: details.nextSibling ?? null,
            attributeName: details.attributeName ?? null, attributeNamespace: null, oldValue: wanted ? details.oldValue : null,
        });
}

class MutationObserver {
    #callback;
    #nodes = new Set();
    #records = [];
    #scheduled = false;
    constructor(callback) {
        if (typeof callback !== "function") throw new TypeError("Failed to construct 'MutationObserver': parameter 1 is not of type 'Function'.");
        this.#callback = callback;
    }
    observe(target, options = {}) {
        if (!(target instanceof Node)) throw new TypeError("Failed to execute 'observe' on 'MutationObserver': parameter 1 is not of type 'Node'.");
        options = { ...options };
        if ((options.attributeOldValue !== undefined || options.attributeFilter !== undefined) && options.attributes === undefined) options.attributes = true;
        if (options.characterDataOldValue !== undefined && options.characterData === undefined) options.characterData = true;
        if (!options.childList && !options.attributes && !options.characterData)
            throw new TypeError("Failed to execute 'observe' on 'MutationObserver': The options object must set at least one of 'attributes', 'characterData', or 'childList' to true.");
        if (options.attributeFilter) options.attributeFilter = Array.from(options.attributeFilter);
        if (!this.#nodes.size) observing++;
        this.#nodes.add(target);
        const all = (registrations.get(target) ?? []).filter(r => r.observer !== this);
        registrations.set(target, [...all, { observer: this, options }]);
    }
    disconnect() {
        if (this.#nodes.size) observing--;
        for (const node of this.#nodes) registrations.set(node, registrations.get(node).filter(r => r.observer !== this));
        this.#nodes.clear();
        this.#records = [];
    }
    takeRecords() { return this.#records.splice(0); }
    _queue(record) {
        this.#records.push(record);
        if (this.#scheduled) return;
        this.#scheduled = true;
        queueMicrotask(() => {
            this.#scheduled = false;
            const records = this.takeRecords();
            if (records.length) this.#callback.call(this, records, this);
        });
    }
}
define("MutationObserver", MutationObserver);
define("WebKitMutationObserver", MutationObserver);

// ------------------------------------------------------------- collections --

const list = nodes => NodeList.from(nodes); // one that stands still
class HTMLCollection extends Array {}
Object.defineProperty(HTMLCollection, Symbol.species, { get: () => Array });
Object.defineProperty(NodeList, Symbol.species, { get: () => Array });
methods(HTMLCollection.prototype, {
    item(i) { return this[i] ?? null; },
    namedItem(name) { return Array.prototype.find.call(this, el => el.id === name || el.getAttribute("name") === name) ?? null; },
});
define("HTMLCollection", HTMLCollection);
define("NodeList", NodeList);

const FIND = Symbol("find"), FOUND = Symbol("found"), WHEN = Symbol("when");
const now = [() => shape, () => shape + attributes];
function nodesOf(live) {
    const when = live[WHEN][0]();
    if (live[WHEN][1] !== when) {
        live[WHEN][1] = when;
        live[FOUND] = live[FIND]();
    }
    return live[FOUND];
}
const isIndex = key => typeof key === "string" && key.charCodeAt(0) >= 48 && key.charCodeAt(0) <= 57;
const liveHandler = {
    get(live, key, receiver) {
        if (isIndex(key)) return nodesOf(live)[key];
        if (key === "length") return nodesOf(live).length;
        if (typeof key === "symbol" || key in live) return Reflect.get(live, key, receiver);
        return live instanceof HTMLCollection ? live.namedItem.call(receiver, key) ?? undefined : undefined;
    },
    set(live, key, value) {
        if (!isIndex(key) && key !== "length") live[key] = value;
        return true;
    },
    has: (live, key) => (isIndex(key) ? key in nodesOf(live) : key in live),
    ownKeys: live => [...nodesOf(live).keys()].map(String),
    getOwnPropertyDescriptor(live, key) {
        if (isIndex(key) && key in nodesOf(live)) return { value: nodesOf(live)[key], enumerable: true, configurable: true };
        return undefined;
    },
};
// A collection that is looked up again when the tree (or, `byAttribute`, an
// attribute) has changed since.
export function liveList(Class, find, byAttribute = false) {
    const live = Object.create(Class.prototype);
    live[FIND] = find;
    live[WHEN] = [now[byAttribute ? 1 : 0], -1];
    return new Proxy(live, liveHandler);
}

// (The plain arrays, for the code here: quicker to go through.)
const childLists = new WeakMap(); // node -> { when, nodes }
export function childrenOf(node) {
    let kept = childLists.get(node);
    if (!kept) childLists.set(node, (kept = { when: -1, nodes: null }));
    if (kept.when !== shape) {
        const nodes = [];
        const end = node[END];
        for (let next = node[NEXT]; next !== end; next = lastOf(next)[NEXT]) if (next.nodeType !== ATTRIBUTE) nodes.push(next);
        kept.when = shape;
        kept.nodes = nodes;
    }
    return kept.nodes;
}
const elementLists = new WeakMap();
export function elementsOf(node) {
    let kept = elementLists.get(node);
    if (!kept) elementLists.set(node, (kept = { when: -1, nodes: null }));
    if (kept.when !== shape) {
        kept.nodes = childrenOf(node).filter(isElement);
        kept.when = shape;
    }
    return kept.nodes;
}
export function attributesOf(element) {
    const all = [];
    for (let next = element[NEXT]; next.nodeType === ATTRIBUTE; next = next[NEXT]) all.push(next);
    return all;
}
// Every element inside, in order.
export function* descendants(node) {
    const end = node[END];
    for (let next = node[NEXT]; next !== end; next = next[NEXT]) if (next.nodeType === ELEMENT) yield next;
}

const lives = new WeakMap(); // node -> name -> collection
function live(node, name, Class, find, byAttribute) {
    let all = lives.get(node);
    if (!all) lives.set(node, (all = new Map()));
    let found = all.get(name);
    if (!found) all.set(name, (found = liveList(Class, find, byAttribute)));
    return found;
}
export const liveOf = live;

methods(ParentNode.prototype, {
    get childNodes() { return live(this, "childNodes", NodeList, () => childrenOf(this)); },
    get children() { return live(this, "children", HTMLCollection, () => elementsOf(this)); },
    get childElementCount() { return elementsOf(this).length; },
    get firstElementChild() { return elementsOf(this)[0] ?? null; },
    get lastElementChild() { return elementsOf(this).at(-1) ?? null; },
    getElementsByTagName(name) {
        name = String(name);
        return live(this, "tag " + name, HTMLCollection, () => {
            const lower = inHtml(this) ? name.toLowerCase() : name;
            const out = [];
            for (const el of descendants(this))
                if (name === "*" || el.localName === (el instanceof HTMLElement ? lower : name)) out.push(el);
            return out;
        });
    },
    getElementsByTagNameNS(namespace, name) {
        return liveList(HTMLCollection, () => [...descendants(this)].filter(el =>
            (namespace === "*" || el.namespaceURI === namespace) && (name === "*" || el.localName === name)));
    },
    getElementsByClassName(names) {
        names = String(names);
        return live(this, "class " + names, HTMLCollection, () => {
            const wanted = names.split(/\s+/).filter(Boolean);
            const out = [];
            if (wanted.length)
                for (const el of descendants(this)) {
                    const own = findAttribute(el, "class")?.[VALUE];
                    if (!own) continue;
                    const classes = own.split(/\s+/);
                    if (wanted.every(name => classes.includes(name))) out.push(el);
                }
            return out;
        }, true);
    },
});
function byId(root, id) {
    id = String(id);
    if (!id) return null;
    const end = root[END];
    for (let next = root[NEXT]; next && next !== end; next = next[NEXT])
        if (next.nodeType === ATTRIBUTE && next.name === "id" && next[VALUE] === id && next.ownerElement !== root) return next.ownerElement;
    return null;
}
for (const proto of [Document.prototype, DocumentFragment.prototype]) methods(proto, { getElementById(id) { return byId(this, id); } });

// ------------------------------------------------------ putting in, taking out --

const link = (before, after) => {
    before[NEXT] = after;
    after[PREV] = before;
};

function adopt(node, owner) {
    if (node.ownerDocument === owner) return;
    const last = lastOf(node);
    for (let next = node; ; next = next[NEXT]) {
        next.ownerDocument = owner;
        if (next === last) break;
    }
}

const documentOf = node => (node.nodeType === 9 ? node : node.ownerDocument);
const what = "The node to be inserted";
function checkInsert(parent, node, before, method) {
    if (!(node instanceof Node)) throw new TypeError(`Failed to execute '${method}' on 'Node': parameter 1 is not of type 'Node'.`);
    if (node.nodeType === ELEMENT || node.nodeType === FRAGMENT)
        for (let p = parent; p; p = p.parentNode || p.host)
            if (p === node) throw fail(`Failed to execute '${method}' on 'Node': The new child element contains the parent.`, "HierarchyRequestError");
    if (before && before.parentNode !== parent)
        throw fail(`Failed to execute '${method}' on 'Node': The node before which the new node is to be inserted is not a child of this node.`, "NotFoundError");
    if (node.nodeType === ATTRIBUTE || node.nodeType === 9)
        throw fail(`Failed to execute '${method}' on 'Node': ${what} is a ${node.nodeName}, which may not be inserted here.`, "HierarchyRequestError");
}

// Takes `nodes`, a run of children of `parent`, out of it.
function cut(parent, nodes) {
    const last = lastOf(nodes.at(-1));
    const previousSibling = nodes[0].previousSibling, nextSibling = nodes.at(-1).nextSibling;
    link(nodes[0][PREV], last[NEXT]);
    for (const node of nodes) {
        node[PREV] = null;
        lastOf(node)[NEXT] = null;
        node.parentNode = null;
    }
    shape++;
    touched(parent);
    queueRecord("childList", parent, { removedNodes: nodes, previousSibling, nextSibling });
    for (const node of nodes) if (isElement(node)) disconnectedCallback(node);
}
function removeNode(node) {
    if (node.parentNode) cut(node.parentNode, [node]);
}
function removeAll(parent) {
    const nodes = childrenOf(parent);
    if (nodes.length) cut(parent, nodes);
}

function insert(parent, node, before) {
    if (before === node) before = node.nextSibling;
    const nodes = node.nodeType === FRAGMENT ? childrenOf(node) : [node];
    if (!nodes.length) return;
    if (node.nodeType === FRAGMENT) cut(node, nodes);
    else removeNode(node);
    const previousSibling = before ? before.previousSibling : parent.lastChild;
    const owner = documentOf(parent);
    const next = before ?? parent[END];
    let previous = next[PREV];
    for (const each of nodes) {
        adopt(each, owner);
        each.parentNode = parent;
        link(previous, each);
        previous = lastOf(each);
    }
    link(previous, next);
    shape++;
    touched(parent);
    queueRecord("childList", parent, { addedNodes: nodes, previousSibling, nextSibling: before });
    for (const each of nodes) if (isElement(each)) connectedCallback(each);
}

// What append(), before() and the like take: nodes, and anything else as text.
function toNode(values, owner) {
    const nodes = values.map(value => (value instanceof Node ? value : new Text(owner, String(value))));
    if (nodes.length === 1) return nodes[0];
    const fragment = owner.createDocumentFragment();
    for (const node of nodes) fragment.insertBefore(node, null);
    return fragment;
}

methods(ParentNode.prototype, {
    insertBefore(node, before) {
        before ??= null;
        if (before?.nodeType === NODE_END) before = null;
        checkInsert(this, node, before, "insertBefore");
        insert(this, node, before);
        return node;
    },
    appendChild(node) {
        checkInsert(this, node, null, "appendChild");
        return this.insertBefore(node, null);
    },
    removeChild(node) {
        if (!(node instanceof Node)) throw new TypeError("Failed to execute 'removeChild' on 'Node': parameter 1 is not of type 'Node'.");
        if (node.parentNode !== this)
            throw fail("Failed to execute 'removeChild' on 'Node': The node to be removed is not a child of this node.", "NotFoundError");
        removeNode(node);
        return node;
    },
    replaceChild(node, old) {
        if (!(old instanceof Node)) throw new TypeError("Failed to execute 'replaceChild' on 'Node': parameter 2 is not of type 'Node'.");
        checkInsert(this, node, null, "replaceChild");
        if (old.parentNode !== this)
            throw fail("Failed to execute 'replaceChild' on 'Node': The node to be replaced is not a child of this node.", "NotFoundError");
        if (node === old) return old;
        let before = old.nextSibling;
        if (before === node) before = node.nextSibling;
        removeNode(old);
        this.insertBefore(node, before);
        return old;
    },
    append(...values) { if (values.length) this.insertBefore(toNode(values, documentOf(this)), null); },
    prepend(...values) { if (values.length) this.insertBefore(toNode(values, documentOf(this)), this.firstChild); },
    replaceChildren(...values) {
        const node = values.length ? toNode(values, documentOf(this)) : null;
        if (node) checkInsert(this, node, null, "replaceChildren");
        removeAll(this);
        if (node) this.insertBefore(node, null);
    },
    normalize() {
        const runs = [];
        const end = this[END];
        for (let next = this[NEXT]; next !== end; next = next[NEXT])
            if (next.nodeType === TEXT && next.previousSibling?.nodeType !== TEXT) runs.push(next);
        for (const first of runs) {
            let data = first.data;
            for (let next = first.nextSibling; next?.nodeType === TEXT; next = first.nextSibling) {
                data += next.data;
                removeNode(next);
            }
            if (!data) removeNode(first);
            else if (data !== first.data) first.data = data;
        }
    },
});

const childMethods = {
    remove() { removeNode(this); },
    before(...values) {
        const parent = this.parentNode;
        if (!parent || !values.length) return;
        let previous = this.previousSibling;
        while (previous && values.includes(previous)) previous = previous.previousSibling;
        const node = toNode(values, documentOf(parent));
        parent.insertBefore(node, previous ? previous.nextSibling : parent.firstChild);
    },
    after(...values) {
        const parent = this.parentNode;
        if (!parent || !values.length) return;
        let next = this.nextSibling;
        while (next && values.includes(next)) next = next.nextSibling;
        parent.insertBefore(toNode(values, documentOf(parent)), next);
    },
    replaceWith(...values) {
        const parent = this.parentNode;
        if (!parent) return;
        let next = this.nextSibling;
        while (next && values.includes(next)) next = next.nextSibling;
        const node = values.length ? toNode(values, documentOf(parent)) : null;
        if (this.parentNode === parent) removeNode(this);
        if (node) parent.insertBefore(node, next);
    },
};
for (const proto of [Element.prototype, CharacterData.prototype, DocumentType.prototype]) methods(proto, childMethods);

const textContent = Object.getOwnPropertyDescriptor(Element.prototype, "textContent").get;
for (const proto of [Element.prototype, DocumentFragment.prototype])
    methods(proto, {
        get textContent() { return textContent.call(this); },
        set textContent(value) {
            removeAll(this);
            if (value !== null && value !== undefined && value !== "") this.insertBefore(new Text(this.ownerDocument, String(value)), null);
        },
    });

methods(CharacterData.prototype, {
    get data() { return this[VALUE]; },
    set data(value) {
        const oldValue = this[VALUE];
        this[VALUE] = value === null ? "" : String(value);
        touched(this);
        queueRecord("characterData", this, { oldValue });
    },
    get nodeValue() { return this[VALUE]; },
    set nodeValue(value) { this.data = value ?? ""; },
    get textContent() { return this[VALUE]; },
    set textContent(value) { this.data = value ?? ""; },
});

// ------------------------------------------------- comparing, class names --

methods(Node.prototype, {
    compareDocumentPosition(other) {
        if (this === other) return 0;
        const path = node => {
            const out = [];
            for (; node; node = node.nodeType === ATTRIBUTE ? node.ownerElement : node.parentNode) out.unshift(node);
            return out;
        };
        const a = path(this), b = path(other);
        if (a[0] !== b[0]) return 1 | 32 | (a.length < b.length ? 4 : 2);
        let i = 0;
        while (i < a.length && i < b.length && a[i] === b[i]) i++;
        if (i === a.length) return 16 | 4;
        if (i === b.length) return 8 | 2;
        const siblings = childrenOf(a[i - 1]);
        return siblings.indexOf(a[i]) < siblings.indexOf(b[i]) ? 4 : 2;
    },
    isEqualNode(other) {
        if (!other || this.nodeType !== other.nodeType || this.nodeName !== other.nodeName) return false;
        if (this instanceof CharacterData) return this.data === other.data;
        if (this.nodeType === ELEMENT) {
            const mine = attributesOf(this);
            if (mine.length !== attributesOf(other).length || !mine.every(a => other.getAttribute(a.name) === a[VALUE])) return false;
        }
        if (!this[END]) return true;
        const mine = childrenOf(this), its = childrenOf(other);
        return mine.length === its.length && mine.every((node, i) => node.isEqualNode(its[i]));
    },
    toString() { return `[object ${this[Symbol.toStringTag]}]`; },
    get [Symbol.toStringTag]() { return this.constructor.name; },
});
Object.defineProperty(NodeList.prototype, Symbol.toStringTag, { value: "NodeList", configurable: true });
Object.defineProperty(HTMLCollection.prototype, Symbol.toStringTag, { value: "HTMLCollection", configurable: true });

const svgName = node => !(node instanceof HTMLElement) || !inHtml(node);
methods(Element.prototype, {
    get tagName() { return svgName(this) ? this.localName : this.localName.toUpperCase(); },
    get nodeName() { return this.tagName; },
    insertAdjacentElement(position, element) {
        const place = String(position).toLowerCase();
        switch (place) {
            case "beforebegin":
            case "afterend":
                if (!this.parentNode) return null;
                this.parentNode.insertBefore(element, place === "afterend" ? this.nextSibling : this);
                return element;
            case "afterbegin":
                this.insertBefore(element, this.firstChild);
                return element;
            case "beforeend":
                this.insertBefore(element, null);
                return element;
        }
        throw fail(`The value provided ('${position}') is not one of 'beforeBegin', 'afterBegin', 'beforeEnd', or 'afterEnd'.`, "SyntaxError");
    },
    insertAdjacentText(position, text) { this.insertAdjacentElement(position, this.ownerDocument.createTextNode(String(text))); },
});

// The nearest <svg> around an SVG element. (linkedom tells SVG elements by
// having this.)
methods(SVGElement.prototype, {
    get ownerSVGElement() {
        for (let node = this.parentNode; node && node instanceof SVGElement; node = node.parentNode) if (node.localName === "svg") return node;
        return null;
    },
    set ownerSVGElement(value) {},
});

// (<script>, <style>, <textarea> and <title> have their own of these)
for (const proto of [TextElement.prototype, linkedom.HTMLStyleElement.prototype])
    for (const name of ["innerHTML", "innerText", "textContent", "toString"]) delete proto[name];

// A <template>'s nodes are in its content, not in itself.
const TEMPLATE = linkedom.HTMLTemplateElement.prototype;
methods(TEMPLATE, {
    get content() {
        this[CONTENT][PRIVATE] = null;
        return this[CONTENT];
    },
});
const { cloneNode } = Element.prototype;
methods(Element.prototype, {
    cloneNode(deep = false) {
        const copy = cloneNode.call(this, !!deep);
        if (deep) {
            const end = this[END];
            for (let from = this, to = copy; from !== end; from = from[NEXT], to = to[NEXT])
                if (from.localName === "template" && from[CONTENT]) for (const node of childrenOf(from.content)) to.content.appendChild(node.cloneNode(true));
        }
        return copy;
    },
});

// -------------------------------------------------------------- attributes --

// HTML attribute names have no case ("onClick" is onclick), SVG's do
// ("viewBox"). linkedom keeps every name as written.
const small = new Set(); // names seen without capitals
function attributeName(element, name) {
    if (small.has(name)) return name;
    name = String(name);
    if (!/[A-Z]/.test(name)) {
        if (small.size < 5000) small.add(name);
        return name;
    }
    return svgName(element) ? name : name.toLowerCase();
}
function findAttribute(element, name) {
    for (let next = element[NEXT]; next.nodeType === ATTRIBUTE; next = next[NEXT]) if (next.name === name) return next;
    return null;
}
const onName = []; // told of every id and name given
export const whenNamed = callback => onName.push(callback);
export function named(element, attribute, value) {
    if (value && (attribute === "id" || attribute === "name")) for (const callback of onName) callback(element, attribute, value);
}
function attributeChanged(element, name, oldValue, value) {
    attributes++;
    touched(element);
    queueRecord("attributes", element, { attributeName: name, oldValue });
    attributeChangedCallback(element, name, oldValue, value);
    if (name.startsWith("on")) handlerAttributeChanged(element, name);
    named(element, name, value);
}
// After the element's others, as in browsers.
export function linkAttribute(element, attribute) {
    let last = element;
    while (last[NEXT].nodeType === ATTRIBUTE) last = last[NEXT];
    const next = last[NEXT];
    link(last, attribute);
    link(attribute, next);
    attribute.ownerElement = element;
}
function addAttribute(element, attribute) {
    linkAttribute(element, attribute);
    attributeChanged(element, attribute.name, null, attribute[VALUE]);
}
function dropAttribute(element, attribute) {
    link(attribute[PREV], attribute[NEXT]);
    attribute.ownerElement = attribute[PREV] = attribute[NEXT] = null;
    attributeChanged(element, attribute.name, attribute[VALUE], null);
}
methods(Attr.prototype, {
    get value() { return this[VALUE]; },
    set value(value) {
        const oldValue = this[VALUE];
        this[VALUE] = String(value);
        if (this.ownerElement) attributeChanged(this.ownerElement, this.name, oldValue, this[VALUE]);
    },
    get nodeValue() { return this[VALUE]; },
    set nodeValue(value) { this.value = value ?? ""; },
    get textContent() { return this[VALUE]; },
    set textContent(value) { this.value = value ?? ""; },
    get prefix() { return this.name.includes(":") ? this.name.split(":")[0] : null; },
    get specified() { return true; },
});

const attributeMethods = {
    setAttribute(name, value) {
        name = attributeName(this, name);
        value = String(value);
        const attribute = findAttribute(this, name);
        if (attribute) attribute.value = value;
        else {
            if (!name || /[\s\/>=\0]/.test(name))
                throw fail(`Failed to execute 'setAttribute' on 'Element': '${name}' is not a valid attribute name.`, "InvalidCharacterError");
            addAttribute(this, new Attr(this.ownerDocument, name, value));
        }
    },
    getAttribute(name) {
        const attribute = findAttribute(this, attributeName(this, name));
        return attribute ? attribute[VALUE] : null;
    },
    getAttributeNode(name) { return findAttribute(this, attributeName(this, name)); },
    hasAttribute(name) { return findAttribute(this, attributeName(this, name)) !== null; },
    getAttributeNames() { return attributesOf(this).map(attribute => attribute.name); },
    removeAttribute(name) {
        const attribute = findAttribute(this, attributeName(this, name));
        if (attribute) dropAttribute(this, attribute);
    },
    toggleAttribute(name, force) {
        if (this.hasAttribute(name)) {
            if (force === undefined || !force) this.removeAttribute(name);
            else return true;
            return false;
        }
        if (force !== undefined && !force) return false;
        this.setAttribute(name, "");
        return true;
    },
    setAttributeNode(attribute) {
        const old = findAttribute(this, attribute.name);
        if (old === attribute) return attribute;
        if (old) dropAttribute(this, old);
        if (attribute.ownerElement) dropAttribute(attribute.ownerElement, attribute);
        addAttribute(this, attribute);
        return old;
    },
    removeAttributeNode(attribute) {
        if (attribute.ownerElement !== this) throw fail("The node provided is owned by another element.", "NotFoundError");
        dropAttribute(this, attribute);
        return attribute;
    },
    // (names with their prefix: xlink:href)
    getAttributeNS(_, name) { return (findAttribute(this, name) ?? attributesOf(this).find(a => a.name.endsWith(":" + name)))?.[VALUE] ?? null; },
    getAttributeNodeNS(_, name) { return findAttribute(this, name) ?? attributesOf(this).find(a => a.name.endsWith(":" + name)) ?? null; },
    hasAttributeNS(_, name) { return this.getAttributeNS(_, name) !== null; },
    setAttributeNS(_, name, value) { this.setAttribute(name, value); },
    removeAttributeNS(_, name) {
        const attribute = this.getAttributeNodeNS(_, name);
        if (attribute) dropAttribute(this, attribute);
    },
};
for (const name of ["getAttribute", "setAttribute"]) delete SVGElement.prototype[name];
methods(Element.prototype, attributeMethods);
{
    const proto = Object.getPrototypeOf(document);
    const { createAttribute } = Document.prototype;
    methods(proto, {
        createAttribute(name) { return createAttribute.call(this, String(name).toLowerCase()); },
        createAttributeNS(_, name) { return createAttribute.call(this, String(name)); },
    });
}

// ---------------------------------------------------------------- classList --

const OWNER = Symbol("owner");
const splitTokens = text => [...new Set(text.split(/[ \t\n\f\r]+/).filter(Boolean))];
class DOMTokenList {
    constructor(element) { this[OWNER] = element; }
    #tokens() { return splitTokens(this.value); }
    #check(tokens, method) {
        return tokens.map(token => {
            token = String(token);
            if (!token) throw fail(`Failed to execute '${method}' on 'DOMTokenList': The token provided must not be empty.`, "SyntaxError");
            if (/[ \t\n\f\r]/.test(token))
                throw fail(`Failed to execute '${method}' on 'DOMTokenList': The token provided ('${token}') contains HTML space characters, which are not valid in tokens.`, "InvalidCharacterError");
            return token;
        });
    }
    #store(tokens) {
        if (tokens.length || this[OWNER].hasAttribute("class")) this[OWNER].setAttribute("class", tokens.join(" "));
    }
    get length() { return this.#tokens().length; }
    get value() { return findAttribute(this[OWNER], "class")?.[VALUE] ?? ""; }
    set value(value) { this[OWNER].setAttribute("class", value); }
    toString() { return this.value; }
    item(i) { return this.#tokens()[i] ?? null; }
    contains(token) { return this.#tokens().includes(String(token)); }
    add(...tokens) { this.#store([...new Set([...this.#tokens(), ...this.#check(tokens, "add")])]); }
    remove(...tokens) {
        tokens = this.#check(tokens, "remove");
        this.#store(this.#tokens().filter(token => !tokens.includes(token)));
    }
    toggle(token, force) {
        [token] = this.#check([token], "toggle");
        const tokens = this.#tokens();
        if (tokens.includes(token)) {
            if (force !== undefined && force) return true;
            this.#store(tokens.filter(t => t !== token));
            return false;
        }
        if (force !== undefined && !force) return false;
        this.#store([...tokens, token]);
        return true;
    }
    replace(token, other) {
        [token, other] = this.#check([token, other], "replace");
        const tokens = this.#tokens();
        if (!tokens.includes(token)) return false;
        this.#store([...new Set(tokens.map(t => (t === token ? other : t)))]);
        return true;
    }
    supports() { throw new TypeError("Failed to execute 'supports' on 'DOMTokenList': DOMTokenList has no supported tokens."); }
    forEach(callback, self) { this.#tokens().forEach((token, i) => callback.call(self, token, i, this)); }
    entries() { return this.#tokens().entries(); }
    keys() { return this.#tokens().keys(); }
    values() { return this.#tokens().values(); }
    [Symbol.iterator]() { return this.#tokens().values(); }
    get [Symbol.toStringTag]() { return "DOMTokenList"; }
}
for (let i = 0; i < 64; i++) Object.defineProperty(DOMTokenList.prototype, String(i), { get() { return this.item(i) ?? undefined; }, configurable: true });
define("DOMTokenList", DOMTokenList);

const classLists = new WeakMap();
methods(Element.prototype, {
    get classList() {
        let own = classLists.get(this);
        if (!own) classLists.set(this, (own = new DOMTokenList(this)));
        return own;
    },
    set classList(value) { this.setAttribute("class", value); },
    get className() { return findAttribute(this, "class")?.[VALUE] ?? ""; },
    set className(value) { this.setAttribute("class", value); },
});
methods(SVGElement.prototype, {
    get className() {
        const element = this;
        return {
            get baseVal() { return element.getAttribute("class") ?? ""; },
            set baseVal(value) { element.setAttribute("class", value); },
            get animVal() { return element.getAttribute("class") ?? ""; },
        };
    },
    set className(value) {},
});
