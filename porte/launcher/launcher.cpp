// Launcher do Pokémon Alola PC: escolhe um dos quatro jogos de Alola e abre o porte.
// Fica ao lado do PokemonUltraMoon-Recomp.exe (em bin\ ou na pasta instalada). Os jogos instalados
// estão em jogo\<cxi> (nomes de ../jogos.h); um jogo não instalado pode ser aberto pela ROM, e o
// launcher lembra a ROM de cada jogo (launcher.txt ao lado dele).
// Win32 + Direct2D (v0.6, visual do Windows 11, fluent.h): nada além do Windows (sem Python, sem SDL).
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <shellapi.h>
#include <winhttp.h>
#include <shlobj.h>
#include <wincodec.h>   // (0.9) the screenshots page: Windows decodes the pictures (WIC)
#include "../frontend/placas_video.h"   // (21/12) the graphics cards (launcher_placa.h): here, outside the namespace below
#include <commctrl.h>   // (21/12) TaskDialogIndirect (the question "which graphics card?")
#include <thread>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <cwctype>
#include <vector>
#include <string>

#include "../jogos.h"
#include "../versao.h"     // (03/12) the port's version
#include "../atualiza.h"   // (03/12) a newer release on GitHub?
#include "../idiomas/idiomas.h"
#include "fluent.h"        // (10/12, v0.6) the Windows 11 look
#define PORTE_CANAL_W L"" PORTE_CANAL

namespace
{

const wchar_t* kExe = L"PokemonUltraMoon-Recomp.exe";

struct Card
{
    const Jogos::Jogo* jogo = nullptr;
    const wchar_t* nome = L"";
    const wchar_t* regiao = L"";
    COLORREF cor = 0;
    bool instalado = false;
    bool incompleto = false;   // the game copied but its native code (DLL) missing: the install stopped in the middle
    bool v12 = false;          // (v0.7) its 1.2 update is installed (in the game's data folder)
    bool v12Nativo = false;    // (v0.7) and the update's native code (<dll>_v12.dll) is there
    bool recompilar = false;   // (v0.7, Astra L06) installed, but its native code is from another translator: Play rebuilds first
    double gb = 0;
    std::wstring rom;   // the ROM remembered for it (when not installed)
    RECT r {};
};

std::wstring gDir;            // the launcher's folder (= the port's exe and jogo\)
std::wstring gInstaladorExe;  // Instalador.exe of the package this was installed from (instalador_origem.txt)
std::wstring gInstalador;     // instalador\instalador.py, when this is the development folder
Card gCards[4];
int gSel = 0;
int& gHover = Fluent::gHover; // what the mouse is over (hit ids: see the drawing part)
std::string gNovidadesVista;   // (0.9) the version whose notes the launcher already opened by itself
int gNav = 0;                // (v0.6) the page: 0 games, 1 saves, 2 updates, 3 check installation, 4 settings, 5 about
// (v0.6) Settings (launcher.txt): theme 0 system / 1 light / 2 dark; look for updates when it opens; close (or only
// minimize) when a game starts
int gTema = 0;
bool gChecarAoAbrir = true, gFecharAoJogar = true;
int gChecagem = 0;            // the update check: 0 not done, 1 running, 2 up to date, 3 no answer, 4 a new version
std::wstring gChecagemHora;
std::wstring gStatus;
float gS = 1;                 // DPI scale
HFONT fTitulo, fNome, fTexto, fPeq, fBotao;

enum { BT_JOGAR, BT_ROM, BT_INSTALAR, BT_PASTA, BT_N };
RECT gBt[BT_N];
// (23/11) English by default; Portuguese only when the game's menu was set to it (idioma=0 in the game's config.ini)
// (21/12) fifteen languages (idiomas/idiomas.h): the others are looked up by the English text
int gLang = Idiomas::EN;
bool EN() { return gLang != Idiomas::PT; }
const wchar_t* Tr(const wchar_t* t) { return Idiomas::AchaW(t, gLang); }   // (a text already chosen by EN() ? english : portuguese)
const wchar_t* T(const wchar_t* pt, const wchar_t* en) { return EN() ? Tr(en) : pt; }
const wchar_t* kBtPt[BT_N] = { L"Jogar", L"Abrir ROM…", L"Instalar jogo…", L"Pasta do jogo" };
const wchar_t* kBtEn[BT_N] = { L"Play", L"Open ROM…", L"Install game…", L"Game folder" };

// (02/12) anonymous count, ONLY with consent: when a game is started (at most once a day) the launcher fills, in the
// background, the project's Google Form with two answers - the version and which game. Nothing else: no ID, no name,
// no hardware, nothing from the ROM or the saves. Asked once in the launcher; changed any time (top right).
const wchar_t* kVersao = L"" PORTE_VERSAO;   // (03/12) versao.h: one number for the launcher and the game
// (v0.6) the count itself is sent by the game now (main.cpp ContagemAnonima); the launcher only asks and keeps the answer
int gTele = -1;                  // -1 not asked yet, 0 no, 1 yes
std::string gTeleDia;            // the day of the last count
bool gPergunta = false;          // the question is on the screen
RECT gTeleSim {}, gTeleNao {}, gTeleLink {};

const COLORREF kFundo = RGB(20, 15, 38), kCartao = RGB(34, 27, 60), kCartaoSel = RGB(46, 37, 82),
               kTexto = RGB(242, 238, 252), kFraco = RGB(170, 160, 205), kBotao = RGB(52, 43, 90);

int S(int v) { return (int)(v * gS + 0.5f); }

std::wstring ConfigPath() { return gDir + L"launcher.txt"; }

std::string Utf8(const std::wstring& w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring Wide(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}
bool Existe(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

void Carregar()
{
    std::ifstream f(ConfigPath().c_str());
    std::map<std::string, std::string> kv;
    for (std::string l; std::getline(f, l);)
    {
        const auto eq = l.find('=');
        if (eq != std::string::npos) kv[l.substr(0, eq)] = l.substr(eq + 1);
    }
    for (Card& c : gCards)
    {
        auto it = kv.find("rom" + Utf8(c.jogo->sufixo[0] ? c.jogo->sufixo : L"_ultramoon"));
        if (it != kv.end()) c.rom = Wide(it->second);
    }
    if (kv.count("sel")) gSel = std::clamp(atoi(kv["sel"].c_str()), 0, 3);
    // (v0.6) the Settings page
    if (kv.count("tema")) gTema = std::clamp(atoi(kv["tema"].c_str()), 0, 2);
    if (kv.count("atualizacoes_ao_abrir")) gChecarAoAbrir = kv["atualizacoes_ao_abrir"] != "0";
    if (kv.count("fechar_ao_jogar")) gFecharAoJogar = kv["fechar_ao_jogar"] != "0";
    if (kv.count("novidades_vista")) gNovidadesVista = kv["novidades_vista"];
}

void Salvar()
{
    const std::wstring tmp = ConfigPath() + L".tmp";   // (22/12) written whole, then replaced: a cut in the middle lost the ROMs' places
    std::ofstream f(tmp.c_str());
    if (!f) return;   // (a read-only folder: just not remembered)
    f << "sel=" << gSel << "\n";
    f << "tema=" << gTema << "\n" << "atualizacoes_ao_abrir=" << (gChecarAoAbrir ? 1 : 0) << "\n"
      << "fechar_ao_jogar=" << (gFecharAoJogar ? 1 : 0) << "\n" << "novidades_vista=" << gNovidadesVista << "\n";
    for (const Card& c : gCards)
        if (!c.rom.empty()) f << "rom" << Utf8(c.jogo->sufixo[0] ? c.jogo->sufixo : L"_ultramoon") << "=" << Utf8(c.rom) << "\n";
    f.close();
    if (f.fail() || !MoveFileExW(tmp.c_str(), ConfigPath().c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp.c_str());
}

// ---------------------------------------------------------------- anonymous data (02/12)
std::wstring TelePath()
{
    wchar_t ad[MAX_PATH * 2] = L"";
    if (!GetEnvironmentVariableW(L"APPDATA", ad, MAX_PATH * 2)) return {};
    const std::wstring dir = std::wstring(ad) + L"\\Pokemon Ultra Moon";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\telemetria.txt";
}

void TeleCarregar()
{
    const std::wstring p = TelePath();
    if (p.empty()) return;
    std::ifstream f(p.c_str());
    for (std::string l; std::getline(f, l);)
    {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.rfind("consentimento=", 0) == 0) gTele = l.substr(14) == "1" ? 1 : 0;
        else if (l.rfind("dia=", 0) == 0) gTeleDia = l.substr(4);
    }
}

// (10/12, v0.6.1, Astra L01/L03) only the choice is written here (the day of the last count is the game's, in
// telemetria_dia.txt), and it is read back: false = the choice was NOT saved (the caller says so and keeps the old one)
bool TeleSalvar()
{
    const std::wstring p = TelePath();
    if (p.empty()) return false;
    {
        std::ofstream f(p.c_str());
        if (!f) return false;
        f << "# dados anonimos: consentimento=1 envia (versao, jogo e se e 1.0 ou 1.2; 1 vez por dia, pelo jogo), 0 nao envia.\n";
        f << "consentimento=" << (gTele == 1 ? 1 : 0) << "\n";
        f.close();
        if (f.fail()) return false;
    }
    std::ifstream g(p.c_str());
    for (std::string l; std::getline(g, l);)
    {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.rfind("consentimento=", 0) == 0) return (l.substr(14) == "1") == (gTele == 1);
    }
    return false;
}

// (04/12, v0.3, Astra 6ª #40) the native code: a real Windows DLL (at least 1 MB), not an empty file. (v0.7, Astra R01)
// the same test as the installer: the PE header says x64 (PE32+) and DLL, not just "MZ" at the start
bool DllBoa(const std::wstring& p)
{
    FILE* f = _wfopen(p.c_str(), L"rb");
    if (!f) return false;
    unsigned char h[4096] = {};
    const size_t n = fread(h, 1, sizeof(h), f);
    _fseeki64(f, 0, SEEK_END);
    const long long sz = _ftelli64(f);
    fclose(f);
    if (n < 0x40 || h[0] != 'M' || h[1] != 'Z' || sz < (1 << 20)) return false;
    const unsigned e = h[0x3C] | (h[0x3D] << 8) | (h[0x3E] << 16) | ((unsigned)h[0x3F] << 24);
    if (e + 0x1A > n || h[e] != 'P' || h[e + 1] != 'E' || h[e + 2] || h[e + 3]) return false;
    const unsigned maquina = h[e + 4] | (h[e + 5] << 8), carac = h[e + 0x16] | (h[e + 0x17] << 8), magia = h[e + 0x18] | (h[e + 0x19] << 8);
    return maquina == 0x8664 && magia == 0x20B && (carac & 0x2000);
}
bool NativoDesatualizado(const Jogos::Jogo* j);
// non-empty files in dir and its subfolders (the controller icons are in icones_controle\ps and \xbox)
int ContaArquivos(const std::wstring& dir)
{
    int n = 0;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(dir, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec) && it->file_size(ec) > 0) n++;
    return n;
}
void Atualizar()
{
    for (Card& c : gCards)
    {
        const std::wstring cxi = gDir + L"jogo\\" + c.jogo->cxi;
        WIN32_FILE_ATTRIBUTE_DATA a;
        c.instalado = GetFileAttributesExW(cxi.c_str(), GetFileExInfoStandard, &a) != 0;
        c.gb = c.instalado ? (((unsigned long long)a.nFileSizeHigh << 32) | a.nFileSizeLow) / 1073741824.0 : 0;
        c.incompleto = c.instalado && !DllBoa(gDir + c.jogo->dll);
        c.recompilar = c.instalado && !c.incompleto && NativoDesatualizado(c.jogo);
        // (v0.7) the update: installed by the game's exe in its data folder (title\0004000e\<id>); its own native code
        wchar_t ad[MAX_PATH * 2] = L"", sub[160];
        GetEnvironmentVariableW(L"APPDATA", ad, MAX_PATH * 2);
        swprintf(sub, 160, L"\\Pokemon Ultra Moon\\sdmc\\Nintendo 3DS\\00000000000000000000000000000000\\00000000000000000000000000000000\\title\\0004000e\\%08x", c.jogo->tidLow);
        c.v12 = c.instalado && Existe(std::wstring(ad) + sub);
        const std::wstring dll = c.jogo->dll;
        c.v12Nativo = c.v12 && DllBoa(gDir + dll.substr(0, dll.size() - 4) + L"_v12.dll");
    }
}

void TesteSaida(const std::wstring& s);
void Status(HWND w, const std::wstring& s)
{
    gStatus = s;
    TesteSaida(L"[status] " + s);   // (03/12 test aid)
    InvalidateRect(w, nullptr, FALSE);
}

// ---------------------------------------------------------------- v0.2 (03/12): update, saves, crash report, check
enum { WM_ATUALIZACAO = WM_APP + 1, WM_BAIXANDO, WM_BAIXOU, WM_APLICOU, WM_SEMNOVA };
// (04/12, v0.3, Astra 6ª #26) the background check hands its result to the window thread in one piece; only the
// window thread writes gNovaVersao / gNovaUrl
struct NovaVersao { std::wstring tag, url; };
std::wstring gNovaVersao, gNovaUrl, gZipTemp;   // a newer release and its update zip (empty: none)
RECT gUpd {};                                     // the "new version" button (footer)
bool gBaixando = false;
int gPainel = 0;                                  // 1 restore a save backup, 2 crash report
bool gQuedaPendente = false;                      // the last session did not end well (shown after the data question)
RECT gLinkRest {}, gLinkVerif {}, gItens[8] {}, gFechar {}, gPSim {}, gPNao {};
std::vector<std::wstring> gBackups;               // the files listed in the restore panel
int gBackupTopo = 0, gVerifTopo = 0;   // (v0.7, Astra L08) the first backup / check line shown (the lists scroll)
std::string gSessaoEstado, gSessaoQuando;

std::wstring AppData()
{
    wchar_t ad[MAX_PATH * 2] = L"";
    GetEnvironmentVariableW(L"APPDATA", ad, MAX_PATH * 2);
    return std::wstring(ad) + L"\\Pokemon Ultra Moon\\";
}
// the game holds this mutex while it runs (main.cpp): nothing of its files is touched then
bool JogoAberto()
{
    if (HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\PokemonAlolaPC_jogo")) { CloseHandle(m); return true; }
    return GetLastError() == ERROR_ACCESS_DENIED;   // (22/12: there, but opened as administrator)
}
std::wstring SemBarra(std::wstring d) { while (!d.empty() && (d.back() == L'\\' || d.back() == L'/')) d.pop_back(); return d; }
// (03/12) test aid: LAUNCHER_TESTE_SAIDA=<file> gets every message and status; LAUNCHER_SIM answers Yes by itself
void TesteSaida(const std::wstring& s)
{
    if (const char* p = getenv("LAUNCHER_TESTE_SAIDA"))
        if (FILE* f = _wfopen(Wide(p).c_str(), L"ab")) { const std::string u = Utf8(s) + "\n"; fwrite(u.data(), 1, u.size(), f); fclose(f); }
}
int Mensagem(HWND w, const std::wstring& txt, const wchar_t* titulo, UINT tipo)
{
    if (getenv("LAUNCHER_SIM")) { TesteSaida(std::wstring(L"[") + titulo + L"] " + txt); return IDYES; }
    return MessageBoxW(w, txt.c_str(), titulo, tipo);
}

// one GET (WinHTTP follows GitHub's redirects) into a string or a file; progress 0..100 posted to a window
bool HttpGet(const std::wstring& url, std::string* out, const std::wstring& file, HWND prog)
{
    URL_COMPONENTS u { sizeof(u) };
    wchar_t host[256] = L"", path[4096] = L"";
    u.lpszHostName = host; u.dwHostNameLength = 256;
    u.lpszUrlPath = path; u.dwUrlPathLength = 4096;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) return false;
    HINTERNET s = WinHttpOpen(L"AlolaHawaiCpp-launcher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, 5000, 5000, 10000, 30000);
    bool ok = false;
    HINTERNET c = WinHttpConnect(s, host, u.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    const wchar_t* h = out ? L"Accept: application/vnd.github+json\r\n" : WINHTTP_NO_ADDITIONAL_HEADERS;
    if (r && WinHttpSendRequest(r, h, out ? (DWORD)-1 : 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr))
    {
        DWORD st = 0, n = sizeof(st);
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &st, &n, WINHTTP_NO_HEADER_INDEX);
        wchar_t lb[32] = L"";
        DWORD ln = sizeof(lb);
        unsigned long long total = 0;
        if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lb, &ln, WINHTTP_NO_HEADER_INDEX)) total = _wcstoui64(lb, nullptr, 10);
        FILE* f = nullptr;   // (v0.6) never into a file: the launcher downloads nothing
        (void)file;
        if (st == 200 && (out || f))
        {
            ok = true;
            unsigned long long got = 0;
            int last = -1;
            std::vector<char> buf(65536);
            for (;;)
            {
                DWORD rd = 0;
                if (!WinHttpReadData(r, buf.data(), (DWORD)buf.size(), &rd)) { ok = false; break; }
                if (rd == 0) break;
                if (f) { if (fwrite(buf.data(), 1, rd, f) != rd) { ok = false; break; } }
                else out->append(buf.data(), rd);
                got += rd;
                if (prog && total) { const int pc = (int)(got * 100 / total); if (pc != last) { last = pc; PostMessageW(prog, WM_BAIXANDO, pc, 0); } }
            }
            if (total && got != total) ok = false;
        }
        if (f) fclose(f);
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}

// the project's releases on GitHub (atualiza.h): the newest one above this version that has an update zip. In the
// background; nothing happens without network
DWORD WINAPI ChecaAtualizacao(void* w)
{
    std::string js;
    std::wstring api = Atualiza::kApi;
    if (const char* t = getenv("LAUNCHER_ATUALIZA_API")) api = Wide(t);   // test aid
    // (v0.5.0.1) the old account name first, the new one when it does not answer (atualiza.h)
    if (!HttpGet(api, &js, L"", nullptr) && (getenv("LAUNCHER_ATUALIZA_API") || (js.clear(), !HttpGet(Atualiza::kApiNova, &js, L"", nullptr))))
    { PostMessageW((HWND)w, WM_SEMNOVA, 3, 0); return 0; }   // (v0.6) no answer
    // (v0.7, Astra L13) a 200 that is not the list of releases (a proxy's HTML page, an error object, a cut answer)
    // is "could not check", never "you're up to date"
    {
        size_t a = js.find_first_not_of(" \t\r\n"), b = js.find_last_not_of(" \t\r\n");
        if (a == std::string::npos || js[a] != '[' || js[b] != ']' || (js.find("\"tag_name\"") == std::string::npos && js.find_first_not_of(" \t\r\n", a + 1) != b))
        { PostMessageW((HWND)w, WM_SEMNOVA, 3, 0); return 0; }
    }
    std::string tag, url;
    const std::string atual = getenv("LAUNCHER_VERSAO_TESTE") ? getenv("LAUNCHER_VERSAO_TESTE") : Utf8(kVersao);   // (test aid: an older version)
    if (!Atualiza::AchaNova(js, atual, getenv("LAUNCHER_ATUALIZA_API") != nullptr, tag, url)) { PostMessageW((HWND)w, WM_SEMNOVA, 2, 0); return 0; }
    NovaVersao* n = new NovaVersao { Wide(tag), Wide(url) };
    if (!PostMessageW((HWND)w, WM_ATUALIZACAO, 0, (LPARAM)n)) delete n;
    return 0;
}

// saves: <APPDATA>\Pokemon Ultra Moon\sdmc\...\title\00040000\<id>\data\00000001\main; backups as the game makes them
std::wstring SavePath(const Jogos::Jogo* j)
{
    wchar_t b[256];
    swprintf(b, 256, L"sdmc\\Nintendo 3DS\\00000000000000000000000000000000\\00000000000000000000000000000000\\title\\00040000\\%08x\\data\\00000001\\main", j->tidLow);
    return AppData() + b;
}
std::wstring BackupDir(const Jogos::Jogo* j) { return AppData() + L"backups\\" + Wide(j->nome) + L"\\"; }
std::wstring Agora(bool legivel = false)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t b[40];
    if (legivel) swprintf(b, 40, L"%04u-%02u-%02u %02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    else swprintf(b, 40, L"%04u%02u%02u_%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return b;
}
// (04/12, v0.3, Astra 6ª #18) a save file the game can use: a regular file of the exact size of that game's save
// (Ultra Sun/Ultra Moon 0x6CC00, Sun/Moon 0x6BE00) and not all zeros. An empty or cut file is never restored
bool SaveValido(const std::wstring& p, const Jogos::Jogo* j)
{
    const DWORD a = GetFileAttributesW(p.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY)) return false;
    const size_t esperado = (j->tidLow == 0x1B5000 || j->tidLow == 0x1B5100) ? 0x6CC00 : 0x6BE00;
    FILE* f = _wfopen(p.c_str(), L"rb");
    if (!f) return false;
    std::vector<unsigned char> b(0x80000);
    const size_t n = fread(b.data(), 1, b.size(), f);
    fclose(f);
    if (n != esperado) return false;
    for (size_t i = 0; i < n; i++) if (b[i]) return true;
    return false;
}
bool MesmoConteudo(const std::wstring& a, const std::wstring& b)
{
    FILE* fa = _wfopen(a.c_str(), L"rb");
    FILE* fb = _wfopen(b.c_str(), L"rb");
    bool igual = fa && fb;
    std::vector<char> x(65536), y(65536);
    while (igual)
    {
        const size_t na = fread(x.data(), 1, x.size(), fa), nb = fread(y.data(), 1, y.size(), fb);
        if (na != nb || memcmp(x.data(), y.data(), na)) igual = false;
        if (na < x.size()) break;
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return igual;
}
// (04/12, v0.3, Astra 6ª #17/#19) copy a -> b through a temporary next to b, checked byte by byte, then put in place
bool CopiaConferida(const std::wstring& a, const std::wstring& b)
{
    const std::wstring tmp = b + L".parcial";
    DeleteFileW(tmp.c_str());
    if (!CopyFileW(a.c_str(), tmp.c_str(), FALSE) || !MesmoConteudo(a, tmp)) { DeleteFileW(tmp.c_str()); return false; }
    if (!MoveFileExW(tmp.c_str(), b.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { DeleteFileW(tmp.c_str()); return false; }
    return true;
}
// a copy of the current save into the game's backup folder (main_<date>_<why>.bin)
enum class Copia { SemSave, Ok, Falhou };
Copia CopiaSave(const Jogos::Jogo* j, const wchar_t* motivo)
{
    const std::wstring s = SavePath(j);
    // (10/12, v0.6, Astra L3) only "not there" is "no save": a save that cannot be looked at (no access, disk error)
    // fails the backup, so the update / restore that asked for it stops
    if (GetFileAttributesW(s.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        const DWORD e = GetLastError();
        return (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) ? Copia::SemSave : Copia::Falhou;
    }
    const std::wstring d = BackupDir(j);
    SHCreateDirectoryExW(nullptr, d.c_str(), nullptr);
    std::wstring nome = d + L"main_" + Agora() + L"_" + motivo + L".bin";
    for (int i = 2; Existe(nome) && i < 100; i++)   // never over another backup (two in the same second)
        nome = d + L"main_" + Agora() + L"_" + motivo + L"_" + std::to_wstring(i) + L".bin";
    if (Existe(nome)) return Copia::Falhou;
    return CopiaConferida(s, nome) ? Copia::Ok : Copia::Falhou;
}

// ---- (04/12, v0.3) applying an update safely
const wchar_t* kPastaNova = L"atualizacao_nova";          // the zip opened here first
const wchar_t* kPastaAnterior = L"atualizacao_anterior";  // the replaced files (removed at the next start)
// (10/12, v0.6, Astra L2) the lock is per install folder (two installs never wait for each other) and the installer
// takes the same one: Local\PokemonAlolaPC_atualizando_<FNV-1a of the folder in lower case, UTF-16, no final slash>
std::wstring NomeTrava()
{
    std::wstring d = SemBarra(gDir);
    if (!d.empty()) CharLowerBuffW(d.data(), (DWORD)d.size());
    uint32_t h = 0x811C9DC5u;
    for (wchar_t c : d) h = (h ^ (uint16_t)c) * 0x01000193u;
    wchar_t b[80];
    swprintf(b, 80, L"Local\\PokemonAlolaPC_atualizando_%08x", h);
    return b;
}
enum { APL_OK, APL_ZIP, APL_INCOMPLETO, APL_TROCA, APL_TEMPO, APL_OCUPADO, APL_TRAVA };
// (07/12, revisão L1) a mark on disk while files are being swapped: if the launcher dies in the middle (crash, power
// off), the next start finishes the swap ("trocando": the new files are still in atualizacao_nova) or puts the old
// files back ("voltando") BEFORE anything is cleaned. Before, the next start removed both folders = lost the files.
const wchar_t* kMarcaTroca = L"atualizacao_em_andamento.txt";
// puts a file in place; the running launcher cannot be replaced, but it can be renamed out of the way (it is removed
// at the next start as "Pokemon Alola PC.old.exe")
static bool PoeNoLugar(const std::filesystem::path& de, const std::filesystem::path& para)
{
    std::error_code ec;
    std::filesystem::create_directories(para.parent_path(), ec);
    if (MoveFileExW(de.c_str(), para.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    if (_wcsicmp(para.filename().c_str(), L"Pokemon Alola PC.exe") == 0 &&
        MoveFileExW(para.c_str(), (para.parent_path() / L"Pokemon Alola PC.old.exe").c_str(), MOVEFILE_REPLACE_EXISTING))
        return MoveFileExW(de.c_str(), para.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    return false;
}
// at the start (no other launcher applying): true when there is nothing left to recover
bool gTrocaPendente = false;   // (v0.7, Astra I10) a cut update could not be finished / undone: the games do not open
static bool RecuperaTroca()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir(gDir), nova = dir / kPastaNova, ant = dir / kPastaAnterior, marca = dir / kMarcaTroca;
    // (v0.7, Astra I10) "no mark" only when that is CERTAIN: an error looking at it, or reading it, keeps everything
    const bool existe = fs::exists(marca, ec);
    if (ec) return false;
    if (!existe) return true;
    std::string fase;
    FILE* f = _wfopen(marca.c_str(), L"rb");
    if (!f) return false;
    { char b[32] = {}; fase.assign(b, fread(b, 1, sizeof(b) - 1, f)); fclose(f); }
    while (!fase.empty() && (fase.back() == '\n' || fase.back() == '\r' || fase.back() == ' ')) fase.pop_back();
    // (Astra I11) only the two phases the installer and this launcher write; anything else is left as it is
    if (fase != "trocando" && fase != "voltando") return false;
    bool ok = true;
    if (fase == "trocando")   // finish the swap: what is still in atualizacao_nova goes in place
    {
        std::vector<fs::path> arqs;
        for (auto it = fs::recursive_directory_iterator(nova, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->is_regular_file(ec)) arqs.push_back(fs::relative(it->path(), nova, ec));
        { std::error_code e2; if (ec && fs::exists(nova, e2)) ok = false; }
        for (const auto& rel : arqs)
        {
            const fs::path alvo = dir / rel;
            if (!fs::exists(ant / rel, ec) && fs::exists(alvo, ec))   // the old one was not moved away yet
            {
                fs::create_directories((ant / rel).parent_path(), ec);
                if (!MoveFileExW(alvo.c_str(), (ant / rel).c_str(), MOVEFILE_REPLACE_EXISTING)) { ok = false; continue; }
            }
            if (!PoeNoLugar(nova / rel, alvo)) ok = false;
        }
    }
    else   // "voltando": the old files go back
    {
        std::vector<fs::path> arqs;
        for (auto it = fs::recursive_directory_iterator(ant, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->is_regular_file(ec)) arqs.push_back(fs::relative(it->path(), ant, ec));
        { std::error_code e2; if (ec && fs::exists(ant, e2)) ok = false; }
        for (const auto& rel : arqs)
            if (rel != fs::path(L".criados.txt") && !PoeNoLugar(ant / rel, dir / rel)) ok = false;
        // (v0.7, Astra I09) the files the swap had ADDED (the installer lists them before each one goes in) go too
        if (FILE* c = _wfopen((ant / L".criados.txt").c_str(), L"rb"))
        {
            std::string tudo;
            char b[4096];
            for (size_t n; (n = fread(b, 1, sizeof(b), c)) > 0;) tudo.append(b, n);
            fclose(c);
            size_t a = 0;
            while (a < tudo.size())
            {
                size_t e = tudo.find('\n', a);
                if (e == std::string::npos) e = tudo.size();
                std::string l = tudo.substr(a, e - a);
                a = e + 1;
                while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
                if (l.empty() || l.find("..") != std::string::npos || l.find(':') != std::string::npos) continue;   // (only inside the folder)
                const int n = MultiByteToWideChar(CP_UTF8, 0, l.data(), (int)l.size(), nullptr, 0);
                std::wstring wl(n, L'\0');
                MultiByteToWideChar(CP_UTF8, 0, l.data(), (int)l.size(), wl.data(), n);
                const fs::path alvo = dir / wl;
                std::error_code e3;
                if (fs::exists(alvo, e3) && !DeleteFileW(alvo.c_str())) ok = false;
            }
        }
    }
    // (Astra I10) the mark is gone for sure before the caller cleans the folders
    if (ok && !DeleteFileW(marca.c_str()))
    {
        std::error_code e4;
        if (fs::exists(marca, e4) || e4) ok = false;
    }
    return ok;
}
// (10/12, v0.6) the launcher no longer downloads, unpacks or replaces anything (that is what made antivirus heuristics
// take it for a "stealer"): the installer does the update - it downloads the new version, opens it and updates this
// folder (the same work as an update by hand). The launcher only says there is one and opens the installer.
void PedeAtualizacao(HWND w)
{
    if (gNovaUrl.empty()) return;
    if (JogoAberto()) { Status(w, T(L"Feche o jogo antes de atualizar.", L"Close the game before updating.")); return; }
    const std::wstring inst = gDir + L"Instalador.exe";
    if (!Existe(inst))   // (an install without its own installer: the release page)
    {
        ShellExecuteW(w, L"open", L"https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp/releases/latest", nullptr, nullptr, SW_SHOWNORMAL);
        Status(w, T(L"Baixe o zip da versão nova e abra o Instalador.exe dele: ele atualiza esta pasta.",
                    L"Download the new version's zip and open its Instalador.exe: it updates this folder."));
        return;
    }
    const std::wstring q = std::wstring(T(L"Atualizar para a ", L"Update to ")) + gNovaVersao +
        T(L"?\n\nO instalador vai abrir, baixar a versão nova, fazer um backup dos seus saves e trocar os arquivos. Os saves continuam.",
          L"?\n\nThe installer will open, download the new version, back up your saves and replace the files. Your saves stay.");
    if (Mensagem(w, q, T(L"Atualizar", L"Update"), MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    const std::wstring args = L"--atualizar-online --pasta \"" + SemBarra(gDir) + L"\" --url \"" + gNovaUrl + L"\" --versao \"" + gNovaVersao + L"\"";
    TesteSaida(L"[instalador] " + args);
    if (getenv("LAUNCHER_TESTE_SAIDA") && getenv("LAUNCHER_SIM")) { DestroyWindow(w); return; }   // (test aid: only what it would run)
    HINSTANCE r = ShellExecuteW(w, L"open", inst.c_str(), args.c_str(), gDir.c_str(), SW_SHOWNORMAL);
    if ((INT_PTR)r <= 32) { Status(w, T(L"Não consegui abrir o instalador.", L"Could not open the installer.")); return; }
    DestroyWindow(w);   // (the installer replaces this launcher's files: it must be closed)
}

// ---- restore a save backup
void AbrePainelBackups(HWND w)
{
    const Card& c = gCards[gSel];
    gBackups.clear();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((BackupDir(c.jogo) + L"main_*.bin").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do gBackups.push_back(fd.cFileName); while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(gBackups.rbegin(), gBackups.rend());   // newest first (the names are dates)
    gBackupTopo = 0;
    if (gBackups.empty())
    {
        Status(w, std::wstring(T(L"Ainda não há backups do ", L"No backups of ")) + c.nome +
                  T(L" (o jogo faz um sempre que abre, com Saves > Backup automático).", L" yet (the game makes one every time it opens, with Saves > Automatic backup)."));
        return;
    }
    gNav = 1;   // (v0.6) the "Saves e backups" page
    gHover = -1;
    InvalidateRect(w, nullptr, FALSE);
}
// main_20261123_175037_antes_atualizar.bin -> "23/11/2026  17:50:37  ·  antes de atualizar"
std::wstring NomeBackup(const std::wstring& f)
{
    if (f.size() < 20) return f;
    std::wstring s = (EN() ? f.substr(5, 4) + L"-" + f.substr(9, 2) + L"-" + f.substr(11, 2) : f.substr(11, 2) + L"/" + f.substr(9, 2) + L"/" + f.substr(5, 4)) + L"   " + f.substr(14, 2) + L":" + f.substr(16, 2) + L":" + f.substr(18, 2);
    if (f.find(L"antes_atualizar") != std::wstring::npos) s += T(L"   ·   antes de atualizar", L"   ·   before an update");
    else if (f.find(L"antes_restaurar") != std::wstring::npos) s += T(L"   ·   antes de restaurar", L"   ·   before a restore");
    return s;
}
void RestauraBackup(HWND w, int i)
{
    if (i < 0 || i >= (int)gBackups.size()) return;
    const Card& c = gCards[gSel];
    const std::wstring arq = gBackups[i];   // (24/12) kept by name: the list is read again when the question closes, and i could be another one
    if (JogoAberto()) { Status(w, T(L"Feche o jogo antes de restaurar um save.", L"Close the game before restoring a save.")); return; }
    const std::wstring q = std::wstring(T(L"Restaurar o save do ", L"Restore the save of ")) + c.nome + T(L" de ", L" from ") + NomeBackup(arq) +
        T(L"?\n\nO save atual será guardado como backup antes (dá para voltar).", L"?\n\nThe current save is backed up first (you can go back).");
    if (Mensagem(w, q, T(L"Restaurar save", L"Restore save"), MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    // (22/12, Astra S06) the game may have been opened while the question was on screen. From here to the end the launcher
    // holds the game's own lock: a game opened now says it is already running instead of using the save being replaced
    struct Reserva { HANDLE h; bool livre; ~Reserva() { if (h) CloseHandle(h); } } reserva { CreateMutexW(nullptr, FALSE, L"Local\\PokemonAlolaPC_jogo"), false };
    reserva.livre = reserva.h && GetLastError() != ERROR_ALREADY_EXISTS;
    if (!reserva.livre) { Status(w, T(L"Feche o jogo antes de restaurar um save.", L"Close the game before restoring a save.")); return; }
    const std::wstring src = BackupDir(c.jogo) + arq;
    // (04/12, v0.3, Astra 6ª #18) an empty / cut / wrong backup is refused before the save is touched
    if (!SaveValido(src, c.jogo))
    {
        Status(w, T(L"Esse backup está vazio ou danificado: o save atual não foi mexido.", L"That backup is empty or damaged: the current save was not touched."));
        return;
    }
    // (04/12, v0.3, Astra 6ª #17) the promised backup of the current save: if it fails, nothing is replaced
    if (CopiaSave(c.jogo, L"antes_restaurar") == Copia::Falhou)
    {
        Status(w, T(L"Não consegui guardar o save atual (disco cheio ou pasta sem permissão?): nada foi restaurado.",
                    L"Could not keep the current save (disk full or folder without permission?): nothing was restored."));
        return;
    }
    const std::wstring dst = SavePath(c.jogo);
    SHCreateDirectoryExW(nullptr, dst.substr(0, dst.find_last_of(L'\\')).c_str(), nullptr);
    const bool ok = CopiaConferida(src, dst);
    // (04/12, v0.3, Astra 6ª #20) the game skips "continue where you left off" once for this game: the automatic
    // state (slot 11) is from before the restore. The game deletes the mark after reading it
    if (ok)
    {
        wchar_t b[64];
        swprintf(b, 64, L"sem_retomar_%08x.txt", c.jogo->tidLow);
        if (FILE* f = _wfopen((AppData() + b).c_str(), L"w")) { fputs("restaurado pelo launcher\n", f); fclose(f); }
    }
    Status(w, ok ? std::wstring(T(L"Save restaurado: ", L"Save restored: ")) + c.nome + L" (" + NomeBackup(arq) + L")"
                 : std::wstring(T(L"Não consegui restaurar o save.", L"Could not restore the save.")));
}

// ---- crash report: <APPDATA>\Pokemon Ultra Moon\sessao.txt (written by the game: aberta / fechada / queda / erro)
void LeSessao()
{
    std::ifstream f((AppData() + L"sessao.txt").c_str());
    for (std::string l; std::getline(f, l);)
    {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.rfind("estado=", 0) == 0) gSessaoEstado = l.substr(7);
        else if (l.rfind("quando=", 0) == 0) gSessaoQuando = l.substr(7);
    }
    gQuedaPendente = (gSessaoEstado == "aberta" || gSessaoEstado == "queda" || gSessaoEstado == "erro") && !JogoAberto();
}
void MarcaSessaoVista()
{
    gQuedaPendente = false;
    // (v0.7, Astra L10) only when the file still describes the session shown (same state and time): a session opened
    // after it (the launcher minimized, another one) keeps its own "aberta", so ITS abrupt end is still caught
    if (JogoAberto()) return;
    const std::wstring p = AppData() + L"sessao.txt";
    std::ifstream f(p.c_str());
    std::string all, l, estado, quando;
    while (std::getline(f, l))
    {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.rfind("estado=", 0) == 0) estado = l.substr(7);
        else if (l.rfind("quando=", 0) == 0) quando = l.substr(7);
        all += (l.rfind("estado=", 0) == 0 ? "estado=visto_" + l.substr(7) : l) + "\n";
    }
    f.close();
    if (estado != gSessaoEstado || quando != gSessaoQuando) return;
    const std::wstring tmp = p + L".tmp";
    {
        std::ofstream o(tmp.c_str(), std::ios::binary);
        o << all;
        if (!o.good()) { o.close(); DeleteFileW(tmp.c_str()); return; }
    }
    if (!MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp.c_str());
}
// (04/12, v0.3, Astra 6ª #38) "quando=" of sessao.txt (local time) -> FILETIME (UTC); false: unreadable
bool QuandoSessao(FILETIME& ft)
{
    SYSTEMTIME st {};
    int a, mo, d, h, mi, s;
    if (sscanf(gSessaoQuando.c_str(), "%d-%d-%d %d:%d:%d", &a, &mo, &d, &h, &mi, &s) != 6) return false;
    st.wYear = (WORD)a; st.wMonth = (WORD)mo; st.wDay = (WORD)d; st.wHour = (WORD)h; st.wMinute = (WORD)mi; st.wSecond = (WORD)s;
    SYSTEMTIME utc;
    if (!TzSpecificLocalTimeToSystemTime(nullptr, &st, &utc)) return false;
    return SystemTimeToFileTime(&utc, &ft) != 0;
}
// (27/12) the same window the game shows after a crash (what to try, GitHub already filled in with the diagnosis, or only
// the .zip): PokemonUltraMoon-Recomp.exe --relatorio-queda <summary>. false = it could not open (the .zip is made here)
bool AbreRelator()
{
    const std::wstring log = AppData() + L"log\\", exe = gDir + kExe;
    if (!Existe(exe)) return false;
    FILETIME quando {};
    const bool tem = QuandoSessao(quando);
    std::wstring resumo;
    if (gSessaoEstado != "aberta" && tem)   // the summary the crash left (it is written at the time of the session's end)
    {
        ULARGE_INTEGER u { { quando.dwLowDateTime, quando.dwHighDateTime } };
        u.QuadPart -= 60ull * 10000000;
        FILETIME t { u.LowPart, u.HighPart };
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((log + L"queda_*.txt").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            do if (CompareFileTime(&fd.ftLastWriteTime, &t) >= 0) { t = fd.ftLastWriteTime; resumo = log + fd.cFileName; }
            while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    if (resumo.empty())   // the game was ended by something else (Windows, an antivirus, the power): nothing was written
    {
        CreateDirectoryW(log.c_str(), nullptr);
        resumo = log + L"queda_fechou.txt";
        HANDLE f = CreateFileW(resumo.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;
        const std::string t = "codigo=0\njogo=?\nquando=" + gSessaoQuando + "\ntipo=" + (gSessaoEstado == "erro" ? "erro\nmensagem=" + Utf8(T(L"O jogo parou com um erro", L"The game stopped with an error")) : std::string("fechou")) +
                              "\nversao=" + PORTE_VERSAO + "\n";
        DWORD n = 0;
        WriteFile(f, t.data(), (DWORD)t.size(), &n, nullptr);
        if (tem) SetFileTime(f, nullptr, nullptr, &quando);   // (the logs of THAT session are found by this time)
        CloseHandle(f);
    }
    std::wstring cmd = L"\"" + exe + L"\" --relatorio-queda \"" + resumo + L"\"";
    STARTUPINFOW si { sizeof(si) };
    PROCESS_INFORMATION pi {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, gDir.c_str(), &si, &pi)) return false;
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
// true: the zip was made (the crash notice is consumed only then: Astra 6ª #39)
bool GeraRelatorio(HWND w)
{
    // (v0.7, Astra L09) with the game open, a NEWER session is writing logs: they would be mixed with the crash's
    if (JogoAberto())
    {
        Status(w, T(L"Feche o jogo antes de gerar o relatório (senão os logs da sessão nova se misturam com os da queda). O aviso continua.",
                    L"Close the game before making the report (otherwise the new session's logs mix with the crash's). The notice stays."));
        return false;
    }
    if (AbreRelator()) return true;
    const std::wstring base = AppData();
    std::vector<std::wstring> arqs;
    auto add = [&](const std::wstring& rel) { if (Existe(base + rel)) arqs.push_back(rel); };
    // (04/12, v0.3, Astra 6ª #38) only a log / dump of THAT session: written at most 10 min before its time in
    // sessao.txt (the crash, or the opening when it was killed) - an older one from another session is left out
    FILETIME desde {};
    const bool temQuando = QuandoSessao(desde);
    if (temQuando)
    {
        ULARGE_INTEGER u { { desde.dwLowDateTime, desde.dwHighDateTime } };
        u.QuadPart -= 10ull * 60 * 10000000;
        desde.dwLowDateTime = u.LowPart; desde.dwHighDateTime = u.HighPart;
    }
    auto maisNovo = [&](const wchar_t* padrao, unsigned long long limite) -> std::wstring {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((base + L"log\\" + padrao).c_str(), &fd);
        std::wstring melhor;
        FILETIME t = desde;
        if (h == INVALID_HANDLE_VALUE) return melhor;
        do {
            const unsigned long long sz = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            if (sz <= limite && CompareFileTime(&fd.ftLastWriteTime, &t) >= 0) { t = fd.ftLastWriteTime; melhor = fd.cFileName; }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        return melhor.empty() ? melhor : L"log\\" + melhor;
    };
    // (Astra L09) Azahar's logs too only when written since the session (they have no session of their own)
    auto addRecente = [&](const std::wstring& rel) {
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (GetFileAttributesExW((base + rel).c_str(), GetFileExInfoStandard, &a) && (!temQuando || CompareFileTime(&a.ftLastWriteTime, &desde) >= 0))
            arqs.push_back(rel);
    };
    addRecente(L"log\\alola_pc.log");   // (24/12) the short one, the first to read (the only one of ours with the advanced log off)
    addRecente(L"log\\azahar_log.txt");
    addRecente(L"log\\azahar_log.old.txt");
    // (Astra L09) without a readable time the session's own files cannot be told apart: only the newest, and said
    if (!temQuando) Status(w, T(L"A hora da queda não pôde ser lida: o relatório leva só o log mais recente.", L"The crash time could not be read: the report takes only the newest log."));
    const std::wstring log = maisNovo(L"porte_*.txt", 200ull << 20);
    if (!log.empty()) arqs.push_back(log);
    // (04/12, v0.3, Astra 6ª #37) the memory dump is optional and explained: it may hold pieces of the game's memory
    const std::wstring dmp = maisNovo(L"queda_*.dmp", 100ull << 20);
    if (!dmp.empty() &&
        Mensagem(w, T(L"Incluir também o arquivo de memória da queda (.dmp)?\n\nEle ajuda muito a achar o erro, mas guarda pedaços da memória do jogo "
                      L"naquele momento (pode ter nomes de pastas e outros dados do seu PC). Sem ele, o relatório leva só os logs e as configurações.",
                      L"Also include the crash memory file (.dmp)?\n\nIt helps a lot to find the error, but it holds pieces of the game's memory at that "
                      L"moment (it may contain folder names and other data from your PC). Without it, the report has only the logs and the settings."),
                 T(L"Relatório", L"Report"), MB_YESNO | MB_ICONQUESTION) == IDYES)
        arqs.push_back(dmp);
    add(L"config.ini");
    add(L"sessao.txt");
    wchar_t desk[MAX_PATH] = L"";
    SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desk);
    if (const char* d = getenv("LAUNCHER_DESKTOP")) wcsncpy(desk, Wide(d).c_str(), MAX_PATH - 1);   // (test aid)
    std::wstring zip = std::wstring(desk) + L"\\" + T(L"Relatorio Alola PC ", L"Alola PC report ") + Agora() + L".zip";
    for (int i = 2; Existe(zip) && i < 100; i++)   // (Astra 6ª #39) never over another report
        zip = std::wstring(desk) + L"\\" + T(L"Relatorio Alola PC ", L"Alola PC report ") + Agora() + L"_" + std::to_wstring(i) + L".zip";
    wchar_t sys[MAX_PATH] = L"";
    GetSystemDirectoryW(sys, MAX_PATH);
    // (v0.7, Astra L11) tar writes a temporary name; the report appears only when it ended well in time (one that runs
    // over is stopped and its file removed: never a half-written zip on the Desktop)
    const std::wstring parcial = zip + L".parcial";
    DeleteFileW(parcial.c_str());
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\tar.exe\" -a --format zip -c -f \"" + parcial + L"\" -C \"" + SemBarra(base) + L"\"";
    for (const auto& a : arqs) cmd += L" \"" + a + L"\"";
    STARTUPINFOW si { sizeof(si) };
    PROCESS_INFORMATION pi {};
    DWORD code = 1;
    if (!arqs.empty() && CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, base.c_str(), &si, &pi))
    {
        if (WaitForSingleObject(pi.hProcess, 60000) == WAIT_TIMEOUT)
        {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 10000);
            code = 1;
        }
        else GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (code == 0 && Existe(parcial) && !MoveFileExW(parcial.c_str(), zip.c_str(), 0)) code = 1;
    DeleteFileW(parcial.c_str());
    if (code == 0 && Existe(zip))
    {
        if (!getenv("LAUNCHER_OCULTO")) ShellExecuteW(w, L"open", L"explorer.exe", (L"/select,\"" + zip + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
        std::wstring lista;   // (Astra 6ª #37) what is inside
        for (const auto& a : arqs) lista += (lista.empty() ? L"" : L", ") + a.substr(a.find_last_of(L'\\') + 1);
        Status(w, std::wstring(T(L"Relatório salvo na Área de Trabalho (", L"Report saved on the Desktop (")) + lista +
                  T(L"). Mande para o desenvolvedor (GitHub > Issues).", L"). Send it to the developer (GitHub > Issues)."));
        return true;
    }
    DeleteFileW(zip.c_str());
    Status(w, T(L"Não consegui criar o relatório (a Área de Trabalho deixa gravar?). O aviso continua: tente de novo depois.",
                L"Could not create the report (can the Desktop be written?). The notice stays: try again later."));
    return false;
}

// ---- check the installation
// (v0.6) the list (ok, text) is shown in the "Verificar instalação" page; Verificar() turns it into a message (test aid)
std::vector<std::pair<bool, std::wstring>> VerificarItens()
{
    std::vector<std::pair<bool, std::wstring>> itens;
    auto bom = [&](const std::wstring& s) { itens.push_back({ true, s }); };
    auto mal = [&](const std::wstring& s) { itens.push_back({ false, s }); };
    if (Existe(gDir + kExe)) bom(T(L"Programa do jogo", L"Game program"));
    else mal(T(L"Falta o PokemonUltraMoon-Recomp.exe nesta pasta: reinstale ou copie a atualização de novo. O antivírus pode ter apagado.",
               L"PokemonUltraMoon-Recomp.exe is missing in this folder: reinstall or copy the update again. An antivirus may have removed it."));
    bool algum = false;
    for (const Card& c : gCards)
    {
        if (c.instalado)
        {
            algum = true;
            if (c.incompleto) mal(std::wstring(c.nome) + T(L": falta o código nativo (a instalação parou no meio). Instale esse jogo de novo.", L": its native code is missing (the install stopped midway). Install this game again."));
            else if (c.recompilar) mal(std::wstring(c.nome) + T(L": o código nativo é de outra versão e precisa ser recompilado (alguns minutos, sem a ROM). Clique em Jogar ou abra o instalador.",
                                                                L": its native code is from another version and must be rebuilt (a few minutes, no ROM). Click Play or open the installer."));
            else if (c.v12 && !c.v12Nativo)   // (v0.7; 11/12: this install then runs the base game, 1.0 - not an error)
                bom(std::wstring(c.nome) + T(L": instalado (roda a 1.0: esta instalação não tem o código nativo da 1.2; para usá-la aqui, escolha o .cia no instalador)",
                                             L": installed (runs 1.0: this install has no native code for the 1.2; to use it here, choose the .cia in the installer)"));
            else if (c.gb < 0.5) mal(std::wstring(c.nome) + T(L": o arquivo do jogo está pequeno demais. Instale esse jogo de novo.", L": the game file is too small. Install this game again."));
            else bom(std::wstring(c.nome) + T(L": instalado", L": installed"));
        }
        else if (!c.rom.empty())
        {
            algum = true;
            if (Existe(c.rom)) bom(std::wstring(c.nome) + T(L": pela ROM", L": from the ROM"));
            else mal(std::wstring(c.nome) + T(L": a ROM lembrada não existe mais (foi movida?). Use \"Abrir ROM…\".", L": the remembered ROM is gone (moved?). Use \"Open ROM…\"."));
        }
    }
    if (!algum) mal(T(L"Nenhum jogo instalado: use \"Instalar jogo…\".", L"No game installed: use \"Install game…\"."));
    if (ContaArquivos(gDir + L"icones_controle") >= 100) bom(T(L"Ícones do controle", L"Controller icons"));   // (v0.3: 168 in the package)
    else mal(T(L"Faltam os ícones do controle (pasta icones_controle): o jogo mostra os botões do 3DS. Reinstale para tê-los.",
               L"The controller icons are missing (icones_controle folder): the game shows the 3DS buttons. Reinstall to get them."));
    // (Astra 6ª #40) only the Vulkan loader is checked here (the graphics card itself is tested when the game opens)
    if (HMODULE vk = LoadLibraryW(L"vulkan-1.dll")) { bom(T(L"Vulkan instalado no Windows", L"Vulkan installed in Windows")); FreeLibrary(vk); }
    else mal(T(L"Sem Vulkan: atualize o driver da placa de vídeo (NVIDIA, AMD ou Intel).", L"No Vulkan: update the graphics driver (NVIDIA, AMD or Intel)."));
    // (04/12, v0.3, Astra 6ª #41) a name of its own, created only if it does not exist: no file of the folder is touched
    const std::wstring tst = gDir + L"verificar_escrita_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()) + L".tmp";
    const HANDLE ht = CreateFileW(tst.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (ht != INVALID_HANDLE_VALUE) { CloseHandle(ht); bom(T(L"A pasta deixa gravar", L"The folder can be written")); }
    else mal(T(L"Esta pasta não deixa gravar (Arquivos de Programas?): instale em outra, por exemplo C:\\Users\\<você>\\Pokemon Alola PC.",
               L"This folder cannot be written (Program Files?): install elsewhere, e.g. C:\\Users\\<you>\\Pokemon Alola PC."));
    ULARGE_INTEGER livre {};
    if (GetDiskFreeSpaceExW(gDir.c_str(), &livre, nullptr, nullptr))
    {
        wchar_t b[96];
        swprintf(b, 96, T(L"Espaço livre no disco: %.1f GB", L"Free disk space: %.1f GB"), livre.QuadPart / 1073741824.0);
        if (Idiomas::Virgula(gLang)) for (wchar_t* q = b; *q; q++) if (*q == L'.') *q = L',';   // 359,1 GB
        if (livre.QuadPart < (1ull << 30)) mal(std::wstring(b) + T(L" (pouco: libere espaço)", L" (low: free some space)"));
        else bom(b);
    }
    wchar_t sys[MAX_PATH] = L"";
    GetSystemDirectoryW(sys, MAX_PATH);
    if (!Existe(std::wstring(sys) + L"\\tar.exe"))
        mal(T(L"Sem o tar.exe do Windows: atualização automática e relatório não funcionam (precisa do Windows 10 1803 ou mais novo).",
              L"No Windows tar.exe: automatic update and report do not work (needs Windows 10 1803 or newer)."));
    return itens;
}
void Verificar(HWND w)
{
    std::wstring ok, prob;
    for (const auto& i : VerificarItens()) (i.first ? ok : prob) += (i.first ? L"✓  " : L"✗  ") + i.second + L"\n";
    const std::wstring msg = (prob.empty() ? std::wstring(T(L"Tudo certo!\n\n", L"All good!\n\n")) + ok
                                           : std::wstring(T(L"Problemas encontrados:\n\n", L"Problems found:\n\n")) + prob + T(L"\nO resto está certo:\n\n", L"\nThe rest is fine:\n\n") + ok) +
                             T(L"\nVersão do launcher: ", L"\nLauncher version: ") + kVersao;
    Mensagem(w, msg, T(L"Verificar instalação", L"Check installation"), prob.empty() ? MB_ICONINFORMATION : MB_ICONWARNING);
}

#include "launcher_placa.h"   // (21/12) "which graphics card?" the first time, on PCs with two or more

// opens the port with this file (installed cxi or ROM); the launcher closes when it starts
bool Abrir(HWND w, const std::wstring& arquivo)
{
    const std::wstring exe = gDir + kExe;
    if (!Existe(exe))
    {
        Status(w, std::wstring(T(L"Não achei o ", L"Could not find ")) + kExe + T(L" nesta pasta.", L" in this folder."));
        return false;
    }
    if (!Placa::PerguntaSePreciso(w)) return false;   // (21/12) cancelled: the game stays closed
    std::wstring cmd = L"\"" + exe + L"\" \"" + arquivo + L"\"";
    STARTUPINFOW si { sizeof(si) };
    PROCESS_INFORMATION pi {};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, gDir.c_str(), &si, &pi))
    {
        Status(w, std::wstring(T(L"Não consegui abrir o jogo (erro ", L"Could not start the game (error ")) + std::to_wstring(GetLastError()) + L").");
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    Salvar();
    if (gFecharAoJogar) DestroyWindow(w);
    else ShowWindow(w, SW_MINIMIZE);   // (v0.6, Settings) the launcher stays, minimized
    return true;
}

bool EscolherRom(HWND w, std::wstring& out)
{
    wchar_t buf[MAX_PATH * 4] = L"";
    OPENFILENAMEW ofn { sizeof(ofn) };
    ofn.hwndOwner = w;
    ofn.lpstrFilter = T(L"ROM de 3DS (*.3ds;*.cci;*.cxi)\0*.3ds;*.cci;*.cxi\0Todos os arquivos\0*.*\0",
                        L"3DS ROM (*.3ds;*.cci;*.cxi)\0*.3ds;*.cci;*.cxi\0All files\0*.*\0");
    ofn.lpstrFile = buf;
    ofn.nMaxFile = (DWORD)std::size(buf);
    ofn.lpstrTitle = T(L"Escolha a sua ROM de Pokémon Sun, Moon, Ultra Sun ou Ultra Moon (descriptografada)",
                       L"Choose your Pokémon Sun, Moon, Ultra Sun or Ultra Moon ROM (decrypted)");
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    out = buf;
    return true;
}

// Abrir ROM: reads which game it is, remembers it for that card and plays
void AbrirRom(HWND w)
{
    std::wstring rom;
    if (!EscolherRom(w, rom)) return;
    const Jogos::Jogo* j = Jogos::Por(Jogos::TitleDoArquivo(rom));
    if (!j)
    {
        Status(w, T(L"Essa ROM não é Pokémon Sun, Moon, Ultra Sun ou Ultra Moon (ou está criptografada).", L"That ROM is not Pokémon Sun, Moon, Ultra Sun or Ultra Moon (or it is encrypted)."));
        return;
    }
    for (int i = 0; i < 4; i++)
        if (gCards[i].jogo == j) { gSel = i; gCards[i].rom = rom; }
    Abrir(w, rom);
}

void Instalar(HWND w);
// (10/12, v0.6) the game's native code was built by another translator than this version's (an update changed it):
// nativo_versao.txt (comes with the package) x the first field of montado_<game>.txt (written by the installer).
// No mark = an install older than 0.6, built by the translator that is still current
bool NativoDesatualizado(const Jogos::Jogo* j)
{
    auto primeira = [](const std::wstring& p) {
        std::ifstream f(p.c_str());
        std::string l;
        std::getline(f, l);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        return l;
    };
    const std::string atual = primeira(gDir + L"nativo_versao.txt");
    const std::wstring marca = gDir + L"montado" + (*j->sufixo ? std::wstring(j->sufixo) : std::wstring(L"_ultramoon")) + L".txt";
    if (atual.empty()) return false;
    if (!Existe(marca)) return atual != "1";   // (24/12: as the installer - no mark = built by the translator of before 0.6)
    const std::string feito = primeira(marca);
    return feito.substr(0, feito.find('|')) != atual;
}

namespace Shaders { inline bool Rodando(); }
void Jogar(HWND w)
{
    Card& c = gCards[gSel];
    if (Shaders::Rodando())   // (0.9) the hidden game of the precompile holds the game's lock (and writes its cache)
    {
        Status(w, T(L"Espere a pré-compilação dos shaders terminar (ou pare na página Shaders).", L"Wait for the shader precompile to finish (or stop it on the Shaders page)."));
        return;
    }
    bool trocando = false;   // (v0.7, Astra L15) another program is swapping this folder now, or a mark was left
    if (HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, NomeTrava().c_str())) { CloseHandle(m); trocando = true; }
    if (Existe(gDir + kMarcaTroca)) trocando = true;
    if (gTrocaPendente || trocando)   // (v0.7, Astra I10) a cut update is still pending: opening a half-swapped install is refused
    {
        Mensagem(w, T(L"Uma atualização desta pasta ficou pela metade e ainda não foi terminada (os arquivos estão guardados). "
                      L"Feche o jogo e o antivírus e abra o launcher de novo; se continuar, abra o instalador.",
                      L"An update of this folder was cut in the middle and is not finished yet (the files are kept). Close the game "
                      L"and the antivirus and open the launcher again; if it stays, open the installer."),
                 T(L"Atualização pendente", L"Update pending"), MB_OK | MB_ICONWARNING);
        return;
    }
    // (22/12) asked once each time the launcher is open; "No" plays with the native code already there (it still works, it
    // is only slower: before, "No" left the game closed)
    static bool perguntou[16] = {};
    if (c.instalado && gSel < 16 && !perguntou[gSel] && NativoDesatualizado(c.jogo))
    {
        perguntou[gSel] = true;
        const std::wstring q = std::wstring(T(L"Esta versão precisa recompilar o código nativo do ", L"This version needs to rebuild the native code of ")) + c.nome +
            T(L" (alguns minutos, sem a ROM; os saves continuam).\n\nAbrir o instalador para fazer isso agora?",
              L" (a few minutes, no ROM needed; your saves stay).\n\nOpen the installer to do it now?");
        if (Mensagem(w, q, T(L"Atualizar", L"Update"), MB_YESNO | MB_ICONQUESTION) == IDYES) { Instalar(w); return; }
    }
    if (c.instalado) { Abrir(w, gDir + L"jogo\\" + c.jogo->cxi); return; }
    if (!c.rom.empty() && Existe(c.rom)) { Abrir(w, c.rom); return; }
    Status(w, std::wstring(c.nome) + T(L" não está instalado: use \"Instalar jogo…\" ou \"Abrir ROM…\".", L" is not installed: use \"Install game…\" or \"Open ROM…\"."));
}

void Instalar(HWND w)
{
    if (!gInstaladorExe.empty())
    {
        const std::wstring dirExe = gInstaladorExe.substr(0, gInstaladorExe.find_last_of(L"\\/"));
        // (04/12, Astra 6ª #32) this folder already chosen in the installer, and the launcher closes: open, its exe could
        // not be replaced and the installer refused the folder. The installer's "Abrir" brings the launcher back
        const std::wstring args = L"--pasta \"" + SemBarra(gDir) + L"\"";
        HINSTANCE r = ShellExecuteW(w, L"open", gInstaladorExe.c_str(), args.c_str(), dirExe.c_str(), SW_SHOWNORMAL);
        if ((INT_PTR)r <= 32) { Status(w, T(L"Não consegui abrir o instalador.", L"Could not open the installer.")); return; }
        DestroyWindow(w);
        return;
    }
    if (gInstalador.empty())
    {
        Status(w, T(L"Não achei o Instalador.exe (abra-o direto da pasta do pacote que você baixou).", L"Could not find Instalador.exe (open it straight from the folder of the package you downloaded)."));
        return;
    }
    const std::wstring dirInst = gInstalador.substr(0, gInstalador.find_last_of(L'\\'));
    HINSTANCE r = ShellExecuteW(w, L"open", L"pythonw", (L"\"" + gInstalador + L"\"").c_str(), dirInst.c_str(), SW_SHOWNORMAL);
    if ((INT_PTR)r <= 32) Status(w, T(L"Não consegui abrir o instalador (precisa do Python nesta versão de teste).", L"Could not open the installer (this test version needs Python)."));
    else Status(w, T(L"Instalador aberto. Quando terminar, abra o launcher da pasta onde instalou.", L"Installer opened. When it finishes, open the launcher from the folder you installed to."));
}

void Pasta(HWND w)
{
    ShellExecuteW(w, L"open", gDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void Acao(HWND w, int b)
{
    switch (b)
    {
    case BT_JOGAR: Jogar(w); break;
    case BT_ROM: AbrirRom(w); break;
    case BT_INSTALAR: Instalar(w); break;
    case BT_PASTA: Pasta(w); break;
    }
}

// ---------------------------------------------------------------- drawing (10/12, v0.6: the Windows 11 look, fluent.h)
// Pages on the left like Windows Settings: Jogos (the cards, the update and crash notices), Saves e backups (restore),
// Verificar instalação (the check, inside the window), Sobre (version, anonymous data). The data question is a dialog.
// Hit ids: 0-3 games, 10+b actions, 20/21 data question, 30 data switch, 33 update, 34 hide update notice,
// 40-47 restore a backup, 50/51 crash report, 60-63 pages, 70-73 game on the saves page, 80 check again,
// 81 backups folder, 82 GitHub, 83 data folder
bool gAvisoFechado = false;
std::wstring gDicaIcone;   // the name of an icon-only button under the mouse
float gDpi = 96;
ID2D1HwndRenderTarget* gAlvoJanela = nullptr;
std::vector<std::pair<bool, std::wstring>> gVerif;   // the last check: (ok, text)

std::vector<std::pair<bool, std::wstring>> VerificarItens();
void CarregaBackups()
{
    const Card& c = gCards[gSel];
    gBackups.clear();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((BackupDir(c.jogo) + L"main_*.bin").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do gBackups.push_back(fd.cFileName); while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(gBackups.rbegin(), gBackups.rend());   // newest first (the names are dates)
    gBackupTopo = std::clamp(gBackupTopo, 0, std::max(0, (int)gBackups.size() - 1));   // (Astra L08: all of them, scrolled)
}
namespace Extras { inline void BuscaNovidades(HWND w, bool forcar); inline void CarregaMods(); inline void CarregaFotos(); }   // (0.9, launcher_extras.h)
namespace Shaders { inline void Carrega(); }   // (0.9, launcher_shaders.h)
void IrPara(HWND w, int pagina)
{
    gNav = pagina;
    if (pagina == 1) CarregaBackups();
    if (pagina == 3) { Atualizar(); gVerif = VerificarItens(); gVerifTopo = 0; }
    if (pagina == 6) Extras::BuscaNovidades(w, false);   // (0.9)
    if (pagina == 7) Extras::CarregaMods();
    if (pagina == 8) Extras::CarregaFotos();
    if (pagina == 9) Shaders::Carrega();
    InvalidateRect(w, nullptr, FALSE);
}

using Fluent::Cor;
using Fluent::Txt;
using Fluent::Icone;
using Fluent::Ret;
using Fluent::Botao;
using Fluent::Regiao;
using Fluent::TxPri;
using Fluent::TxSec;
using Fluent::TxTer;

std::wstring EstadoJogo(const Card& c, Cor& cor, wchar_t& ic)
{
    ic = 0xE946;
    cor = TxSec();
    if (c.instalado && c.incompleto) { ic = 0xE7BA; cor = Fluent::AvisoIc(); return T(L"Incompleto: instale de novo", L"Incomplete: install again"); }
    if (c.instalado && c.recompilar) { ic = 0xE7BA; cor = Fluent::AvisoIc(); return T(L"Precisa recompilar (clique em Jogar)", L"Needs a rebuild (click Play)"); }
    if (c.instalado)
    {
        wchar_t b[64];
        swprintf(b, 64, T(L"Instalado · %.2f GB", L"Installed · %.2f GB"), c.gb);
        std::wstring s = b;
        if (Idiomas::Virgula(gLang)) std::replace(s.begin(), s.end(), L'.', L',');   // 3,45 GB
        ic = 0xE73E;
        cor = Fluent::Ok();
        if (c.v12)   // (v0.7) the version: "1.2" with its native code; without it this install runs the base game (11/12)
        {
            s = (c.v12Nativo ? std::wstring(T(L"Instalado · 1.2 · ", L"Installed · 1.2 · ")) : std::wstring(T(L"Instalado · 1.0 · ", L"Installed · 1.0 · ")))
                + s.substr(s.find(L"· ") + 2);
        }
        return s;
    }
    if (!c.rom.empty() && Existe(c.rom)) { ic = 0xE8E5; return std::wstring(T(L"Pela ROM: ", L"From ROM: ")) + c.rom.substr(c.rom.find_last_of(L"\\/") + 1); }
    return T(L"Não instalado", L"Not installed");
}

#include "launcher_extras.h"   // (0.9) Mods (several at once), Capturas, Novidades (notes + GitHub announcements)
#include "launcher_shaders.h"  // (0.9) Shaders: precompile, export / import, clear, the new-driver notice

void PaginaJogos(float px, float pw, float y, float H)
{
    const Card& sel = gCards[gSel];
    // notices (InfoBar): the crash report, a new version
    if (gPainel == 2)
    {
        const bool erro = gSessaoEstado == "erro";
        Fluent::BarraAviso(px, y, pw, 52, erro ? 2 : 1, erro ? T(L"O jogo parou com um erro", L"The game stopped with an error") : T(L"O jogo fechou sozinho", L"The game closed by itself"),
                           std::wstring(T(L"Em ", L"On ")) + Wide(gSessaoQuando) + T(L". Um relatório ajuda a corrigir.", L". A report helps fix it."), 300);
        Botao(px + pw - 292, y + 10, 160, 32, T(L"Enviar relatório", L"Send report"), false, 50);
        Botao(px + pw - 124, y + 10, 110, 32, T(L"Agora não", L"Not now"), false, 51);
        y += 64;
    }
    if (!gNovaVersao.empty() && !gAvisoFechado)
    {
        const std::wstring txt = gBaixando ? (gStatus.empty() ? std::wstring(T(L"Atualizando…", L"Updating…")) : gStatus)
                                           : std::wstring(T(L"A versão ", L"Version ")) + gNovaVersao + T(L" está pronta. Os saves continuam.", L" is ready. Your saves stay.");
        Fluent::BarraAviso(px, y, pw, 52, 0, T(L"Atualização disponível", L"Update available"), txt, 180);
        Botao(px + pw - 172, y + 10, 116, 32, T(L"Atualizar", L"Update"), true, 33, 0, !gBaixando);
        if (!gBaixando)
        {
            Icone(0xE711, px + pw - 48, y + 10, 11, TxSec(), 32);
            Regiao(px + pw - 48, y + 10, 32, 32, 34);
        }
        y += 64;
    }
    // (0.9) a game's shaders were built for another driver / card: the next start compiles everything again
    if (gPainel != 2 && (gNovaVersao.empty() || gAvisoFechado) && !Shaders::gAvisoFechado && Shaders::DriverMudou() && !Shaders::Rodando())
    {
        Fluent::BarraAviso(px, y, pw, 52, 0, T(L"Driver de vídeo novo", L"New video driver"),
                           T(L"Pré-compile os shaders para o jogo não engasgar ao abrir.", L"Precompile the shaders so the game does not stutter."), 236);
        Botao(px + pw - 220, y + 10, 156, 32, T(L"Pré-compilar", L"Precompile"), true, 541);
        Icone(0xE711, px + pw - 48, y + 10, 11, TxSec(), 32);
        Regiao(px + pw - 48, y + 10, 32, 32, 543);
        y += 64;
    }

    // (17/12, v0.8, usuário) Sun and Moon are tested less than Ultra Sun / Ultra Moon: an amber tag next to their name
    auto menosTestado = [](uint32_t tid) { return tid == 0x00164800 || tid == 0x00175E00; };
    auto selo = [](float sx, float sy, float sh, float pt) {
        const std::wstring t = T(L"MENOS TESTADO", L"LESS TESTED");
        const float sw = Fluent::Largura(t, pt, Fluent::SEMI) + 14;
        Ret(sx, sy, sw, sh, sh / 2, Fluent::C(0xF2A33A, 0.22f), Fluent::C(0xF2A33A, 0.85f));
        Txt(t, sx, sy, sw, sh, pt, Fluent::SEMI, Fluent::C(0xC77A12, 1.f), DWRITE_TEXT_ALIGNMENT_CENTER);
    };
    const bool selMenos = menosTestado((uint32_t)(sel.jogo ? sel.jogo->tidLow : 0));

    // the chosen game
    const float hh = 196;
    Ret(px, y, pw, hh, 8, Fluent::Cartao(), Fluent::Borda());
    const float iw = std::min(260.f, pw * 0.3f);
    Fluent::RT->PushAxisAlignedClip(D2D1::RectF(px + 1, y + 1, px + 1 + iw, y + hh - 1), D2D1_ANTIALIAS_MODE_ALIASED);
    Fluent::Grad(px + 1, y + 1, pw - 2, hh - 2, 7, Fluent::CRef(sel.cor, 0.95f), Fluent::CRef(sel.cor, 0.12f));
    Fluent::RT->PopAxisAlignedClip();
    Icone(0xE7FC, px + 1 + (iw - (hh - 2)) / 2, y + 1, 54, Fluent::C(0xFFFFFF, 0.9f), hh - 2);
    const float tx = px + iw + 28, tw = pw - iw - 44;
    Txt(sel.nome, tx, y + 20, tw, 40, 26, Fluent::SEMI, TxPri(), DWRITE_TEXT_ALIGNMENT_LEADING, &Fluent::gFonteD);
    if (selMenos) selo(tx + Fluent::Largura(sel.nome, 26, Fluent::SEMI, &Fluent::gFonteD) + 14, y + 29, 22, 11);
    Txt(selMenos ? std::wstring(sel.regiao) + T(L"  ·  menos testado: o foco é o Ultra Sun e o Ultra Moon", L"  ·  less tested: the focus is Ultra Sun and Ultra Moon")
                 : std::wstring(sel.regiao), tx, y + 60, tw, 22, 14, Fluent::NORMAL, TxSec());
    Cor stc;
    wchar_t stic;
    const std::wstring st = EstadoJogo(sel, stc, stic);
    Icone(stic, tx - 4, y + 88, 12, stc, 26);
    Txt(st, tx + 22, y + 88, tw - 22, 26, 13, Fluent::NORMAL, TxSec());
    const bool podeInstalar = !gInstalador.empty() || !gInstaladorExe.empty();
    const bool joga = (sel.instalado && !sel.incompleto) || (!sel.instalado && !sel.rom.empty() && Existe(sel.rom));
    struct B { int id; bool prim; wchar_t ic; };
    std::vector<B> bs;
    if (joga) bs.push_back({ BT_JOGAR, true, 0xE768 });
    bs.push_back({ BT_INSTALAR, !joga, 0xE896 });
    bs.push_back({ BT_ROM, false, 0xE8E5 });
    bs.push_back({ BT_PASTA, false, 0xE838 });
    // the buttons with their text while they fit; the ones after that only with the icon (the text is in the hint line)
    float bx = tx;
    const float limite = px + pw - 16;
    for (size_t k = 0; k < bs.size(); k++)
    {
        const B& b = bs[k];
        const std::wstring t = Tr((EN() ? kBtEn : kBtPt)[b.id]);
        float bw = std::max(b.prim ? 130.f : 0.f, Fluent::Largura(t, 14) + 48);
        const float resto = 46.f * (float)(bs.size() - k - 1);   // the next ones, at least as icons
        const bool soIcone = !b.prim && bx + bw + resto > limite;
        if (soIcone) bw = 40;
        if (bx + bw > limite) break;
        Botao(bx, y + hh - 58, bw, 36, soIcone ? std::wstring() : t, b.prim, 10 + b.id, b.ic, b.id != BT_INSTALAR || podeInstalar);
        if (soIcone && Fluent::gHover == 10 + b.id) gDicaIcone = t;   // (what the icon does, in the hint line)
        bx += bw + 8;
    }
    y += hh + 24;

    // the four games, as rows of Windows Settings
    Txt(T(L"Seus jogos", L"Your games"), px, y, pw, 22, 14, Fluent::SEMI, TxPri());
    y += 30;
    const float rh = std::clamp((H - y - 48) / 4 - 6, 50.f, 66.f);
    for (int i = 0; i < 4; i++)
    {
        const Card& c = gCards[i];
        const bool hv = Fluent::gHover == i, s = i == gSel;
        Ret(px, y, pw, rh, 4, hv ? Fluent::CartaoHv() : Fluent::Cartao(), Fluent::Borda());
        if (s) Ret(px + 1, y + rh / 2 - 13, 3, 26, 1.5f, Fluent::gAcc);
        const bool tem = c.instalado || !c.rom.empty();
        Ret(px + 18, y + (rh - 36) / 2, 36, 36, 6, Fluent::CRef(c.cor, tem ? 1.f : 0.35f));
        Icone(0xE7FC, px + 18, y + (rh - 36) / 2, 15, Fluent::C(0xFFFFFF, tem ? 1.f : 0.7f), 36);
        Txt(c.nome, px + 70, y + rh / 2 - 21, pw - 380, 22, 14, Fluent::NORMAL, TxPri());
        if (menosTestado((uint32_t)(c.jogo ? c.jogo->tidLow : 0))) selo(px + 70 + Fluent::Largura(c.nome, 14) + 10, y + rh / 2 - 19, 18, 9);
        Txt(c.regiao, px + 70, y + rh / 2 + 1, pw - 380, 20, 12, Fluent::NORMAL, TxSec());
        Cor cc;
        wchar_t ic;
        const std::wstring e = EstadoJogo(c, cc, ic);
        Txt(e, px + pw - 300, y, 250, rh, 13, Fluent::NORMAL, c.instalado ? TxSec() : TxTer(), DWRITE_TEXT_ALIGNMENT_TRAILING);
        Icone(0xE76C, px + pw - 44, y, 11, TxSec(), 30, rh);
        Regiao(px, y, pw, rh, i);
        y += rh + 4;
    }
}

int gBackupsVisiveis = 1, gVerifVisiveis = 1;
void PaginaSaves(float px, float pw, float y, float H)
{
    Txt(T(L"O jogo guarda um backup do save sempre que abre (Saves > Backup automático) e o launcher, antes de cada atualização. "
          L"Restaurar guarda o save atual como backup antes.",
          L"The game keeps a backup of the save every time it opens (Saves > Automatic backup) and the launcher before every "
          L"update. Restoring keeps the current save as a backup first."),
        px, y, pw, 44, 13, Fluent::NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
    y += 52;
    // the game: pills
    float bx = px;
    for (int i = 0; i < 4; i++)
    {
        const std::wstring n = gCards[i].nome;
        const float bw = Fluent::Largura(n, 14) + 32;
        const bool s = i == gSel, hv = Fluent::gHover == 70 + i;
        Ret(bx, y, bw, 32, 16, s ? Fluent::gAcc : hv ? Fluent::ControleHv() : Fluent::Controle(), s ? Cor { 0, 0, 0, 0 } : Fluent::BordaClara());
        Txt(n, bx, y, bw, 32, 14, Fluent::NORMAL, s ? Fluent::gAccTexto : TxPri(), DWRITE_TEXT_ALIGNMENT_CENTER);
        Regiao(bx, y, bw, 32, 70 + i);
        bx += bw + 8;
    }
    y += 48;
    if (gBackups.empty())
    {
        Ret(px, y, pw, 84, 8, Fluent::Cartao(), Fluent::Borda());
        Icone(0xE81C, px + 20, y, 20, TxSec(), 40, 84);
        Txt(std::wstring(T(L"Ainda não há backups do ", L"No backups of ")) + gCards[gSel].nome + T(L".", L" yet."), px + 72, y, pw - 92, 84, 14, Fluent::NORMAL, TxSec());
        y += 96;
    }
    int mostrados = 0;
    for (int i = 0; gBackupTopo + i < (int)gBackups.size() && i < 8 && y + 56 <= H - 130; i++, mostrados++)
    {
        const bool hv = Fluent::gHover == 40 + i;
        Ret(px, y, pw, 52, 4, hv ? Fluent::CartaoHv() : Fluent::Cartao(), Fluent::Borda());
        Icone(0xE81C, px + 14, y, 14, TxPri(), 32, 52);
        Txt(NomeBackup(gBackups[gBackupTopo + i]), px + 56, y, pw - 220, 52, 14, Fluent::NORMAL, TxPri());
        Botao(px + pw - 136, y + 10, 120, 32, T(L"Restaurar", L"Restore"), false, 40 + i);
        y += 56;
    }
    if (mostrados < (int)gBackups.size())   // (v0.7, Astra L08) how many, and how to reach the rest
    {
        wchar_t b[160];
        swprintf(b, 160, T(L"%d a %d de %d backups · role com a roda do mouse ou Page Up / Page Down", L"%d to %d of %d backups · scroll with the mouse wheel or Page Up / Page Down"),
                 gBackupTopo + 1, gBackupTopo + mostrados, (int)gBackups.size());
        Txt(b, px, y, pw, 22, 13, Fluent::NORMAL, TxSec());
        y += 24;
    }
    gBackupsVisiveis = std::max(1, mostrados);
    y += 10;
    Botao(px, y, 230, 34, T(L"Abrir a pasta de backups", L"Open the backups folder"), false, 81, 0xE838);
}

void PaginaVerificar(float px, float pw, float y, float H)
{
    int probs = 0;
    for (const auto& v : gVerif) probs += !v.first;
    Fluent::BarraAviso(px, y, pw, 52, probs ? 1 : 3, probs ? T(L"Problemas encontrados", L"Problems found") : T(L"Tudo certo", L"All good"),
                       probs ? std::wstring(T(L"Veja abaixo como resolver cada um.", L"See below how to fix each one.")) : std::wstring(T(L"A instalação está completa.", L"The install is complete.")), 180);
    Botao(px + pw - 172, y + 10, 156, 32, T(L"Verificar de novo", L"Check again"), false, 80, 0xE72C);
    y += 66;
    // (v0.7, Astra L08) the problems first, then the rest, from gVerifTopo on (the list scrolls); never cut silently
    std::vector<const std::pair<bool, std::wstring>*> ordem;
    for (int pass = 0; pass < 2; pass++)
        for (const auto& v : gVerif)
            if (v.first == (pass == 1)) ordem.push_back(&v);
    gVerifTopo = std::clamp(gVerifTopo, 0, std::max(0, (int)ordem.size() - 1));
    int mostrados = 0;
    for (size_t i = gVerifTopo; i < ordem.size(); i++)
    {
        const auto& v = *ordem[i];
        const float th = std::max(22.f, Fluent::Altura(v.second, pw - 80, 14));
        const float rh = th + 24;
        if (y + rh > H - 64 && mostrados > 0) break;
        Ret(px, y, pw, rh, 4, Fluent::Cartao(), Fluent::Borda());
        Icone(v.first ? 0xE73E : 0xE7BA, px + 14, y, 14, v.first ? Fluent::Ok() : Fluent::AvisoIc(), 32, rh);
        Txt(v.second, px + 56, y + 12, pw - 72, th, 14, Fluent::NORMAL, TxPri(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
        y += rh + 4;
        mostrados++;
    }
    gVerifVisiveis = std::max(1, mostrados);
    if (gVerifTopo > 0 || gVerifTopo + mostrados < (int)ordem.size())
    {
        wchar_t b[160];
        swprintf(b, 160, T(L"%d a %d de %d itens · role com a roda do mouse ou Page Up / Page Down", L"%d to %d of %d items · scroll with the mouse wheel or Page Up / Page Down"),
                 gVerifTopo + 1, gVerifTopo + mostrados, (int)ordem.size());
        Txt(b, px, y, pw, 22, 13, Fluent::NORMAL, TxSec());
    }
}

void PaginaSobre(float px, float pw, float y, float)
{
    Ret(px, y, pw, 110, 8, Fluent::Cartao(), Fluent::Borda());
    Fluent::Grad(px + 20, y + 23, 64, 64, 12, Fluent::C(0xAA7DFF), Fluent::C(0xFFA032));
    Icone(0xE7FC, px + 20, y + 23, 26, Fluent::C(0xFFFFFF), 64);
    Txt(L"Pokémon Alola PC", px + 104, y + 22, pw - 124, 30, 20, Fluent::SEMI, TxPri(), DWRITE_TEXT_ALIGNMENT_LEADING, &Fluent::gFonteD);
    Txt(std::wstring(T(L"Versão ", L"Version ")) + kVersao + L" · " PORTE_CANAL_W, px + 104, y + 52, pw - 124, 20, 13, Fluent::NORMAL, TxSec());
    Txt(T(L"Projeto não oficial e sem fins lucrativos. Não traz nada do jogo: você usa a sua ROM.",
          L"Unofficial, non-profit project. Nothing from the game comes with it: you use your own ROM."),
        px + 104, y + 74, pw - 124, 20, 13, Fluent::NORMAL, TxSec());
    y += 124;
    auto linha = [&](wchar_t ic, const std::wstring& tit, const std::wstring& sub, float h = 68) {
        Ret(px, y, pw, h, 4, Fluent::Cartao(), Fluent::Borda());
        Icone(ic, px + 16, y, 16, TxPri(), 32, h);
        Txt(tit, px + 62, y + h / 2 - 21, pw - 260, 22, 14, Fluent::NORMAL, TxPri());
        Txt(sub, px + 62, y + h / 2 + 1, pw - 260, 20, 12, Fluent::NORMAL, TxSec());
    };
    linha(0xE8B7, T(L"Pasta de dados", L"Data folder"), T(L"Saves, configurações, estados salvos, capturas e logs", L"Saves, settings, save states, screenshots and logs"));
    Botao(px + pw - 136, y + 17, 120, 34, T(L"Abrir", L"Open"), false, 83);
    y += 72;
    linha(0xE774, T(L"Código-fonte e avisos de problemas", L"Source code and bug reports"), L"github.com/1iokjamfdjoiasd/AlolaHawaiCpp");
    Botao(px + pw - 136, y + 17, 120, 34, L"GitHub", false, 82, 0xE8A7);
    y += 72;
    linha(0xE7BE, T(L"Créditos", L"Credits"), T(L"Núcleo: Azahar (GPLv2+). Compilador incluído: GCC / MinGW-w64. Fontes: Segoe UI (Windows).",
                                                 L"Core: Azahar (GPLv2+). Bundled compiler: GCC / MinGW-w64. Fonts: Segoe UI (Windows)."));
}

// (v0.6) a row of Windows Settings: icon, title, subtitle; the control goes on the right
void LinhaConfig(float px, float pw, float y, wchar_t ic, const std::wstring& tit, const std::wstring& sub, float reserva = 400, float h = 68)
{
    Ret(px, y, pw, h, 4, Fluent::Cartao(), Fluent::Borda());
    Icone(ic, px + 16, y, 16, TxPri(), 32, h);
    const bool duas = Fluent::Largura(sub, 12) > pw - reserva;   // (22/12) the privacy sentence was cut in all the languages: two lines
    Txt(tit, px + 62, y + h / 2 - (duas ? 29 : 21), pw - reserva, 22, 14, Fluent::NORMAL, TxPri());
    if (duas) Txt(sub, px + 62, y + h / 2 - 6, pw - reserva, 34, 12, Fluent::NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
    else Txt(sub, px + 62, y + h / 2 + 1, pw - reserva, 20, 12, Fluent::NORMAL, TxSec());
}
// a segmented choice (the options side by side, the chosen one in the accent colour), right-aligned at xr
void Segmento(float xr, float y, const std::vector<std::wstring>& ops, int sel, int idBase)
{
    float tot = 0;
    std::vector<float> ws;
    for (const auto& o : ops) { ws.push_back(Fluent::Largura(o, 14) + 28); tot += ws.back(); }
    float x = xr - tot;
    Ret(x - 2, y - 2, tot + 4, 36, 6, Fluent::Controle(), Fluent::BordaClara());
    for (size_t i = 0; i < ops.size(); i++)
    {
        const bool s = (int)i == sel, hv = Fluent::gHover == idBase + (int)i;
        if (s) Ret(x, y, ws[i], 32, 4, Fluent::gAcc);
        else if (hv) Ret(x, y, ws[i], 32, 4, Fluent::SutilHv());
        Txt(ops[i], x, y, ws[i], 32, 14, Fluent::NORMAL, s ? Fluent::gAccTexto : TxPri(), DWRITE_TEXT_ALIGNMENT_CENTER);
        Regiao(x, y, ws[i], 32, idBase + (int)i);
        x += ws[i];
    }
}

bool SobRL() { return Jogos::SobRecompLauncher() || Existe(gDir + L"recompdata"); }

void PaginaAtualizacoes(float px, float pw, float y, float)
{
    // the state, as Windows Update shows it
    const bool rl = SobRL();
    const bool nova = !gNovaVersao.empty();
    Ret(px, y, pw, 120, 8, Fluent::Cartao(), Fluent::Borda());
    const Cor ic = nova ? Fluent::gAcc : gChecagem == 3 ? Fluent::AvisoIc() : gChecagem == 2 ? Fluent::Ok() : TxSec();
    Ret(px + 24, y + 30, 60, 60, 30, Fluent::Sutil());
    Icone(nova ? 0xE896 : gChecagem == 3 ? 0xE7BA : gChecagem == 2 ? 0xE73E : 0xE895, px + 24, y + 30, 24, ic, 60);
    std::wstring tit, sub;
    if (rl) { tit = T(L"Atualizado pelo RecompLauncher", L"Updated by RecompLauncher"); sub = T(L"Esta instalação recebe as versões novas pelo RecompLauncher.", L"This install gets new versions through RecompLauncher."); }
    else if (nova) { tit = std::wstring(T(L"Versão nova disponível: ", L"New version available: ")) + gNovaVersao; sub = gBaixando ? gStatus : std::wstring(T(L"O instalador abre, baixa a versão nova, faz backup dos saves e troca os arquivos. No fim, clique em Abrir o launcher.", L"The installer opens, downloads the new version, backs up the saves and replaces the files. At the end, click Open the launcher.")); }
    else if (gChecagem == 1) { tit = T(L"Procurando atualizações…", L"Looking for updates…"); sub = T(L"Consultando as versões publicadas no GitHub.", L"Asking GitHub for the published versions."); }
    else if (gChecagem == 2) { tit = T(L"Você tem a versão mais recente", L"You're up to date"); sub = std::wstring(T(L"Última verificação: hoje, ", L"Last checked: today, ")) + gChecagemHora; }
    else if (gChecagem == 3) { tit = T(L"Não consegui procurar atualizações", L"Could not look for updates"); sub = T(L"O GitHub não respondeu. Confira a internet e tente de novo.", L"GitHub did not answer. Check your connection and try again."); }
    else { tit = T(L"Procure atualizações", L"Look for updates"); sub = T(L"Ainda não procurei nesta sessão.", L"Not checked yet in this session."); }
    Txt(tit, px + 104, y + 28, pw - 340, 30, 18, Fluent::SEMI, TxPri(), DWRITE_TEXT_ALIGNMENT_LEADING, &Fluent::gFonteD);
    Txt(sub, px + 104, y + 62, pw - 340, 22, 13, Fluent::NORMAL, TxSec());
    if (!rl)
    {
        if (nova) Botao(px + pw - 196, y + 42, 176, 36, T(L"Baixar e instalar", L"Download and install"), true, 33, 0, !gBaixando);
        else Botao(px + pw - 216, y + 42, 196, 36, T(L"Procurar atualizações", L"Check for updates"), true, 84, 0, gChecagem != 1);
    }
    y += 134;
    LinhaConfig(px, pw, y, 0xE946, T(L"Versão instalada", L"Installed version"), std::wstring(kVersao) + L" · " PORTE_CANAL_W);
    Txt(T(L"O jogo, o launcher e o instalador têm sempre a mesma versão", L"The game, the launcher and the installer always share one version"),
        px + pw - 500, y, 480, 68, 12, Fluent::NORMAL, TxTer(), DWRITE_TEXT_ALIGNMENT_TRAILING);
    y += 72;
    LinhaConfig(px, pw, y, 0xE895, T(L"Procurar ao abrir o launcher", L"Look for updates when the launcher opens"),
                T(L"Só consulta se existe versão nova: nada sobre você é enviado.", L"It only asks whether a newer version exists: nothing about you is sent."));
    Txt(gChecarAoAbrir ? T(L"Ligado", L"On") : T(L"Desligado", L"Off"), px + pw - 170, y, 90, 68, 14, Fluent::NORMAL, TxPri(), DWRITE_TEXT_ALIGNMENT_TRAILING);
    Fluent::Chave(px + pw - 64, y + 24, gChecarAoAbrir, 85);
    y += 72;
    LinhaConfig(px, pw, y, 0xE8A5, T(L"Notas das versões", L"Release notes"), T(L"O que mudou em cada versão, no GitHub", L"What changed in each version, on GitHub"));
    Botao(px + pw - 136, y + 17, 120, 34, T(L"Abrir", L"Open"), false, 86, 0xE8A7);
    y += 72;
    LinhaConfig(px, pw, y, 0xE896, T(L"Atualizar à mão", L"Update by hand"),
                T(L"Baixe o zip da versão nova, extraia e abra o Instalador.exe: ele acha esta instalação sozinho.",
                  L"Download the new version's zip, extract it and open Instalador.exe: it finds this install by itself."), 80);
}

void PaginaConfig(float px, float pw, float y, float)
{
    Txt(T(L"Aparência", L"Appearance"), px, y, pw, 22, 14, Fluent::SEMI, TxPri());
    y += 30;
    LinhaConfig(px, pw, y, 0xE790, T(L"Tema", L"Theme"), T(L"Claro, escuro ou o mesmo do Windows", L"Light, dark or the same as Windows"));
    Segmento(px + pw - 16, y + 18, { T(L"Sistema", L"System"), T(L"Claro", L"Light"), T(L"Escuro", L"Dark") }, gTema, 90);
    y += 72;
    LinhaConfig(px, pw, y, 0xE775, T(L"Idioma", L"Language"), T(L"Vale também para o jogo e o instalador", L"Also used by the game and the installer"));
    Botao(px + pw - 186, y + 17, 170, 34, Idiomas::kNome[gLang], false, 93, 0xE70D);   // (opens the list)
    y += 86;
    Txt(T(L"Ao jogar", L"When playing"), px, y, pw, 22, 14, Fluent::SEMI, TxPri());
    y += 30;
    LinhaConfig(px, pw, y, 0xE768, T(L"Fechar o launcher ao abrir um jogo", L"Close the launcher when a game starts"),
                T(L"Desligado: o launcher só minimiza e fica na barra de tarefas", L"Off: the launcher is only minimized and stays on the taskbar"));
    Txt(gFecharAoJogar ? T(L"Ligado", L"On") : T(L"Desligado", L"Off"), px + pw - 170, y, 90, 68, 14, Fluent::NORMAL, TxPri(), DWRITE_TEXT_ALIGNMENT_TRAILING);
    Fluent::Chave(px + pw - 64, y + 24, gFecharAoJogar, 95);
    y += 86;
    Txt(T(L"Privacidade", L"Privacy"), px, y, pw, 22, 14, Fluent::SEMI, TxPri());
    y += 30;
    LinhaConfig(px, pw, y, 0xE9D9, T(L"Dados anônimos", L"Anonymous data"),
                T(L"Só a versão, qual jogo e se ele está na 1.0 ou na 1.2, no máximo uma vez por dia. Nada pessoal.",
                  L"Only the version, which game and whether it runs as 1.0 or 1.2, at most once a day. Nothing personal."));
    Txt(gTele == 1 ? T(L"Ligado", L"On") : T(L"Desligado", L"Off"), px + pw - 170, y, 90, 68, 14, Fluent::NORMAL, TxPri(), DWRITE_TEXT_ALIGNMENT_TRAILING);
    Fluent::Chave(px + pw - 64, y + 24, gTele == 1, 30);
}

// what the balloon says over a text that ends in "…"
const wchar_t* ExplicaReticencias(const std::wstring& s)
{
    if (s == Tr((EN() ? kBtEn : kBtPt)[BT_ROM]))
        return T(L"Escolhe a ROM do jogo no seu PC (.3ds, descriptografada) e joga direto dela, sem instalar.",
                 L"Choose the game's ROM on your PC (.3ds, decrypted) and play straight from it, without installing.");
    if (s == Tr((EN() ? kBtEn : kBtPt)[BT_INSTALAR]))
        return T(L"Abre o instalador: ele instala o jogo a partir da sua ROM e prepara tudo para este PC (roda mais rápido do que abrir a ROM).",
                 L"Opens the installer: it installs the game from your ROM and prepares it for this PC (runs faster than opening the ROM).");
    return T(L"Em andamento: espere terminar.", L"In progress: wait for it to finish.");
}
void Desenha(float W, float H)
{
    Fluent::gExplica = ExplicaReticencias;
    using namespace Fluent;
    gAlvos.clear();
    gCortados.clear();
    gDicaIcone.clear();
    if (gMica) RT->Clear(D2D1::ColorF(0, 0, 0, 0));
    else RT->Clear(F(Fundo()));
    RT->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    // the pages (over the Mica)
    const float navW = 280;
    float y = 16;
    Grad(18, y + 4, 36, 36, 8, C(0xAA7DFF), C(0xFFA032));
    Icone(0xE7FC, 18, y + 4, 16, C(0xFFFFFF), 36);
    Txt(L"Pokémon Alola PC", 64, y, navW - 70, 24, 14, SEMI, TxPri());
    Txt(std::wstring(kVersao) + L" · " PORTE_CANAL_W, 64, y + 22, navW - 70, 20, 12, NORMAL, TxSec());
    y += 64;
    // (0.9) nine pages: Novidades, Mods and Capturas right after Jogos (their numbers 6-8 keep the old ones as they were);
    // ten with Shaders (9), between Atualizações and Verificar instalação
    static const wchar_t kIc[10] = { 0xE7FC, 0xE81C, 0xE895, 0xE9D9, 0xE713, 0xE946, 0xE789, 0xEA86, 0xE722, 0xEC4A };
    static const wchar_t* kTitPt[10] = { L"Jogos", L"Saves e backups", L"Atualizações", L"Verificar instalação", L"Configurações", L"Sobre",
                                         L"Novidades", L"Mods", L"Capturas", L"Shaders" };
    static const wchar_t* kTitEn[10] = { L"Games", L"Saves and backups", L"Updates", L"Check installation", L"Settings", L"About",
                                         L"What's new", L"Mods", L"Screenshots", L"Shaders" };
    static const int kOrdem[10] = { 0, 6, 7, 8, 1, 2, 9, 3, 4, 5 };
    for (int o = 0; o < 10; o++)
    {
        const int i = kOrdem[o];
        const bool s = i == gNav, hv = gHover == 60 + i;
        if (s || hv) Ret(8, y, navW - 16, 38, 4, s ? Sutil() : SutilHv());
        if (s) Ret(8, y + 11, 3, 16, 1.5f, gAcc);
        Icone(kIc[i], 22, y, 15, TxPri(), 38);
        Txt(Tr((EN() ? kTitEn : kTitPt)[i]), 60, y, navW - 100, 38, 14, NORMAL, TxPri());
        if (i == 2 && !gNovaVersao.empty()) Ret(navW - 36, y + 15, 8, 8, 4, gAcc);   // (a new version: a dot, like Windows Update)
        if (i == 9 && (Shaders::DriverMudou() || Shaders::Rodando())) Ret(navW - 36, y + 15, 8, 8, 4, Shaders::Rodando() ? gAcc : Fluent::AvisoIc());
        Regiao(8, y, navW - 16, 38, 60 + i);
        y += 42;
        if (i == 3 || i == 8) y += 10;   // (small gaps: after the game pages, before Settings / About)
    }

    // the content layer (rounded top-left corner, like Windows Settings)
    Ret(navW, 0, W - navW + 20, H + 20, 8, Camada(), BordaClara());
    const float px = navW + 36, pw = W - navW - 72;
    Txt(Tr((EN() ? kTitEn : kTitPt)[gNav]), px, 26, pw, 44, 28, SEMI, TxPri(), DWRITE_TEXT_ALIGNMENT_LEADING, &gFonteD);
    const float y0 = 86;
    if (gNav == 0) PaginaJogos(px, pw, y0, H);
    else if (gNav == 1) PaginaSaves(px, pw, y0, H);
    else if (gNav == 2) PaginaAtualizacoes(px, pw, y0, H);
    else if (gNav == 3) PaginaVerificar(px, pw, y0, H);
    else if (gNav == 4) PaginaConfig(px, pw, y0, H);
    else if (gNav == 6) Extras::PaginaNovidades(px, pw, y0, H);
    else if (gNav == 7) Extras::PaginaMods(px, pw, y0, H);
    else if (gNav == 8) Extras::PaginaCapturas(px, pw, y0, H);
    else if (gNav == 9) Shaders::Pagina(px, pw, y0, H);
    else PaginaSobre(px, pw, y0, H);

    // the status line (what just happened), or the hint
    const bool statusNoAviso = gNav == 0 && gBaixando && !gNovaVersao.empty() && !gAvisoFechado;
    const std::wstring dica = !gDicaIcone.empty() ? gDicaIcone : !gStatus.empty() && !statusNoAviso ? gStatus
        : gNav == 0 ? std::wstring(T(L"Enter joga  ·  setas escolhem  ·  duplo clique no jogo joga  ·  Esc no jogo abre o menu",
                                     L"Enter plays  ·  arrows choose  ·  double-click a game to play  ·  Esc in game opens the menu"))
                    : std::wstring();
    Txt(dica, px, H - 36, pw, 24, 12, NORMAL, gStatus.empty() || statusNoAviso ? TxTer() : TxSec());

    // the data question (asked once): a Windows 11 dialog over a dimmed window
    if (gPergunta)
    {
        gAlvos.clear();
        gCortados.clear();   // (what is under the dialog does not answer)
        Ret(0, 0, W, H, 0, C(0x000000, gEscuro ? 0.45f : 0.3f));
        const float dw = std::min(540.f, W - 64), dh = 286;
        const float dx = (W - dw) / 2, dy = (H - dh) / 2;
        Ret(dx, dy, dw, dh, 8, gEscuro ? C(0x2B2B2B) : C(0xFFFFFF), gEscuro ? C(0xFFFFFF, 0.09f) : C(0x000000, 0.1f));
        Txt(T(L"Dados anônimos", L"Anonymous data"), dx + 24, dy + 22, dw - 48, 30, 20, SEMI, TxPri(), DWRITE_TEXT_ALIGNMENT_LEADING, &gFonteD);
        Txt(T(L"Gostaria de mandar dados anônimos? Isso ajuda a descobrir se tudo está funcionando conforme planejado. "
              L"Isso ocorre apenas com seu consentimento.",
              L"Would you like to send anonymous data? It helps find out whether everything is working as planned. "
              L"This only happens with your consent."),
            dx + 24, dy + 64, dw - 48, 70, 14, NORMAL, TxPri(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
        Txt(T(L"Enviado ao abrir um jogo, no máximo uma vez por dia: só a versão, qual dos quatro jogos e se ele está na 1.0 ou na 1.2. Nada pessoal. "
              L"Dá para mudar depois em Configurações.",
              L"Sent when a game starts, at most once a day: only the version, which of the four games and whether it runs as 1.0 or 1.2. Nothing personal. "
              L"You can change it later in Settings."),
            dx + 24, dy + 136, dw - 48, 60, 12, NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
        const float fy = dy + dh - 80;
        RT->PushAxisAlignedClip(D2D1::RectF(dx + 1, fy, dx + dw - 1, dy + dh - 1), D2D1_ANTIALIAS_MODE_ALIASED);
        Ret(dx + 1, fy - 10, dw - 2, 90, 7, gEscuro ? C(0x202020) : C(0xF3F3F3));
        RT->PopAxisAlignedClip();
        Ret(dx + 1, fy, dw - 2, 1, 0, BordaClara());
        const float bw = (dw - 48 - 8) / 2;
        Botao(dx + 24, fy + 24, bw, 34, T(L"Sim", L"Yes"), true, 20);
        Botao(dx + 24 + bw + 8, fy + 24, bw, 34, T(L"Não", L"No"), false, 21);
    }
    Balao(W, H);   // (22/12) the whole text of what is cut under the mouse
}

void Pintar(HWND w)
{
    if (!gAlvoJanela)
    {
        RECT rc;
        GetClientRect(w, &rc);
        const D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), gDpi, gDpi);
        if (FAILED(Fluent::gD2->CreateHwndRenderTarget(p, D2D1::HwndRenderTargetProperties(w, D2D1::SizeU(rc.right, rc.bottom)), &gAlvoJanela)))
            return;
    }
    gAlvoJanela->SetDpi(gDpi, gDpi);
    Fluent::RT = gAlvoJanela;
    const D2D1_SIZE_F sz = gAlvoJanela->GetSize();
    gAlvoJanela->BeginDraw();
    Desenha(sz.width, sz.height);
    if (const HRESULT r = gAlvoJanela->EndDraw(); FAILED(r))   // (the driver restarted...: a new one, and what was made for the old one goes with it)
    {
        Extras::EsqueceMiniaturas();
        gAlvoJanela->Release();
        gAlvoJanela = nullptr;
        if (r == (HRESULT)D2DERR_RECREATE_TARGET) InvalidateRect(w, nullptr, FALSE);
    }
}

int Acerto(int x, int y)
{
    const float k = 96.f / gDpi;
    return Fluent::Acerta(x * k, y * k);
}

// (v0.6) the theme chosen in Settings over the one of Windows
void AplicaTema(HWND w)
{
    Fluent::LeTema();
    if (gTema == 1) Fluent::gEscuro = false;
    else if (gTema == 2) Fluent::gEscuro = true;
    Fluent::AplicaJanela(w);
}
// (v0.6) the language is the game's (config.ini idioma=: idiomas.h): the game and the installer follow it
void GravaIdioma(int lang)
{
    const std::string linha = "idioma=" + std::to_string(lang);
    const std::wstring p = AppData() + L"config.ini";
    std::vector<std::string> linhas;
    bool achou = false;
    {
        std::ifstream f(p.c_str(), std::ios::binary);
        if (!f && Existe(p)) return;   // (v0.7, Astra L05) there but unreadable (the game writing it?): the other options are never cut
        for (std::string l; std::getline(f, l);)
        {
            if (!l.empty() && l.back() == 13) l.pop_back();
            if (l.rfind("idioma=", 0) == 0) { l = linha; achou = true; }
            linhas.push_back(l);
        }
        if (f.bad()) return;
    }
    if (!achou) linhas.push_back(linha);
    SHCreateDirectoryExW(nullptr, SemBarra(AppData()).c_str(), nullptr);
    const std::wstring tmp = p + L".launcher.tmp";
    {
        std::ofstream f(tmp.c_str(), std::ios::binary);
        for (const auto& l : linhas) f << l << (char)10;
        if (!f.good()) { f.close(); DeleteFileW(tmp.c_str()); return; }
    }
    if (!MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp.c_str());
}
// Configurações > Idioma: the fifteen languages, each with its own name
void EscolheIdioma(HWND w)
{
    HMENU m = CreatePopupMenu();
    for (int i = 0; i < Idiomas::N; i++) AppendMenuW(m, MF_STRING | (i == gLang ? MF_CHECKED : 0), 1 + i, Idiomas::kNome[i]);
    POINT p;
    GetCursorPos(&p);
    const int r = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_NONOTIFY, p.x, p.y, 0, w, nullptr);
    DestroyMenu(m);
    if (r <= 0 || r - 1 == gLang) return;
    gLang = r - 1;
    Fluent::gLocal = Idiomas::Local(gLang);
    GravaIdioma(gLang);
}
void ProcuraAtualizacao(HWND w)
{
    if (gChecagem == 1) return;
    gChecagem = 1;
    if (HANDLE t = CreateThread(nullptr, 0, ChecaAtualizacao, w, 0, nullptr)) CloseHandle(t);
    else gChecagem = 3;
}

LRESULT CALLBACK Proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m)
    {
    case WM_CREATE:
        AplicaTema(w);
        return 0;
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        BeginPaint(w, &ps);
        Pintar(w);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_DPICHANGED:
    {
        RECT r = *(const RECT*)lp;
        gDpi = Fluent::CabeNaTela(r, HIWORD(wp), 960, 660, false);
        gS = gDpi / 96.f;
        SetWindowPos(w, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_SIZE:
        if (gAlvoJanela) gAlvoJanela->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_GETMINMAXINFO:
    {
        auto* mi = (MINMAXINFO*)lp;
        mi->ptMinTrackSize = { MulDiv(960, (int)gDpi, 96), MulDiv(660, (int)gDpi, 96) };
        return 0;
    }
    case WM_SETTINGCHANGE:   // the Windows theme / accent changed
        if (lp && lstrcmpW((LPCWSTR)lp, L"ImmersiveColorSet") == 0) { AplicaTema(w); InvalidateRect(w, nullptr, FALSE); }
        return 0;
    case WM_MOUSEMOVE:
    {
        const int h = Acerto(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        const bool balao = Fluent::MouseEm(GET_X_LPARAM(lp) * 96.f / gDpi, GET_Y_LPARAM(lp) * 96.f / gDpi);
        if (h != gHover || balao) { gHover = h; InvalidateRect(w, nullptr, FALSE); }
        TRACKMOUSEEVENT t { sizeof(t), TME_LEAVE, w, 0 };
        static const bool semSaida = getenv("LAUNCHER_SEM_SAIDA") != nullptr;   // (test aid: mouse messages with the real cursor elsewhere)
        if (!semSaida) TrackMouseEvent(&t);
        return 0;
    }
    case WM_MOUSELEAVE: gHover = -1; Fluent::MouseEm(-1, -1); Fluent::gPress = -1; InvalidateRect(w, nullptr, FALSE); return 0;
    case WM_LBUTTONDOWN:
        Fluent::gPress = Acerto(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        SetCapture(w);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP:
    {
        ReleaseCapture();
        const int h = Acerto(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        const int p = Fluent::gPress;
        Fluent::gPress = -1;
        InvalidateRect(w, nullptr, FALSE);
        if (h < 0 || h != p) return 0;   // (Windows buttons act on release, over the same button)
        if (h >= 0 && h < 4) { gSel = h; gStatus.clear(); }
        else if (h == 20 || h == 21)   // (02/12) the answer
        {
            const int antes = gTele;
            gTele = h == 20 ? 1 : 0;
            gPergunta = false;
            gHover = -1;
            if (!TeleSalvar())   // (v0.6.1, Astra L01) never a "saved" that was not
            {
                gTele = antes;
                Status(w, T(L"Não consegui salvar a sua escolha (pasta de dados sem permissão?). Tente de novo em Configurações.",
                            L"Could not save your choice (data folder without permission?). Try again in Settings."));
            }
            else Status(w, gTele == 1 ? T(L"Obrigado! Dados anônimos ligados (dá para mudar em Configurações).", L"Thank you! Anonymous data on (you can change it in Settings).")
                                      : T(L"Dados anônimos desligados: nada é enviado.", L"Anonymous data off: nothing is sent."));
            if (gQuedaPendente) gPainel = 2;   // (03/12) then the crash report, if the last session did not end well
        }
        else if (h == 30)   // the switch in Settings
        {
            const int antes = gTele;
            gTele = gTele == 1 ? 0 : 1;
            if (!TeleSalvar())
            {
                gTele = antes;
                Status(w, T(L"Não consegui salvar a sua escolha (pasta de dados sem permissão?): nada mudou.",
                            L"Could not save your choice (data folder without permission?): nothing changed."));
            }
            else Status(w, gTele == 1 ? T(L"Dados anônimos ligados.", L"Anonymous data on.") : T(L"Dados anônimos desligados: nada é enviado.", L"Anonymous data off: nothing is sent."));
        }
        else if (h == 33) PedeAtualizacao(w);
        else if (h == 34) gAvisoFechado = true;
        else if (h >= 40 && h < 48) { gHover = -1; RestauraBackup(w, gBackupTopo + h - 40); CarregaBackups(); }
        else if (h == 50 || h == 51)
        {
            gPainel = 0;
            gHover = -1;
            // (04/12, v0.3, Astra 6ª #39) "Agora não" consumes the notice; "Salvar relatório" only when the zip was made
            if (h == 51 || GeraRelatorio(w)) MarcaSessaoVista();
            else gPainel = 2;
        }
        else if (h >= 60 && h < 70) { gStatus.clear(); IrPara(w, h - 60); }
        // (0.9) Shaders
        else if (h >= 500 && h < 504) Shaders::Precompilar(w, h - 500);
        else if (h >= 510 && h < 514) Shaders::Exportar(w, h - 510);
        else if (h >= 520 && h < 524) Shaders::Importar(w, h - 520);
        else if (h >= 530 && h < 534) Shaders::Limpar(w, h - 530);
        else if (h == 540) { SHCreateDirectoryExW(nullptr, SemBarra(Shaders::Pasta()).c_str(), nullptr); ShellExecuteW(w, L"open", Shaders::Pasta().c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
        else if (h == 541) { if (gNav == 0) IrPara(w, 9); Shaders::PrecompilarTodos(w); }
        else if (h == 542) Shaders::Parar(w);
        else if (h == 543) Shaders::gAvisoFechado = true;
        // (0.9) Mods, Capturas, Novidades
        else if (h >= 110 && h < 114) { gSel = h - 110; Extras::gModsTopo = 0; Extras::CarregaMods(); }
        else if (h >= 120 && h < 160) Extras::AlternaMod(w, Extras::gModsTopo + h - 120);
        else if (h >= 160 && h < 200) Extras::MoveMod(Extras::gModsTopo + h - 160, -1);
        else if (h >= 200 && h < 240) Extras::MoveMod(Extras::gModsTopo + h - 200, +1);
        else if (h == 240)
        {
            const std::wstring d = Extras::LibDir();
            SHCreateDirectoryExW(nullptr, SemBarra(d).c_str(), nullptr);
            ShellExecuteW(w, L"open", d.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        else if (h == 241) { Extras::CarregaMods(); Status(w, T(L"Lista de mods lida de novo.", L"Mods list read again.")); }
        else if (h >= 300 && h < 330)
        {
            const int i = Extras::gFotosPag * Extras::gFotosPorPag + h - 300;
            if (i < (int)Extras::gFotos.size()) ShellExecuteW(w, L"open", (Extras::PastaFotos() + Extras::gFotos[i].arq).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        else if (h == 330) { SHCreateDirectoryExW(nullptr, SemBarra(Extras::PastaFotos()).c_str(), nullptr); ShellExecuteW(w, L"open", Extras::PastaFotos().c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
        else if (h == 331 || h == 332) Extras::gFotosPag = std::max(0, Extras::gFotosPag + (h == 331 ? -1 : 1));
        else if (h >= 400 && h < 420) { const size_t i = (size_t)(h - 400); if (i < Extras::gAnuncios.size()) ShellExecuteW(w, L"open", Extras::gAnuncios[i].url.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
        else if (h == 420) ShellExecuteW(w, L"open", L"https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp/discussions", nullptr, nullptr, SW_SHOWNORMAL);
        else if (h == 421 && !Extras::gNotasUrl.empty()) ShellExecuteW(w, L"open", Extras::gNotasUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        else if (h == 422) Extras::BuscaNovidades(w, true);
        else if (h >= 70 && h < 74) { gSel = h - 70; gBackupTopo = 0; CarregaBackups(); }
        else if (h == 80) { Atualizar(); gVerif = VerificarItens(); gVerifTopo = 0; Status(w, T(L"Instalação verificada.", L"Install checked.")); }
        else if (h == 81)
        {
            const std::wstring d = BackupDir(gCards[gSel].jogo);
            SHCreateDirectoryExW(nullptr, SemBarra(d).c_str(), nullptr);
            ShellExecuteW(w, L"open", d.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        else if (h == 82) ShellExecuteW(w, L"open", L"https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp", nullptr, nullptr, SW_SHOWNORMAL);
        else if (h == 83) { SHCreateDirectoryExW(nullptr, SemBarra(AppData()).c_str(), nullptr); ShellExecuteW(w, L"open", AppData().c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
        else if (h == 84) ProcuraAtualizacao(w);
        else if (h == 85) { gChecarAoAbrir = !gChecarAoAbrir; Salvar(); }
        else if (h == 86) ShellExecuteW(w, L"open", L"https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp/releases", nullptr, nullptr, SW_SHOWNORMAL);
        else if (h >= 90 && h <= 92) { gTema = h - 90; Salvar(); AplicaTema(w); }
        else if (h == 93) EscolheIdioma(w);
        else if (h == 95) { gFecharAoJogar = !gFecharAoJogar; Salvar(); }
        else if (h >= 10 && h < 20) Acao(w, h - 10);
        if (IsWindow(w)) InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_GPU:   // (0.9) the graphics card was asked (Vulkan, in the background): the shaders' state can be told now
        Shaders::gGpuPronto = true;
        Shaders::Carrega();
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_TIMER:
        if (wp == 7) { Shaders::LeProgresso(); InvalidateRect(w, nullptr, FALSE); }
        return 0;
    case WM_PRECOMP_FIM:   // (0.9) the hidden game of the precompile closed
        Shaders::Terminou(w, (DWORD)wp);
        if (getenv("LAUNCHER_TESTE_ACAO") && !Shaders::Rodando()) { TesteSaida(L"[precompilar] fim"); DestroyWindow(w); return 0; }
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_NOVIDADES:   // (0.9) the GitHub notes / announcements were looked at (in the background)
        Extras::gNovBuscando = false;
        Extras::LeCacheNov();
        if (!wp && gNav == 6) Status(w, T(L"Não consegui buscar as novidades agora (sem internet?): mostrando as da última vez.", L"Could not look for the news now (no internet?): showing the last ones."));
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_SEMNOVA:   // (v0.6) the check ended without a new version: 2 up to date, 3 no answer
    {
        gChecagem = (int)wp;
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t b[16];
        swprintf(b, 16, L"%02u:%02u", t.wHour, t.wMinute);
        gChecagemHora = b;
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_ATUALIZACAO:   // (03/12) a newer version was found
        gChecagem = 4;
        if (NovaVersao* n = (NovaVersao*)lp) { gNovaVersao = n->tag; gNovaUrl = n->url; delete n; }
        InvalidateRect(w, nullptr, FALSE);
        if (getenv("LAUNCHER_ATUALIZA_AUTO") && !gNovaUrl.empty()) PedeAtualizacao(w);   // test aid
        return 0;
    case WM_LBUTTONDBLCLK:
    {
        if (gPergunta) return 0;
        const int h = Acerto(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (h >= 0 && h < 4) { gSel = h; Jogar(w); }
        return 0;
    }
    case WM_KEYDOWN:
        if (gPergunta) return 0;   // (02/12) answered with the buttons only
        switch (wp)
        {
        case VK_DOWN: case VK_UP:   // (v0.6) the games are a list
            gSel = (gSel + (wp == VK_DOWN ? 1 : 3)) & 3;
            if (gNav == 1) { gBackupTopo = 0; CarregaBackups(); }
            else if (gNav == 7) { Extras::gModsTopo = 0; Extras::CarregaMods(); }   // (24/12: the mods of one game were turned on in another's list)
            break;
        case VK_RETURN: if (gNav == 0) Jogar(w); return 0;
        case VK_PRIOR: case VK_NEXT:   // (v0.7, Astra L08) the backups / check lists scroll
            if (gNav == 1) gBackupTopo = std::clamp(gBackupTopo + (wp == VK_NEXT ? gBackupsVisiveis : -gBackupsVisiveis), 0, std::max(0, (int)gBackups.size() - 1));
            else if (gNav == 3) gVerifTopo = std::max(0, gVerifTopo + (wp == VK_NEXT ? gVerifVisiveis : -gVerifVisiveis));
            break;
        case VK_ESCAPE: DestroyWindow(w); return 0;
        default: return 0;
        }
        gStatus.clear();
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL:   // (v0.7, Astra L08) the backups / check lists scroll
    {
        const int d = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1;
        if (gNav == 1) gBackupTopo = std::clamp(gBackupTopo + d, 0, std::max(0, (int)gBackups.size() - 1));
        else if (gNav == 3) gVerifTopo = std::max(0, gVerifTopo + d);
        else if (gNav == 7) Extras::gModsTopo = std::clamp(Extras::gModsTopo + d, 0, std::max(0, (int)Extras::gMods.size() - 1));   // (0.9)
        else if (gNav == 8) Extras::gFotosPag = std::max(0, Extras::gFotosPag + d);
        else return 0;
        gHover = -1;
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE)   // (an install may have finished; v0.7, Astra L07: the page shown too)
        {
            Atualizar();
            if (!gPergunta && gPainel != 2 && !Shaders::Rodando())   // (24/12) the launcher stayed open and the game crashed meanwhile
            {
                LeSessao();
                if (gQuedaPendente) gPainel = 2;
            }
            if (gNav == 1) CarregaBackups();
            if (gNav == 3) gVerif = VerificarItens();
            if (gNav == 7) Extras::CarregaMods();   // (0.9) a mod put in the folder / a screenshot taken meanwhile
            if (gNav == 8) Extras::CarregaFotos();
            if (gNav == 9 || gNav == 0) Shaders::Carrega();   // (0.9) the game may have rebuilt them meanwhile
            InvalidateRect(w, nullptr, FALSE);
        }
        return 0;
    case WM_DESTROY:
        Salvar();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

}   // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t exe[MAX_PATH * 2] = L"";
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    gDir = exe;
    gDir = gDir.substr(0, gDir.find_last_of(L"\\/") + 1);
    // development folder (bin\ inside the port's folder): the installer is next to it
    const std::wstring inst1 = gDir + L"..\\instalador\\instalador.py";
    if (Existe(inst1))
    {
        wchar_t full[MAX_PATH * 2];
        GetFullPathNameW(inst1.c_str(), MAX_PATH * 2, full, nullptr);
        gInstalador = full;
    }

    // installed from a package: the Instalador.exe it came from (the installer writes its path here)
    {
        std::ifstream f((gDir + L"instalador_origem.txt").c_str());
        std::string l;
        if (std::getline(f, l))
        {
            const std::wstring e = Wide(l);
            if (Existe(e)) gInstaladorExe = e;
        }
        // (06/12, v0.4.1) an update brings a newer Instalador.exe into this folder: that one (it finds the package's
        // compiler through instalador_origem.txt)
        // (10/12, v0.6) since the one-zip package, the install folder has its own Instalador.exe with the compiler next
        // to it (also when it was updated by an older launcher, without instalador_origem.txt pointing anywhere)
        if (Existe(gDir + L"Instalador.exe")) gInstaladorExe = gDir + L"Instalador.exe";
    }

    // the cards, in the games' order: Sun, Moon, Ultra Sun, Ultra Moon
    const struct { uint32_t tid; const wchar_t* nome; const wchar_t* reg; COLORREF cor; } kOrdem[] = {
        { 0x00164800, L"Pokémon Sun", L"2016  ·  Solgaleo", RGB(255, 160, 50) },
        { 0x00175E00, L"Pokémon Moon", L"2016  ·  Lunala", RGB(105, 140, 255) },
        { 0x001B5000, L"Pokémon Ultra Sun", L"2017  ·  Necrozma Dusk Mane", RGB(255, 105, 70) },
        { 0x001B5100, L"Pokémon Ultra Moon", L"2017  ·  Necrozma Dawn Wings", RGB(170, 125, 255) },
    };
    for (int i = 0; i < 4; i++)
    {
        gCards[i].jogo = Jogos::Por(0x0004000000000000ull | kOrdem[i].tid);
        gCards[i].nome = kOrdem[i].nome;
        gCards[i].regiao = kOrdem[i].reg;
        gCards[i].cor = kOrdem[i].cor;
    }
    // language: the game's own setting (shared by the four games); never chosen = Windows' (when it is one of the new ones) or English
    gLang = Idiomas::DoSistema();
    {
        wchar_t ad[MAX_PATH * 2] = L"";
        if (GetEnvironmentVariableW(L"APPDATA", ad, MAX_PATH * 2))
        {
            std::ifstream f((std::wstring(ad) + L"\\Pokemon Ultra Moon\\config.ini").c_str());
            for (std::string l; std::getline(f, l);)
                if (l.rfind("idioma=", 0) == 0) gLang = Idiomas::Valido(atoi(l.c_str() + 7));
        }
        if (const char* lg = getenv("LAUNCHER_LANG")) gLang = Idiomas::DaSigla(lg);   // test aid
        Fluent::gLocal = Idiomas::Local(gLang);
    }
    Carregar();
    Atualizar();
    TeleCarregar();
    gPergunta = gTele < 0 || getenv("LAUNCHER_PERGUNTA") != nullptr;   // (02/12) asked once (test aid: always)
    DeleteFileW((gDir + L"Pokemon Alola PC.old.exe").c_str());   // (03/12) the launcher an update replaced (v0.2)
    // (04/12, v0.3) the files the last update replaced; never while another launcher is applying one (Astra 6ª #25)
    // (10/12, v0.6, Astra L2) the lock is TAKEN for the whole recovery / clean-up (before, it was only looked at, and
    // another launcher could start a swap between the look and the clean-up); held by someone else or not taken = skip
    if (HANDLE m = CreateMutexW(nullptr, TRUE, NomeTrava().c_str()))
    {
        if (GetLastError() != ERROR_ALREADY_EXISTS)
        {
            // (07/12, revisão L1) an update cut in the middle is finished / undone first; the folders are kept while
            // something could not be put back
            if (RecuperaTroca())
            {
                std::error_code ec;
                std::filesystem::remove_all(std::filesystem::path(gDir) / kPastaAnterior, ec);
                std::filesystem::remove_all(std::filesystem::path(gDir) / kPastaNova, ec);
            }
            else gTrocaPendente = true;   // (v0.7, Astra I10) kept: the games do not open until it is finished
            ReleaseMutex(m);
        }
        CloseHandle(m);
    }
    // (v0.6) where this install is: the next installer (a new version downloaded by hand) finds it by itself
    if (Existe(gDir + L"jogo") && !Jogos::SobRecompLauncher() && !Existe(gDir + L"recompdata"))
    {
        SHCreateDirectoryExW(nullptr, SemBarra(AppData()).c_str(), nullptr);
        if (FILE* f = _wfopen((AppData() + L"pasta_instalada.txt").c_str(), L"wb"))
        {
            const std::string u = Utf8(SemBarra(gDir)) + "\n";
            fwrite(u.data(), 1, u.size(), f);
            fclose(f);
        }
    }
    // (v0.6) the folders the installer opened a downloaded version in (%TEMP%\AlolaPC_pacote_*): gone once the
    // update is over (one still in use stays for the next time)
    {
        wchar_t tmp[MAX_PATH] = L"";
        GetTempPathW(MAX_PATH, tmp);
        std::error_code ec;
        std::vector<std::filesystem::path> velhos;
        for (auto it = std::filesystem::directory_iterator(tmp, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
        {
            // (v0.7, Astra J02) the exact name the installer gives (AlolaPC_pacote_<pid>_<ticks>[.zip], or one already
            // set aside _apagar), at least 6 h old, its downloader no longer running
            std::wstring n = it->path().filename().wstring();
            if (n.rfind(L"AlolaPC_pacote_", 0) != 0) continue;
            std::wstring r = n.substr(15);
            const bool apagar = r.size() > 7 && r.compare(r.size() - 7, 7, L"_apagar") == 0;
            if (apagar) r.resize(r.size() - 7);
            else if (r.size() > 4 && r.compare(r.size() - 4, 4, L".zip") == 0) r.resize(r.size() - 4);
            const size_t u = r.find(L'_');
            if (u == std::wstring::npos || u == 0 || u + 1 >= r.size() ||
                r.find_first_not_of(L"0123456789", 0) != u || r.find_first_not_of(L"0123456789", u + 1) != std::wstring::npos) continue;
            std::error_code e2;
            const auto t = std::filesystem::last_write_time(it->path(), e2);
            if (e2 || std::filesystem::file_time_type::clock::now() - t < std::chrono::hours(6)) continue;
            if (HANDLE pr = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)_wtoi(r.substr(0, u).c_str())))
            {
                const bool vivo = WaitForSingleObject(pr, 0) == WAIT_TIMEOUT;
                CloseHandle(pr);
                if (vivo) continue;
            }
            velhos.push_back(it->path());
        }
        for (const auto& v : velhos)
        {
            std::error_code e2;
            if (!std::filesystem::is_directory(v, e2)) { DeleteFileW(v.c_str()); continue; }
            // a folder in use (the new version's installer runs from it) cannot be renamed: it stays for the next time
            std::filesystem::path alvo = v;
            if (v.filename().wstring().size() < 7 || v.filename().wstring().compare(v.filename().wstring().size() - 7, 7, L"_apagar") != 0)
            {
                alvo = std::filesystem::path(v.wstring() + L"_apagar");
                if (!MoveFileExW(v.c_str(), alvo.c_str(), 0)) continue;
            }
            std::filesystem::remove_all(alvo, e2);
        }
    }
    LeSessao();   // (03/12) did the last session end well?
    if (gQuedaPendente && !gPergunta) gPainel = 2;
    if (getenv("LAUNCHER_QUEDA")) { gSessaoEstado = getenv("LAUNCHER_QUEDA"); gSessaoQuando = "2026-12-03 14:00:00"; gQuedaPendente = true; gPainel = 2; }   // test aid
    if (const char* nv = getenv("LAUNCHER_NOVA")) gNovaVersao = Wide(nv);   // test aid: the button only

    WNDCLASSEXW wc { sizeof(wc) };
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"PokemonAlolaLauncher";
    RegisterClassExW(&wc);

    if (!Fluent::Iniciar())
    {
        MessageBoxW(nullptr, T(L"Não consegui iniciar o Direct2D do Windows.", L"Could not start Windows' Direct2D."), L"Pokémon Alola PC", MB_ICONERROR);
        return 1;
    }
    gDpi = (float)GetDpiForSystem();
    gS = gDpi / 96.f;
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"Pokémon Alola PC", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             MulDiv(1180, (int)gDpi, 96), MulDiv(780, (int)gDpi, 96), nullptr, nullptr, inst, nullptr);
    {
        RECT r;
        GetWindowRect(w, &r);
        const float d = (float)GetDpiForWindow(w);
        r.right = r.left + MulDiv(1180, (int)d, 96);
        r.bottom = r.top + MulDiv(780, (int)d, 96);
        gDpi = Fluent::CabeNaTela(r, d, 960, 660, true);
        gS = gDpi / 96.f;
        SetWindowPos(w, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    // (21/12, test aid) LAUNCHER_TESTE_PLACA=1: only the question "which card?" (with LAUNCHER_SIM: no window, the
    // recommended card), its answer and the config.ini keys go to LAUNCHER_TESTE_SAIDA; then it quits
    if (getenv("LAUNCHER_TESTE_PLACA"))
    {
        const bool ok = Placa::PerguntaSePreciso(w);
        std::string u, n, p;
        Placa::LeChave("placa_video", &u);
        Placa::LeChave("placa_video_nome", &n);
        const bool perg = Placa::LeChave("placa_video_perguntada", &p);
        TesteSaida(std::wstring(L"[placa de vídeo] abrir o jogo: ") + (ok ? L"sim" : L"cancelado") + L" | placa_video=" + Wide(u) +
                   L" | placa_video_nome=" + Wide(n) + L" | placa_video_perguntada=" + (perg ? Wide(p) : std::wstring(L"(não existe)")));
        DestroyWindow(w);
        return 0;
    }
    // (0.9) the graphics card, for the Shaders page and the new-driver notice: in the background (a picture waits for it)
    if (getenv("LAUNCHER_FOTO")) { Shaders::PerguntaGpu(w); Shaders::gGpuPronto = true; Shaders::Carrega(); }
    else if (HANDLE t = CreateThread(nullptr, 0, Shaders::PerguntaGpu, w, 0, nullptr)) CloseHandle(t);
    if (const char* pg = getenv("LAUNCHER_PAGINA")) IrPara(w, std::clamp(atoi(pg), 0, 9));   // (v0.6 test aid)
    // (0.9) the first time this version opens (after an update, or the first install): the What's new page, once. Not
    // when a crash notice is waiting (it is on the Games page) nor in the test aids
    else if (!getenv("LAUNCHER_FOTO") && !getenv("LAUNCHER_OCULTO") && !gQuedaPendente && gNovidadesVista != PORTE_VERSAO)
    {
        gNovidadesVista = PORTE_VERSAO;
        Salvar();
        IrPara(w, 6);
    }
    else if (!getenv("LAUNCHER_FOTO")) Extras::BuscaNovidades(w, false);   // (keeps the news fresh in the background; at most every 3 h)
    if (const char* foto = getenv("LAUNCHER_FOTO"))   // test aid: draws the (hidden) window into a .bmp and quits
    {
        if (getenv("LAUNCHER_SEL")) gSel = std::clamp(atoi(getenv("LAUNCHER_SEL")), 0, 3);
        if (getenv("LAUNCHER_HOVER")) gHover = atoi(getenv("LAUNCHER_HOVER"));
        if (const char* mo = getenv("LAUNCHER_MOUSE")) sscanf(mo, "%f,%f", &Fluent::gMouseX, &Fluent::gMouseY);   // (22/12) test aid: the balloon
        if (getenv("LAUNCHER_BACKUPS")) AbrePainelBackups(w);   // (03/12) test aid: the restore panel
        if (const char* pc = getenv("LAUNCHER_FOTO_PRECOMP"))   // (0.9) test aid: a precompile running "<game> <phase> <left> <total>"
            sscanf(pc, "%d %d %d %d", &Shaders::gRodando, &Shaders::gFase, &Shaders::gRest, &Shaders::gTotal);
        if (gNav == 1) CarregaBackups();
        RECT cr;
        GetClientRect(w, &cr);
        HDC sdc2 = GetDC(nullptr);
        HDC dc = CreateCompatibleDC(sdc2);
        BITMAPINFO bi {};
        bi.bmiHeader = { sizeof(BITMAPINFOHEADER), cr.right, -cr.bottom, 1, 32, BI_RGB };
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(sdc2, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ ob = SelectObject(dc, bmp);
        {   // (v0.6) the same drawing through a Direct2D target on the bitmap (no Mica in a picture: solid background)
            ID2D1DCRenderTarget* dcrt = nullptr;
            const D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), gDpi, gDpi);
            if (SUCCEEDED(Fluent::gD2->CreateDCRenderTarget(&p, &dcrt)) && SUCCEEDED(dcrt->BindDC(dc, &cr)))
            {
                Fluent::gMica = false;
                Fluent::RT = dcrt;
                dcrt->BeginDraw();
                Desenha(cr.right * 96.f / gDpi, cr.bottom * 96.f / gDpi);
                dcrt->EndDraw();
            }
            if (dcrt) dcrt->Release();
        }
        GdiFlush();
        const DWORD n = (DWORD)cr.right * cr.bottom * 4;
        BITMAPFILEHEADER fh { 0x4D42, (DWORD)(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + n), 0, 0,
                              (DWORD)(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)) };
        if (FILE* f = fopen(foto, "wb"))
        {
            fwrite(&fh, sizeof(fh), 1, f);
            fwrite(&bi.bmiHeader, sizeof(BITMAPINFOHEADER), 1, f);
            fwrite(bits, 1, n, f);
            fclose(f);
        }
        SelectObject(dc, ob);
        DeleteObject(bmp);
        DeleteDC(dc);
        ReleaseDC(nullptr, sdc2);
        DestroyWindow(w);
    }
    else
    {
        if (!getenv("LAUNCHER_OCULTO")) { ShowWindow(w, show); UpdateWindow(w); }   // (test aid: no window on the screen)
        if (const char* a = getenv("LAUNCHER_TESTE_ACAO"))   // (03/12) test aid: one action, then quit
        {
            const std::string ac = a;
            if (ac == "verificar") Verificar(w);
            else if (ac.rfind("restaurar:", 0) == 0) { AbrePainelBackups(w); RestauraBackup(w, atoi(ac.c_str() + 10)); }
            else if (ac == "relatorio") GeraRelatorio(w);
            else if (ac.rfind("jogar:", 0) == 0) { gSel = atoi(ac.c_str() + 6) & 3; Jogar(w); }   // (v0.6) only with LAUNCHER_SIM off-screen
            // (0.9) Shaders (LAUNCHER_TESTE_ZIP = the zip instead of the file dialog); a precompile quits when it ends
            else if (ac.rfind("precompilar:", 0) == 0) { Shaders::Carrega(); if (ac == "precompilar:todos") Shaders::PrecompilarTodos(w); else Shaders::Precompilar(w, atoi(ac.c_str() + 12) & 3); }
            else if (ac.rfind("exportar:", 0) == 0) { Shaders::Carrega(); Shaders::Exportar(w, atoi(ac.c_str() + 9) & 3); }
            else if (ac.rfind("importar:", 0) == 0) { Shaders::Carrega(); Shaders::Importar(w, atoi(ac.c_str() + 9) & 3); }
            else if (ac.rfind("limpar:", 0) == 0) { Shaders::Carrega(); Shaders::Limpar(w, atoi(ac.c_str() + 7) & 3); }
            if (IsWindow(w) && !Shaders::Rodando()) DestroyWindow(w);
        }
        // (03/12) a newer version on GitHub? (in the background; nothing happens without network)
        // (09/12) a folder installed by RecompLauncher (it has its recompdata\) is updated by it, never by this launcher
        // (v0.6) unless turned off in Updates
        if (!getenv("LAUNCHER_SEM_ATUALIZA") && !SobRL() && gChecarAoAbrir) ProcuraAtualizacao(w);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
