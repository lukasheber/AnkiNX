// What scripts ask SVG elements: sizes and positions (svg.width.baseVal.value,
// viewBox), how long a path is and where it goes (stroke animations of
// characters), the box around a shape. From the attributes alone.
import * as linkedom from "linkedom";
import { define } from "./dom.js";
import { DOMRect } from "./layout.js";

const { SVGElement } = linkedom;
const SVG = SVGElement.prototype;
const NUMBERS = /[-+]?(?:\d*\.\d+|\d+\.?)(?:e[-+]?\d+)?/gi;

function lengthValue(el, name) {
    const text = el.getAttribute(name) ?? "";
    const v = parseFloat(text);
    if (!Number.isFinite(v)) return el.localName === "svg" && (name === "width" || name === "height") ? el.getBoundingClientRect()[name] : 0;
    if (!text.trim().endsWith("%")) return v;
    const side = name === "y" || name === "height" || name === "cy" || name === "ry" ? "height" : "width";
    const owner = el.ownerSVGElement;
    return (v / 100) * (owner ? owner.viewBox.baseVal[side] || lengthValue(owner, side) : el.getBoundingClientRect()[side]);
}
const animated = value => ({ baseVal: value, animVal: value });
for (const name of ["x", "y", "width", "height", "cx", "cy", "r", "rx", "ry", "x1", "y1", "x2", "y2"])
    Object.defineProperty(SVG, name, {
        configurable: true,
        get() {
            const el = this;
            return animated({
                unitType: 1,
                get value() { return lengthValue(el, name); },
                set value(v) { el.setAttribute(name, String(v)); },
                get valueInSpecifiedUnits() { return parseFloat(el.getAttribute(name)) || 0; },
                get valueAsString() { return el.getAttribute(name) ?? "0"; },
            });
        },
    });
Object.defineProperty(SVG, "viewBox", {
    configurable: true,
    get() {
        const [x = 0, y = 0, width = 0, height = 0] = (this.getAttribute("viewBox")?.match(NUMBERS) ?? []).map(Number);
        return animated(new DOMRect(x, y, width, height));
    },
});

class SVGPoint {
    constructor(x = 0, y = 0) { Object.assign(this, { x, y }); }
    matrixTransform({ a = 1, b = 0, c = 0, d = 1, e = 0, f = 0 } = {}) {
        return new SVGPoint(a * this.x + c * this.y + e, b * this.x + d * this.y + f);
    }
}
define("SVGPoint", SVGPoint);
SVG.createSVGPoint = () => new SVGPoint();
SVG.getElementById = function (id) { return this.querySelector("#" + CSS.escape(id)); };

// ---------------------------------------------------------------- outlines --

const COUNTS = { M: 2, L: 2, H: 1, V: 1, C: 6, S: 4, Q: 4, T: 2, A: 7, Z: 0 };

// Path data as straight lines: [[x, y], ...] for each part.
function flatten(d) {
    const parts = [];
    let line = null, x = 0, y = 0, startX = 0, startY = 0, last = "", cx = 0, cy = 0;
    const to = (nx, ny) => {
        if (!line) parts.push((line = [[x, y]]));
        line.push([(x = nx), (y = ny)]);
    };
    const curve = (n, at) => { for (let i = 1; i <= n; i++) to(...at(i / n)); };
    for (const [, letter, rest] of String(d).matchAll(/([a-z])((?:[^a-z]|e(?=[-+\d]))*)/gi)) {
        const type = letter.toUpperCase();
        const count = COUNTS[type];
        if (count === undefined) break;
        if (type === "Z") {
            if (line) to(startX, startY);
            line = null;
            last = type;
            continue;
        }
        // (an arc's two flags may be written with nothing around them)
        const text = type !== "A" ? rest :
            rest.replace(/((?:[-+]?(?:\d*\.\d+|\d+\.?)(?:e[-+]?\d+)?[\s,]*){3}?)([01])[\s,]*([01])[\s,]*([-+.\d]+(?:e[-+]?\d+)?[\s,]*[-+]?(?:\d*\.\d+|\d+\.?)(?:e[-+]?\d+)?)/gi, "$1 $2 $3 $4 ");
        const values = (text.match(NUMBERS) ?? []).map(Number);
        for (let i = 0; i + count <= values.length; i += count) {
            const v = values.slice(i, i + count);
            const [ox, oy] = letter === type ? [0, 0] : [x, y];
            const p = n => [v[n] + ox, v[n + 1] + oy];
            const from = [x, y];
            if (type === "M" && i === 0) {
                line = null;
                [x, y] = [startX, startY] = p(0);
            } else if (type === "M" || type === "L") to(...p(0));
            else if (type === "H") to(v[0] + ox, y);
            else if (type === "V") to(x, v[0] + oy);
            else if (type === "C" || type === "S") {
                const c1 = type === "C" ? p(0) : last === "C" || last === "S" ? [2 * x - cx, 2 * y - cy] : from;
                const c2 = p(count - 4), end = p(count - 2);
                [cx, cy] = c2;
                curve(24, t => [0, 1].map(k => (1 - t) ** 3 * from[k] + 3 * (1 - t) ** 2 * t * c1[k] + 3 * (1 - t) * t * t * c2[k] + t ** 3 * end[k]));
            } else if (type === "Q" || type === "T") {
                const c = type === "Q" ? p(0) : last === "Q" || last === "T" ? [2 * x - cx, 2 * y - cy] : from;
                const end = p(count - 2);
                [cx, cy] = c;
                curve(16, t => [0, 1].map(k => (1 - t) ** 2 * from[k] + 2 * (1 - t) * t * c[k] + t * t * end[k]));
            } else if (type === "A") arc(from, v, p(5), curve, to);
            last = type;
        }
    }
    return parts;
}

// (SVG 1.1, F.6: from the two ends to the middle)
function arc([x0, y0], [radiusX, radiusY, rotation, large, sweep], [x1, y1], curve, to) {
    let rx = Math.abs(radiusX), ry = Math.abs(radiusY);
    if (x0 === x1 && y0 === y1) return;
    if (!rx || !ry) return to(x1, y1);
    const phi = (rotation * Math.PI) / 180, cos = Math.cos(phi), sin = Math.sin(phi);
    const dx = (x0 - x1) / 2, dy = (y0 - y1) / 2;
    const px = cos * dx + sin * dy, py = cos * dy - sin * dx;
    const grow = Math.max(1, Math.hypot(px / rx, py / ry));
    rx *= grow;
    ry *= grow;
    const below = (rx * py) ** 2 + (ry * px) ** 2;
    const k = (!large === !sweep ? -1 : 1) * Math.sqrt(Math.max(0, ((rx * ry) ** 2 - below) / below));
    const qx = (k * rx * py) / ry, qy = (-k * ry * px) / rx;
    const mx = cos * qx - sin * qy + (x0 + x1) / 2, my = sin * qx + cos * qy + (y0 + y1) / 2;
    const from = Math.atan2((py - qy) / ry, (px - qx) / rx);
    let turn = Math.atan2((-py - qy) / ry, (-px - qx) / rx) - from;
    if (sweep && turn < 0) turn += 2 * Math.PI;
    if (!sweep && turn > 0) turn -= 2 * Math.PI;
    const steps = Math.max(8, Math.ceil(Math.abs(turn) * 12));
    curve(steps, t => {
        if (t === 1) return [x1, y1];
        const a = from + turn * t, ux = rx * Math.cos(a), uy = ry * Math.sin(a);
        return [mx + cos * ux - sin * uy, my + sin * ux + cos * uy];
    });
}

function outline(el) {
    const n = name => lengthValue(el, name);
    switch (el.localName) {
        case "path": return flatten(el.getAttribute("d") ?? "");
        case "line": return [[[n("x1"), n("y1")], [n("x2"), n("y2")]]];
        case "rect": return flatten(`M${n("x")} ${n("y")}h${n("width")}v${n("height")}h${-n("width")}z`);
        case "circle":
        case "ellipse": {
            const [x, y] = [n("cx"), n("cy")];
            const [rx, ry] = el.localName === "circle" ? [n("r"), n("r")] : [n("rx"), n("ry")];
            return flatten(`M${x + rx} ${y}A${rx} ${ry} 0 0 1 ${x - rx} ${y}A${rx} ${ry} 0 0 1 ${x + rx} ${y}`);
        }
        case "polyline":
        case "polygon": {
            const all = (el.getAttribute("points")?.match(NUMBERS) ?? []).map(Number);
            const line = [];
            for (let i = 0; i + 1 < all.length; i += 2) line.push([all[i], all[i + 1]]);
            if (el.localName === "polygon" && line.length) line.push(line[0]);
            return line.length ? [line] : [];
        }
        default: return [];
    }
}
const pieces = el => outline(el).flatMap(line => line.slice(1).map((p, i) => [line[i], p, Math.hypot(p[0] - line[i][0], p[1] - line[i][1])]));

SVG.getTotalLength = function () { return pieces(this).reduce((sum, [, , length]) => sum + length, 0); };
SVG.getPointAtLength = function (at) {
    let left = Math.max(0, Number(at) || 0);
    let end = [0, 0];
    for (const [a, b, length] of pieces(this)) {
        if (length && left <= length) return new SVGPoint(a[0] + ((b[0] - a[0]) * left) / length, a[1] + ((b[1] - a[1]) * left) / length);
        left -= length;
        end = b;
    }
    return new SVGPoint(...end);
};
SVG.getBBox = function () {
    const points = [this, ...this.querySelectorAll("*")].flatMap(outline).flat();
    if (!points.length) return new DOMRect(0, 0, 0, 0);
    const at = (pick, k) => points.reduce((v, p) => pick(v, p[k]), points[0][k]);
    const x = at(Math.min, 0), y = at(Math.min, 1);
    return new DOMRect(x, y, at(Math.max, 0) - x, at(Math.max, 1) - y);
};
const identity = { a: 1, b: 0, c: 0, d: 1, e: 0, f: 0, inverse: () => identity };
SVG.getCTM = SVG.getScreenCTM = () => identity;
