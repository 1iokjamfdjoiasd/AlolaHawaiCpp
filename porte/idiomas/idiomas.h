// (21/12) the languages of the menu, the launcher and the installer. Portuguese and English are in the code: T(pt, en);
// the others are looked up by the English text (idiomas_textos.h, made by gerar.py from es.txt, fr.txt...). A text with
// no translation shows in English. config.ini "idioma": the numbers below never change (saved in the players' files)
#pragma once
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <windows.h>
#ifndef PORTE_GAME_LETTER
#define PORTE_GAME_LETTER ""
#define PORTE_IDIOMAS_SEM_LETRA
#endif
namespace Idiomas
{
enum { PT = 0, EN = 1, ES = 2, FR = 3, DE = 4, IT = 5, JA = 6, KO = 7, ZH = 8, NL = 9, ID = 10, PL = 11, VI = 12, TR = 13, RU = 14, N = 15 };
inline const wchar_t* const kNome[N] = { L"Português", L"English", L"Español", L"Français", L"Deutsch", L"Italiano", L"日本語", L"한국어", L"简体中文",
                                         L"Nederlands", L"Bahasa Indonesia", L"Polski", L"Tiếng Việt", L"Türkçe", L"Русский" };
inline const char* const kNomeU8[N] = { "Português", "English", "Español", "Français", "Deutsch", "Italiano", "日本語", "한국어", "简体中文",
                                        "Nederlands", "Bahasa Indonesia", "Polski", "Tiếng Việt", "Türkçe", "Русский" };
inline const char* const kSigla[N] = { "pt", "en", "es", "fr", "de", "it", "ja", "ko", "zh", "nl", "id", "pl", "vi", "tr", "ru" };
struct Texto { const char* en; std::string_view t[N - ES]; };
#define TX(x) std::string_view(x, sizeof(x) - 1)
inline const Texto kTextos[] = {
#include "idiomas_textos.h"
};
#undef TX
inline int Valido(int l) { return l >= 0 && l < N ? l : (int)EN; }
inline bool Asiatico(int l) { return l >= JA && l <= ZH; }
inline bool Virgula(int l) { return l == PT || (l >= ES && l <= IT) || l >= NL; }   // 3,5 GB
inline const wchar_t* Local(int l)
{
    static const wchar_t* const n[N] = { L"pt-BR", L"en-US", L"es-ES", L"fr-FR", L"de-DE", L"it-IT", L"ja-JP", L"ko-KR", L"zh-CN", L"nl-NL", L"id-ID", L"pl-PL", L"vi-VN", L"tr-TR", L"ru-RU" };
    return n[Valido(l)];
}
inline int DaSigla(const std::string& s)
{
    for (int i = 0; i < N; i++) if (s == kSigla[i]) return i;
    return EN;
}
// the first time only (nothing chosen yet): the Windows language when it is one of the new ones. A Portuguese Windows starts
// in English too, as decided on 23/11 (the player picks Português)
inline int DoSistema()
{
    LANGID id = GetUserDefaultUILanguage();
    if (const char* e = getenv("PORTE_IDIOMA_WINDOWS")) id = (LANGID)strtoul(e, nullptr, 16);   // (test aid: 0411 = Japanese)
    switch (PRIMARYLANGID(id))
    {
    case LANG_SPANISH: return ES;
    case LANG_FRENCH: return FR;
    case LANG_GERMAN: return DE;
    case LANG_ITALIAN: return IT;
    case LANG_JAPANESE: return JA;
    case LANG_KOREAN: return KO;
    case LANG_CHINESE: return ZH;   // (Traditional too: closer than English)
    case LANG_DUTCH: return NL;
    case LANG_INDONESIAN: return ID;
    case LANG_POLISH: return PL;
    case LANG_VIETNAMESE: return VI;
    case LANG_TURKISH: return TR;
    case LANG_RUSSIAN: return RU;
    default: return EN;
    }
}
// the translation of an English text; null = none (English is shown)
inline const std::string_view* Acha(std::string_view en, int l)
{
    if (l < ES || l >= N) return nullptr;
    static const auto mapa = [] {
        std::unordered_map<std::string_view, const Texto*> m;
        m.reserve(std::size(kTextos) * 2);
        for (const Texto& x : kTextos) m.emplace(x.en, &x);
        return m;
    }();
    const auto it = mapa.find(en);
    return it != mapa.end() && !it->second->t[l - ES].empty() ? &it->second->t[l - ES] : nullptr;
}
inline std::wstring Largo(std::string_view s)
{
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    return w;
}
// the same for the launcher / installer (wide text; the pointers live for the whole run)
inline const wchar_t* AchaW(const wchar_t* en, int l)
{
    if (l < ES || l >= N) return en;
    static std::unordered_map<std::wstring, std::wstring> mapa[N];
    static std::once_flag feito[N];
    std::call_once(feito[l], [&] {
        for (const Texto& x : kTextos) if (!x.t[l - ES].empty()) mapa[l].emplace(Largo(x.en), Largo(x.t[l - ES]));
    });
    const auto it = mapa[l].find(en);
    return it != mapa[l].end() ? it->second.c_str() : en;
}
// capitals as the language writes them (Turkish: i -> İ, ı -> I)
inline std::string Maiusculas(const std::string& s, int l)
{
    const std::wstring w = Largo(s);
    const int n = LCMapStringEx(Local(l), LCMAP_UPPERCASE | LCMAP_LINGUISTIC_CASING, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr, 0);
    if (n <= 0) return s;
    std::wstring m(n, L'\0');
    LCMapStringEx(Local(l), LCMAP_UPPERCASE | LCMAP_LINGUISTIC_CASING, w.data(), (int)w.size(), m.data(), n, nullptr, nullptr, 0);
    std::string r(WideCharToMultiByte(CP_UTF8, 0, m.data(), n, nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, m.data(), n, r.data(), (int)r.size(), nullptr, nullptr);
    return r;
}
}   // namespace Idiomas
#ifdef PORTE_IDIOMAS_SEM_LETRA
#undef PORTE_GAME_LETTER
#endif
