// CSS's text-transform for a word, in any alphabet (Unicode's tables, from
// QuickJS): the C library's toupper only knows ASCII, so "é" and "д" stayed
// small in headings set in capitals.
#pragma once

#include <cstdint>
#include <string>

extern "C"
{
#include <libunicode.h>
}

enum class TextCase
{
    Upper,
    Lower,
    Capitalize, // the first letter only
};

inline std::string withCase(const std::string& text, TextCase to)
{
    std::string out;
    auto put = [&](uint32_t c) {
        if (c < 0x80)
            out += (char)c;
        else if (c < 0x800)
            out += { (char)(0xC0 | c >> 6), (char)(0x80 | (c & 0x3F)) };
        else if (c < 0x10000)
            out += { (char)(0xE0 | c >> 12), (char)(0x80 | (c >> 6 & 0x3F)), (char)(0x80 | (c & 0x3F)) };
        else
            out += { (char)(0xF0 | c >> 18), (char)(0x80 | (c >> 12 & 0x3F)), (char)(0x80 | (c >> 6 & 0x3F)),
                     (char)(0x80 | (c & 0x3F)) };
    };
    for (size_t i = 0; i < text.size();)
    {
        unsigned char lead = text[i];
        size_t len         = lead < 0x80 ? 1 : lead < 0xC2 ? 0 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : lead < 0xF5 ? 4 : 0;
        bool valid         = len > 0 && i + len <= text.size();
        uint32_t c         = len < 2 ? lead : lead & (0xFF >> (len + 1));
        for (size_t k = 1; valid && k < len; k++)
        {
            valid = ((unsigned char)text[i + k] & 0xC0) == 0x80;
            c     = c << 6 | (text[i + k] & 0x3F);
        }
        if (!valid)
        {
            out += text[i++]; // (not UTF-8: as it is)
            continue;
        }
        uint32_t converted[LRE_CC_RES_LEN_MAX];
        int n = lre_case_conv(converted, c, to == TextCase::Lower ? 1 : 0);
        for (int k = 0; k < n; k++)
            put(converted[k]);
        i += len;
        // (past an opening quote or bracket: its letter is the next one)
        if (to == TextCase::Capitalize && (c >= 0x80 ? c != 0xAB && (c < 0x2010 || c > 0x2027) && c != 0xA1 && c != 0xBF
                                                     : (c >= '0' && c <= '9') || (c | 32) - 'a' < 26))
            return out.append(text, i, std::string::npos);
    }
    return out;
}
