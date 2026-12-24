// element.style as CSSOM's CSSStyleDeclaration: camelCase, vendor-prefixed
// and custom property names, priorities, cssText, and "" removing a
// property. Every write goes through the style attribute: linkedom's own
// declaration writes the attribute's value behind the DOM's back, which
// mutation observers (and so the renderer) never see.
import * as linkedom from "linkedom";
import { join, partsOf, plainName, readPart, shorthandsOf, valueOf } from "./css_values.js";

export function kebab(name) {
    name = String(name);
    if (name.startsWith("--")) return name;
    if (name.includes("-")) return name.toLowerCase();
    if (name === "cssFloat") return "float";
    return name.replace(/^(webkit|moz|ms|o)(?=[A-Z])/, "-$1").replace(/[A-Z]/g, c => "-" + c.toLowerCase());
}

// "a: b; c: url(x;y) !important" -> [[name, value, important]], keeping
// semicolons inside quotes and brackets (data: URLs).
export function parseDeclarations(text) {
    const out = [];
    let start = 0;
    let depth = 0;
    let quote = "";
    const push = part => {
        const colon = part.indexOf(":");
        if (colon <= 0) return;
        const name = part.slice(0, colon).trim();
        let value = part.slice(colon + 1).trim();
        const important = /!\s*important\s*$/i.test(value);
        if (important) value = value.replace(/!\s*important\s*$/i, "").trim();
        if (name && value) out.push([name.startsWith("--") ? name : name.toLowerCase(), value, important]);
    };
    text = String(text || "");
    for (let i = 0; i < text.length; i++) {
        const c = text[i];
        if (quote) {
            if (c === "\\") i++;
            else if (c === quote) quote = "";
        } else if (c === "\"" || c === "'") quote = c;
        else if (c === "(") depth++;
        else if (c === ")") depth = Math.max(0, depth - 1);
        else if (c === ";" && depth === 0) {
            push(text.slice(start, i));
            start = i + 1;
        }
    }
    push(text.slice(start));
    return out;
}

function serialize(declarations) {
    return declarations.map(([name, value, important]) => `${name}: ${value}${important ? " !important" : ""};`).join(" ");
}

// What the declarations say of a property: its own, its shorthand's, or (a
// shorthand) what its parts say. The last one counts.
function find(declarations, name) {
    const shorthands = shorthandsOf(name), all = partsOf(name);
    for (let i = declarations.length - 1; i >= 0; i--) {
        const [own, value, important] = declarations[i];
        if (own === name) return [value, important];
        if (shorthands.includes(own)) return [readPart(own, value, name), important];
        if (all.includes(own)) break;
    }
    const parts = all.filter(part => !partsOf(part).length).map(part => find(declarations, part));
    if (!parts.length || parts.some(part => !part)) return null;
    const value = join(name, parts.map(([v]) => v));
    return value ? [value, parts.every(([, important]) => important)] : null;
}

const ELEMENT = Symbol("element");

const declarationsOf = style => parseDeclarations(style[ELEMENT].getAttribute("style"));
function store(style, declarations) {
    style[ELEMENT].setAttribute("style", serialize(declarations));
}

// (Methods run with `this` as the proxy below, so state is symbol-keyed,
// not in private fields.)
export class CSSStyleDeclaration {
    constructor(element) {
        this[ELEMENT] = element;
    }
    get cssText() { return serialize(declarationsOf(this)); }
    set cssText(value) {
        const kept = [];
        for (const [written, text, important] of parseDeclarations(value)) {
            const name = plainName(written);
            const v = valueOf(name, text);
            if (v === null) continue;
            const at = kept.findIndex(([n]) => n === name);
            if (at >= 0) kept.splice(at, 1);
            kept.push([name, v, important]);
        }
        store(this, kept);
    }
    get length() { return declarationsOf(this).length; }
    get parentRule() { return null; }
    get cssFloat() { return this.getPropertyValue("float"); }
    set cssFloat(value) { this.setProperty("float", value); }
    item(index) {
        const d = declarationsOf(this)[index];
        return d ? d[0] : "";
    }
    getPropertyValue(name) { return find(declarationsOf(this), plainName(kebab(name)))?.[0] ?? ""; }
    getPropertyPriority(name) { return find(declarationsOf(this), plainName(kebab(name)))?.[1] ? "important" : ""; }
    setProperty(name, value, priority = "") {
        name = plainName(kebab(name));
        value = value == null ? "" : String(value).trim();
        if (value === "") {
            this.removeProperty(name);
            return;
        }
        value = valueOf(name, value);
        if (value === null) return;
        const parts = partsOf(name), shorthands = shorthandsOf(name);
        const old = declarationsOf(this);
        const entry = [name, value, String(priority ?? "").toLowerCase() === "important"];
        const at = old.findIndex(([n]) => n === name);
        // (in its place, unless its shorthand after it would win)
        if (at >= 0 && !old.slice(at).some(([n]) => shorthands.includes(n) || parts.includes(n))) old[at] = entry;
        else {
            old.push(entry);
            if (at >= 0) old.splice(at, 1);
        }
        store(this, old.filter(([n]) => !parts.includes(n)));
    }
    removeProperty(name) {
        name = plainName(kebab(name));
        const old = declarationsOf(this);
        const value = find(old, name)?.[0] ?? "";
        const parts = partsOf(name), shorthands = shorthandsOf(name);
        const left = [];
        for (const declaration of old) {
            const [own, text, important] = declaration;
            if (own === name || parts.includes(own)) continue;
            // A part taken out of a shorthand leaves the others.
            if (shorthands.includes(own)) {
                for (const part of partsOf(own))
                    if (part !== name && !parts.includes(part) && !partsOf(part).length) left.push([part, readPart(own, text, part), important]);
            } else left.push(declaration);
        }
        if (left.length !== old.length || value) store(this, left);
        return value;
    }
    *[Symbol.iterator]() {
        for (const [name] of declarationsOf(this)) yield name;
    }
}

// Property access by name: style.backgroundColor, style["font-size"], style[0].
const proxyHandler = {
    get(target, key) {
        if (typeof key !== "string" || key in target) return Reflect.get(target, key, target);
        if (/^\d+$/.test(key)) return target.item(Number(key));
        return target.getPropertyValue(key);
    },
    set(target, key, value) {
        if (typeof key !== "string" || key in target) return Reflect.set(target, key, value, target);
        target.setProperty(key, value);
        return true;
    },
    has(target, key) { return typeof key === "string" || key in target; },
};

const styles = new WeakMap();
export function styleOf(element) {
    let style = styles.get(element);
    if (!style) styles.set(element, (style = new Proxy(new CSSStyleDeclaration(element), proxyHandler)));
    return style;
}

for (const proto of [linkedom.Element.prototype, linkedom.HTMLElement.prototype, linkedom.SVGElement.prototype])
    Object.defineProperty(proto, "style", {
        get() { return styleOf(this); },
        set(value) { styleOf(this).cssText = value; },
        configurable: true,
    });
