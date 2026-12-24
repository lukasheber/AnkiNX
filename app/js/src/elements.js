// What browsers' elements have and linkedom's don't: tables' rows and cells,
// attributes as properties, dialogs, progress bars, animations (cards don't
// move: an animation is over when its time is) and the document's lists.
import * as linkedom from "linkedom";
import { define, document, ownClasses } from "./dom.js";
import { dispatchEvent, Event, KeyboardEvent } from "./events.js";
import { elementsOf, liveOf } from "./tree.js";

const { Element, HTMLElement, Node, NodeList } = linkedom;

function prop(proto, name, get, set) {
    Object.defineProperty(proto, name, { get, set, configurable: true, enumerable: true });
}
const list = nodes => NodeList.from(nodes);
const live = (node, name, find) => liveOf(node, name, HTMLCollection, find, true);

// ------------------------------------------------- attributes as properties --

const strings = (proto, names, fallback = "") => {
    for (const name of names) {
        const attribute = name.toLowerCase();
        prop(proto, name, function () { return this.getAttribute(attribute) ?? fallback; }, function (v) { this.setAttribute(attribute, String(v)); });
    }
};
const flags = (proto, names) => {
    for (const name of names)
        prop(proto, name, function () { return this.hasAttribute(name.toLowerCase()); }, function (v) { this.toggleAttribute(name.toLowerCase(), !!v); });
};
const numbers = (proto, names, fallback) => {
    for (const name of names)
        prop(proto, name, function () {
            const v = parseInt(this.getAttribute(name.toLowerCase()), 10);
            return Number.isNaN(v) ? fallback : v;
        }, function (v) { this.setAttribute(name.toLowerCase(), String(Math.trunc(Number(v)) || 0)); });
};
const P = name => linkedom[name].prototype;

strings(HTMLElement.prototype, ["autocapitalize", "enterKeyHint", "inputMode", "popover"]);
flags(HTMLElement.prototype, ["autofocus", "inert"]);
prop(HTMLElement.prototype, "translate", function () { return this.closest("[translate]")?.getAttribute("translate") !== "no"; },
    function (v) { this.setAttribute("translate", v ? "yes" : "no"); });
// (These are words, not flags.)
prop(HTMLElement.prototype, "contentEditable", function () {
    const v = this.getAttribute("contenteditable")?.toLowerCase();
    return v === undefined ? "inherit" : v === "" ? "true" : ["true", "false", "plaintext-only"].includes(v) ? v : "inherit";
}, function (v) {
    if (String(v).toLowerCase() === "inherit") this.removeAttribute("contenteditable");
    else this.setAttribute("contenteditable", String(v));
});
prop(HTMLElement.prototype, "isContentEditable", function () {
    for (let el = this; el instanceof HTMLElement; el = el.parentNode) if (el.contentEditable !== "inherit") return el.contentEditable !== "false";
    return false;
});
prop(HTMLElement.prototype, "draggable", function () {
    const v = this.getAttribute("draggable");
    return v === "true" || (v !== "false" && (this.localName === "img" || (this.localName === "a" && this.hasAttribute("href"))));
}, function (v) { this.setAttribute("draggable", v ? "true" : "false"); });
prop(HTMLElement.prototype, "spellcheck", function () { return this.getAttribute("spellcheck") !== "false"; },
    function (v) { this.setAttribute("spellcheck", v ? "true" : "false"); });
// role and aria-*: null without the attribute.
const optional = (name, attribute) => prop(Element.prototype, name, function () { return this.getAttribute(attribute); }, function (v) {
    if (v == null) this.removeAttribute(attribute);
    else this.setAttribute(attribute, String(v));
});
optional("role", "role");
for (const name of ("Atomic AutoComplete Busy Checked ColCount ColIndex ColSpan Current Description Disabled Expanded HasPopup " +
    "Hidden Invalid KeyShortcuts Label Level Live Modal MultiLine MultiSelectable Orientation Placeholder PosInSet Pressed " +
    "ReadOnly Relevant Required RoleDescription RowCount RowIndex RowSpan Selected SetSize Sort ValueMax ValueMin ValueNow ValueText").split(" "))
    optional("aria" + name, "aria-" + name.toLowerCase());

for (const name of ["HTMLDivElement", "HTMLParagraphElement", "HTMLTableElement", "HTMLTableRowElement", "HTMLTableCellElement",
    "HTMLImageElement", "HTMLIFrameElement", "HTMLHRElement", "HTMLHeadingElement", "HTMLTableCaptionElement"])
    if (linkedom[name]) strings(P(name), ["align"]);
strings(P("HTMLFontElement"), ["color", "face", "size"]);

const IMAGE = P("HTMLImageElement");
strings(IMAGE, ["name", "useMap", "border", "longDesc", "referrerPolicy"]);
strings(IMAGE, ["loading"], "eager");
strings(IMAGE, ["decoding"], "auto");
flags(IMAGE, ["isMap"]);
numbers(IMAGE, ["hspace", "vspace"], 0);
// (an address of the page's: "http://.../cat%201.jpg", as Anki's page has it)
prop(IMAGE, "src", function () {
    const src = this.getAttribute("src");
    if (!src) return "";
    try { return new URL(src.trim(), document.baseURI).href; } catch (e) { return src; }
}, function (v) { this.setAttribute("src", String(v)); });
prop(IMAGE, "currentSrc", function () { return this.src; });
prop(IMAGE, "x", function () { return Math.round(this.getBoundingClientRect().left); });
prop(IMAGE, "y", function () { return Math.round(this.getBoundingClientRect().top); });
IMAGE.decode = function () {
    return this.naturalWidth > 0 ? Promise.resolve() : Promise.reject(new DOMException("The source image cannot be decoded.", "EncodingError"));
};

strings(P("HTMLIFrameElement"), ["width", "height", "scrolling", "frameBorder"]);
prop(P("HTMLIFrameElement"), "contentWindow", () => null);
prop(P("HTMLIFrameElement"), "contentDocument", () => null);

const MEDIA = P("HTMLMediaElement");
numbers(P("HTMLVideoElement"), ["width", "height"], 0);
strings(P("HTMLVideoElement"), ["poster"]);
flags(P("HTMLVideoElement"), ["playsInline"]);
prop(P("HTMLVideoElement"), "videoWidth", () => 0);
prop(P("HTMLVideoElement"), "videoHeight", () => 0);
strings(MEDIA, ["preload"], "metadata");
strings(MEDIA, ["crossOrigin"], null);
flags(MEDIA, ["defaultMuted"]);
prop(MEDIA, "error", () => null);
prop(MEDIA, "seeking", () => false);
const outside = () => { throw new DOMException("The index provided is outside the range.", "IndexSizeError"); };
for (const name of ["buffered", "played", "seekable"]) prop(MEDIA, name, () => ({ length: 0, start: outside, end: outside }));
prop(MEDIA, "textTracks", () => []);
Object.assign(MEDIA, { defaultPlaybackRate: 1, preservesPitch: true, srcObject: null });

numbers(P("HTMLLIElement"), ["value"], 0);
strings(P("HTMLLIElement"), ["type"]);
strings(P("HTMLUListElement"), ["type"]);
strings(P("HTMLOListElement"), ["type"]);
numbers(P("HTMLOListElement"), ["start"], 1);
flags(P("HTMLOListElement"), ["reversed"]);
strings(P("HTMLDetailsElement"), ["name"]);
strings(P("HTMLFormElement"), ["name", "rel"]);
strings(P("HTMLStyleElement"), ["media", "type"]);
strings(P("HTMLLinkElement"), ["as", "integrity"]);

const ANCHOR = P("HTMLAnchorElement");
strings(ANCHOR, ["name", "hreflang", "ping", "referrerPolicy"]);
Object.defineProperty(ANCHOR, "toString", { value() { return this.href; }, configurable: true, writable: true });
prop(ANCHOR, "text", function () { return this.textContent; }, function (v) { this.textContent = v; });
for (const name of ["protocol", "host", "hostname", "port", "pathname", "search", "hash"]) {
    const { get } = Object.getOwnPropertyDescriptor(ANCHOR, name);
    prop(ANCHOR, name, get, function (value) {
        try {
            const url = new URL(this.href);
            url[name] = value;
            this.href = url.href;
        } catch (e) {}
    });
}

// ------------------------------------------------------------------- tables --

const TABLE = P("HTMLTableElement");
const children = (el, ...names) => elementsOf(el).filter(c => names.includes(c.localName));
const rowsOf = el => el.localName !== "table" ? children(el, "tr") : [
    ...children(el, "thead").flatMap(rowsOf),
    ...children(el, "tbody", "tr").flatMap(c => (c.localName === "tr" ? [c] : rowsOf(c))),
    ...children(el, "tfoot").flatMap(rowsOf),
];
function insertAt(existing, index, tag, append) {
    index = Math.trunc(Number(index ?? -1));
    if (index < -1 || index > existing.length) outside();
    const added = document.createElement(tag);
    if (index === -1 || index === existing.length) append(added);
    else existing[index].parentNode.insertBefore(added, existing[index]);
    return added;
}
function deleteAt(existing, index) {
    index = Math.trunc(Number(index));
    if (index === -1) index = existing.length - 1;
    if (index === -1) return;
    if (!existing[index]) outside();
    existing[index].remove();
}
strings(TABLE, ["border", "width", "bgColor", "cellPadding", "cellSpacing", "frame", "rules", "summary"]);
prop(TABLE, "rows", function () { return live(this, "rows", () => rowsOf(this)); });
prop(TABLE, "tBodies", function () { return live(this, "tBodies", () => children(this, "tbody")); });
for (const [name, tag, method] of [["caption", "caption", "Caption"], ["tHead", "thead", "THead"], ["tFoot", "tfoot", "TFoot"]]) {
    const place = (table, el) => {
        if (tag === "caption") table.prepend(el);
        else if (tag === "tfoot") table.append(el);
        else table.insertBefore(el, [...table.children].find(c => c.localName !== "caption" && c.localName !== "colgroup") || null);
        return el;
    };
    prop(TABLE, name, function () { return children(this, tag)[0] || null; }, function (el) {
        this["delete" + method]();
        if (el) place(this, el);
    });
    TABLE["create" + method] = function () { return this[name] || place(this, document.createElement(tag)); };
    TABLE["delete" + method] = function () { this[name]?.remove(); };
}
TABLE.createTBody = function () {
    const body = document.createElement("tbody");
    this.insertBefore(body, children(this, "tbody").at(-1)?.nextSibling || null);
    return body;
};
TABLE.insertRow = function (index) {
    return insertAt(rowsOf(this), index, "tr", row =>
        (rowsOf(this).at(-1)?.parentNode || children(this, "tbody").at(-1) || this.createTBody()).append(row));
};
TABLE.deleteRow = function (index) { deleteAt(rowsOf(this), index); };
class HTMLTableSectionElement extends HTMLElement {
    get rows() { return live(this, "rows", () => rowsOf(this)); }
    insertRow(index) { return insertAt(rowsOf(this), index, "tr", row => this.append(row)); }
    deleteRow(index) { deleteAt(rowsOf(this), index); }
}
define("HTMLTableSectionElement", HTMLTableSectionElement);
ownClasses.thead = ownClasses.tbody = ownClasses.tfoot = HTMLTableSectionElement;
const ROW = P("HTMLTableRowElement");
strings(ROW, ["bgColor", "vAlign"]);
prop(ROW, "cells", function () { return live(this, "cells", () => children(this, "td", "th")); });
prop(ROW, "rowIndex", function () { const table = this.closest("table"); return table ? rowsOf(table).indexOf(this) : -1; });
prop(ROW, "sectionRowIndex", function () { return this.parentNode?.nodeType === 1 ? rowsOf(this.parentNode).indexOf(this) : -1; });
ROW.insertCell = function (index) { return insertAt([...this.cells], index, "td", cell => this.append(cell)); };
ROW.deleteCell = function (index) { deleteAt([...this.cells], index); };
const CELL = P("HTMLTableCellElement");
numbers(CELL, ["colSpan", "rowSpan"], 1);
strings(CELL, ["width", "height", "headers", "abbr", "scope", "bgColor", "vAlign"]);
flags(CELL, ["noWrap"]);
prop(CELL, "cellIndex", function () { return this.parentNode?.localName === "tr" ? children(this.parentNode, "td", "th").indexOf(this) : -1; });

// ------------------------------------------- progress bars, meters, dialogs --

const number = (el, name, fallback) => {
    const v = parseFloat(el.getAttribute(name));
    return Number.isFinite(v) ? v : fallback;
};
const PROGRESS = P("HTMLProgressElement"), METER = P("HTMLMeterElement");
const measure = (proto, name, get) => prop(proto, name, get, function (v) {
    if (!Number.isFinite(Number(v))) throw new TypeError(`Failed to set the '${name}' property: The provided double value is non-finite.`);
    this.setAttribute(name, String(Number(v)));
});
const between = (v, low, high) => Math.max(low, Math.min(v, high));
measure(PROGRESS, "max", function () { const v = number(this, "max", 1); return v > 0 ? v : 1; });
measure(PROGRESS, "value", function () { return between(number(this, "value", 0), 0, this.max); });
prop(PROGRESS, "position", function () { return this.hasAttribute("value") ? this.value / this.max : -1; });
measure(METER, "min", function () { return number(this, "min", 0); });
measure(METER, "max", function () { return Math.max(this.min, number(this, "max", 1)); });
measure(METER, "value", function () { return between(number(this, "value", 0), this.min, this.max); });
measure(METER, "low", function () { return between(number(this, "low", this.min), this.min, this.max); });
measure(METER, "high", function () { return between(number(this, "high", this.max), this.low, this.max); });
measure(METER, "optimum", function () { return between(number(this, "optimum", (this.min + this.max) / 2), this.min, this.max); });
for (const proto of [PROGRESS, METER])
    prop(proto, "labels", function () { return list([...document.querySelectorAll("label")].filter(label => label.control === this)); });

class HTMLDialogElement extends HTMLElement {
    get open() { return this.hasAttribute("open"); }
    set open(v) { this.toggleAttribute("open", !!v); }
    get returnValue() { return results.get(this) ?? ""; }
    set returnValue(v) { results.set(this, String(v)); }
    show() { this.setAttribute("open", ""); }
    showModal() { this.setAttribute("open", ""); }
    close(result) {
        if (!this.open) return;
        this.removeAttribute("open");
        if (result !== undefined) this.returnValue = result;
        globalThis.setTimeout(() => dispatchEvent(this, new Event("close")), 0);
    }
    requestClose(result) {
        if (this.open && dispatchEvent(this, new Event("cancel", { cancelable: true }))) this.close(result);
    }
}
const results = new WeakMap();
define("HTMLDialogElement", HTMLDialogElement);
ownClasses.dialog = HTMLDialogElement;

// --------------------------------------------------------------- animations --

// Nothing moves on a card: an animation runs its time and is then finished;
// what it leaves (fill: forwards) is put on the element.
class Animation extends linkedom.EventTarget {
    #timer = null;
    #resolve;
    #reject;
    #before = null;
    constructor(effect = null) {
        super();
        Object.assign(this, { effect, id: "", playState: "idle", playbackRate: 1, currentTime: null, startTime: null, pending: false,
            onfinish: null, oncancel: null, onremove: null, ready: Promise.resolve(this) });
        this.#promise();
    }
    #promise() {
        this.finished = new Promise((resolve, reject) => { [this.#resolve, this.#reject] = [resolve, reject]; });
        this.finished.catch(() => {});
    }
    #event(type) {
        const event = new Event(type);
        event.currentTime = this.currentTime;
        this["on" + type]?.call(this, event);
        dispatchEvent(this, event);
    }
    play() {
        if (this.playState === "finished") this.#promise();
        globalThis.clearTimeout(this.#timer);
        this.playState = "running";
        this.currentTime = 0;
        const time = this.effect ? this.effect.getComputedTiming().endTime : 0;
        if (time < Infinity) this.#timer = globalThis.setTimeout(() => this.finish(), time / (Math.abs(this.playbackRate) || 1));
    }
    pause() {
        globalThis.clearTimeout(this.#timer);
        this.playState = "paused";
    }
    reverse() {
        this.playbackRate = -this.playbackRate;
        this.play();
    }
    updatePlaybackRate(rate) { this.playbackRate = Number(rate); }
    finish() {
        if (this.playState === "finished") return;
        globalThis.clearTimeout(this.#timer);
        this.playState = "finished";
        const timing = this.effect?.getComputedTiming();
        this.currentTime = timing?.endTime ?? 0;
        if (timing?.fill === "forwards" || timing?.fill === "both") this.commitStyles();
        this.#resolve(this);
        this.#event("finish");
    }
    cancel() {
        if (this.playState === "idle") return;
        globalThis.clearTimeout(this.#timer);
        this.playState = "idle";
        this.currentTime = null;
        for (const [name, value] of this.#before ?? []) this.effect.target.style.setProperty(name, value);
        this.#before = null;
        this.#reject(new DOMException("The user aborted a request.", "AbortError"));
        this.#promise();
        this.#event("cancel");
    }
    commitStyles() {
        const { target } = this.effect ?? {};
        if (!target || this.#before) return;
        this.#before = [];
        const frames = this.effect.getKeyframes();
        for (const [key, value] of Object.entries((this.playbackRate < 0 ? frames[0] : frames.at(-1)) ?? {})) {
            if (["offset", "computedOffset", "easing", "composite"].includes(key)) continue;
            const name = key === "cssFloat" ? "float" : key === "cssOffset" ? "offset" : key.startsWith("--") ? key : key.replace(/[A-Z]/g, c => "-" + c.toLowerCase());
            this.#before.push([name, target.style.getPropertyValue(name)]);
            target.style.setProperty(name, value);
        }
    }
    persist() {}
}
class KeyframeEffect {
    #frames;
    #timing;
    constructor(target, frames, timing) {
        this.target = target;
        this.setKeyframes(frames);
        this.#timing = { delay: 0, endDelay: 0, duration: 0, iterations: 1, fill: "auto", direction: "normal", easing: "linear",
            ...(typeof timing === "object" && timing ? timing : { duration: Number(timing) || 0 }) };
        if (typeof this.#timing.duration !== "number") this.#timing.duration = 0;
    }
    // A list of frames, or the properties each with its values.
    setKeyframes(frames) {
        if (!frames || typeof frames !== "object" || typeof frames[Symbol.iterator] === "function") {
            this.#frames = Array.from(frames ?? []);
            return;
        }
        const out = new Map();
        for (const [name, values] of Object.entries(frames))
            [].concat(values).forEach((value, i, all) => {
                const at = all.length === 1 ? 1 : i / (all.length - 1);
                if (!out.has(at)) out.set(at, { offset: null, computedOffset: at });
                out.get(at)[name] = value;
            });
        this.#frames = [...out.values()].sort((a, b) => a.computedOffset - b.computedOffset);
    }
    getKeyframes() { return this.#frames.map(frame => ({ ...frame })); }
    getTiming() { return { ...this.#timing }; }
    updateTiming(timing) { Object.assign(this.#timing, timing); }
    getComputedTiming() {
        const { delay, endDelay, duration, iterations } = this.#timing;
        const activeDuration = duration * iterations || 0;
        return { ...this.#timing, activeDuration, endTime: Math.max(0, delay + activeDuration + endDelay), progress: null, currentIteration: null };
    }
}
define("Animation", Animation);
define("KeyframeEffect", KeyframeEffect);
const animations = new WeakMap();
Element.prototype.animate = function (frames, timing = {}) {
    const animation = new Animation(new KeyframeEffect(this, frames, timing));
    if (typeof timing === "object" && timing?.id) animation.id = String(timing.id);
    animations.set(this, [...this.getAnimations(), animation]);
    animation.play();
    return animation;
};
Element.prototype.getAnimations = function () { return (animations.get(this) ?? []).filter(a => a.playState === "running" || a.playState === "paused"); };
document.getAnimations = () => [];
document.startViewTransition = update => {
    const done = Promise.resolve().then(() => (typeof update === "function" ? update : update?.update)?.());
    return { updateCallbackDone: done, ready: done, finished: done, skipTransition() {} };
};

// --------------------------------------------------------- elements, nodes --

Object.assign(Element.prototype, {
    webkitMatchesSelector(selector) { return this.matches(selector); },
    setPointerCapture() {},
    releasePointerCapture() {},
    hasPointerCapture: () => false,
    requestFullscreen: () => Promise.reject(new TypeError("Fullscreen is not available.")),
    webkitRequestFullscreen() {},
    requestPointerLock: () => Promise.resolve(),
    getHTML() { return this.innerHTML; },
    setHTMLUnsafe(html) { this.innerHTML = html; },
});
for (const proto of [Element.prototype, linkedom.DocumentFragment.prototype])
    proto.moveBefore = function (node, before) { this.insertBefore(node, before ?? null); };
const constants = (C, names) => {
    for (const [name, value] of Object.entries(names))
        for (const target of [C, C.prototype]) if (!(name in target)) Object.defineProperty(target, name, { value, configurable: true });
};
constants(Node, {
    ENTITY_REFERENCE_NODE: 5, ENTITY_NODE: 6, PROCESSING_INSTRUCTION_NODE: 7, NOTATION_NODE: 12,
    DOCUMENT_POSITION_DISCONNECTED: 1, DOCUMENT_POSITION_PRECEDING: 2, DOCUMENT_POSITION_FOLLOWING: 4,
    DOCUMENT_POSITION_CONTAINS: 8, DOCUMENT_POSITION_CONTAINED_BY: 16, DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC: 32,
});
constants(KeyboardEvent, { DOM_KEY_LOCATION_STANDARD: 0, DOM_KEY_LOCATION_LEFT: 1, DOM_KEY_LOCATION_RIGHT: 2, DOM_KEY_LOCATION_NUMPAD: 3 });
if (globalThis.FileReader) constants(globalThis.FileReader, { EMPTY: 0, LOADING: 1, DONE: 2 });
constants(globalThis.HTMLMediaElement, {
    NETWORK_EMPTY: 0, NETWORK_IDLE: 1, NETWORK_LOADING: 2, NETWORK_NO_SOURCE: 3,
    HAVE_NOTHING: 0, HAVE_METADATA: 1, HAVE_CURRENT_DATA: 2, HAVE_FUTURE_DATA: 3, HAVE_ENOUGH_DATA: 4,
});

// ----------------------------------------------------------------- document --

const lists = { forms: "form", images: "img", links: "a[href],area[href]", scripts: "script", anchors: "a[name]", embeds: "embed", plugins: "embed" };
for (const [name, selector] of Object.entries(lists)) prop(document, name, () => live(document, name, () => [...document.querySelectorAll(selector)]));
document.getElementsByName = name => liveOf(document, "name " + name, NodeList,
    () => [...document.querySelectorAll("[name]")].filter(el => el.getAttribute("name") === String(name)), true);
document.adoptNode = node => {
    node.remove?.();
    return node;
};
prop(document, "dir", () => document.documentElement.getAttribute("dir") ?? "", v => document.documentElement.setAttribute("dir", String(v)));
prop(document, "lastModified", () => {
    const d = new Date(), two = n => String(n).padStart(2, "0");
    return `${two(d.getMonth() + 1)}/${two(d.getDate())}/${d.getFullYear()} ${two(d.getHours())}:${two(d.getMinutes())}:${two(d.getSeconds())}`;
});
for (const name of ["fullscreenElement", "webkitFullscreenElement", "pointerLockElement", "pictureInPictureElement"]) prop(document, name, () => null);
for (const name of ["fullscreenEnabled", "webkitFullscreenEnabled", "fullscreen", "webkitHidden"]) prop(document, name, () => false);
document.queryCommandState = document.queryCommandIndeterm = () => false;
document.queryCommandValue = () => "";
document.exitPointerLock = () => {};

// ------------------------------------------------------------------- window --

const marks = [];
const entry = (name, entryType, startTime, duration, detail = null) => {
    const made = { name: String(name), entryType, startTime, duration, detail, toJSON() { return { ...this }; } };
    marks.push(made);
    return made;
};
const clear = (type, name) => {
    for (let i = marks.length; i--;) if (marks[i].entryType === type && (name === undefined || marks[i].name === name)) marks.splice(i, 1);
};
Object.assign(performance, {
    mark: (name, { startTime = performance.now(), detail } = {}) => entry(name, "mark", startTime, 0, detail),
    measure(name, from, to) {
        const options = typeof from === "object" && from ? from : { start: from, end: to };
        const at = (point, fallback) => (point === undefined ? fallback : typeof point === "number" ? point : marks.findLast(m => m.name === String(point))?.startTime);
        const start = at(options.start, 0), end = at(options.end, performance.now());
        if (start === undefined || end === undefined)
            throw new DOMException(`The mark '${start === undefined ? options.start : options.end}' does not exist.`, "SyntaxError");
        return entry(name, "measure", start, options.duration ?? end - start, options.detail);
    },
    getEntries: () => marks.slice(),
    getEntriesByName: (name, type) => marks.filter(m => m.name === String(name) && (!type || m.entryType === type)),
    getEntriesByType: type => marks.filter(m => m.entryType === type),
    clearMarks: name => clear("mark", name),
    clearMeasures: name => clear("measure", name),
    clearResourceTimings() {},
});
AbortSignal.any ??= signals => {
    const controller = new AbortController();
    for (const signal of signals) {
        if (signal.aborted) controller.abort(signal.reason);
        else signal.addEventListener("abort", () => controller.abort(signal.reason));
    }
    return controller.signal;
};
