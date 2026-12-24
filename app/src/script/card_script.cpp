#include "script/card_script.hpp"
#include "script/html_parse.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <list>
#include <map>
#include <quickjs.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

using Clock = std::chrono::steady_clock;

namespace
{

// Budget for one entry into the page (a tap, timers), including what it starts
// at once.
constexpr auto TIME_BUDGET = std::chrono::milliseconds(3000);
// For showing a side: templates that bring a whole library (a Markdown editor,
// a chart) take seconds on the console, and show nothing when stopped halfway.
constexpr auto SHOW_BUDGET = std::chrono::milliseconds(20000);
// The runtime (linkedom, jQuery once used) takes a few MB of this, a Markdown
// editor 80. Less when the console gave the app little (opened from the album).
size_t memoryLimit()
{
    static const size_t limit = [] {
        size_t most = 256u << 20;
#ifdef __SWITCH__
        u64 memory = 0;
        if (R_SUCCEEDED(svcGetInfo(&memory, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)))
            most = std::clamp<size_t>(memory / 6, 64u << 20, most);
#endif
        return most;
    }();
    return limit;
}
// Scripts longer than this are kept compiled.
constexpr size_t LONG_SCRIPT = 16u << 10;
// Within the calling thread's stack (borealis' main thread): half of what is
// left of it, as a layout may run on top. (A diagram library needs 384 KB.)
size_t stackLimit()
{
    size_t most = 512u << 10;
#ifdef __SWITCH__
    MemoryInfo stack = {};
    u32 page         = 0;
    if (R_SUCCEEDED(svcQueryMemory(&stack, &page, (u64)&stack)))
        most = std::clamp<size_t>(((u64)&stack - stack.addr) / 2, 256u << 10, most);
#endif
    return most;
}
// Rounds of "run what is due now" after an entry (zero-delay timers chained),
// begun within this time.
constexpr int SETTLE_ROUNDS = 64;
constexpr auto SETTLE_TIME  = std::chrono::milliseconds(500);
// Timers that run out of their time this often are stopped: they would stop the
// app again and again.
constexpr int SLOW_TIMERS = 3;

// localStorage, sessionStorage, cookies: kept for the app session.
std::map<std::string, std::string>& storage(const std::string& kind)
{
    static std::map<std::string, std::map<std::string, std::string>> all;
    return all[kind];
}

// The runtime compiled once per app session (parsing ~600 KB of JavaScript
// per card would cost more than running it).
struct Compiled
{
    std::string source;
    std::vector<uint8_t> bytecode;
};
Compiled& compiled()
{
    static Compiled c;
    return c;
}

// The scripts of a template are the same on each of its cards and sides, and
// parsing a library takes longer than running it: the long ones used last are
// kept compiled.
struct LongScript
{
    std::pair<size_t, std::string> key; // hash; name and length
    std::vector<uint8_t> bytecode;
};
std::list<LongScript>& longScripts()
{
    static std::list<LongScript> all;
    return all;
}

// A media file's path inside the media folder, or "" if `name` leaves it.
std::string mediaFile(const std::string& dir, std::string name)
{
    while (name.rfind("./", 0) == 0)
        name.erase(0, 2);
    if (name.empty() || name[0] == '/' || name.find('\\') != std::string::npos || name.find('\0') != std::string::npos)
        return "";
    for (size_t start = 0; start <= name.size();)
    {
        size_t end = name.find('/', start);
        if (end == std::string::npos)
            end = name.size();
        std::string part = name.substr(start, end - start);
        if (part.empty() || part == "." || part == "..")
            return "";
        start = end + 1;
    }
    return dir + "/" + name;
}

bool readFile(const std::string& path, std::string& out)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    out.assign(std::istreambuf_iterator<char>(in), {});
    return true;
}

} // namespace

std::function<void(int, const std::string&)> CardScript::log = [](int level, const std::string& msg) {
    std::fprintf(stderr, "card script [%d]: %s\n", level, msg.c_str());
};

struct CardScript::Native
{
    JSRuntime* rt = nullptr;
    JSContext* ctx = nullptr;
    JSValue entry = JS_UNDEFINED; // globalThis.__ankinx
    std::string mediaDir;
    Host host;
    std::vector<std::string> commands;
    Clock::time_point deadline;
    int slowTimers = 0;
    std::string error;
};

namespace
{

CardScript::Native& self(JSContext* ctx) { return *(CardScript::Native*)JS_GetContextOpaque(ctx); }

std::string str(JSContext* ctx, JSValueConst value)
{
    size_t len;
    const char* s = JS_ToCStringLen(ctx, &len, value);
    std::string out = s ? std::string(s, len) : std::string();
    JS_FreeCString(ctx, s);
    return out;
}

std::string argStr(JSContext* ctx, int argc, JSValueConst* argv, int i)
{
    return i < argc ? str(ctx, argv[i]) : std::string();
}

std::string exceptionText(JSContext* ctx)
{
    JSValue exc      = JS_GetException(ctx);
    std::string text = str(ctx, exc);
    JSValue stack    = JS_GetPropertyStr(ctx, exc, "stack");
    if (JS_IsString(stack))
        text += "\n" + str(ctx, stack);
    JS_FreeValue(ctx, stack);
    JS_FreeValue(ctx, exc);
    return text;
}

#define NATIVE(name) JSValue name(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)

NATIVE(nLog)
{
    int level = 0;
    if (argc > 0)
        JS_ToInt32(ctx, &level, argv[0]);
    CardScript::log(level, argStr(ctx, argc, argv, 1));
    return JS_UNDEFINED;
}

// A classic script in the global scope (its top-level let/const/class are
// shared with the page's other scripts, as in browsers). Errors are thrown to
// the caller, which reports them.
NATIVE(nEvalScript)
{
    std::string code = argStr(ctx, argc, argv, 0);
    std::string name = argStr(ctx, argc, argv, 1);
    if (code.size() < LONG_SCRIPT)
        return JS_Eval(ctx, code.c_str(), code.size(), name.c_str(), JS_EVAL_TYPE_GLOBAL);
    auto& kept     = longScripts();
    const auto key = std::make_pair(std::hash<std::string>()(code), name + "\n" + std::to_string(code.size()));
    auto known     = std::find_if(kept.begin(), kept.end(), [&](const LongScript& one) { return one.key == key; });
    if (known != kept.end())
    {
        kept.splice(kept.begin(), kept, known);
        JSValue fn = JS_ReadObject(ctx, known->bytecode.data(), known->bytecode.size(), JS_READ_OBJ_BYTECODE);
        return JS_IsException(fn) ? fn : JS_EvalFunction(ctx, fn);
    }
    JSValue fn = JS_Eval(ctx, code.c_str(), code.size(), name.c_str(), JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(fn))
        return fn;
    code         = {};
    size_t size  = 0;
    if (uint8_t* data = JS_WriteObject(ctx, &size, fn, JS_WRITE_OBJ_BYTECODE))
    {
        kept.push_front({ key, std::vector<uint8_t>(data, data + size) });
        js_free(ctx, data);
        size_t total = 0;
        for (auto it = kept.begin(); it != kept.end();)
        {
            total += it->bytecode.size();
            it = total > memoryLimit() / 4 ? kept.erase(it) : std::next(it);
        }
    }
    else
        JS_FreeValue(ctx, JS_GetException(ctx)); // (no memory for the copy)
    return JS_EvalFunction(ctx, fn);
}

// A module script; returns its evaluation promise.
NATIVE(nEvalModule)
{
    std::string code = argStr(ctx, argc, argv, 0);
    std::string name = argStr(ctx, argc, argv, 1);
    return JS_Eval(ctx, code.c_str(), code.size(), name.c_str(), JS_EVAL_TYPE_MODULE);
}

// The media file an import names: "./b.js" is beside the module that asks for
// it, "/b.js" in the media folder, the root of the card's page (AnKing's note
// types load Closet that way).
char* moduleName(JSContext* ctx, const char* base, const char* name, void*)
{
    std::string path = name;
    path.resize(std::min(path.find_first_of("?#"), path.size()));
    if (path.rfind("http://127.0.0.1/", 0) == 0)
        path.erase(0, std::strlen("http://127.0.0.1"));
    if (!path.empty() && path[0] == '/')
        path.erase(0, 1);
    else if (path.rfind("./", 0) == 0 || path.rfind("../", 0) == 0)
    {
        std::string from = base;
        from.resize(from.rfind('/') == std::string::npos ? 0 : from.rfind('/'));
        while (path.rfind("./", 0) == 0 || path.rfind("../", 0) == 0)
        {
            if (path[1] == '.')
                from.resize(from.rfind('/') == std::string::npos ? 0 : from.rfind('/'));
            path.erase(0, path.find('/') + 1);
        }
        path = from.empty() ? path : from + "/" + path;
    }
    return js_strdup(ctx, path.c_str());
}

JSModuleDef* loadModule(JSContext* ctx, const char* name, void*)
{
    std::string path = mediaFile(self(ctx).mediaDir, name);
    std::string code;
    if (path.empty() || !readFile(path, code))
    {
        JS_ThrowReferenceError(ctx, "could not load module '%s' (modules come from the media folder)", name);
        return nullptr;
    }
    JSValue fn = JS_Eval(ctx, code.c_str(), code.size(), name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(fn))
        return nullptr;
    auto* module = (JSModuleDef*)JS_VALUE_GET_PTR(fn);
    JS_FreeValue(ctx, fn);
    return module;
}

NATIVE(nReadMedia)
{
    std::string path = mediaFile(self(ctx).mediaDir, argStr(ctx, argc, argv, 0));
    std::string data;
    if (path.empty() || !readFile(path, data))
        return JS_NULL;
    return JS_NewStringLen(ctx, data.data(), data.size());
}

NATIVE(nReadMediaBytes)
{
    std::string path = mediaFile(self(ctx).mediaDir, argStr(ctx, argc, argv, 0));
    std::string data;
    if (path.empty() || !readFile(path, data))
        return JS_NULL;
    return JS_NewArrayBufferCopy(ctx, (const uint8_t*)data.data(), data.size());
}

// TextDecoder: a Uint8Array's text; utf-8 unless told "latin1" (windows-1252,
// as browsers have it), "utf-16le" or "utf-16be".
NATIVE(nDecodeText)
{
    size_t size    = 0;
    uint8_t* bytes = argc > 0 ? JS_GetUint8Array(ctx, &size, argv[0]) : nullptr;
    if (!bytes)
    {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return JS_NewString(ctx, "");
    }
    std::string kind = argStr(ctx, argc, argv, 1);
    if (kind == "utf-16le" || kind == "utf-16be" || kind == "latin1")
    {
        static const uint16_t WINDOWS[32] = { 0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                                              0x2039, 0x0152, 0x8D, 0x017D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
                                              0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178 };
        const size_t each = kind == "latin1" ? 1 : 2, low = kind == "utf-16be" ? 1 : 0;
        std::vector<uint16_t> text(size / each);
        for (size_t i = 0; i < text.size(); i++)
            text[i] = each == 2 ? (uint16_t)(bytes[2 * i + low] | bytes[2 * i + 1 - low] << 8)
                      : bytes[i] >= 0x80 && bytes[i] < 0xA0 ? WINDOWS[bytes[i] - 0x80]
                                                            : bytes[i];
        return JS_NewStringUTF16(ctx, text.data(), text.size());
    }
    return JS_NewStringLen(ctx, (const char*)bytes, size);
}

// TextEncoder: a string as UTF-8, in a Uint8Array.
NATIVE(nEncodeText)
{
    std::string text = argStr(ctx, argc, argv, 0);
    // Half a surrogate pair comes out as itself; it has no UTF-8.
    for (size_t i = 0; (i = text.find('\xED', i)) != std::string::npos; i += 3)
        if (i + 2 < text.size() && (unsigned char)text[i + 1] >= 0xA0)
            text.replace(i, 3, "\xEF\xBF\xBD");
    return JS_NewUint8ArrayCopy(ctx, (const uint8_t*)text.data(), text.size());
}

// A byte per letter, or nothing if one is above 255
NATIVE(nLetterBytes)
{
    const std::string text = argStr(ctx, argc, argv, 0);
    std::string bytes;
    bytes.reserve(text.size());
    for (size_t i = 0; i < text.size(); i++)
    {
        unsigned char c = text[i];
        if (c >= 0x80)
        {
            if (c > 0xC3 || i + 1 >= text.size())
                return JS_UNDEFINED;
            c = (unsigned char)((c & 3) << 6 | (text[++i] & 0x3F));
        }
        bytes += (char)c;
    }
    return JS_NewUint8ArrayCopy(ctx, (const uint8_t*)bytes.data(), bytes.size());
}

NATIVE(nParseHtml)
{
    return parseHtml(ctx, argStr(ctx, argc, argv, 0), argStr(ctx, argc, argv, 1));
}

NATIVE(nStorage)
{
    auto& map       = storage(argStr(ctx, argc, argv, 0));
    std::string op  = argStr(ctx, argc, argv, 1);
    std::string key = argStr(ctx, argc, argv, 2);
    if (op == "get")
    {
        auto it = map.find(key);
        return it == map.end() ? JS_NULL : JS_NewStringLen(ctx, it->second.data(), it->second.size());
    }
    if (op == "set")
        map[key] = argStr(ctx, argc, argv, 3);
    else if (op == "remove")
        map.erase(key);
    else if (op == "clear")
        map.clear();
    else if (op == "length")
        return JS_NewString(ctx, std::to_string(map.size()).c_str());
    else if (op == "key")
    {
        size_t index = std::strtoul(key.c_str(), nullptr, 10);
        if (index < map.size())
            return JS_NewString(ctx, std::next(map.begin(), (long)index)->first.c_str());
        return JS_NULL;
    }
    return JS_UNDEFINED;
}

NATIVE(nCommand)
{
    self(ctx).commands.push_back(argStr(ctx, argc, argv, 0));
    return JS_UNDEFINED;
}

// The body's layout: {serial: [x, y, w, h, clientLeft, clientTop,
// clientWidth, clientHeight, {property: value}, scrollWidth, scrollHeight]},
// or null without a renderer.
NATIVE(nMeasure)
{
    auto& s = self(ctx);
    if (!s.host.layout)
        return JS_NULL;
    CardScript::Layout layout =
        s.host.layout(argStr(ctx, argc, argv, 0), argStr(ctx, argc, argv, 1), argStr(ctx, argc, argv, 2),
                      argc > 3 && JS_ToBool(ctx, argv[3]) > 0);
    JSValue out = JS_NewObject(ctx);
    for (const auto& [serial, box] : layout)
    {
        JSValue entry = JS_NewArray(ctx);
        const float numbers[] = { box.x, box.y, box.width, box.height, box.clientLeft, box.clientTop, box.clientWidth, box.clientHeight };
        for (uint32_t i = 0; i < 8; i++)
            JS_SetPropertyUint32(ctx, entry, i, JS_NewFloat64(ctx, numbers[i]));
        JSValue style = JS_NewObject(ctx);
        for (const auto& [name, value] : box.style)
            JS_SetPropertyStr(ctx, style, name.c_str(), JS_NewStringLen(ctx, value.data(), value.size()));
        JS_SetPropertyUint32(ctx, entry, 8, style);
        JS_SetPropertyUint32(ctx, entry, 9, JS_NewFloat64(ctx, std::max(box.scrollWidth, box.clientWidth)));
        JS_SetPropertyUint32(ctx, entry, 10, JS_NewFloat64(ctx, std::max(box.scrollHeight, box.clientHeight)));
        JS_SetPropertyUint32(ctx, out, (uint32_t)serial, entry);
    }
    return out;
}

NATIVE(nViewport)
{
    auto& s                     = self(ctx);
    CardScript::Viewport view = s.host.viewport ? s.host.viewport() : CardScript::Viewport {};
    JSValue out                 = JS_NewArray(ctx);
    const float values[]        = { view.width, view.height, view.scrollY, view.pixelRatio };
    for (uint32_t i = 0; i < 4; i++)
        JS_SetPropertyUint32(ctx, out, i, JS_NewFloat64(ctx, values[i]));
    return out;
}

NATIVE(nScrollTo)
{
    auto& s  = self(ctx);
    double y = 0;
    if (argc > 0)
        JS_ToFloat64(ctx, &y, argv[0]);
    if (s.host.scrollTo)
        s.host.scrollTo((float)y);
    return JS_UNDEFINED;
}

// The shown card's scheduling states and context (JSON), or null.
NATIVE(nSchedulingStates)
{
    auto& s          = self(ctx);
    std::string json = s.host.schedulingStates ? s.host.schedulingStates() : std::string();
    return json.empty() ? JS_NULL : JS_NewStringLen(ctx, json.data(), json.size());
}

NATIVE(nSetSchedulingStates)
{
    auto& s = self(ctx);
    if (s.host.setSchedulingStates)
        s.host.setSchedulingStates(argStr(ctx, argc, argv, 0), argStr(ctx, argc, argv, 1));
    return JS_UNDEFINED;
}

int interrupt(JSRuntime*, void* opaque)
{
    return Clock::now() > ((CardScript::Native*)opaque)->deadline ? 1 : 0;
}

// A side ran out of its time: a script that never ends, most likely. The next
// ones don't get as much of it, or each card would freeze the app that long.
bool ranOut = false;

// Start an entry into the page: a fresh time budget.
void begin(CardScript::Native& s, bool show = false)
{
    s.deadline = Clock::now() + (show && !ranOut ? SHOW_BUDGET : TIME_BUDGET);
    JS_UpdateStackTop(s.rt);
}

// Call __ankinx[name](args) (args are freed). The result is freed unless
// `result` takes it; false after an exception.
bool callEntry(CardScript::Native& s, const char* name, std::vector<JSValue> args = {}, JSValue* result = nullptr)
{
    JSValue fn = JS_GetPropertyStr(s.ctx, s.entry, name);
    JSValue r  = JS_Call(s.ctx, fn, s.entry, (int)args.size(), args.data());
    for (JSValue& a : args)
        JS_FreeValue(s.ctx, a);
    JS_FreeValue(s.ctx, fn);
    if (JS_IsException(r))
    {
        s.error = exceptionText(s.ctx);
        CardScript::log(2, std::string(name) + ": " + s.error);
        return false;
    }
    if (result)
        *result = r;
    else
        JS_FreeValue(s.ctx, r);
    return true;
}

void runJobs(CardScript::Native& s)
{
    JSContext* jobCtx;
    for (int i = 0; i < 10000; i++)
    {
        int r = JS_ExecutePendingJob(s.rt, &jobCtx);
        if (r == 0)
            break;
        if (r < 0)
        {
            s.error = exceptionText(jobCtx);
            CardScript::log(2, s.error);
        }
    }
}

} // namespace

CardScript::CardScript(const std::string& runtime, std::string mediaDir, Host host)
    : native(std::make_unique<Native>())
{
    Native& s  = *native;
    s.mediaDir = std::move(mediaDir);
    s.host     = std::move(host);
    s.rt       = JS_NewRuntime();
    JS_SetMemoryLimit(s.rt, memoryLimit());
    JS_SetMaxStackSize(s.rt, stackLimit());
    JS_SetInterruptHandler(s.rt, interrupt, &s);
    JS_SetModuleLoaderFunc(s.rt, moduleName, loadModule, &s);
    s.ctx = JS_NewContext(s.rt);
    JS_SetContextOpaque(s.ctx, &s);
    begin(s, true);

    JSValue bridge = JS_NewObject(s.ctx);
    struct
    {
        const char* name;
        JSCFunction* fn;
        int length;
    } functions[] = {
        { "log", nLog, 2 },           { "evalScript", nEvalScript, 2 },
        { "evalModule", nEvalModule, 2 }, { "readMedia", nReadMedia, 1 },
        { "readMediaBytes", nReadMediaBytes, 1 }, { "storage", nStorage, 4 },
        { "decodeText", nDecodeText, 2 }, { "encodeText", nEncodeText, 1 },
        { "parseHtml", nParseHtml, 2 }, { "letterBytes", nLetterBytes, 1 },
        { "command", nCommand, 1 },   { "measure", nMeasure, 3 },
        { "viewport", nViewport, 0 }, { "scrollTo", nScrollTo, 1 },
        { "schedulingStates", nSchedulingStates, 0 }, { "setSchedulingStates", nSetSchedulingStates, 2 },
    };
    for (const auto& f : functions)
        JS_SetPropertyStr(s.ctx, bridge, f.name, JS_NewCFunction(s.ctx, f.fn, f.name, f.length));
    JSValue global = JS_GetGlobalObject(s.ctx);
    JS_SetPropertyStr(s.ctx, global, "__native", bridge);

    Compiled& c = compiled();
    JSValue fn;
    if (!c.bytecode.empty() && c.source == runtime)
        fn = JS_ReadObject(s.ctx, c.bytecode.data(), c.bytecode.size(), JS_READ_OBJ_BYTECODE);
    else
    {
        fn = JS_Eval(s.ctx, runtime.c_str(), runtime.size(), "runtime.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(fn))
        {
            size_t size   = 0;
            uint8_t* data = JS_WriteObject(s.ctx, &size, fn, JS_WRITE_OBJ_BYTECODE);
            if (data)
            {
                c.source = runtime;
                c.bytecode.assign(data, data + size);
                js_free(s.ctx, data);
            }
        }
    }
    JSValue r = JS_IsException(fn) ? JS_EXCEPTION : JS_EvalFunction(s.ctx, fn);
    if (JS_IsException(r))
    {
        s.error = exceptionText(s.ctx);
        log(2, "runtime.js: " + s.error);
    }
    JS_FreeValue(s.ctx, r);
    s.entry = JS_GetPropertyStr(s.ctx, global, "__ankinx");
    JS_FreeValue(s.ctx, global);
    runJobs(s);
}

CardScript::~CardScript()
{
    Native& s = *native;
    JS_FreeValue(s.ctx, s.entry);
    JS_FreeContext(s.ctx);
    JS_FreeRuntime(s.rt);
}

bool CardScript::wanted(const std::string& html)
{
    // As browsers read them: in any case, and an attribute (onclick="...")
    // after any white space, a quote or a slash, with spaces around its "="
    // (then its value is quoted, or a text's "one = 1" would do).
    auto lower = [&](size_t i) { return i < html.size() ? (char)std::tolower((unsigned char)html[i]) : '\0'; };
    auto space = [&](size_t i) { return i < html.size() && std::isspace((unsigned char)html[i]); };
    auto is    = [&](size_t at, const char* word) {
        for (; *word; word++, at++)
            if (lower(at) != *word)
                return false;
        return true;
    };
    for (size_t at = 0; at < html.size(); at++)
    {
        if (html[at] == '<' && (is(at, "<script") || is(at, "<details")))
            return true;
        if (!(space(at) || html[at] == '"' || html[at] == '\'' || html[at] == '/') || !is(at + 1, "on"))
            continue;
        size_t i = at + 3;
        while (i < html.size() && std::isalpha((unsigned char)html[i]))
            i++;
        if (i == at + 3)
            continue;
        bool spaced = space(i);
        while (space(i))
            i++;
        if (i >= html.size() || html[i] != '=')
            continue;
        for (i++; spaced && space(i);)
            i++;
        if (!spaced || (i < html.size() && (html[i] == '"' || html[i] == '\'')))
            return true;
    }
    return false;
}

const std::string& CardScript::lastError() const { return native->error; }

// Run what the last entry started and is due now: promise callbacks,
// zero-delay timers, script files, until nothing is due (within the entry's
// budget). Later timers are the reviewer's to schedule (nextTimer()).
void CardScript::settle()
{
    Native& s = *native;
    pendingValid = false;
    runJobs(s); // (a side's scripts themselves)
    const auto until = std::min(s.deadline, Clock::now() + SETTLE_TIME);
    for (int round = 0; round < SETTLE_ROUNDS && Clock::now() < until; round++)
    {
        runJobs(s);
        JSValue next = JS_UNDEFINED;
        int ms       = -1;
        if (callEntry(s, "nextTimer", {}, &next))
            JS_ToInt32(s.ctx, &ms, next);
        JS_FreeValue(s.ctx, next);
        if (ms != 0)
            break;
        callEntry(s, "runTimers");
    }
    runJobs(s);
}

void CardScript::show(bool answer, const std::string& html, const std::string& bodyClass)
{
    Native& s = *native;
    begin(s, true);
    s.slowTimers = 0;
    callEntry(s, "show",
              { JS_NewBool(s.ctx, answer), JS_NewStringLen(s.ctx, html.data(), html.size()), JS_NewString(s.ctx, ""),
                JS_NewStringLen(s.ctx, bodyClass.data(), bodyClass.size()) });
    settle();
    ranOut = ranOut || Clock::now() > s.deadline;
}

void CardScript::place(const std::string& html, const std::string& bodyClass)
{
    Native& s = *native;
    begin(s, true);
    callEntry(s, "place",
              { JS_NewStringLen(s.ctx, html.data(), html.size()), JS_NewStringLen(s.ctx, bodyClass.data(), bodyClass.size()) });
    settle();
}

bool CardScript::mutateStates(const std::string& key, const std::string& code)
{
    Native& s = *native;
    begin(s);
    // RUN_STATE_MUTATION in Anki's qt/aqt/reviewer.py: the code on lines of its
    // own, so a comment on its last line doesn't swallow what follows.
    std::string run = "anki.mutateNextCardStates('" + key + "', async (states, customData, ctx) => {\n" + code +
                      "\n}).finally(() => bridgeCommand('statesMutated'));";
    JSValue r    = JS_Eval(s.ctx, run.c_str(), run.size(), "custom scheduling", JS_EVAL_TYPE_GLOBAL);
    bool started = !JS_IsException(r);
    if (!started)
    {
        s.error = exceptionText(s.ctx);
        log(2, "custom scheduling: " + s.error);
    }
    JS_FreeValue(s.ctx, r);
    settle();
    return started;
}

std::string CardScript::serialize()
{
    Native& s = *native;
    begin(s);
    JSValue r = JS_UNDEFINED;
    std::string out;
    if (callEntry(s, "html", {}, &r))
        out = str(s.ctx, r);
    JS_FreeValue(s.ctx, r);
    return out;
}

std::string CardScript::html()
{
    if (!pendingValid)
        pending = serialize();
    pendingValid = false;
    rendered     = pending;
    return rendered;
}

bool CardScript::dirty()
{
    pending      = serialize();
    pendingValid = true;
    return pending != rendered;
}

std::string CardScript::bodyClass()
{
    Native& s = *native;
    begin(s);
    JSValue r = JS_UNDEFINED;
    std::string out;
    if (callEntry(s, "bodyClass", {}, &r))
        out = str(s.ctx, r);
    JS_FreeValue(s.ctx, r);
    return out;
}

std::string CardScript::pageTags()
{
    Native& s = *native;
    begin(s);
    JSValue r = JS_UNDEFINED;
    std::string out;
    if (callEntry(s, "pageTags", {}, &r))
        out = str(s.ctx, r);
    JS_FreeValue(s.ctx, r);
    return out;
}

std::string CardScript::extraCss()
{
    Native& s = *native;
    begin(s);
    JSValue r = JS_UNDEFINED;
    std::string out;
    if (callEntry(s, "extraCss", {}, &r))
        out = str(s.ctx, r);
    JS_FreeValue(s.ctx, r);
    return out;
}

bool CardScript::tap(int serial, float x, float y)
{
    Native& s = *native;
    begin(s);
    JSValue r    = JS_UNDEFINED;
    bool handled = false;
    if (callEntry(s, "tap", { JS_NewInt32(s.ctx, serial), JS_NewFloat64(s.ctx, x), JS_NewFloat64(s.ctx, y) }, &r))
        handled = JS_ToBool(s.ctx, r);
    else
        handled = true; // card code ran, even if it failed
    JS_FreeValue(s.ctx, r);
    settle();
    return handled;
}

void CardScript::typed(int serial, const std::string& text)
{
    Native& s = *native;
    begin(s);
    JSValue r = JS_UNDEFINED;
    callEntry(s, "typed", { JS_NewInt32(s.ctx, serial), JS_NewStringLen(s.ctx, text.data(), text.size()) }, &r);
    JS_FreeValue(s.ctx, r);
    settle();
}

bool CardScript::key(const std::string& key, const std::string& code, int keyCode)
{
    Native& s     = *native;
    begin(s);
    bool handled  = true;
    for (const char* type : { "keydown", "keyup" })
    {
        JSValue r = JS_UNDEFINED;
        if (callEntry(s, "key",
                      { JS_NewString(s.ctx, type), JS_NewString(s.ctx, key.c_str()), JS_NewString(s.ctx, code.c_str()),
                        JS_NewInt32(s.ctx, keyCode) },
                      &r) &&
            std::strcmp(type, "keydown") == 0)
            handled = !JS_ToBool(s.ctx, r); // cancelled: the page took it
        JS_FreeValue(s.ctx, r);
    }
    settle();
    return handled;
}

void CardScript::played(int play, bool atEnd)
{
    Native& s = *native;
    begin(s);
    callEntry(s, "played", { JS_NewInt32(s.ctx, play), JS_NewBool(s.ctx, atEnd) });
    settle();
}

void CardScript::eval(const std::string& code)
{
    Native& s = *native;
    begin(s);
    JSValue r = JS_Eval(s.ctx, code.c_str(), code.size(), "app", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r))
    {
        s.error = exceptionText(s.ctx);
        log(2, "app: " + s.error);
    }
    JS_FreeValue(s.ctx, r);
    settle();
}

int CardScript::nextTimer()
{
    Native& s = *native;
    if (s.slowTimers >= SLOW_TIMERS)
        return -1;
    begin(s);
    JSValue r = JS_UNDEFINED;
    int ms    = -1;
    if (callEntry(s, "nextTimer", {}, &r))
        JS_ToInt32(s.ctx, &ms, r);
    JS_FreeValue(s.ctx, r);
    return ms;
}

void CardScript::runTimers()
{
    Native& s = *native;
    begin(s);
    callEntry(s, "runTimers");
    settle();
    if (Clock::now() > s.deadline && ++s.slowTimers == SLOW_TIMERS)
        log(1, "timers that never end: stopped until the next side");
}

std::vector<std::string> CardScript::takeCommands()
{
    std::vector<std::string> out;
    out.swap(native->commands);
    return out;
}
