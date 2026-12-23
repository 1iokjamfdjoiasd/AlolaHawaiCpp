// launcher_placa.h - (21/12) "Qual placa de vídeo?" the first time a game is opened, ONLY on PCs with two or more cards
// (notebooks with integrated + dedicated). The answer goes to the game's config.ini (placa_video = the card's Vulkan
// UUID, placa_video_nome = its name, placa_video_perguntada = 1); the game reads it when it opens (main.cpp
// EscolhePlacaVideo) and the player can change it in Gráficos > Placa de vídeo.
// (test) LAUNCHER_SIM: no window, the recommended card is chosen and the list goes to LAUNCHER_TESTE_SAIDA.
#pragma once
#include "../frontend/placas_video.h"
#include <commctrl.h>

namespace Placa
{

// the value of a key of the game's config.ini; false = the key is not there
inline bool LeChave(const char* chave, std::string* valor = nullptr)
{
    std::ifstream f((AppData() + L"config.ini").c_str(), std::ios::binary);
    const std::string k = std::string(chave) + "=";
    for (std::string l; std::getline(f, l);)
    {
        if (!l.empty() && l.back() == 13) l.pop_back();
        if (l.rfind(k, 0) == 0) { if (valor) *valor = l.substr(k.size()); return true; }
    }
    return false;
}

// changes / adds these keys, keeping every other line (as GravaIdioma: a temporary file, then replaced at once)
inline bool GravaChaves(const std::vector<std::pair<std::string, std::string>>& kv)
{
    const std::wstring p = AppData() + L"config.ini";
    std::vector<std::string> linhas;
    std::vector<bool> achou(kv.size(), false);
    {
        std::ifstream f(p.c_str(), std::ios::binary);
        if (!f && Existe(p)) return false;   // there but unreadable (the game writing it?): nothing is cut
        for (std::string l; std::getline(f, l);)
        {
            if (!l.empty() && l.back() == 13) l.pop_back();
            for (size_t i = 0; i < kv.size(); i++)
                if (l.rfind(kv[i].first + "=", 0) == 0) { l = kv[i].first + "=" + kv[i].second; achou[i] = true; }
            linhas.push_back(l);
        }
        if (f.bad()) return false;
    }
    for (size_t i = 0; i < kv.size(); i++)
        if (!achou[i]) linhas.push_back(kv[i].first + "=" + kv[i].second);
    SHCreateDirectoryExW(nullptr, SemBarra(AppData()).c_str(), nullptr);
    const std::wstring tmp = p + L".launcher.tmp";
    {
        std::ofstream f(tmp.c_str(), std::ios::binary);
        for (const auto& l : linhas) f << l << (char)10;
        if (!f.good()) { f.close(); DeleteFileW(tmp.c_str()); return false; }
    }
    if (!MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(tmp.c_str()); return false; }
    return true;
}

inline std::wstring GBw(unsigned long long b)
{
    wchar_t s[32];
    swprintf(s, 32, L"%.1f GB", b / 1073741824.0);
    if (Idiomas::Virgula(gLang)) for (wchar_t* q = s; *q; q++) if (*q == L'.') *q = L',';
    return s;
}

// before the game opens: asks once, when there are two or more cards. false = the player cancelled (the game stays closed)
inline bool PerguntaSePreciso(HWND w)
{
    if (LeChave("placa_video_perguntada")) return true;   // asked before (here or chosen in the game)
    auto l = PlacasVideo::Lista();
    if (getenv("LAUNCHER_TESTE_PLACA") && PlacasVideo::Reais(l) < 2)   // (test aid: a second, fake card - only to ask)
    {
        PlacasVideo::Placa f;
        f.indice = (int)l.size();
        f.nome = "Intel(R) UHD Graphics (teste)";
        f.vendor = 0x8086;
        f.tipo = 1;
        f.temUuid = true;
        memset(f.uuid, 0xAB, 16);
        l.push_back(f);
    }
    if (PlacasVideo::Reais(l) < 2) return true;           // one card: nothing to ask
    const int rec = PlacasVideo::Recomendada(l);
    std::vector<std::wstring> textos;
    std::vector<const PlacasVideo::Placa*> placas;
    for (const auto& p : l)
    {
        if (p.tipo == 4) continue;
        std::wstring nota = p.Dedicada() ? std::wstring(T(L"Dedicada", L"Dedicated")) + (p.Vram() ? L" · " + GBw(p.Vram()) : L"")
                          : p.Integrada() ? std::wstring(T(L"Integrada (usa a memória do PC, mais lenta)", L"Integrated (shares the PC's memory, slower)"))
                                          : std::wstring(T(L"Outra", L"Other"));
        if (p.indice == rec) nota += T(L" · recomendada", L" · recommended");
        textos.push_back(Wide(p.nome) + L"\n" + nota);
        placas.push_back(&p);
    }
    std::vector<TASKDIALOG_BUTTON> bts;
    for (size_t i = 0; i < textos.size(); i++) bts.push_back({ (int)(100 + placas[i]->indice), textos[i].c_str() });

    int bt = 0;
    if (getenv("LAUNCHER_SIM"))
    {
        std::wstring s = L"[placa de vídeo] ";
        for (const auto& t : textos) s += L"{" + t + L"} ";
        TesteSaida(s);
        bt = 100 + rec;
    }
    else
    {
        using TDI = HRESULT(WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);
        HMODULE cc = LoadLibraryW(L"comctl32.dll");   // (the manifest makes it the version 6, which has TaskDialogIndirect)
        TDI tdi = cc ? (TDI)(void*)GetProcAddress(cc, "TaskDialogIndirect") : nullptr;
        if (!tdi) return true;   // (an old comctl32: the game chooses by itself - the dedicated card)
        TASKDIALOGCONFIG c {};
        c.cbSize = sizeof(c);
        c.hwndParent = w;
        c.dwFlags = TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
        c.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        c.pszWindowTitle = L"Pokémon Alola PC";
        c.pszMainIcon = TD_INFORMATION_ICON;
        c.pszMainInstruction = T(L"Qual placa de vídeo o jogo deve usar?", L"Which graphics card should the game use?");
        c.pszContent = T(L"Este PC tem mais de uma. A dedicada é a mais forte; a integrada gasta menos bateria, mas deixa o jogo mais lento.",
                         L"This PC has more than one. The dedicated one is the strongest; integrated graphics save battery but make the game slower.");
        c.pszFooter = T(L"Dá para trocar depois no jogo: Gráficos > Placa de vídeo.", L"You can change it later in the game: Graphics > Graphics card.");
        c.cButtons = (UINT)bts.size();
        c.pButtons = bts.data();
        c.nDefaultButton = 100 + rec;
        if (FAILED(tdi(&c, &bt, nullptr, nullptr))) return true;
    }
    if (bt < 100) return false;   // Cancel / Esc: the game is not opened
    for (const auto* p : placas)
        if (100 + p->indice == bt)
        {
            GravaChaves({ { "placa_video", p->Uuid() }, { "placa_video_nome", p->nome }, { "placa_video_perguntada", "1" } });
            break;
        }
    return true;
}

// the card the game will use (for the Shaders page: its pipeline cache is per card)
inline int Escolhida(const std::vector<PlacasVideo::Placa>& l)
{
    std::string u, n;
    LeChave("placa_video", &u);
    LeChave("placa_video_nome", &n);
    return PlacasVideo::Escolhe(l, u, n);
}

}   // namespace Placa
