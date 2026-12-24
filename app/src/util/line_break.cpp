#include "util/line_break.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>

namespace line_break
{

namespace
{

// How a character takes a line's end before and after it
enum Kind : uint8_t
{
    LETTER,      // only next to a wide one
    WIDE,        // Chinese, Japanese, Korean, emoji: on both sides
    AFTER,       // closing marks, dashes: after, never before
    CLOSE,       // the closing marks of ASCII: after, if a wide character follows
    OPEN,        // opening marks: before (a narrow one: if it follows a wide character)
    NONE,        // quotes, no-break spaces: never
    UNIT_AFTER,  // % ° : stays with what is before it
    UNIT_BEFORE, // $ ± : stays with what follows
    DASH,        // — : on both sides, but not between two
    SPACE,       // the zero-width one
};

struct Range
{
    char32_t first, last;
    Kind kind;
};

// All but the letters, as Chrome treats them (rare scripts left out)
const Range RANGES[] = {
    {0xA0, 0xA0, NONE},
    {0xA1, 0xA1, OPEN}, {0xA2, 0xA2, UNIT_AFTER}, {0xA3, 0xA5, UNIT_BEFORE}, {0xAB, 0xAB, NONE},
    {0xB0, 0xB0, UNIT_AFTER}, {0xB1, 0xB1, UNIT_BEFORE}, {0xBB, 0xBB, NONE}, {0xBF, 0xBF, OPEN},
    {0x58A, 0x58A, AFTER}, {0x58F, 0x58F, UNIT_BEFORE}, {0x5BE, 0x5BE, AFTER}, {0x5C6, 0x5C6, AFTER},
    {0x609, 0x60B, UNIT_AFTER}, {0x61B, 0x61B, AFTER}, {0x61D, 0x61F, AFTER}, {0x66A, 0x66A, UNIT_AFTER},
    {0x6D4, 0x6D4, AFTER}, {0x964, 0x965, AFTER}, {0x9F2, 0x9F3, UNIT_AFTER}, {0x9F9, 0x9F9, UNIT_AFTER},
    {0x9FB, 0x9FB, UNIT_BEFORE}, {0xAF1, 0xAF1, UNIT_BEFORE}, {0xBF9, 0xBF9, UNIT_BEFORE},
    {0xE3F, 0xE3F, UNIT_BEFORE}, {0xE5A, 0xE5B, AFTER}, {0xF0B, 0xF0B, AFTER}, {0xF0C, 0xF0C, NONE},
    {0xF0D, 0xF11, AFTER}, {0x104A, 0x104B, AFTER}, {0x17D4, 0x17D6, AFTER}, {0x17D8, 0x17D8, AFTER},
    {0x17DA, 0x17DA, AFTER}, {0x17DB, 0x17DB, UNIT_BEFORE}, {0x2000, 0x2006, AFTER}, {0x2007, 0x2007, NONE},
    {0x2008, 0x200A, AFTER}, {0x200B, 0x200B, SPACE}, {0x200D, 0x200D, NONE}, {0x2010, 0x2010, AFTER},
    {0x2011, 0x2011, NONE}, {0x2012, 0x2013, AFTER}, {0x2014, 0x2014, DASH}, {0x2018, 0x2019, NONE},
    {0x201A, 0x201A, OPEN}, {0x201B, 0x201D, NONE}, {0x201E, 0x201E, OPEN}, {0x201F, 0x201F, NONE},
    {0x2024, 0x2027, AFTER}, {0x202F, 0x202F, NONE}, {0x2030, 0x2037, UNIT_AFTER}, {0x2039, 0x203A, NONE},
    {0x203C, 0x203D, AFTER}, {0x2045, 0x2045, OPEN}, {0x2046, 0x2049, AFTER}, {0x2056, 0x2056, AFTER},
    {0x2057, 0x2057, UNIT_AFTER}, {0x2058, 0x205B, AFTER}, {0x205D, 0x205F, AFTER}, {0x2060, 0x2060, NONE},
    {0x207D, 0x207D, OPEN}, {0x207E, 0x207E, AFTER}, {0x208D, 0x208D, OPEN}, {0x208E, 0x208E, AFTER},
    {0x20A0, 0x20A6, UNIT_BEFORE}, {0x20A7, 0x20A7, UNIT_AFTER}, {0x20A8, 0x20B5, UNIT_BEFORE},
    {0x20B6, 0x20B6, UNIT_AFTER}, {0x20B7, 0x20BA, UNIT_BEFORE}, {0x20BB, 0x20BB, UNIT_AFTER},
    {0x20BC, 0x20BD, UNIT_BEFORE}, {0x20BE, 0x20BE, UNIT_AFTER}, {0x20BF, 0x20BF, UNIT_BEFORE},
    {0x20C0, 0x20C0, UNIT_AFTER}, {0x2103, 0x2103, UNIT_AFTER}, {0x2109, 0x2109, UNIT_AFTER},
    {0x2116, 0x2116, UNIT_BEFORE}, {0x2212, 0x2213, UNIT_BEFORE}, {0x22EF, 0x22EF, AFTER}, {0x2308, 0x2308, OPEN},
    {0x2309, 0x2309, AFTER}, {0x230A, 0x230A, OPEN}, {0x230B, 0x230B, AFTER}, {0x231A, 0x231B, WIDE},
    {0x2329, 0x2329, OPEN}, {0x232A, 0x232A, AFTER}, {0x23F0, 0x23F3, WIDE}, {0x2600, 0x2603, WIDE},
    {0x2614, 0x2615, WIDE}, {0x2618, 0x2618, WIDE}, {0x261A, 0x261F, WIDE}, {0x2639, 0x263B, WIDE},
    {0x2668, 0x2668, WIDE}, {0x267F, 0x267F, WIDE}, {0x26BD, 0x26C8, WIDE}, {0x26CD, 0x26CD, WIDE},
    {0x26CF, 0x26D1, WIDE}, {0x26D3, 0x26D4, WIDE}, {0x26D8, 0x26D9, WIDE}, {0x26DC, 0x26DC, WIDE},
    {0x26DF, 0x26E1, WIDE}, {0x26EA, 0x26EA, WIDE}, {0x26F1, 0x26F5, WIDE}, {0x26F7, 0x26FA, WIDE},
    {0x26FD, 0x2704, WIDE}, {0x2708, 0x270D, WIDE}, {0x275B, 0x2760, NONE}, {0x2762, 0x2763, AFTER},
    {0x2764, 0x2764, WIDE}, {0x2768, 0x2768, OPEN}, {0x2769, 0x2769, AFTER}, {0x276A, 0x276A, OPEN},
    {0x276B, 0x276B, AFTER}, {0x276C, 0x276C, OPEN}, {0x276D, 0x276D, AFTER}, {0x276E, 0x276E, OPEN},
    {0x276F, 0x276F, AFTER}, {0x2770, 0x2770, OPEN}, {0x2771, 0x2771, AFTER}, {0x2772, 0x2772, OPEN},
    {0x2773, 0x2773, AFTER}, {0x2774, 0x2774, OPEN}, {0x2775, 0x2775, AFTER}, {0x27C5, 0x27C5, OPEN},
    {0x27C6, 0x27C6, AFTER}, {0x27E6, 0x27E6, OPEN}, {0x27E7, 0x27E7, AFTER}, {0x27E8, 0x27E8, OPEN},
    {0x27E9, 0x27E9, AFTER}, {0x27EA, 0x27EA, OPEN}, {0x27EB, 0x27EB, AFTER}, {0x27EC, 0x27EC, OPEN},
    {0x27ED, 0x27ED, AFTER}, {0x27EE, 0x27EE, OPEN}, {0x27EF, 0x27EF, AFTER}, {0x2800, 0x2800, AFTER},
    {0x2E3A, 0x2E3B, DASH}, {0x2E80, 0x2FFF, WIDE}, {0x3000, 0x3002, AFTER}, {0x3003, 0x3004, WIDE},
    {0x3005, 0x3005, AFTER}, {0x3006, 0x3007, WIDE}, {0x3008, 0x3008, OPEN}, {0x3009, 0x3009, AFTER},
    {0x300A, 0x300A, OPEN}, {0x300B, 0x300B, AFTER}, {0x300C, 0x300C, OPEN}, {0x300D, 0x300D, AFTER},
    {0x300E, 0x300E, OPEN}, {0x300F, 0x300F, AFTER}, {0x3010, 0x3010, OPEN}, {0x3011, 0x3011, AFTER},
    {0x3012, 0x3013, WIDE}, {0x3014, 0x3014, OPEN}, {0x3015, 0x3015, AFTER}, {0x3016, 0x3016, OPEN},
    {0x3017, 0x3017, AFTER}, {0x3018, 0x3018, OPEN}, {0x3019, 0x3019, AFTER}, {0x301A, 0x301A, OPEN},
    {0x301B, 0x301C, AFTER}, {0x301D, 0x301D, OPEN}, {0x301E, 0x301F, AFTER}, {0x3020, 0x3029, WIDE},
    {0x3030, 0x3034, WIDE}, {0x3036, 0x303A, WIDE}, {0x303B, 0x303C, AFTER}, {0x303D, 0x3096, WIDE},
    {0x309B, 0x309E, AFTER}, {0x309F, 0x309F, WIDE}, {0x30A0, 0x30A0, AFTER}, {0x30A1, 0x30FA, WIDE},
    {0x30FB, 0x30FB, AFTER}, {0x30FC, 0x30FC, WIDE}, {0x30FD, 0x30FE, AFTER}, {0x30FF, 0x3247, WIDE},
    {0x3250, 0xA014, WIDE}, {0xA960, 0xA97C, DASH}, {0xAC00, 0xD7A3, WIDE}, {0xF900, 0xFAFF, WIDE},
    {0xFE10, 0xFE16, AFTER}, {0xFE17, 0xFE17, OPEN}, {0xFE18, 0xFE19, AFTER}, {0xFE30, 0xFE34, WIDE},
    {0xFE35, 0xFE35, OPEN}, {0xFE36, 0xFE36, AFTER}, {0xFE37, 0xFE37, OPEN}, {0xFE38, 0xFE38, AFTER},
    {0xFE39, 0xFE39, OPEN}, {0xFE3A, 0xFE3A, AFTER}, {0xFE3B, 0xFE3B, OPEN}, {0xFE3C, 0xFE3C, AFTER},
    {0xFE3D, 0xFE3D, OPEN}, {0xFE3E, 0xFE3E, AFTER}, {0xFE3F, 0xFE3F, OPEN}, {0xFE40, 0xFE40, AFTER},
    {0xFE41, 0xFE41, OPEN}, {0xFE42, 0xFE42, AFTER}, {0xFE43, 0xFE43, OPEN}, {0xFE44, 0xFE44, AFTER},
    {0xFE45, 0xFE46, WIDE}, {0xFE47, 0xFE47, OPEN}, {0xFE48, 0xFE48, AFTER}, {0xFE49, 0xFE4F, WIDE},
    {0xFE50, 0xFE50, AFTER}, {0xFE51, 0xFE51, WIDE}, {0xFE52, 0xFE57, AFTER}, {0xFE58, 0xFE58, WIDE},
    {0xFE59, 0xFE59, OPEN}, {0xFE5A, 0xFE5A, AFTER}, {0xFE5B, 0xFE5B, OPEN}, {0xFE5C, 0xFE5C, AFTER},
    {0xFE5D, 0xFE5D, OPEN}, {0xFE5E, 0xFE5E, AFTER}, {0xFE5F, 0xFE68, WIDE}, {0xFE69, 0xFE69, UNIT_BEFORE},
    {0xFE6A, 0xFE6A, UNIT_AFTER}, {0xFE6B, 0xFE6B, WIDE}, {0xFEFF, 0xFEFF, NONE}, {0xFF01, 0xFF01, AFTER},
    {0xFF02, 0xFF03, WIDE}, {0xFF04, 0xFF04, UNIT_BEFORE}, {0xFF05, 0xFF05, UNIT_AFTER}, {0xFF06, 0xFF07, WIDE},
    {0xFF08, 0xFF08, OPEN}, {0xFF09, 0xFF09, AFTER}, {0xFF0A, 0xFF0B, WIDE}, {0xFF0C, 0xFF0C, AFTER},
    {0xFF0D, 0xFF0D, WIDE}, {0xFF0E, 0xFF0E, AFTER}, {0xFF0F, 0xFF19, WIDE}, {0xFF1A, 0xFF1B, AFTER},
    {0xFF1C, 0xFF1E, WIDE}, {0xFF1F, 0xFF1F, AFTER}, {0xFF20, 0xFF3A, WIDE}, {0xFF3B, 0xFF3B, OPEN},
    {0xFF3C, 0xFF3C, WIDE}, {0xFF3D, 0xFF3D, AFTER}, {0xFF3E, 0xFF5A, WIDE}, {0xFF5B, 0xFF5B, OPEN},
    {0xFF5C, 0xFF5C, WIDE}, {0xFF5D, 0xFF5D, AFTER}, {0xFF5E, 0xFF5E, WIDE}, {0xFF5F, 0xFF5F, OPEN},
    {0xFF60, 0xFF61, AFTER}, {0xFF62, 0xFF62, OPEN}, {0xFF63, 0xFF65, AFTER}, {0xFF66, 0xFF9D, WIDE},
    {0xFF9E, 0xFF9F, AFTER}, {0xFFA0, 0xFFDC, WIDE}, {0xFFE0, 0xFFE0, UNIT_AFTER}, {0xFFE1, 0xFFE1, UNIT_BEFORE},
    {0xFFE2, 0xFFE4, WIDE}, {0xFFE5, 0xFFE6, UNIT_BEFORE}, {0xFFFC, 0xFFFC, WIDE},
    {0x1F000, 0x1F0FF, WIDE}, {0x1F1E6, 0x1F1FF, WIDE}, {0x1F200, 0x1F39B, WIDE},
    {0x1F39E, 0x1F3B4, WIDE}, {0x1F3B7, 0x1F3BB, WIDE}, {0x1F3BD, 0x1F49F, WIDE}, {0x1F4A1, 0x1F4A1, WIDE},
    {0x1F4A3, 0x1F4A3, WIDE}, {0x1F4A5, 0x1F4AE, WIDE}, {0x1F4B0, 0x1F4B0, WIDE}, {0x1F4B3, 0x1F4FF, WIDE},
    {0x1F507, 0x1F516, WIDE}, {0x1F525, 0x1F531, WIDE}, {0x1F54A, 0x1F5D3, WIDE}, {0x1F5DC, 0x1F5F3, WIDE},
    {0x1F5FA, 0x1F64F, WIDE}, {0x1F676, 0x1F678, NONE}, {0x1F679, 0x1F67B, AFTER}, {0x1F680, 0x1F6FF, WIDE},
    {0x1F774, 0x1F77F, WIDE}, {0x1F7D5, 0x1F7FF, WIDE}, {0x1F90C, 0x1F9FF, WIDE}, {0x1FA58, 0x1FAFF, WIDE},
    {0x20000, 0x3FFFF, WIDE},
};

Kind kindOf(char32_t c)
{
    if (c < 0x80)
    {
        if (strchr("!),./:;?]}", static_cast<int>(c)))
            return CLOSE;
        if (strchr("([{", static_cast<int>(c)))
            return OPEN;
        switch (c)
        {
            case '-':
            case '|':
                return AFTER;
            case '%':
                return UNIT_AFTER;
            case '$':
            case '+':
            case '\\':
                return UNIT_BEFORE;
            case '"':
            case '\'':
                return NONE;
            default:
                return LETTER;
        }
    }
    const Range* range = std::upper_bound(std::begin(RANGES), std::end(RANGES), c,
                                          [](char32_t value, const Range& r) { return value < r.first; });
    return range != std::begin(RANGES) && c <= std::prev(range)->last ? std::prev(range)->kind : LETTER;
}

// Marks that belong to the character before them
bool isMark(char32_t c)
{
    return (c >= 0x300 && c <= 0x36F) || (c >= 0x20D0 && c <= 0x20FF) || c == 0x3099 || c == 0x309A ||
        (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0020 && c <= 0xE01EF);
}

bool isFlagLetter(char32_t c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }
bool isDigit(char32_t c) { return c >= '0' && c <= '9'; }
bool isAsciiLetter(char32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// Browsers have rules of their own for two ASCII characters.
bool allowedAscii(char32_t previous, char32_t a, char32_t b)
{
    const int next = static_cast<int>(b);
    switch (a)
    {
        case '-': // "ABC-123", but "-5"
            if (isDigit(b))
                return isDigit(previous) || isAsciiLetter(previous);
            return !strchr("!'),./:;?]}", next);
        case '?':
            return !strchr("!\"'),./:;?]}", next);
        default:
            return strchr("!\"#%&)*+,.:;=>\\]|}~", static_cast<int>(a)) && strchr("(<[{", next);
    }
}

bool allowedAfter(const std::u32string& before, char32_t b, bool keepAll)
{
    if (before.empty() || b == 0x200D || isMark(b))
        return false;
    // Past the marks, the character that carries them
    size_t at = before.size() - 1;
    while (at > 0 && isMark(before[at]))
        at--;
    const char32_t a        = before[at];
    const char32_t previous = at > 0 ? before[at - 1] : 0;
    if (a < 0x80 && b < 0x80)
        return allowedAscii(previous, a, b);
    if (isFlagLetter(a) && isFlagLetter(b))
    {
        // Two make a flag.
        size_t letters = 0;
        while (letters <= at && isFlagLetter(before[at - letters]))
            letters++;
        return letters % 2 == 0;
    }
    const Kind left = kindOf(a), right = kindOf(b);
    if (left == DASH && right == DASH)
        return false;
    if (at == 0 && a >= 0x2010 && a <= 0x2013 && right == LETTER)
        return false; // a word ending: "‐ness"
    if (keepAll && (left == LETTER || left == WIDE) && (right == LETTER || right == WIDE) && a != 0xFFFC && b != 0xFFFC)
        return false;
    // 2: always, 1: with a wide character
    const int ends   = left == WIDE || left == AFTER || left == DASH || left == SPACE ? 2
          : left == LETTER || left == CLOSE || left == UNIT_AFTER                     ? 1
                                                                                      : 0;
    const int starts = right == WIDE || right == DASH || (right == OPEN && b >= 0x2E80) ? 2
        : right == LETTER || right == OPEN || right == UNIT_BEFORE                      ? 1
                                                                                        : 0;
    return ends + starts > 2;
}

std::u32string decode(const std::string& text)
{
    std::u32string ret;
    for (size_t i = 0; i < text.size();)
    {
        const auto lead = static_cast<unsigned char>(text[i]);
        size_t length   = lead < 0xC0 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        length          = std::min(length, text.size() - i);
        char32_t c      = length == 1 ? lead : lead & (0x7F >> length);
        for (size_t j = 1; j < length; j++)
            c = (c << 6) | (static_cast<unsigned char>(text[i + j]) & 0x3F);
        ret += c;
        i += length;
    }
    return ret;
}

void append(std::string& out, char32_t c)
{
    if (c < 0x80)
        out += static_cast<char>(c);
    else if (c < 0x800)
    {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
    else if (c < 0x10000)
    {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
    else
    {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

} // namespace

void split(const std::string& text, const std::function<void(const char*)>& onWord,
           const std::function<void(const char*)>& onSpace)
{
    std::string word;      // as shown
    std::u32string before; // since the last space or cut, with what isn't shown
    std::string spaces;    // a run of them goes as one
    auto finish = [&]() {
        if (!word.empty())
            onWord(word.c_str());
        word.clear();
        if (!spaces.empty())
            onSpace(spaces.c_str());
        spaces.clear();
    };
    for (char32_t c : decode(text))
    {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f')
        {
            if (!word.empty() || c != ' ' || (!spaces.empty() && spaces[0] != ' '))
                finish();
            before.clear();
            spaces += static_cast<char>(c);
            continue;
        }
        if (!spaces.empty())
            finish();
        if (c == 0xAD)
            continue;
        if (allowedAfter(before, c, false))
            finish();
        // (flags and signs before a number look further back than one character)
        before += c;
        if (c != 0x200B && c != 0x2060 && c != 0xFEFF)
            append(word, c);
    }
    finish();
}

bool allowed(const std::string& before, const std::string& after, bool keepAll)
{
    const std::u32string next = decode(after);
    return next.empty() || allowedAfter(decode(before), next.front(), keepAll);
}

} // namespace line_break
