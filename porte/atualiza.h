#pragma once
// (03/12) is there a newer release on GitHub? Shared by the launcher (update button) and the game (update notice).
// The release list comes from https://api.github.com/repos/1iokjamfdjoiasd/AlolaHawaiCpp/releases; a release counts
// when it is not a draft, its version is above ours and it has an update zip ("...-update.zip") among this project's
// own release files.
// (04/12, v0.3, Astra 6ª #27/#28) the JSON is read field by field inside each release (spaces and field order no
// longer matter), and the versions have a stage: x.y.z-alpha < x.y.z-beta < x.y.z-rc < x.y.z (final). An install only
// follows its own channel (PORTE_CANAL in versao.h) and the final releases: an alpha is never offered a beta.
#include <cctype>
#include <string>
#include <vector>

#ifndef PORTE_CANAL
#define PORTE_CANAL "alpha"
#endif

namespace Atualiza
{

inline const wchar_t* kApi = L"https://api.github.com/repos/1iokjamfdjoiasd/AlolaHawaiCpp/releases?per_page=20";
inline const char* kDownload = "https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp/releases/download/";
// (10/12, v0.5.0.1) the account will be renamed to IloveRTX5090 later: the old name is asked first and the new one only
// when the old one does not answer (after the rename, the old name is kept by an empty account: 404 -> the new one).
// The links of either name are accepted - always from GitHub's own answer for this project
inline const wchar_t* kApiNova = L"https://api.github.com/repos/IloveRTX5090/AlolaHawaiCpp/releases?per_page=20";
inline const char* kDownloadNova = "https://github.com/IloveRTX5090/AlolaHawaiCpp/releases/download/";
inline bool LinkNosso(const std::string& u) { return u.rfind(kDownload, 0) == 0 || u.rfind(kDownloadNova, 0) == 0; }

// the stage of a version: 0 alpha, 1 beta, 2 rc, 3 final (no suffix), -1 unknown suffix
inline int Estagio(const std::string& sufixo)
{
    std::string s;
    for (char c : sufixo) if (isalpha((unsigned char)c)) s += (char)tolower((unsigned char)c); else break;
    if (s.empty()) return 3;
    if (s == "alpha") return 0;
    if (s == "beta") return 1;
    if (s == "rc") return 2;
    return -1;
}

// "v0.2-alpha" / "0.1.3.1" -> {0, 2} / {0, 1, 3, 1}; *estagio (when given) = the stage of the suffix
inline std::vector<int> Versao(std::string s, int* estagio = nullptr)
{
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
    std::vector<int> v;
    size_t i = 0;
    while (i < s.size() && isdigit((unsigned char)s[i]))
    {
        int n = 0;
        while (i < s.size() && isdigit((unsigned char)s[i])) n = n * 10 + (s[i++] - '0');
        v.push_back(n);
        if (i < s.size() && s[i] == '.' && i + 1 < s.size() && isdigit((unsigned char)s[i + 1])) i++;
        else break;
    }
    if (estagio) *estagio = Estagio(i < s.size() && (s[i] == '-' || s[i] == '.' || s[i] == '_') ? s.substr(i + 1) : s.substr(i));
    return v;
}

inline bool Maior(const std::vector<int>& a, const std::vector<int>& b)
{
    for (size_t i = 0; i < (a.size() > b.size() ? a.size() : b.size()); i++)
    {
        const int x = i < a.size() ? a[i] : 0, y = i < b.size() ? b[i] : 0;
        if (x != y) return x > y;
    }
    return false;
}
// numbers first, then the stage (0.3-alpha < 0.3-beta < 0.3)
inline bool MaiorCom(const std::vector<int>& a, int ea, const std::vector<int>& b, int eb)
{
    if (Maior(a, b)) return true;
    if (Maior(b, a)) return false;
    return ea > eb;
}

// ---- a tiny JSON reader: enough for the GitHub releases list
inline size_t PulaEspaco(const std::string& js, size_t p) { while (p < js.size() && isspace((unsigned char)js[p])) p++; return p; }
// the end (one past) of the value starting at p: string, object, array or a bare word / number
inline size_t FimValor(const std::string& js, size_t p)
{
    p = PulaEspaco(js, p);
    if (p >= js.size()) return js.size();
    if (js[p] == '"')
    {
        for (size_t i = p + 1; i < js.size(); i++)
        {
            if (js[i] == '\\') { i++; continue; }
            if (js[i] == '"') return i + 1;
        }
        return js.size();
    }
    if (js[p] == '{' || js[p] == '[')
    {
        int prof = 0;
        for (size_t i = p; i < js.size(); i++)
        {
            const char c = js[i];
            if (c == '"') { i = FimValor(js, i) - 1; continue; }
            if (c == '{' || c == '[') prof++;
            else if (c == '}' || c == ']') { if (--prof == 0) return i + 1; }
        }
        return js.size();
    }
    while (p < js.size() && js[p] != ',' && js[p] != '}' && js[p] != ']' && !isspace((unsigned char)js[p])) p++;
    return p;
}
// a JSON string literal -> its text (the escapes GitHub uses in tags and links)
inline std::string Texto(const std::string& lit)
{
    std::string o;
    if (lit.size() < 2 || lit[0] != '"') return lit;
    for (size_t i = 1; i + 1 < lit.size(); i++)
    {
        if (lit[i] == '\\' && i + 2 < lit.size())
        {
            const char e = lit[++i];
            o += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'u' ? '?' : e;
            if (e == 'u') i += 4;
        }
        else o += lit[i];
    }
    return o;
}
// the members of the object (or the items of the array) in [p, end): calls f(key, value text); key empty for arrays
template <typename F>
inline void Membros(const std::string& js, size_t p, F f)
{
    p = PulaEspaco(js, p);
    if (p >= js.size() || (js[p] != '{' && js[p] != '[')) return;
    const bool obj = js[p] == '{';
    const size_t end = FimValor(js, p) - 1;
    p++;
    while (true)
    {
        p = PulaEspaco(js, p);
        if (p >= end) return;
        std::string chave;
        if (obj)
        {
            const size_t fk = FimValor(js, p);
            chave = Texto(js.substr(p, fk - p));
            p = PulaEspaco(js, fk);
            if (p >= end || js[p] != ':') return;
            p = PulaEspaco(js, p + 1);
        }
        const size_t fv = FimValor(js, p);
        f(chave, p, fv);
        p = PulaEspaco(js, fv);
        if (p < end && js[p] == ',') p++;
        else return;
    }
}

// the newest release above 'atual' in the API's JSON: its tag and update zip link (false: none). qualquerLink: also
// links outside this project (tests with a local server). 'atual' without a suffix is on the PORTE_CANAL channel
inline bool AchaNova(const std::string& js, const std::string& atual, bool qualquerLink, std::string& tag, std::string& url)
{
    int eAtual = 3;
    std::vector<int> melhor = Versao(atual, &eAtual);
    if (atual.find('-') == std::string::npos) eAtual = Estagio(PORTE_CANAL);
    const int canal = eAtual;
    int eMelhor = eAtual;
    tag.clear();
    url.clear();
    Membros(js, 0, [&](const std::string&, size_t a, size_t b) {   // each release
        std::string t, u;
        bool rascunho = false;
        Membros(js, a, [&](const std::string& k, size_t va, size_t vb) {
            const std::string v = js.substr(va, vb - va);
            if (k == "tag_name") t = Texto(v);
            else if (k == "draft") rascunho = v == "true";
            else if (k == "assets")
                Membros(js, va, [&](const std::string&, size_t aa, size_t ab) {   // each file of the release
                    (void)ab;
                    Membros(js, aa, [&](const std::string& k2, size_t xa, size_t xb) {
                        if (k2 != "browser_download_url" || !u.empty()) return;
                        const std::string link = Texto(js.substr(xa, xb - xa));
                        if (link.size() > 11 && link.compare(link.size() - 11, 11, "-update.zip") == 0) u = link;
                    });
                });
        });
        (void)b;
        if (rascunho || t.empty() || u.empty()) return;
        if (!LinkNosso(u) && !qualquerLink) return;
        int e = 3;
        const auto v = Versao(t, &e);
        if (v.empty() || e < 0 || (e != canal && e != 3)) return;   // another channel (or an unknown suffix)
        if (MaiorCom(v, e, melhor, eMelhor)) { melhor = v; eMelhor = e; tag = t; url = u; }
    });
    return !url.empty();
}

}   // namespace Atualiza
