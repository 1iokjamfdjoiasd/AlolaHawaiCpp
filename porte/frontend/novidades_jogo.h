// (21/12, 0.9) the project's posts (GitHub Discussions > Announcements) inside the game: a card at the top of the menu's
// Início while there is a post not read yet, and the latest ones in Sobre. GitHub's public API, no account, at most
// once every 3 hours; the answer stays in <data>\novidades_discussoes.json, the same file as the launcher's Novidades page.
// <data>\novidades_lida.txt = the number of the newest post read
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include "atualiza.h"
#include "launcher/json_texto.h"

namespace NovidadesJogo
{
struct Post { long long num = 0; std::string titulo, iso, corpo, url; };
inline std::mutex gM;
inline std::vector<Post> gPosts;   // newest first
inline long long gLida = -1;       // -1: none read yet on this PC
inline std::filesystem::path gPasta;

inline std::filesystem::path Cache() { return gPasta / L"novidades_discussoes.json"; }
inline std::filesystem::path Lida() { return gPasta / L"novidades_lida.txt"; }

// what the menu's font does not have (emoji and their joiners) goes; bad UTF-8 too
inline std::string SemEmoji(const std::string& s)
{
    std::string o;
    for (size_t i = 0; i < s.size();)
    {
        const unsigned char c = (unsigned char)s[i];
        const size_t n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 0;
        if (n == 0 || i + n > s.size()) { i++; continue; }
        unsigned cp = n == 1 ? c : c & (0xFF >> (n + 1));
        for (size_t k = 1; k < n; k++) cp = cp << 6 | ((unsigned char)s[i + k] & 0x3F);
        const bool fora = cp >= 0x1F000 || (cp >= 0x2600 && cp <= 0x27BF) || (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0x200D;
        if (!fora && !(c == ' ' && !o.empty() && o.back() == ' ')) o.append(s, i, n);   // (no double space where one was)
        i += n;
    }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o;
}
// markdown -> plain text: titles, bold, code and links lose their marks, pictures go, at most one empty line in a row
inline std::string Limpa(const std::string& md, size_t max)
{
    std::string o;
    std::istringstream in(md);
    bool vazia = true;
    for (std::string l; std::getline(in, l);)
    {
        size_t i = 0;
        while (i < l.size() && (l[i] == '#' || l[i] == ' ' || l[i] == '>')) i++;
        std::string s = l.substr(i), t;
        if (s.rfind("- ", 0) == 0 || s.rfind("* ", 0) == 0) s = "\xE2\x80\xA2 " + s.substr(2);
        if (s.find("<img") != std::string::npos || s.find("<!--") != std::string::npos) continue;
        for (size_t k = 0; k < s.size(); k++)
        {
            if (s.compare(k, 2, "**") == 0 || s.compare(k, 2, "__") == 0) { k++; continue; }
            if (s[k] == '`') continue;
            const bool figura = s.compare(k, 2, "![") == 0;
            if (s[k] == '[' || figura)
            {
                const size_t a = k + (figura ? 2 : 1), fe = s.find("](", a), fp = fe == std::string::npos ? fe : s.find(')', fe);
                if (fp != std::string::npos) { if (!figura) t += s.substr(a, fe - a); k = fp; continue; }
            }
            t += s[k];
        }
        while (!t.empty() && (t.back() == ' ' || t.back() == '\r')) t.pop_back();
        if (t.empty() && vazia) continue;
        vazia = t.empty();
        o += t + "\n";
    }
    o = SemEmoji(o);
    if (o.size() > max)
    {
        size_t c = max;
        while (c > 0 && ((unsigned char)o[c] & 0xC0) == 0x80) c--;   // (never half a letter)
        o = o.substr(0, c) + "...";
    }
    while (!o.empty() && (o.back() == '\n' || o.back() == ' ')) o.pop_back();
    return o;
}
inline std::vector<Post> Le(const std::string& js)
{
    std::vector<Post> v;
    Atualiza::Membros(js, 0, [&](const std::string&, size_t a, size_t) {
        Post p;
        std::string cat;
        Atualiza::Membros(js, a, [&](const std::string& k, size_t va, size_t vb) {
            const std::string t = js.substr(va, vb - va);
            if (k == "number") p.num = atoll(t.c_str());
            else if (k == "title") p.titulo = SemEmoji(Extras::TextoJson(t));
            else if (k == "html_url") p.url = Extras::TextoJson(t);
            else if (k == "created_at") p.iso = Extras::TextoJson(t);
            else if (k == "body") p.corpo = Limpa(Extras::TextoJson(t), 380)   /* (what fits the description) */;
            else if (k == "category") Atualiza::Membros(js, va, [&](const std::string& k2, size_t xa, size_t xb) { if (k2 == "name") cat = Atualiza::Texto(js.substr(xa, xb - xa)); });
        });
        if (cat == "Announcements" && p.num > 0 && !p.titulo.empty() && p.iso.size() >= 10 && p.url.rfind("https://github.com/", 0) == 0)
            v.push_back(std::move(p));
    });
    std::sort(v.begin(), v.end(), [](const Post& x, const Post& y) { return x.num > y.num; });
    if (v.size() > 3) v.resize(3);
    return v;
}
inline std::string LeArquivo(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), {});
}
inline double Dias(const std::string& iso)   // how many days old
{
    struct tm t {};
    if (sscanf(iso.c_str(), "%d-%d-%d", &t.tm_year, &t.tm_mon, &t.tm_mday) != 3) return 1e9;
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    return difftime(time(nullptr), _mkgmtime(&t)) / 86400.0;
}
inline std::vector<Post> Posts() { std::lock_guard<std::mutex> l(gM); return gPosts; }
// the newest post when it was not read yet. Someone who never read one is not told about old ones (a week)
inline bool Nova(Post& p)
{
    std::lock_guard<std::mutex> l(gM);
    if (gPosts.empty() || gPosts[0].num <= gLida || Dias(gPosts[0].iso) > (gLida < 0 ? 7 : 60)) return false;
    p = gPosts[0];
    return true;
}
inline void MarcaLida()
{
    std::lock_guard<std::mutex> l(gM);
    if (gPosts.empty() || gPosts[0].num <= gLida) return;
    gLida = gPosts[0].num;
    std::ofstream f(Lida());
    f << gLida << "\n";
}
// baixa: the game's own GET (never called when null: hidden test runs only read the file)
inline void Inicia(const std::filesystem::path& pasta, bool (*baixa)(const std::wstring&, std::string&))
{
    gPasta = pasta;
    if (const std::string s = LeArquivo(Lida()); !s.empty()) gLida = atoll(s.c_str());
    gPosts = Le(LeArquivo(Cache()));
    if (!baixa) return;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(Cache(), ec);
    if (!ec && std::filesystem::file_time_type::clock::now() - t < std::chrono::hours(3)) return;
    std::thread([baixa] {
        std::this_thread::sleep_for(std::chrono::seconds(5));   // (after the game's own loading)
        std::string js;
        // (the old account name first, the new one when it does not answer: atualiza.h)
        for (const wchar_t* conta : { L"1iokjamfdjoiasd", L"IloveRTX5090" })
        {
            js.clear();
            if (baixa(std::wstring(L"https://api.github.com/repos/") + conta + L"/AlolaHawaiCpp/discussions?per_page=20", js) && !js.empty() && js[0] == '[') break;
            js.clear();
        }
        if (js.empty()) return;
        auto v = Le(js);
        std::filesystem::path tmp = Cache();
        tmp += L".tmp";
        std::error_code e;
        { std::ofstream f(tmp, std::ios::binary); f << js; }
        std::filesystem::rename(tmp, Cache(), e);
        std::lock_guard<std::mutex> l(gM);
        gPosts = std::move(v);
        fprintf(stderr, "novidades: %zu postagens do GitHub\n", gPosts.size());
    }).detach();
}
} // namespace NovidadesJogo
