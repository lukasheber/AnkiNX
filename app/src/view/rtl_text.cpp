#include "view/rtl_text.hpp"

#include <algorithm>
#include <cstdint>

namespace rtl
{
namespace
{

std::vector<uint32_t> decode(const std::string& s)
{
    std::vector<uint32_t> out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();)
    {
        unsigned char c = s[i];
        int extra       = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (extra < 0)
        {
            out.push_back(0xFFFD);
            i++;
            continue;
        }
        uint32_t cp = extra == 0 ? c : c & (0x3F >> extra);
        bool ok     = true;
        for (int k = 1; k <= extra; k++)
        {
            if (i + k >= s.size() || ((unsigned char)s[i + k] >> 6) != 2)
            {
                ok = false;
                break;
            }
            cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
        }
        if (!ok)
        {
            out.push_back(0xFFFD);
            i++;
            continue;
        }
        out.push_back(cp);
        i += extra + 1;
    }
    return out;
}

void encode(std::string& out, uint32_t c)
{
    if (c < 0x80)
        out += (char)c;
    else if (c < 0x800)
    {
        out += (char)(0xC0 | (c >> 6));
        out += (char)(0x80 | (c & 0x3F));
    }
    else if (c < 0x10000)
    {
        out += (char)(0xE0 | (c >> 12));
        out += (char)(0x80 | ((c >> 6) & 0x3F));
        out += (char)(0x80 | (c & 0x3F));
    }
    else
    {
        out += (char)(0xF0 | (c >> 18));
        out += (char)(0x80 | ((c >> 12) & 0x3F));
        out += (char)(0x80 | ((c >> 6) & 0x3F));
        out += (char)(0x80 | (c & 0x3F));
    }
}

// Combining marks (Hebrew points, Arabic harakat) and the zero width
// (non-)joiners: they belong with the letter before them.
bool attached(uint32_t c)
{
    return (c >= 0x0591 && c <= 0x05BD) || c == 0x05BF || c == 0x05C1 || c == 0x05C2 || c == 0x05C4 ||
           c == 0x05C5 || c == 0x05C7 || (c >= 0x0610 && c <= 0x061A) || (c >= 0x064B && c <= 0x065F) ||
           c == 0x0670 || (c >= 0x06D6 && c <= 0x06DC) || (c >= 0x06DF && c <= 0x06E4) || c == 0x06E7 ||
           c == 0x06E8 || (c >= 0x06EA && c <= 0x06ED) || c == 0x200C || c == 0x200D;
}

bool isDigit(uint32_t c)
{
    return (c >= '0' && c <= '9') || (c >= 0x0660 && c <= 0x0669) || (c >= 0x06F0 && c <= 0x06F9);
}

bool isRtl(uint32_t c)
{
    if (isDigit(c))
        return false;
    return (c >= 0x0590 && c <= 0x08FF) || (c >= 0xFB1D && c <= 0xFDFF) || (c >= 0xFE70 && c <= 0xFEFF);
}

bool isLtr(uint32_t c)
{
    if (c < 0x80)
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || isDigit(c);
    // Letters of other scripts; punctuation and symbol blocks are neutral.
    return !isRtl(c) && c >= 0xC0 && c != 0xD7 && c != 0xF7 && !(c >= 0x2000 && c <= 0x2BFF) &&
           !(c >= 0x3000 && c <= 0x303F) && !(c >= 0xFE30 && c <= 0xFE4F) && !(c >= 0xFF00 && c <= 0xFF0F) &&
           c != 0xFFFD;
}

uint32_t mirrored(uint32_t c)
{
    switch (c)
    {
        case '(': return ')';
        case ')': return '(';
        case '[': return ']';
        case ']': return '[';
        case '{': return '}';
        case '}': return '{';
        case '<': return '>';
        case '>': return '<';
        case 0xAB: return 0xBB; // « »
        case 0xBB: return 0xAB;
        default: return c;
    }
}

// The forms of the letters that join (Unicode's Arabic Presentation Forms):
// alone, at the end, and for those that join on both sides at the start and
// in the middle, one after the other.
struct Joining
{
    uint16_t letter, alone;
    bool both;
};
const Joining JOINING[] = {
    { 0x0622, 0xFE81, false }, { 0x0623, 0xFE83, false }, { 0x0624, 0xFE85, false }, { 0x0625, 0xFE87, false },
    { 0x0626, 0xFE89, true },  { 0x0627, 0xFE8D, false }, { 0x0628, 0xFE8F, true },  { 0x0629, 0xFE93, false },
    { 0x062A, 0xFE95, true },  { 0x062B, 0xFE99, true },  { 0x062C, 0xFE9D, true },  { 0x062D, 0xFEA1, true },
    { 0x062E, 0xFEA5, true },  { 0x062F, 0xFEA9, false }, { 0x0630, 0xFEAB, false }, { 0x0631, 0xFEAD, false },
    { 0x0632, 0xFEAF, false }, { 0x0633, 0xFEB1, true },  { 0x0634, 0xFEB5, true },  { 0x0635, 0xFEB9, true },
    { 0x0636, 0xFEBD, true },  { 0x0637, 0xFEC1, true },  { 0x0638, 0xFEC5, true },  { 0x0639, 0xFEC9, true },
    { 0x063A, 0xFECD, true },  { 0x0641, 0xFED1, true },  { 0x0642, 0xFED5, true },  { 0x0643, 0xFED9, true },
    { 0x0644, 0xFEDD, true },  { 0x0645, 0xFEE1, true },  { 0x0646, 0xFEE5, true },  { 0x0647, 0xFEE9, true },
    { 0x0648, 0xFEED, false }, { 0x0649, 0xFEEF, false }, { 0x064A, 0xFEF1, true },
    // Persian, Urdu
    { 0x0679, 0xFB66, true },  { 0x067E, 0xFB56, true },  { 0x0686, 0xFB7A, true },  { 0x0688, 0xFB88, false },
    { 0x0691, 0xFB8C, false }, { 0x0698, 0xFB8A, false }, { 0x06A9, 0xFB8E, true },  { 0x06AF, 0xFB92, true },
    { 0x06BA, 0xFB9E, false }, { 0x06BE, 0xFBAA, true },  { 0x06C1, 0xFBA6, true },  { 0x06CC, 0xFBFC, true },
    { 0x06D2, 0xFBAE, false },
};
const uint32_t TATWEEL = 0x0640, NON_JOINER = 0x200C, JOINER = 0x200D, LAM = 0x0644;

const Joining* joining(uint32_t c)
{
    for (const Joining& j : JOINING)
        if (j.letter == c)
            return &j;
    return nullptr;
}

// Letters in logical order as they are drawn: joined, last first.
std::string joined(const std::string& letters)
{
    std::vector<uint32_t> cps;
    for (uint32_t c : decode(letters))
        if (!attached(c) || c == NON_JOINER || c == JOINER)
            cps.push_back(c);
    auto forward = [&cps](size_t i) { // joins the letter after it
        const Joining* j = joining(cps[i]);
        return cps[i] == TATWEEL || cps[i] == JOINER || (j && j->both);
    };
    auto backward = [&cps](size_t i) { return cps[i] == TATWEEL || cps[i] == JOINER || joining(cps[i]); };
    std::vector<uint32_t> drawn;
    for (size_t i = 0; i < cps.size(); i++)
    {
        uint32_t c = cps[i];
        if (c == NON_JOINER || c == JOINER)
            continue;
        const Joining* j = joining(c);
        if (!j)
        {
            drawn.push_back(c);
            continue;
        }
        bool before = i > 0 && forward(i - 1), after = false;
        // (lam and alef are one sign)
        if (c == LAM && i + 1 < cps.size())
        {
            uint32_t alef = cps[i + 1];
            uint32_t sign = alef == 0x0622 ? 0xFEF5 : alef == 0x0623 ? 0xFEF7 : alef == 0x0625 ? 0xFEF9 : alef == 0x0627 ? 0xFEFB : 0;
            if (sign)
            {
                drawn.push_back(sign + before);
                i++;
                continue;
            }
        }
        after = j->both && i + 1 < cps.size() && backward(i + 1);
        drawn.push_back(j->alone + (after ? 2 : 0) + (before ? 1 : 0));
    }
    std::string out;
    for (size_t i = drawn.size(); i > 0; i--)
        encode(out, drawn[i - 1]);
    return out;
}

enum class Dir
{
    Ltr,
    Rtl,
    Neutral,
};

Dir dirOf(uint32_t c) { return isRtl(c) ? Dir::Rtl : isLtr(c) ? Dir::Ltr : Dir::Neutral; }

} // namespace

bool hasRtl(const std::string& utf8)
{
    // Fast path: ASCII has none.
    if (std::all_of(utf8.begin(), utf8.end(), [](char c) { return (unsigned char)c < 0x80; }))
        return false;
    for (uint32_t c : decode(utf8))
        if (isRtl(c))
            return true;
    return false;
}

bool rtlWord(const std::string& utf8)
{
    if (std::all_of(utf8.begin(), utf8.end(), [](char c) { return (unsigned char)c < 0x80; }))
        return false;
    for (uint32_t c : decode(utf8))
        if (isRtl(c) || (isDigit(c) && c >= 0x0660))
            return true;
    return false;
}

std::vector<Piece> pieces(const std::string& utf8)
{
    std::vector<uint32_t> cps = decode(utf8);

    // Clusters (a character and what is attached to it) with a direction
    // each; neutrals take the direction around them, else right to left (the
    // word's).
    struct Cluster
    {
        size_t start, end;
        Dir dir;
    };
    std::vector<Cluster> clusters;
    for (size_t i = 0; i < cps.size(); i++)
    {
        if (attached(cps[i]) && !clusters.empty())
        {
            clusters.back().end = i + 1;
            continue;
        }
        clusters.push_back({ i, i + 1, dirOf(cps[i]) });
    }
    for (size_t i = 0; i < clusters.size(); i++)
    {
        if (clusters[i].dir != Dir::Neutral)
            continue;
        Dir before = Dir::Rtl, after = Dir::Rtl;
        for (size_t p = i; p > 0;)
            if (clusters[--p].dir != Dir::Neutral)
            {
                before = clusters[p].dir;
                break;
            }
        for (size_t n = i + 1; n < clusters.size(); n++)
            if (clusters[n].dir != Dir::Neutral)
            {
                after = clusters[n].dir;
                break;
            }
        clusters[i].dir = before == after ? before : Dir::Rtl;
    }

    std::vector<Piece> out;
    auto add = [&out](bool shaped, const std::string& text) {
        if (!out.empty() && out.back().shaped == shaped && !shaped)
            out.back().text += text;
        else
            out.push_back({ text, shaped });
    };
    auto text = [&cps](const Cluster& cl, bool mirror) {
        std::string s;
        encode(s, mirror ? mirrored(cps[cl.start]) : cps[cl.start]);
        for (size_t m = cl.start + 1; m < cl.end; m++)
            encode(s, cps[m]);
        return s;
    };

    // Runs of one direction, drawn last to first. In a right-to-left run,
    // letters go to the shaper in logical order (it lays them out right to
    // left); what lies between them is reversed here, brackets mirrored.
    size_t runEnd = clusters.size();
    while (runEnd > 0)
    {
        size_t runStart = runEnd - 1;
        while (runStart > 0 && clusters[runStart - 1].dir == clusters[runEnd - 1].dir)
            runStart--;
        if (clusters[runStart].dir == Dir::Rtl)
        {
            size_t k = runEnd;
            while (k > runStart)
            {
                if (isRtl(cps[clusters[k - 1].start]))
                {
                    size_t first = k - 1;
                    while (first > runStart && isRtl(cps[clusters[first - 1].start]))
                        first--;
                    std::string letters;
                    for (size_t c = first; c < k; c++)
                        letters += text(clusters[c], false);
                    add(true, letters);
                    k = first;
                }
                else
                {
                    add(false, text(clusters[k - 1], true));
                    k--;
                }
            }
        }
        else
            for (size_t k = runStart; k < runEnd; k++)
                add(false, text(clusters[k], false));
        runEnd = runStart;
    }
    return out;
}

// Hindi's short i is written before the letters it is spoken after.
static std::string shortIFirst(const std::string& line)
{
    if (line.find("\u093F") == std::string::npos)
        return line;
    std::vector<uint32_t> cps = decode(line);
    auto consonant            = [](uint32_t c) { return (c >= 0x0915 && c <= 0x0939) || (c >= 0x0958 && c <= 0x095F); };
    for (size_t i = 1; i < cps.size(); i++)
    {
        if (cps[i] != 0x093F)
            continue;
        size_t first = i - (cps[i - 1] == 0x093C && i > 1 ? 2 : 1); // (a dot below its letter)
        if (!consonant(cps[first]))
            continue;
        while (first >= 2 && cps[first - 1] == 0x094D && consonant(cps[first - 2]))
            first -= 2; // joined consonants
        std::rotate(cps.begin() + first, cps.begin() + i, cps.begin() + i + 1);
    }
    std::string out;
    for (uint32_t c : cps)
        encode(out, c);
    return out;
}

std::string drawingOrder(const std::string& text)
{
    std::string line = shortIFirst(text);
    if (!hasRtl(line))
        return line;
    auto drawn = [](const std::string& text) {
        std::string out;
        for (const Piece& piece : pieces(text))
            out += piece.shaped ? joined(piece.text) : piece.text;
        return out;
    };
    std::vector<uint32_t> cps = decode(line);
    auto part                 = [&cps](size_t from, size_t to) {
        std::string s;
        for (size_t i = from; i < to; i++)
            encode(s, cps[i]);
        return s;
    };
    std::string out;
    for (size_t start = 0; start <= cps.size();)
    {
        size_t end = std::find(cps.begin() + start, cps.end(), (uint32_t)'\n') - cps.begin();
        // The first letter says which way the line goes. (Digits don't.)
        size_t first = start;
        while (first < end && (dirOf(cps[first]) == Dir::Neutral || isDigit(cps[first])))
            first++;
        if (first < end && isRtl(cps[first]))
            out += drawn(part(start, end));
        else
            for (size_t i = start; i < end;)
            {
                if (!isRtl(cps[i]))
                {
                    encode(out, cps[i++]);
                    continue;
                }
                // From one right-to-left letter to the last before others:
                // what is between them, digits too, goes along.
                size_t last = i;
                for (size_t k = i; k < end && (isRtl(cps[k]) || attached(cps[k]) || isDigit(cps[k]) || dirOf(cps[k]) == Dir::Neutral); k++)
                    if (isRtl(cps[k]) || attached(cps[k]))
                        last = k;
                out += drawn(part(i, last + 1));
                i = last + 1;
            }
        if (end < cps.size())
            out += '\n';
        start = end + 1;
    }
    return out;
}

} // namespace rtl
