// (0.9) a JSON string literal -> UTF-8 text, with all the escapes GitHub uses in titles and bodies (Atualiza::Texto,
// made for tags and links, turns "\r" into "r" and "é" into "?": the news showed a loose "r" at every line end)
#pragma once
#include <string>
#include <cstdlib>

namespace Extras {

inline std::string TextoJson(const std::string& lit)
{
    std::string o;
    if (lit.size() < 2 || lit[0] != '"') return lit;
    auto put = [&](unsigned cp) {
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
        else
        {
            o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F));
            o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F));
        }
    };
    for (size_t i = 1; i + 1 < lit.size(); i++)
    {
        const char c = lit[i];
        if (c != '\\' || i + 2 >= lit.size()) { o += c; continue; }
        const char e = lit[++i];
        if (e == 'n') o += '\n';
        else if (e == 'r') { }               // (Windows line ends: the \n that follows is enough)
        else if (e == 't') o += ' ';
        else if (e == 'u' && i + 4 < lit.size())
        {
            unsigned cp = (unsigned)strtoul(lit.substr(i + 1, 4).c_str(), nullptr, 16);
            i += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && i + 6 < lit.size() && lit[i + 1] == '\\' && lit[i + 2] == 'u')   // (emoji: a pair)
            {
                const unsigned lo = (unsigned)strtoul(lit.substr(i + 3, 4).c_str(), nullptr, 16);
                if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); i += 6; }
            }
            put(cp);
        }
        else o += e;   // (quote, backslash, slash)
    }
    return o;
}

} // namespace Extras
