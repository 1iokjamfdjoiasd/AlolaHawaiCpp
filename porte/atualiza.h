#pragma once
// (03/12) is there a newer release on GitHub? Shared by the launcher (update button) and the game (update notice).
// The release list comes from https://api.github.com/repos/1iokjamfdjoiasd/AlolaHawaiCpp/releases; a release counts
// when it is not a draft, its version is above ours and it has an update zip ("...-update.zip") among this project's
// own release files.
#include <cctype>
#include <string>
#include <vector>

namespace Atualiza
{

inline const wchar_t* kApi = L"https://api.github.com/repos/1iokjamfdjoiasd/AlolaHawaiCpp/releases?per_page=10";
inline const char* kDownload = "https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp/releases/download/";

// "v0.2-alpha" / "0.1.3.1" -> {0, 2} / {0, 1, 3, 1}
inline std::vector<int> Versao(std::string s)
{
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
    std::vector<int> v;
    size_t i = 0;
    while (i < s.size() && isdigit((unsigned char)s[i]))
    {
        int n = 0;
        while (i < s.size() && isdigit((unsigned char)s[i])) n = n * 10 + (s[i++] - '0');
        v.push_back(n);
        if (i < s.size() && s[i] == '.') i++;
        else break;
    }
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

// the newest release above 'atual' in the API's JSON: its tag and update zip link (false: none). qualquerLink: also
// links outside this project (tests with a local server)
inline bool AchaNova(const std::string& js, const std::string& atual, bool qualquerLink, std::string& tag, std::string& url)
{
    std::vector<int> melhor = Versao(atual);
    tag.clear();
    url.clear();
    size_t p = 0;
    while ((p = js.find("\"tag_name\":\"", p)) != std::string::npos)
    {
        const size_t q1 = p + 11, q2 = js.find('"', q1 + 1);
        if (q2 == std::string::npos) break;
        const std::string t = js.substr(q1 + 1, q2 - q1 - 1);
        const size_t fim = js.find("\"tag_name\":\"", q2);
        const std::string bloco = js.substr(q2, fim == std::string::npos ? std::string::npos : fim - q2);
        p = q2;
        if (bloco.find("\"draft\":true") != std::string::npos) continue;
        // its download links (an asset's "name" comes before its link: look at the links only)
        std::string u;
        for (size_t b = bloco.find("\"browser_download_url\":\""); b != std::string::npos; b = bloco.find("\"browser_download_url\":\"", b + 24))
        {
            const size_t e = bloco.find('"', b + 24);
            if (e == std::string::npos) break;
            const std::string link = bloco.substr(b + 24, e - (b + 24));
            if (link.size() > 11 && link.compare(link.size() - 11, 11, "-update.zip") == 0) { u = link; break; }
        }
        if (u.empty()) continue;
        if (u.rfind(kDownload, 0) != 0 && !qualquerLink) continue;
        const auto v = Versao(t);
        if (!v.empty() && Maior(v, melhor)) { melhor = v; tag = t; url = u; }
    }
    return !url.empty();
}

}   // namespace Atualiza
