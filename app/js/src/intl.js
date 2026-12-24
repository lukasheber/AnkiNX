// Numbers, dates and the order of words as people write them: QuickJS has no
// Intl, and its toLocaleString() and localeCompare() know no locales. Numbers
// and the order of dates follow the locale asked for; month and weekday names
// are English.
import { define } from "./dom.js";

const localeOf = locales => String([].concat(locales ?? "en-US")[0] ?? "en-US");
const languageOf = locale => locale.split("-")[0].toLowerCase();
const method = (proto, name, value) => Object.defineProperty(proto, name, { value, writable: true, configurable: true });

// ----------------------------------------------------------------- numbers --

const SEPARATORS = { // thousands, decimals
    de: ".,", es: ".,", it: ".,", nl: ".,", pt: ".,", id: ".,", tr: ".,", da: ".,", el: ".,", ro: ".,", hr: ".,", sl: ".,", vi: ".,", ca: ".,",
    fr: "\u202f,", ru: "\u00a0,", uk: "\u00a0,", pl: "\u00a0,", cs: "\u00a0,", sk: "\u00a0,", hu: "\u00a0,", bg: "\u00a0,", sv: "\u00a0,",
    fi: "\u00a0,", nb: "\u00a0,", no: "\u00a0,",
};
const CURRENCIES = { USD: "$", EUR: "€", GBP: "£", JPY: "¥", CNY: "CN¥", KRW: "₩", INR: "₹", BRL: "R$" };

class NumberFormat {
    #o;
    constructor(locales, options = {}) {
        const { style = "decimal", currency, notation = "standard", useGrouping = true } = options;
        const digits = style === "currency" ? (currency === "JPY" || currency === "KRW" ? [0, 0] : [2, 2]) : style === "percent" ? [0, 0] : [0, 3];
        let { minimumFractionDigits: least, maximumFractionDigits: most } = options;
        least ??= Math.min(digits[0], most ?? digits[0]);
        most ??= Math.max(digits[1], least);
        this.#o = { ...options, locale: localeOf(locales), style, currency, notation, useGrouping, least, most };
    }
    formatToParts(value) {
        const { locale, style, currency, least, most, useGrouping, minimumIntegerDigits = 1, maximumSignificantDigits, minimumSignificantDigits = 1,
            signDisplay = "auto", notation, unit } = this.#o;
        const [group, decimal] = SEPARATORS[languageOf(locale)] ?? ",.";
        const big = typeof value === "bigint";
        let n = big ? value : Number(value);
        const parts = [];
        const negative = n < 0 || Object.is(n, -0);
        if (negative) n = -n;
        if (negative && signDisplay !== "never" && (n || signDisplay === "always")) parts.push({ type: "minusSign", value: "-" });
        else if (!negative && (signDisplay === "always" || (signDisplay === "exceptZero" && n))) parts.push({ type: "plusSign", value: "+" });
        if (style === "currency") parts.push({ type: "currency", value: CURRENCIES[currency] ?? currency + "\u00a0" });
        if (style === "percent") n *= 100;
        let suffix = "";
        if (notation === "compact" && !big)
            for (const [size, letter] of [[1e12, "T"], [1e9, "B"], [1e6, "M"], [1e3, "K"]])
                if (n >= size) {
                    n /= size;
                    n = n < 10 ? Math.round(n * 10) / 10 : Math.round(n);
                    suffix = letter;
                    break;
                }
        if (Number.isNaN(n)) parts.push({ type: "nan", value: "NaN" });
        else if (n === Infinity) parts.push({ type: "infinity", value: "∞" });
        else {
            let text;
            if (big) text = String(n);
            else if (maximumSignificantDigits) {
                text = Number(n.toPrecision(maximumSignificantDigits)).toFixed(20).replace(/\.?0+$/, "");
                const digits = text.replace(/^0\.0*|\./g, "").length;
                if (digits < minimumSignificantDigits) text += (text.includes(".") ? "" : ".") + "0".repeat(minimumSignificantDigits - digits);
            } else {
                text = n >= 1e21 ? String(BigInt(n)) : roundTo(n, most);
                if (text.includes("."))
                    while (text.endsWith("0") && text.length - text.indexOf(".") - 1 > least) text = text.slice(0, -1);
                if (text.endsWith(".")) text = text.slice(0, -1);
            }
            let [whole, rest = ""] = text.split(".");
            whole = whole.padStart(minimumIntegerDigits, "0");
            const grouped = useGrouping && useGrouping !== "false" && !(languageOf(locale) === "es" && whole.length < 5);
            const pieces = grouped ? whole.replace(/\B(?=(\d{3})+$)/g, ",").split(",") : [whole];
            pieces.forEach((piece, i) => {
                if (i) parts.push({ type: "group", value: group });
                parts.push({ type: "integer", value: piece });
            });
            if (rest) parts.push({ type: "decimal", value: decimal }, { type: "fraction", value: rest });
        }
        if (suffix) parts.push({ type: "compact", value: suffix });
        if (style === "percent") parts.push({ type: "percentSign", value: "%" });
        if (style === "unit" && unit) parts.push({ type: "unit", value: " " + unit });
        return parts;
    }
    get format() { return value => this.formatToParts(value).map(part => part.value).join(""); }
    resolvedOptions() {
        const { locale, style, currency, notation, least, most } = this.#o;
        return { locale, numberingSystem: "latn", style, currency, notation, minimumIntegerDigits: 1, minimumFractionDigits: least, maximumFractionDigits: most, useGrouping: "auto" };
    }
}
// (halves away from zero, by what the number reads as: 1.005 is 1.01)
function roundTo(n, digits) {
    const [mantissa, exponent = "0"] = String(n).split("e");
    const rounded = Math.round(Number(`${mantissa}e${Number(exponent) + digits}`));
    const [m, e = "0"] = String(rounded).split("e");
    return Number(`${m}e${Number(e) - digits}`).toFixed(digits);
}
method(Number.prototype, "toLocaleString", function toLocaleString(locales, options) { return new NumberFormat(locales, options).format(Number(this)); });
method(BigInt.prototype, "toLocaleString", function toLocaleString(locales, options) { return new NumberFormat(locales, options).format(BigInt(this)); });

// ------------------------------------------------------------------- dates --

const MONTHS = "January February March April May June July August September October November December".split(" ");
const DAYS = "Sunday Monday Tuesday Wednesday Thursday Friday Saturday".split(" ");
const two = n => String(n).padStart(2, "0");
const STYLES = {
    date: { full: { weekday: "long", year: "numeric", month: "long", day: "numeric" }, long: { year: "numeric", month: "long", day: "numeric" },
        medium: { year: "numeric", month: "short", day: "numeric" }, short: { year: "2-digit", month: "numeric", day: "numeric" } },
    time: { full: { hour: "numeric", minute: "2-digit", second: "2-digit" }, long: { hour: "numeric", minute: "2-digit", second: "2-digit" },
        medium: { hour: "numeric", minute: "2-digit", second: "2-digit" }, short: { hour: "numeric", minute: "2-digit" } },
};
// The order of a date written in numbers.
function numeric(locale, y, m, d) {
    const language = languageOf(locale);
    if (/^en(-(US|PH|CA))?$/i.test(locale) || !language) return [m, d, y].filter(Boolean).join("/");
    if (["ja", "zh"].includes(language)) return [y, m, d].filter(Boolean).join("/");
    if (["sv", "lt"].includes(language)) return [y, m && two(m), d && two(d)].filter(Boolean).join("-");
    if (language === "ko") return [y, m, d].filter(Boolean).join(". ") + ".";
    if (["de", "ru", "pl", "cs", "sk", "fi", "nb", "no", "da", "tr", "uk", "ro", "bg", "et", "lv"].includes(language))
        return [d, m, y].filter(Boolean).join(".") + (y ? "" : ".");
    if (language === "nl") return [d, m, y].filter(Boolean).join("-");
    if (language === "es" || language === "it" || language === "el") return [d, m, y].filter(Boolean).join("/");
    return [d && two(d), m && two(m), y].filter(Boolean).join("/");
}

class DateTimeFormat {
    #o;
    constructor(locales, options = {}, needs = "date") {
        let o = { ...options };
        if (o.dateStyle || o.timeStyle) o = { ...o, ...STYLES.date[o.dateStyle], ...STYLES.time[o.timeStyle] };
        const has = names => names.some(name => o[name] !== undefined);
        const date = ["weekday", "year", "month", "day"], time = ["hour", "minute", "second", "dayPeriod", "fractionalSecondDigits"];
        if (!has([...date, ...time]) || (needs === "all" && !has([...date, ...time]))) {
            if (needs !== "time") Object.assign(o, { year: "numeric", month: "numeric", day: "numeric" });
            if (!needs.startsWith("date")) Object.assign(o, { hour: "numeric", minute: "2-digit", second: "2-digit" });
        } else if (needs === "date-only" && !has(date)) Object.assign(o, { year: "numeric", month: "numeric", day: "numeric" });
        else if (needs === "time" && !has(time)) Object.assign(o, { hour: "numeric", minute: "2-digit", second: "2-digit" });
        this.#o = { ...o, locale: localeOf(locales) };
    }
    get format() {
        return value => {
            const o = this.#o;
            let d = value === undefined ? new Date() : new Date(value);
            if (Number.isNaN(d.getTime())) throw new RangeError("Invalid time value");
            // (as if here were there: UTC is the only other zone known)
            if (/^(UTC|GMT|Etc\/UTC)$/i.test(o.timeZone ?? "")) d = new Date(d.getTime() + d.getTimezoneOffset() * 60000);
            const year = o.year && (o.year === "2-digit" ? two(d.getFullYear() % 100) : String(d.getFullYear()));
            const day = o.day && (o.day === "2-digit" ? two(d.getDate()) : String(d.getDate()));
            const weekday = o.weekday && (o.weekday === "long" ? DAYS[d.getDay()] : o.weekday === "narrow" ? DAYS[d.getDay()][0] : DAYS[d.getDay()].slice(0, 3));
            let date;
            if (o.month === undefined || o.month === "numeric" || o.month === "2-digit") {
                const month = o.month && (o.month === "2-digit" ? two(d.getMonth() + 1) : String(d.getMonth() + 1));
                date = [weekday, (year || month || day) && numeric(o.locale, year, month, day)].filter(Boolean).join(", ");
            } else {
                const name = MONTHS[d.getMonth()];
                const month = o.month === "long" ? name : o.month === "narrow" ? name[0] : name.slice(0, 3);
                const american = /^en(-(US|PH|CA))?$/i.test(o.locale);
                if (american) date = [weekday, [month, day].filter(Boolean).join(" "), year].filter(Boolean).join(day || weekday ? ", " : " ");
                else date = [weekday, [day, month, year].filter(Boolean).join(" ")].filter(Boolean).join(", ");
            }
            const twelve = o.hour12 ?? (o.hourCycle ? o.hourCycle.startsWith("h1") : /^(en|hi|ko)/i.test(o.locale) && !/^en-(GB|IE)/i.test(o.locale));
            const time = [];
            if (o.hour) {
                const h = twelve ? d.getHours() % 12 || 12 : d.getHours();
                time.push(o.hour === "2-digit" || (!twelve && !/^(ja|zh|es|cs)/.test(o.locale)) ? two(h) : String(h));
            }
            if (o.minute) time.push(o.hour || o.second ? two(d.getMinutes()) : String(d.getMinutes()));
            if (o.second) time.push(o.minute ? two(d.getSeconds()) : String(d.getSeconds()));
            let clock = time.join(":");
            if (o.fractionalSecondDigits) clock += "." + String(d.getMilliseconds()).padStart(3, "0").slice(0, o.fractionalSecondDigits);
            if (o.hour && twelve) clock += d.getHours() < 12 ? " AM" : " PM";
            return [date, clock].filter(Boolean).join(o.dateStyle === "full" || o.dateStyle === "long" ? " at " : ", ");
        };
    }
    formatToParts(value) { return [{ type: "literal", value: this.format(value) }]; }
    formatRange(from, to) { return `${this.format(from)} – ${this.format(to)}`; }
    resolvedOptions() {
        const offset = Math.round(new Date().getTimezoneOffset() / 60);
        return { ...this.#o, calendar: "gregory", numberingSystem: "latn", timeZone: this.#o.timeZone ?? (offset ? `Etc/GMT${offset > 0 ? "+" : ""}${offset}` : "UTC") };
    }
}
const asDate = (name, needs) => method(Date.prototype, name, function (locales, options) {
    return Number.isNaN(this.getTime()) ? "Invalid Date" : new DateTimeFormat(locales, options, needs).format(this);
});
asDate("toLocaleString", "all");
asDate("toLocaleDateString", "date-only");
asDate("toLocaleTimeString", "time");

// ---------------------------------------------------------- order of words --

// Spaces, then signs, digits and letters; letters by their plain form first,
// then their accents, then small before capital. Hiragana and katakana are
// the same letters.
const kind = c => (/\s/.test(c) ? 0 : c === "_" ? 1 : /\p{P}/u.test(c) ? 2 : /\p{S}/u.test(c) ? 3 : /\p{N}/u.test(c) ? 4 : 5);
const keys = new Map();
function keyOf(text) {
    let key = keys.get(text);
    if (key) return key;
    key = [];
    for (const c of text.normalize("NFD")) {
        if (/\p{M}/u.test(c)) {
            if (key.length) key.at(-1).accent += c;
            continue;
        }
        const lower = c.toLowerCase();
        const base = /[\u30a1-\u30f6]/.test(c) ? String.fromCharCode(c.charCodeAt(0) - 0x60) : lower;
        key.push({ base, order: kind(base) * 0x200000 + base.codePointAt(0), accent: "", capital: lower !== c || base !== lower });
    }
    if (keys.size > 5000) keys.clear();
    keys.set(text, key);
    return key;
}
function compareText(x, y, { numeric: byNumber = false, sensitivity = "variant", caseFirst = "false" } = {}) {
    const a = keyOf(x), b = keyOf(y);
    let i = 0, j = 0;
    while (i < a.length && j < b.length) {
        if (byNumber && /\d/.test(a[i].base) && /\d/.test(b[j].base)) {
            let m = "", n = "";
            while (i < a.length && /\d/.test(a[i].base)) m += a[i++].base;
            while (j < b.length && /\d/.test(b[j].base)) n += b[j++].base;
            m = m.replace(/^0+(?=\d)/, "");
            n = n.replace(/^0+(?=\d)/, "");
            if (m !== n) return m.length !== n.length ? Math.sign(m.length - n.length) : m < n ? -1 : 1;
            continue;
        }
        if (a[i].order !== b[j].order) return a[i].order < b[j].order ? -1 : 1;
        i++;
        j++;
    }
    if (a.length - i !== b.length - j) return a.length - i < b.length - j ? -1 : 1;
    if (sensitivity === "base") return 0;
    const length = Math.min(a.length, b.length);
    if (sensitivity !== "case") for (let k = 0; k < length; k++) if (a[k].accent !== b[k].accent) return a[k].accent < b[k].accent ? -1 : 1;
    if (sensitivity !== "accent")
        for (let k = 0; k < length; k++) if (a[k].capital !== b[k].capital) return a[k].capital === (caseFirst === "upper") ? -1 : 1;
    return 0;
}
class Collator {
    #o;
    constructor(locales, options = {}) { this.#o = { ...options, locale: localeOf(locales) }; }
    get compare() { return (x, y) => compareText(String(x), String(y), this.#o); }
    resolvedOptions() { return { usage: "sort", sensitivity: "variant", ignorePunctuation: false, collation: "default", numeric: false, caseFirst: "false", ...this.#o }; }
}
method(String.prototype, "localeCompare", function localeCompare(other, locales, options) { return compareText(String(this), String(other), options); });

// ------------------------------------------------------------- the others --

class PluralRules {
    #o;
    constructor(locales, options = {}) { this.#o = { type: "cardinal", ...options, locale: localeOf(locales) }; }
    select(n) {
        n = Math.abs(Number(n));
        const language = languageOf(this.#o.locale);
        if (this.#o.type === "ordinal") {
            if (language !== "en" || (n % 100 >= 11 && n % 100 <= 13)) return "other";
            return ["other", "one", "two", "few"][n % 10] ?? "other";
        }
        if (["ja", "zh", "ko", "vi", "th", "id"].includes(language)) return "other";
        return n === 1 || (n === 0 && ["fr", "pt"].includes(language)) ? "one" : "other";
    }
    resolvedOptions() { return { ...this.#o }; }
}
class ListFormat {
    #o;
    constructor(locales, options = {}) { this.#o = { type: "conjunction", style: "long", ...options, locale: localeOf(locales) }; }
    format(values) {
        const all = Array.from(values, String);
        const { type } = this.#o;
        if (all.length < 2 || type === "unit") return all.join(", ");
        const word = type === "disjunction" ? "or" : "and";
        return all.length === 2 ? all.join(` ${word} `) : `${all.slice(0, -1).join(", ")}, ${word} ${all.at(-1)}`;
    }
    formatToParts(values) { return [{ type: "literal", value: this.format(values) }]; }
    resolvedOptions() { return { ...this.#o }; }
}
class RelativeTimeFormat {
    #o;
    constructor(locales, options = {}) { this.#o = { numeric: "always", style: "long", ...options, locale: localeOf(locales) }; }
    format(value, unit) {
        value = Number(value);
        unit = String(unit).replace(/s$/, "");
        if (this.#o.numeric === "auto") {
            const special = { day: { "-1": "yesterday", 0: "today", 1: "tomorrow" } }[unit]?.[value] ??
                { "-1": `last ${unit}`, 0: `this ${unit}`, 1: `next ${unit}` }[["year", "quarter", "month", "week"].includes(unit) ? value : NaN];
            if (special) return special;
        }
        const n = Math.abs(value), text = `${new NumberFormat(this.#o.locale).format(n)} ${unit}${n === 1 ? "" : "s"}`;
        return value < 0 || Object.is(value, -0) ? text + " ago" : "in " + text;
    }
    formatToParts(value, unit) { return [{ type: "literal", value: this.format(value, unit) }]; }
    resolvedOptions() { return { ...this.#o }; }
}
const PIECES = {
    grapheme: /\r\n|(?:\p{RI}\p{RI}|[\u1100-\u115f]+[\u1160-\u11a7]*[\u11a8-\u11ff]*|\P{M}(?:[\p{M}\u{1f3fb}-\u{1f3ff}\ufe0f]|\u200d\P{M})*|\p{M}+)/gsu,
    word: /[\p{Script=Han}々〆]+|\p{Script=Hiragana}+|[\p{Script=Katakana}ー]+|\p{N}+(?:[.,]\p{N}+)*|[\p{L}\p{M}\p{N}_]+(?:['’][\p{L}\p{M}]+)*|\s+|./gsu,
    sentence: /[^.!?。！？]*(?:[.!?。！？]+["'”’」』)]*\s*|$)/gsu,
};
class Segmenter {
    #o;
    constructor(locales, options = {}) { this.#o = { granularity: "grapheme", ...options, locale: localeOf(locales) }; }
    segment(input) {
        input = String(input);
        const { granularity } = this.#o;
        const all = [...input.matchAll(PIECES[granularity])].filter(m => m[0]).map(m => ({
            segment: m[0], index: m.index, input, ...(granularity === "word" ? { isWordLike: /[\p{L}\p{N}]/u.test(m[0]) } : {}),
        }));
        return {
            [Symbol.iterator]: () => all[Symbol.iterator](),
            containing: (at = 0) => all.find(s => at >= s.index && at < s.index + s.segment.length),
        };
    }
    resolvedOptions() { return { ...this.#o }; }
}
// (Collator(), NumberFormat() and DateTimeFormat() may be called without new.)
const callable = Class => new Proxy(Class, { apply: (_, self, args) => new Class(...args) });
const Intl = { Collator: callable(Collator), DateTimeFormat: callable(DateTimeFormat), NumberFormat: callable(NumberFormat), PluralRules, ListFormat, RelativeTimeFormat, Segmenter,
    getCanonicalLocales: locales => [].concat(locales ?? []).map(String), supportedValuesOf: () => [] };
for (const Class of [Collator, DateTimeFormat, NumberFormat, PluralRules, ListFormat, RelativeTimeFormat, Segmenter])
    Class.supportedLocalesOf = locales => [].concat(locales ?? []).map(String);
Object.defineProperty(Intl, Symbol.toStringTag, { value: "Intl", configurable: true });
define("Intl", Intl);
