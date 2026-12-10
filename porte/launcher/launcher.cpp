// Launcher do Pokémon Alola PC: escolhe um dos quatro jogos de Alola e abre o porte.
// Fica ao lado do PokemonUltraMoon-Recomp.exe (em bin\ ou na pasta instalada). Os jogos instalados
// estão em jogo\<cxi> (nomes de ../jogos.h); um jogo não instalado pode ser aberto pela ROM, e o
// launcher lembra a ROM de cada jogo (launcher.txt ao lado dele).
// Win32 + GDI puro: nada além do Windows (sem Python, sem SDL).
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

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <cwctype>
#include <vector>
#include <string>

#include "../jogos.h"
#include "../versao.h"     // (03/12) the port's version
#include "../atualiza.h"   // (03/12) a newer release on GitHub?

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
    double gb = 0;
    std::wstring rom;   // the ROM remembered for it (when not installed)
    RECT r {};
};

std::wstring gDir;            // the launcher's folder (= the port's exe and jogo\)
std::wstring gInstaladorExe;  // Instalador.exe of the package this was installed from (instalador_origem.txt)
std::wstring gInstalador;     // instalador\instalador.py, when this is the development folder
Card gCards[4];
int gSel = 0;
int gHover = -1;              // 0..3 cards, 10 + button
std::wstring gStatus;
float gS = 1;                 // DPI scale
HFONT fTitulo, fNome, fTexto, fPeq, fBotao;

enum { BT_JOGAR, BT_ROM, BT_INSTALAR, BT_PASTA, BT_N };
RECT gBt[BT_N];
// (23/11) English by default; Portuguese only when the game's menu was set to it (idioma=0 in the game's config.ini)
bool gEN = true;
const wchar_t* T(const wchar_t* pt, const wchar_t* en) { return gEN ? en : pt; }
const wchar_t* kBtPt[BT_N] = { L"Jogar", L"Abrir ROM…", L"Instalar jogo…", L"Pasta do jogo" };
const wchar_t* kBtEn[BT_N] = { L"Play", L"Open ROM…", L"Install game…", L"Game folder" };

// (02/12) anonymous count, ONLY with consent: when a game is started (at most once a day) the launcher fills, in the
// background, the project's Google Form with two answers - the version and which game. Nothing else: no ID, no name,
// no hardware, nothing from the ROM or the saves. Asked once in the launcher; changed any time (top right).
const wchar_t* kVersao = L"" PORTE_VERSAO;   // (03/12) versao.h: one number for the launcher and the game
const wchar_t* kFormUrl = L"https://docs.google.com/forms/d/e/1FAIpQLScbcFpuaVoFVPO8xEZPCNEhJaxjqgdH2bAhaduGyH1B4rqAjQ/formResponse";
const char* kCampoVersao = "entry.1530753237";
const char* kCampoJogo = "entry.1605608381";
int gTele = -1;                  // -1 not asked yet, 0 no, 1 yes
std::string gTeleDia;            // the day of the last count
bool gPergunta = false;          // the question is on the screen
RECT gTeleSim {}, gTeleNao {}, gTeleLink {};
HANDLE gTeleThread = nullptr;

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
}

void Salvar()
{
    std::ofstream f(ConfigPath().c_str());
    if (!f) return;   // (a read-only folder: just not remembered)
    f << "sel=" << gSel << "\n";
    for (const Card& c : gCards)
        if (!c.rom.empty()) f << "rom" << Utf8(c.jogo->sufixo[0] ? c.jogo->sufixo : L"_ultramoon") << "=" << Utf8(c.rom) << "\n";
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

void TeleSalvar()
{
    const std::wstring p = TelePath();
    if (p.empty()) return;
    std::ofstream f(p.c_str());
    if (!f) return;
    f << "# dados anonimos do launcher: consentimento=1 envia (versao e jogo, 1 vez por dia), 0 nao envia.\n";
    f << "consentimento=" << (gTele == 1 ? 1 : 0) << "\n";
    if (!gTeleDia.empty()) f << "dia=" << gTeleDia << "\n";
}

std::string TeleHoje()
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    char b[16];
    snprintf(b, sizeof(b), "%04u-%02u-%02u", t.wYear, t.wMonth, t.wDay);
    return b;
}

std::string UrlEnc(const std::string& s)
{
    std::string o;
    for (unsigned char c : s)
    {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
        else { char b[4]; snprintf(b, sizeof(b), "%%%02X", c); o += b; }
    }
    return o;
}

struct TeleEnvio { std::wstring url; std::string corpo; };

// one POST of the two answers, short timeouts; it runs after the game was started (the launcher waits at most 5 s for
// it on closing)
DWORD WINAPI TeleThread(void* arg)
{
    TeleEnvio* e = (TeleEnvio*)arg;
    DWORD status = 0;
    URL_COMPONENTS u { sizeof(u) };
    wchar_t host[256] = L"", path[2048] = L"";
    u.lpszHostName = host; u.dwHostNameLength = 256;
    u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
    if (WinHttpCrackUrl(e->url.c_str(), 0, 0, &u))
        if (HINTERNET s = WinHttpOpen(L"AlolaHawaiCpp-launcher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0))
        {
            WinHttpSetTimeouts(s, 3000, 3000, 3000, 3000);
            if (HINTERNET c = WinHttpConnect(s, host, u.nPort, 0))
            {
                if (HINTERNET r = WinHttpOpenRequest(c, L"POST", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                     u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0))
                {
                    const wchar_t* h = L"Content-Type: application/x-www-form-urlencoded\r\n";
                    if (WinHttpSendRequest(r, h, (DWORD)-1, (void*)e->corpo.data(), (DWORD)e->corpo.size(), (DWORD)e->corpo.size(), 0) &&
                        WinHttpReceiveResponse(r, nullptr))
                    {
                        DWORD n = sizeof(status);
                        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &n, WINHTTP_NO_HEADER_INDEX);
                    }
                    WinHttpCloseHandle(r);
                }
                WinHttpCloseHandle(c);
            }
            WinHttpCloseHandle(s);
        }
    if (const char* lg = getenv("LAUNCHER_TELE_LOG"))   // test aid: what happened
        if (FILE* f = fopen(lg, "a")) { fprintf(f, "status %lu corpo %s\n", (unsigned long)status, e->corpo.c_str()); fclose(f); }
    delete e;
    return 0;
}

// a game is being started: with consent, at most once a day, the count of this version and game, in the background
void TeleTalvez(const Card& c)
{
    std::wstring url = kFormUrl;
    if (const char* t = getenv("LAUNCHER_TELE_URL")) url = Wide(t);   // test aid (another place to send to)
    if (gTele != 1 || url.empty()) return;
    const std::string hoje = TeleHoje();
    if (gTeleDia == hoje && !getenv("LAUNCHER_TELE_URL")) return;
    gTeleDia = hoje;
    TeleSalvar();
    std::wstring jogo = c.nome;   // "Ultra Moon"
    if (jogo.rfind(L"Pokémon ", 0) == 0) jogo = jogo.substr(8);
    TeleEnvio* e = new TeleEnvio { url, std::string(kCampoVersao) + "=" + UrlEnc(Utf8(kVersao)) + "&" + kCampoJogo + "=" + UrlEnc(Utf8(jogo)) };
    gTeleThread = CreateThread(nullptr, 0, TeleThread, e, 0, nullptr);
    if (!gTeleThread) delete e;
}

// (04/12, v0.3, Astra 6ª #40) the native code: a real Windows DLL (at least 1 MB, starting with "MZ"), not an empty file
bool DllBoa(const std::wstring& p)
{
    FILE* f = _wfopen(p.c_str(), L"rb");
    if (!f) return false;
    char mz[2] = {};
    const bool cab = fread(mz, 1, 2, f) == 2 && mz[0] == 'M' && mz[1] == 'Z';
    _fseeki64(f, 0, SEEK_END);
    const long long sz = _ftelli64(f);
    fclose(f);
    return cab && sz >= (1 << 20);
}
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
enum { WM_ATUALIZACAO = WM_APP + 1, WM_BAIXANDO, WM_BAIXOU, WM_APLICOU };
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
    return false;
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
        FILE* f = (st == 200 && !out) ? _wfopen(file.c_str(), L"wb") : nullptr;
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
    if (!HttpGet(api, &js, L"", nullptr)) return 0;
    std::string tag, url;
    const std::string atual = getenv("LAUNCHER_VERSAO_TESTE") ? getenv("LAUNCHER_VERSAO_TESTE") : Utf8(kVersao);   // (test aid: an older version)
    if (!Atualiza::AchaNova(js, atual, getenv("LAUNCHER_ATUALIZA_API") != nullptr, tag, url)) return 0;
    NovaVersao* n = new NovaVersao { Wide(tag), Wide(url) };
    if (!PostMessageW((HWND)w, WM_ATUALIZACAO, 0, (LPARAM)n)) delete n;
    return 0;
}

DWORD WINAPI BaixaAtualizacao(void* w)
{
    wchar_t tmp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, tmp);
    // (04/12, v0.3, Astra 6ª #25) a name of its own: two launchers (two installs) never share the download
    gZipTemp = std::wstring(tmp) + L"AlolaPC_atualizacao_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()) + L".zip";
    const bool ok = HttpGet(gNovaUrl, nullptr, gZipTemp, (HWND)w);
    if (!ok) DeleteFileW(gZipTemp.c_str());   // (10/12, v0.6, Astra L4) a cut download leaves no half zip in %TEMP%
    PostMessageW((HWND)w, WM_BAIXOU, ok, 0);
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
static bool GravaMarcaTroca(const char* fase)
{
    const std::wstring p = gDir + kMarcaTroca;
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const bool ok = WriteFile(h, fase, (DWORD)strlen(fase), &n, nullptr) && n == strlen(fase) && FlushFileBuffers(h);
    CloseHandle(h);
    return ok;
}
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
static bool RecuperaTroca()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir(gDir), nova = dir / kPastaNova, ant = dir / kPastaAnterior, marca = dir / kMarcaTroca;
    if (!fs::exists(marca, ec)) return true;
    std::string fase;
    if (FILE* f = _wfopen(marca.c_str(), L"rb")) { char b[32] = {}; fase.assign(b, fread(b, 1, sizeof(b) - 1, f)); fclose(f); }
    bool ok = true;
    if (fase.rfind("trocando", 0) == 0)   // finish the swap: what is still in atualizacao_nova goes in place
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
    else   // "voltando" (or unreadable): the old files go back
    {
        std::vector<fs::path> arqs;
        for (auto it = fs::recursive_directory_iterator(ant, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->is_regular_file(ec)) arqs.push_back(fs::relative(it->path(), ant, ec));
        { std::error_code e2; if (ec && fs::exists(ant, e2)) ok = false; }
        for (const auto& rel : arqs)
            if (!PoeNoLugar(ant / rel, dir / rel)) ok = false;
    }
    if (ok) DeleteFileW(marca.c_str());
    return ok;
}
DWORD WINAPI AplicaThread(void* pw)
{
    namespace fs = std::filesystem;
    const HWND w = (HWND)pw;
    // (Astra 6ª #25) one update at a time in this install (a second launcher does not clean what this one uses)
    HANDLE trava = CreateMutexW(nullptr, TRUE, NomeTrava().c_str());
    const DWORD errTrava = GetLastError();
    if (!trava)   // (v0.6, Astra L2) no lock is not "nobody else": nothing is touched
    {
        PostMessageW(w, WM_APLICOU, APL_TRAVA, 0);
        return 0;
    }
    if (errTrava == ERROR_ALREADY_EXISTS)   // another launcher (or the installer) is updating this folder: this one stops
    {
        CloseHandle(trava);
        PostMessageW(w, WM_APLICOU, APL_OCUPADO, 0);
        return 0;
    }
    auto fim = [&](int r) { if (trava) { ReleaseMutex(trava); CloseHandle(trava); } PostMessageW(w, WM_APLICOU, r, 0); return (DWORD)0; };
    std::error_code ec;
    const fs::path dir(gDir), nova = dir / kPastaNova, ant = dir / kPastaAnterior;
    fs::remove_all(nova, ec);
    fs::remove_all(ant, ec);
    fs::create_directories(nova, ec);
    wchar_t sys[MAX_PATH] = L"";
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\tar.exe\" -xf \"" + gZipTemp + L"\" -C \"" + nova.wstring() + L"\"";
    STARTUPINFOW si { sizeof(si) };
    PROCESS_INFORMATION pi {};
    DWORD code = 1;
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, gDir.c_str(), &si, &pi))
    {
        // (Astra 6ª #24) a timeout ends tar and WAITS for it to really end before anything is removed
        const int limite = getenv("LAUNCHER_TESTE_TAR_MS") ? atoi(getenv("LAUNCHER_TESTE_TAR_MS")) : 180000;   // (test aid)
        if (WaitForSingleObject(pi.hProcess, limite) == WAIT_TIMEOUT)
        {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, INFINITE);
            code = 0x7FFFFFFF;
        }
        else GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (code != 0) { fs::remove_all(nova, ec); return fim(code == 0x7FFFFFFF ? APL_TEMPO : APL_ZIP); }
    // the files that every update zip has (else it is not a whole update: nothing is touched)
    if (!fs::is_regular_file(nova / L"Pokemon Alola PC.exe", ec) || !fs::is_regular_file(nova / kExe, ec) ||
        fs::file_size(nova / kExe, ec) < (1u << 20))
    {
        fs::remove_all(nova, ec);
        return fim(APL_INCOMPLETO);
    }
    std::vector<fs::path> arqs;   // relative paths, files only
    for (auto it = fs::recursive_directory_iterator(nova, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec)) arqs.push_back(fs::relative(it->path(), nova, ec));
    // (07/12, revisão L1 + item 4 da 1ª revisão) a listing that failed in the middle is not a whole update; and the mark
    // goes on disk before the first file moves
    if (ec || arqs.empty() || !GravaMarcaTroca("trocando"))
    {
        fs::remove_all(nova, ec);
        return fim(APL_INCOMPLETO);
    }
    // the swap: old file -> atualizacao_anterior\<path>, new file -> its place. A running exe (this launcher) cannot
    // be overwritten, but it can be renamed (moved within the disk)
    struct Feito { fs::path rel; bool tinhaVelho; };
    std::vector<Feito> feitos;
    bool ok = true;
    const int falharEm = getenv("LAUNCHER_TESTE_FALHA_TROCA") ? atoi(getenv("LAUNCHER_TESTE_FALHA_TROCA")) : -1;   // (test aid)
    for (size_t i = 0; i < arqs.size() && ok; i++)
    {
        const fs::path& rel = arqs[i];
        const fs::path alvo = dir / rel;
        bool velho = fs::exists(alvo, ec);
        if (velho)
        {
            fs::create_directories((ant / rel).parent_path(), ec);
            if (!MoveFileExW(alvo.c_str(), (ant / rel).c_str(), MOVEFILE_REPLACE_EXISTING)) { ok = false; break; }
        }
        fs::create_directories(alvo.parent_path(), ec);
        if ((int)i == falharEm || !MoveFileExW((nova / rel).c_str(), alvo.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            GravaMarcaTroca("voltando");
            if (velho) MoveFileExW((ant / rel).c_str(), alvo.c_str(), MOVEFILE_REPLACE_EXISTING);
            ok = false;
            break;
        }
        feitos.push_back({ rel, velho });
        if (getenv("LAUNCHER_TESTE_MORRE_TROCA") && (int)i == atoi(getenv("LAUNCHER_TESTE_MORRE_TROCA"))) ExitProcess(9);   // (test aid)
    }
    if (!ok)   // every file already swapped goes back
    {
        bool voltou = true;
        for (auto f = feitos.rbegin(); f != feitos.rend(); ++f)
        {
            const fs::path alvo = dir / f->rel;
            if (f->tinhaVelho) { if (!PoeNoLugar(ant / f->rel, alvo)) voltou = false; }
            else DeleteFileW(alvo.c_str());
        }
        fs::remove_all(nova, ec);
        if (voltou) DeleteFileW((gDir + kMarcaTroca).c_str());   // else: the next start tries again (mark "voltando")
        return fim(APL_TROCA);
    }
    DeleteFileW((gDir + kMarcaTroca).c_str());   // whole: nothing to recover
    fs::remove_all(nova, ec);
    DeleteFileW(gZipTemp.c_str());
    return fim(APL_OK);   // atualizacao_anterior (with the old launcher in use) goes at the next start
}

void AplicaAtualizacao(HWND w)
{
    if (JogoAberto()) { DeleteFileW(gZipTemp.c_str()); Status(w, T(L"Feche o jogo antes de atualizar.", L"Close the game before updating.")); return; }
    // (04/12, v0.3, Astra 6ª #17) the saves are backed up first; a backup that fails stops the update
    for (const auto& j : Jogos::kJogos)
        if (CopiaSave(&j, L"antes_atualizar") == Copia::Falhou)
        {
            DeleteFileW(gZipTemp.c_str());   // (v0.6, Astra L4)
            Status(w, std::wstring(T(L"Atualização cancelada: não consegui fazer o backup do save do ", L"Update cancelled: could not back up the save of ")) +
                      Wide(j.nome) + T(L" (disco cheio ou pasta sem permissão?).", L" (disk full or folder without permission?)."));
            return;
        }
    // (04/12, v0.3, Astra 6ª #23/#24) the zip is opened in a folder of its own, checked, and only then the files are
    // swapped one by one, each old one kept aside; any failure puts every old file back (never a mix of two
    // versions). All of it in a thread: the window keeps painting (and is disabled meanwhile)
    gBaixando = true;
    EnableWindow(w, FALSE);
    if (HANDLE t = CreateThread(nullptr, 0, AplicaThread, w, 0, nullptr)) CloseHandle(t);
    else { gBaixando = false; EnableWindow(w, TRUE); DeleteFileW(gZipTemp.c_str()); Status(w, T(L"Não consegui começar a atualização.", L"Could not start the update.")); }
}

void PedeAtualizacao(HWND w)
{
    if (gBaixando || gNovaUrl.empty()) return;
    if (JogoAberto()) { Status(w, T(L"Feche o jogo antes de atualizar.", L"Close the game before updating.")); return; }
    const std::wstring q = std::wstring(T(L"Atualizar para a ", L"Update to ")) + gNovaVersao +
        T(L"?\n\nO launcher vai baixar a atualização (uns 65 MB), fazer um backup dos seus saves, trocar os arquivos e abrir de novo. "
          L"Os saves continuam.",
          L"?\n\nThe launcher will download the update (about 65 MB), back up your saves, replace the files and open again. "
          L"Your saves stay.");
    if (Mensagem(w, q, T(L"Atualizar", L"Update"), MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    gBaixando = true;
    Status(w, T(L"Baixando a atualização…", L"Downloading the update…"));
    if (HANDLE t = CreateThread(nullptr, 0, BaixaAtualizacao, w, 0, nullptr)) CloseHandle(t);
    else { gBaixando = false; Status(w, T(L"Não consegui começar o download.", L"Could not start the download.")); }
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
    if (gBackups.size() > 8) gBackups.resize(8);
    if (gBackups.empty())
    {
        Status(w, std::wstring(T(L"Ainda não há backups do ", L"No backups of ")) + c.nome +
                  T(L" (o jogo faz um sempre que abre, com Saves > Backup automático).", L" yet (the game makes one every time it opens, with Saves > Automatic backup)."));
        return;
    }
    gPainel = 1;
    gHover = -1;
    InvalidateRect(w, nullptr, FALSE);
}
// main_20261123_175037_antes_atualizar.bin -> "23/11/2026  17:50:37  ·  antes de atualizar"
std::wstring NomeBackup(const std::wstring& f)
{
    if (f.size() < 20) return f;
    std::wstring s = f.substr(11, 2) + L"/" + f.substr(9, 2) + L"/" + f.substr(5, 4) + L"   " + f.substr(14, 2) + L":" + f.substr(16, 2) + L":" + f.substr(18, 2);
    if (f.find(L"antes_atualizar") != std::wstring::npos) s += T(L"   ·   antes de atualizar", L"   ·   before an update");
    else if (f.find(L"antes_restaurar") != std::wstring::npos) s += T(L"   ·   antes de restaurar", L"   ·   before a restore");
    return s;
}
void RestauraBackup(HWND w, int i)
{
    if (i < 0 || i >= (int)gBackups.size()) return;
    const Card& c = gCards[gSel];
    if (JogoAberto()) { Status(w, T(L"Feche o jogo antes de restaurar um save.", L"Close the game before restoring a save.")); return; }
    const std::wstring q = std::wstring(T(L"Restaurar o save do ", L"Restore the save of ")) + c.nome + T(L" de ", L" from ") + NomeBackup(gBackups[i]) +
        T(L"?\n\nO save atual será guardado como backup antes (dá para voltar).", L"?\n\nThe current save is backed up first (you can go back).");
    if (Mensagem(w, q, T(L"Restaurar save", L"Restore save"), MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    const std::wstring src = BackupDir(c.jogo) + gBackups[i];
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
    gPainel = 0;
    Status(w, ok ? std::wstring(T(L"Save restaurado: ", L"Save restored: ")) + c.nome + L" (" + NomeBackup(gBackups[i]) + L")"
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
    const std::wstring p = AppData() + L"sessao.txt";
    std::ifstream f(p.c_str());
    std::string all, l;
    while (std::getline(f, l)) all += (l.rfind("estado=", 0) == 0 ? "estado=visto_" + l.substr(7) : l) + "\n";
    f.close();
    std::ofstream(p.c_str()) << all;
    gQuedaPendente = false;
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
// true: the zip was made (the crash notice is consumed only then: Astra 6ª #39)
bool GeraRelatorio(HWND w)
{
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
    add(L"log\\azahar_log.txt");
    add(L"log\\azahar_log.old.txt");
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
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\tar.exe\" -a -c -f \"" + zip + L"\" -C \"" + SemBarra(base) + L"\"";
    for (const auto& a : arqs) cmd += L" \"" + a + L"\"";
    STARTUPINFOW si { sizeof(si) };
    PROCESS_INFORMATION pi {};
    DWORD code = 1;
    if (!arqs.empty() && CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, base.c_str(), &si, &pi))
    {
        WaitForSingleObject(pi.hProcess, 60000);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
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
void Verificar(HWND w)
{
    std::wstring ok, prob;
    auto bom = [&](const std::wstring& s) { ok += L"✓  " + s + L"\n"; };
    auto mal = [&](const std::wstring& s) { prob += L"✗  " + s + L"\n"; };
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
        if (!gEN) for (wchar_t* q = b; *q; q++) if (*q == L'.') *q = L',';   // 359,1 GB
        if (livre.QuadPart < (1ull << 30)) mal(std::wstring(b) + T(L" (pouco: libere espaço)", L" (low: free some space)"));
        else bom(b);
    }
    wchar_t sys[MAX_PATH] = L"";
    GetSystemDirectoryW(sys, MAX_PATH);
    if (!Existe(std::wstring(sys) + L"\\tar.exe"))
        mal(T(L"Sem o tar.exe do Windows: atualização automática e relatório não funcionam (precisa do Windows 10 1803 ou mais novo).",
              L"No Windows tar.exe: automatic update and report do not work (needs Windows 10 1803 or newer)."));
    const std::wstring msg = (prob.empty() ? std::wstring(T(L"Tudo certo!\n\n", L"All good!\n\n")) + ok
                                           : std::wstring(T(L"Problemas encontrados:\n\n", L"Problems found:\n\n")) + prob + T(L"\nO resto está certo:\n\n", L"\nThe rest is fine:\n\n") + ok) +
                             T(L"\nVersão do launcher: ", L"\nLauncher version: ") + kVersao;
    Mensagem(w, msg, T(L"Verificar instalação", L"Check installation"), prob.empty() ? MB_ICONINFORMATION : MB_ICONWARNING);
}

// opens the port with this file (installed cxi or ROM); the launcher closes when it starts
bool Abrir(HWND w, const std::wstring& arquivo)
{
    const std::wstring exe = gDir + kExe;
    if (!Existe(exe))
    {
        Status(w, std::wstring(T(L"Não achei o ", L"Could not find ")) + kExe + T(L" nesta pasta.", L" in this folder."));
        return false;
    }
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
    TeleTalvez(gCards[gSel]);   // (02/12) only with consent; in the background
    DestroyWindow(w);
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
    if (atual.empty() || !Existe(marca)) return false;
    const std::string feito = primeira(marca);
    return feito.substr(0, feito.find('|')) != atual;
}

void Jogar(HWND w)
{
    Card& c = gCards[gSel];
    if (c.instalado && NativoDesatualizado(c.jogo))
    {
        const std::wstring q = std::wstring(T(L"Esta versão precisa recompilar o código nativo do ", L"This version needs to rebuild the native code of ")) + c.nome +
            T(L" (alguns minutos, sem a ROM; os saves continuam).\n\nAbrir o instalador para fazer isso agora?",
              L" (a few minutes, no ROM needed; your saves stay).\n\nOpen the installer to do it now?");
        if (Mensagem(w, q, T(L"Atualizar", L"Update"), MB_YESNO | MB_ICONQUESTION) == IDYES) Instalar(w);
        return;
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

// ---------------------------------------------------------------- drawing
void Caixa(HDC dc, const RECT& r, int raio, COLORREF fill, COLORREF borda = CLR_INVALID, int esp = 0)
{
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = borda == CLR_INVALID ? (HPEN)GetStockObject(NULL_PEN) : CreatePen(PS_SOLID, esp, borda);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, raio, raio);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    if (borda != CLR_INVALID) DeleteObject(p);
}

void Texto(HDC dc, const std::wstring& t, RECT r, HFONT f, COLORREF c, UINT fmt = DT_LEFT | DT_TOP | DT_SINGLELINE)
{
    SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextW(dc, t.c_str(), (int)t.size(), &r, fmt | DT_NOPREFIX);
}

COLORREF Mistura(COLORREF a, COLORREF b, float t)
{
    return RGB((int)(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t), (int)(GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t),
               (int)(GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t));
}

void Layout(int w, int h)
{
    const int m = S(28), topo = S(96), gap = S(16);
    const int bh = S(46), base = h - m - S(30) - bh;
    const int cw = (w - 2 * m - gap) / 2, ch = (base - topo - gap - S(18)) / 2;
    for (int i = 0; i < 4; i++)
    {
        const int x = m + (i % 2) * (cw + gap), y = topo + (i / 2) * (ch + gap);
        gCards[i].r = { x, y, x + cw, y + ch };
    }
    const int bw0 = S(170), bw = (w - 2 * m - bw0 - 3 * S(12)) / 3;
    int x = w - m;
    gBt[BT_JOGAR] = { x - bw0, base, x, base + bh };
    x -= bw0 + S(12);
    for (int b : { BT_ROM, BT_INSTALAR, BT_PASTA })
    {
        gBt[b] = { x - bw, base, x, base + bh };
        x -= bw + S(12);
    }
}

void Pintar(HWND w, HDC dc0)
{
    RECT cr;
    GetClientRect(w, &cr);
    HDC dc = CreateCompatibleDC(dc0);
    HBITMAP bmp = CreateCompatibleBitmap(dc0, cr.right, cr.bottom);
    HGDIOBJ ob = SelectObject(dc, bmp);
    SetBkMode(dc, TRANSPARENT);
    HBRUSH fundo = CreateSolidBrush(kFundo);
    FillRect(dc, &cr, fundo);
    DeleteObject(fundo);
    Layout(cr.right, cr.bottom);

    const Card& sel = gCards[gSel];
    Texto(dc, L"Pokémon Alola PC", { S(28), S(22), cr.right - S(28), S(62) }, fTitulo, kTexto);
    Texto(dc, T(L"Sun · Moon · Ultra Sun · Ultra Moon — código do jogo recompilado para o PC (teste)", L"Sun · Moon · Ultra Sun · Ultra Moon — game code recompiled for PC (test)"),
          { S(28), S(62), cr.right - S(28), S(86) }, fPeq, kFraco);

    for (int i = 0; i < 4; i++)
    {
        const Card& c = gCards[i];
        const bool s = i == gSel, hv = i == gHover;
        Caixa(dc, c.r, S(18), s ? kCartaoSel : hv ? Mistura(kCartao, kCartaoSel, 0.5f) : kCartao, s ? c.cor : CLR_INVALID, S(3));
        // the game's colour: a band on the left
        RECT band { c.r.left + S(14), c.r.top + S(16), c.r.left + S(20), c.r.bottom - S(16) };
        Caixa(dc, band, S(6), c.instalado || !c.rom.empty() ? c.cor : Mistura(c.cor, kCartao, 0.6f));
        const int x = c.r.left + S(36);
        Texto(dc, c.nome, { x, c.r.top + S(16), c.r.right - S(12), c.r.top + S(52) }, fNome, kTexto);
        Texto(dc, c.regiao, { x, c.r.top + S(52), c.r.right - S(12), c.r.top + S(74) }, fPeq, kFraco);
        std::wstring st;
        COLORREF stc = kFraco;
        if (c.instalado && c.incompleto)
        {
            st = T(L"▲ Incompleta: instale de novo", L"▲ Incomplete: install again");
            stc = RGB(255, 190, 90);
        }
        else if (c.instalado)
        {
            wchar_t b[64];
            swprintf(b, 64, T(L"● Instalado  ·  %.2f GB", L"● Installed  ·  %.2f GB"), c.gb);
            st = b;
            if (!gEN) std::replace(st.begin(), st.end(), L'.', L',');   // 3,45 GB
            stc = c.cor;
        }
        else if (!c.rom.empty() && Existe(c.rom))
        {
            st = std::wstring(T(L"● Pela ROM: ", L"● From ROM: ")) + c.rom.substr(c.rom.find_last_of(L"\\/") + 1);
            stc = Mistura(c.cor, kTexto, 0.3f);
        }
        else st = T(L"○ Não instalado", L"○ Not installed");
        Texto(dc, st, { x, c.r.bottom - S(40), c.r.right - S(14), c.r.bottom - S(14) }, fTexto, stc,
              DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    for (int b = 0; b < BT_N; b++)
    {
        const bool hv = gHover == 10 + b;
        const bool pode = b != BT_INSTALAR || !gInstalador.empty() || !gInstaladorExe.empty();
        COLORREF f = b == BT_JOGAR ? sel.cor : kBotao;
        if (hv && pode) f = Mistura(f, RGB(255, 255, 255), 0.15f);
        Caixa(dc, gBt[b], S(14), f);
        Texto(dc, (gEN ? kBtEn : kBtPt)[b], gBt[b], fBotao, b == BT_JOGAR ? RGB(18, 12, 30) : pode ? kTexto : Mistura(kFraco, kBotao, 0.4f),
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    std::wstring dica = gStatus.empty() ? std::wstring(T(L"Enter joga  ·  setas escolhem  ·  duplo clique no cartão joga  ·  Esc no jogo abre o menu", L"Enter plays  ·  arrows choose  ·  double-click a card to play  ·  Esc in game opens the menu"))
                                        : gStatus;
    // (03/12) a newer version on GitHub: a button at the left of the footer
    int xDica = S(28);
    gUpd = {};
    if (!gNovaVersao.empty())
    {
        const std::wstring t = std::wstring(T(L"⬆  Nova versão ", L"⬆  New version ")) + gNovaVersao + T(L"  —  atualizar", L"  —  update");
        SelectObject(dc, fPeq);
        SIZE sz {};
        GetTextExtentPoint32W(dc, t.c_str(), (int)t.size(), &sz);
        gUpd = { S(28), cr.bottom - S(46), S(28) + sz.cx + S(32), cr.bottom - S(10) };
        Caixa(dc, gUpd, S(12), gHover == 33 ? Mistura(sel.cor, RGB(255, 255, 255), 0.18f) : sel.cor);
        Texto(dc, t, gUpd, fPeq, RGB(18, 12, 30), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        xDica = gUpd.right + S(16);
    }
    Texto(dc, dica, { xDica, cr.bottom - S(40), cr.right - S(28), cr.bottom - S(14) }, fPeq, gStatus.empty() ? kFraco : kTexto,
          DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);

    // (02/12) anonymous data: the current choice, top right (a click asks again)
    gTeleLink = { cr.right - S(300), S(16), cr.right - S(28), S(36) };
    if (gTele >= 0 && !gPergunta)
        Texto(dc, gTele == 1 ? T(L"Dados anônimos: sim", L"Anonymous data: yes") : T(L"Dados anônimos: não", L"Anonymous data: no"),
              gTeleLink, fPeq, gHover == 30 ? kTexto : kFraco, DT_RIGHT | DT_TOP | DT_SINGLELINE);
    // (03/12) restore a save backup · check the installation (under it)
    {
        SelectObject(dc, fPeq);
        const std::wstring lv = T(L"Verificar instalação", L"Check installation"), lr = T(L"Restaurar save", L"Restore save"), sep = L"   ·   ";
        SIZE a {}, b {}, c {};
        GetTextExtentPoint32W(dc, lv.c_str(), (int)lv.size(), &a);
        GetTextExtentPoint32W(dc, sep.c_str(), (int)sep.size(), &b);
        GetTextExtentPoint32W(dc, lr.c_str(), (int)lr.size(), &c);
        const int y0 = S(38), y1 = S(58), xr = cr.right - S(28);
        gLinkVerif = { xr - a.cx, y0, xr, y1 };
        gLinkRest = { gLinkVerif.left - b.cx - c.cx, y0, gLinkVerif.left - b.cx, y1 };
        Texto(dc, lv, gLinkVerif, fPeq, gHover == 32 ? kTexto : kFraco);
        Texto(dc, sep, { gLinkVerif.left - b.cx, y0, gLinkVerif.left, y1 }, fPeq, kFraco);
        Texto(dc, lr, gLinkRest, fPeq, gHover == 31 ? kTexto : kFraco);
    }

    // (02/12) the question, over everything, until it is answered
    if (gPergunta)
    {
        HBRUSH vel = CreateSolidBrush(Mistura(kFundo, RGB(0, 0, 0), 0.35f));
        FillRect(dc, &cr, vel);
        DeleteObject(vel);
        const int pw = std::min<int>(S(600), cr.right - S(56)), ph = S(270);
        const int px = (cr.right - pw) / 2, py = (cr.bottom - ph) / 2;
        Caixa(dc, { px, py, px + pw, py + ph }, S(20), kCartaoSel, sel.cor, S(2));
        const int ix = px + S(28), iw = pw - S(56);
        Texto(dc, T(L"Dados anônimos", L"Anonymous data"), { ix, py + S(22), ix + iw, py + S(54) }, fNome, kTexto);
        Texto(dc, T(L"Gostaria de mandar dados anônimos? Isso ajuda a descobrir se tudo está funcionando conforme planejado. "
                    L"Isso ocorre apenas com seu consentimento.",
                    L"Would you like to send anonymous data? It helps find out whether everything is working as planned. "
                    L"This only happens with your consent."),
              { ix, py + S(62), ix + iw, py + S(136) }, fTexto, kTexto, DT_LEFT | DT_TOP | DT_WORDBREAK);
        Texto(dc, T(L"Enviado ao abrir um jogo, no máximo uma vez por dia: só a versão e qual dos quatro jogos. "
                    L"Nada pessoal. Dá para mudar depois no canto de cima.",
                    L"Sent when a game starts, at most once a day: only the version and which of the four games. "
                    L"Nothing personal. You can change it later at the top right."),
              { ix, py + S(140), ix + iw, py + S(196) }, fPeq, kFraco, DT_LEFT | DT_TOP | DT_WORDBREAK);
        const int bw = S(150), bh = S(44), by = py + ph - S(24) - bh;
        gTeleSim = { px + pw - S(28) - bw, by, px + pw - S(28), by + bh };
        gTeleNao = { gTeleSim.left - S(12) - bw, by, gTeleSim.left - S(12), by + bh };
        COLORREF fs = sel.cor, fn = kBotao;
        if (gHover == 20) fs = Mistura(fs, RGB(255, 255, 255), 0.15f);
        if (gHover == 21) fn = Mistura(fn, RGB(255, 255, 255), 0.15f);
        Caixa(dc, gTeleSim, S(14), fs);
        Caixa(dc, gTeleNao, S(14), fn);
        Texto(dc, T(L"Sim", L"Yes"), gTeleSim, fBotao, RGB(18, 12, 30), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        Texto(dc, T(L"Não", L"No"), gTeleNao, fBotao, kTexto, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    // (03/12) the restore panel (1) and the crash report (2), over everything
    if (gPainel && !gPergunta)
    {
        HBRUSH vel = CreateSolidBrush(Mistura(kFundo, RGB(0, 0, 0), 0.35f));
        FillRect(dc, &cr, vel);
        DeleteObject(vel);
        const int n = gPainel == 1 ? (int)gBackups.size() : 0;
        const int pw = std::min<int>(S(600), cr.right - S(56)), ph = gPainel == 1 ? S(128) + n * S(40) + S(64) : S(290);
        const int px = (cr.right - pw) / 2, py = std::max<int>(S(10), (cr.bottom - ph) / 2);
        Caixa(dc, { px, py, px + pw, py + ph }, S(20), kCartaoSel, sel.cor, S(2));
        const int ix = px + S(28), iw = pw - S(56);
        const int bw = S(170), bh = S(44), by = py + ph - S(24) - bh;
        if (gPainel == 1)
        {
            Texto(dc, std::wstring(T(L"Restaurar save  —  ", L"Restore save  —  ")) + sel.nome, { ix, py + S(22), ix + iw, py + S(54) }, fNome, kTexto,
                  DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
            Texto(dc, T(L"Escolha um backup. O save atual é guardado como backup antes de restaurar.",
                        L"Pick a backup. The current save is backed up before restoring."),
                  { ix, py + S(60), ix + iw, py + S(100) }, fPeq, kFraco, DT_LEFT | DT_TOP | DT_WORDBREAK);
            for (int i = 0; i < n && i < 8; i++)
            {
                gItens[i] = { ix, py + S(104) + i * S(40), ix + iw, py + S(104) + i * S(40) + S(34) };
                Caixa(dc, gItens[i], S(10), gHover == 40 + i ? Mistura(kCartao, sel.cor, 0.35f) : kCartao);
                Texto(dc, NomeBackup(gBackups[i]), { gItens[i].left + S(14), gItens[i].top, gItens[i].right - S(14), gItens[i].bottom }, fTexto, kTexto,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
            gFechar = { px + pw - S(28) - bw, by, px + pw - S(28), by + bh };
            Caixa(dc, gFechar, S(14), gHover == 48 ? Mistura(kBotao, RGB(255, 255, 255), 0.15f) : kBotao);
            Texto(dc, T(L"Fechar", L"Close"), gFechar, fBotao, kTexto, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        else
        {
            const bool erro = gSessaoEstado == "erro";
            Texto(dc, erro ? T(L"O jogo parou com um erro", L"The game stopped with an error") : T(L"O jogo fechou sozinho", L"The game closed by itself"),
                  { ix, py + S(22), ix + iw, py + S(54) }, fNome, kTexto);
            std::wstring quando = Wide(gSessaoQuando);
            Texto(dc, std::wstring(T(L"Da última vez (", L"Last time (")) + quando +
                      T(L") o jogo não fechou normalmente. Quer salvar um relatório para mandar ao desenvolvedor? Isso ajuda a achar e corrigir o problema.",
                        L") the game did not close normally. Would you like to save a report to send to the developer? It helps find and fix the problem."),
                  { ix, py + S(62), ix + iw, py + S(140) }, fTexto, kTexto, DT_LEFT | DT_TOP | DT_WORDBREAK);
            Texto(dc, T(L"O relatório é um .zip na Área de Trabalho com os logs e as configurações (nada do seu save); se houver, você escolhe "
                        L"incluir o arquivo de memória da queda. Os logs podem ter nomes de pastas do seu PC. Nada é enviado sozinho.",
                        L"The report is a .zip on your Desktop with the logs and settings (nothing from your save); if there is one, you choose "
                        L"whether to include the crash memory file. The logs may contain folder names from your PC. Nothing is sent by itself."),
                  { ix, py + S(146), ix + iw, py + S(206) }, fPeq, kFraco, DT_LEFT | DT_TOP | DT_WORDBREAK);
            gPSim = { px + pw - S(28) - bw, by, px + pw - S(28), by + bh };
            gPNao = { gPSim.left - S(12) - bw, by, gPSim.left - S(12), by + bh };
            Caixa(dc, gPSim, S(14), gHover == 50 ? Mistura(sel.cor, RGB(255, 255, 255), 0.15f) : sel.cor);
            Caixa(dc, gPNao, S(14), gHover == 51 ? Mistura(kBotao, RGB(255, 255, 255), 0.15f) : kBotao);
            Texto(dc, T(L"Salvar relatório", L"Save report"), gPSim, fBotao, RGB(18, 12, 30), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            Texto(dc, T(L"Agora não", L"Not now"), gPNao, fBotao, kTexto, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    BitBlt(dc0, 0, 0, cr.right, cr.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
}

int Acerto(int x, int y)
{
    const POINT p { x, y };
    if (gPergunta)   // (02/12) only the question's buttons while it is open
    {
        if (PtInRect(&gTeleSim, p)) return 20;
        if (PtInRect(&gTeleNao, p)) return 21;
        return -1;
    }
    if (gPainel == 1)   // (03/12) the restore panel
    {
        for (int i = 0; i < (int)gBackups.size() && i < 8; i++) if (PtInRect(&gItens[i], p)) return 40 + i;
        return PtInRect(&gFechar, p) ? 48 : -1;
    }
    if (gPainel == 2)   // (03/12) the crash report
    {
        if (PtInRect(&gPSim, p)) return 50;
        return PtInRect(&gPNao, p) ? 51 : -1;
    }
    if (!gNovaVersao.empty() && PtInRect(&gUpd, p)) return 33;
    if (PtInRect(&gLinkRest, p)) return 31;
    if (PtInRect(&gLinkVerif, p)) return 32;
    if (gTele >= 0 && PtInRect(&gTeleLink, p)) return 30;
    for (int i = 0; i < 4; i++) if (PtInRect(&gCards[i].r, p)) return i;
    for (int b = 0; b < BT_N; b++) if (PtInRect(&gBt[b], p)) return 10 + b;
    return -1;
}

HFONT Fonte(int px, int peso, const wchar_t* nome = L"Segoe UI")
{
    return CreateFontW(-S(px), 0, 0, 0, peso, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH, nome);
}

LRESULT CALLBACK Proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        Pintar(w, dc);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_DPICHANGED:
    {
        // dragged to a monitor with another scale: new fonts and the size Windows suggests
        gS = HIWORD(wp) / 96.f;
        for (HFONT* f : { &fTitulo, &fNome, &fTexto, &fPeq, &fBotao }) DeleteObject(*f);
        fTitulo = Fonte(28, FW_SEMIBOLD, L"Segoe UI Semibold");
        fNome = Fonte(22, FW_SEMIBOLD, L"Segoe UI Semibold");
        fTexto = Fonte(15, FW_NORMAL);
        fPeq = Fonte(13, FW_NORMAL);
        fBotao = Fonte(16, FW_SEMIBOLD, L"Segoe UI Semibold");
        const RECT* r = (const RECT*)lp;
        SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_SIZE: InvalidateRect(w, nullptr, FALSE); return 0;
    case WM_GETMINMAXINFO:
    {
        auto* mi = (MINMAXINFO*)lp;
        mi->ptMinTrackSize = { S(720), S(500) };
        return 0;
    }
    case WM_MOUSEMOVE:
    {
        const int h = Acerto(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (h != gHover)
        {
            gHover = h;
            SetCursor(LoadCursor(nullptr, h >= 0 ? IDC_HAND : IDC_ARROW));
            InvalidateRect(w, nullptr, FALSE);
        }
        TRACKMOUSEEVENT t { sizeof(t), TME_LEAVE, w, 0 };
        TrackMouseEvent(&t);
        return 0;
    }
    case WM_MOUSELEAVE: gHover = -1; InvalidateRect(w, nullptr, FALSE); return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursor(nullptr, gHover >= 0 ? IDC_HAND : IDC_ARROW)); return TRUE; }
        break;
    case WM_LBUTTONDOWN:
    {
        const int h = Acerto(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (h >= 0 && h < 4) { gSel = h; gStatus.clear(); InvalidateRect(w, nullptr, FALSE); }
        else if (h == 20 || h == 21)   // (02/12) the answer
        {
            gTele = h == 20 ? 1 : 0;
            gPergunta = false;
            gHover = -1;
            TeleSalvar();
            Status(w, gTele == 1 ? T(L"Obrigado! Dados anônimos ligados (dá para mudar no canto de cima).", L"Thank you! Anonymous data on (you can change it at the top right).")
                                 : T(L"Dados anônimos desligados: nada é enviado.", L"Anonymous data off: nothing is sent."));
            if (gQuedaPendente) gPainel = 2;   // (03/12) then the crash report, if the last session did not end well
        }
        else if (h == 30) { gPergunta = true; gHover = -1; InvalidateRect(w, nullptr, FALSE); }
        else if (h == 31) AbrePainelBackups(w);
        else if (h == 32) Verificar(w);
        else if (h == 33) PedeAtualizacao(w);
        else if (h >= 40 && h < 48) { gHover = -1; RestauraBackup(w, h - 40); }
        else if (h == 48) { gPainel = 0; gHover = -1; InvalidateRect(w, nullptr, FALSE); }
        else if (h == 50 || h == 51)
        {
            gPainel = 0;
            gHover = -1;
            // (04/12, v0.3, Astra 6ª #39) "Agora não" consumes the notice; "Salvar relatório" only when the zip was made
            if (h == 51 || GeraRelatorio(w)) MarcaSessaoVista();
            InvalidateRect(w, nullptr, FALSE);
        }
        else if (h >= 10 && h < 20) Acao(w, h - 10);
        return 0;
    }
    case WM_ATUALIZACAO:   // (03/12) a newer version was found
        if (NovaVersao* n = (NovaVersao*)lp) { gNovaVersao = n->tag; gNovaUrl = n->url; delete n; }
        InvalidateRect(w, nullptr, FALSE);
        if (getenv("LAUNCHER_ATUALIZA_AUTO") && !gNovaUrl.empty())   // test aid: no question, straight to the download
        {
            gBaixando = true;
            if (HANDLE t = CreateThread(nullptr, 0, BaixaAtualizacao, w, 0, nullptr)) CloseHandle(t);
        }
        return 0;
    case WM_BAIXANDO:
        Status(w, std::wstring(T(L"Baixando a atualização… ", L"Downloading the update… ")) + std::to_wstring((int)wp) + L"%");
        return 0;
    case WM_BAIXOU:
        gBaixando = false;
        if (wp) { Status(w, T(L"Instalando a atualização…", L"Installing the update…")); UpdateWindow(w); AplicaAtualizacao(w); }
        else Status(w, T(L"O download da atualização falhou. Confira a internet e tente de novo.", L"The update download failed. Check your connection and try again."));
        return 0;
    case WM_APLICOU:   // (04/12, v0.3) the update thread finished
    {
        gBaixando = false;
        EnableWindow(w, TRUE);
        if (wp != APL_OK)
        {
            DeleteFileW(gZipTemp.c_str());
            Status(w, wp == APL_OCUPADO ? T(L"Outro launcher (ou o instalador) já está atualizando esta instalação; espere ele terminar.",
                                            L"Another launcher (or the installer) is already updating this install; wait for it to finish.")
                    : wp == APL_TRAVA ? T(L"Não consegui travar a pasta para atualizar; nada foi trocado. Tente de novo.",
                                          L"Could not lock the folder to update it; nothing was replaced. Try again.")
                    : wp == APL_TEMPO ? T(L"A atualização demorou demais e foi cancelada; nada foi trocado. Tente de novo.",
                                          L"The update took too long and was cancelled; nothing was replaced. Try again.")
                    : wp == APL_INCOMPLETO ? T(L"O zip da atualização veio incompleto; nada foi trocado. Tente de novo.",
                                               L"The update zip is incomplete; nothing was replaced. Try again.")
                    : wp == APL_TROCA ? T(L"Não consegui trocar os arquivos (antivírus ou pasta sem permissão?); a versão anterior foi mantida.",
                                          L"Could not replace the files (antivirus or folder without permission?); the previous version was kept.")
                                      : T(L"A atualização falhou (o zip não abriu); nada foi trocado. Tente de novo ou copie o zip à mão.",
                                          L"The update failed (the zip did not open); nothing was replaced. Try again or copy the zip by hand."));
            return 0;
        }
        // (04/12, v0.3, Astra 6ª #33) this window closes only when the new launcher really opened
        wchar_t self[MAX_PATH * 2] = L"";
        GetModuleFileNameW(nullptr, self, MAX_PATH * 2);
        const std::wstring novo = gDir + L"Pokemon Alola PC.exe";
        STARTUPINFOW s2 { sizeof(s2) };
        PROCESS_INFORMATION p2 {};
        std::wstring c2 = L"\"" + novo + L"\"";
        if (getenv("LAUNCHER_ATUALIZA_SEM_REABRIR")) { Status(w, T(L"Atualizado (teste: sem reabrir).", L"Updated (test: not reopened).")); DestroyWindow(w); return 0; }
        if (CreateProcessW(novo.c_str(), c2.data(), nullptr, nullptr, FALSE, 0, nullptr, gDir.c_str(), &s2, &p2))
        {
            CloseHandle(p2.hThread);
            CloseHandle(p2.hProcess);
            DestroyWindow(w);
        }
        else
        {
            gNovaVersao.clear();
            gNovaUrl.clear();
            Mensagem(w, T(L"A atualização foi instalada, mas não consegui abrir o launcher novo. Feche esta janela e abra o \"Pokemon Alola PC\" de novo.",
                          L"The update was installed, but the new launcher did not open. Close this window and open \"Pokemon Alola PC\" again."),
                     T(L"Atualizar", L"Update"), MB_ICONWARNING);
            Status(w, T(L"Atualizado: feche e abra o launcher de novo.", L"Updated: close and open the launcher again."));
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK:
    {
        if (gPergunta || gPainel) return 0;
        const int h = Acerto(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (h >= 0 && h < 4) { gSel = h; Jogar(w); }
        return 0;
    }
    case WM_KEYDOWN:
        if (gPergunta || gPainel) return 0;   // (02/12) answered with the buttons only
        switch (wp)
        {
        case VK_LEFT: case VK_RIGHT: gSel ^= 1; break;
        case VK_UP: case VK_DOWN: gSel ^= 2; break;
        case VK_RETURN: Jogar(w); return 0;
        case VK_ESCAPE: DestroyWindow(w); return 0;
        default: return 0;
        }
        gStatus.clear();
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE) { Atualizar(); InvalidateRect(w, nullptr, FALSE); }   // (an install may have finished)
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
    // language: the game's own setting (shared by the four games); no file or no "idioma=0" = English
    {
        wchar_t ad[MAX_PATH * 2] = L"";
        if (GetEnvironmentVariableW(L"APPDATA", ad, MAX_PATH * 2))
        {
            std::ifstream f((std::wstring(ad) + L"\\Pokemon Ultra Moon\\config.ini").c_str());
            for (std::string l; std::getline(f, l);)
                if (l.rfind("idioma=", 0) == 0) gEN = l.substr(7) != "0";
        }
        if (const char* lg = getenv("LAUNCHER_LANG")) gEN = std::string(lg) != "pt";   // test aid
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
    LeSessao();   // (03/12) did the last session end well?
    if (gQuedaPendente && !gPergunta) gPainel = 2;
    if (getenv("LAUNCHER_QUEDA")) { gSessaoEstado = getenv("LAUNCHER_QUEDA"); gSessaoQuando = "2026-12-03 14:00:00"; gQuedaPendente = true; gPainel = 2; }   // test aid
    if (const char* nv = getenv("LAUNCHER_NOVA")) gNovaVersao = Wide(nv);   // test aid: the button only
    if (getenv("LAUNCHER_TELE_TESTE"))   // test aid: only the sending (with the saved choice), then quit
    {
        TeleTalvez(gCards[3]);   // (Ultra Moon)
        if (gTeleThread) { WaitForSingleObject(gTeleThread, 5000); CloseHandle(gTeleThread); }
        return 0;
    }

    WNDCLASSEXW wc { sizeof(wc) };
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"PokemonAlolaLauncher";
    RegisterClassExW(&wc);

    HDC sdc = GetDC(nullptr);
    gS = GetDeviceCaps(sdc, LOGPIXELSY) / 96.f;
    ReleaseDC(nullptr, sdc);
    fTitulo = Fonte(28, FW_SEMIBOLD, L"Segoe UI Semibold");
    fNome = Fonte(22, FW_SEMIBOLD, L"Segoe UI Semibold");
    fTexto = Fonte(15, FW_NORMAL);
    fPeq = Fonte(13, FW_NORMAL);
    fBotao = Fonte(16, FW_SEMIBOLD, L"Segoe UI Semibold");

    RECT r { 0, 0, S(820), S(560) };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"Pokémon Alola PC", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    // dark title bar (Windows 10 20H1+ / 11)
    BOOL dark = TRUE;
    using DwmSet = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll"))
        if (auto set = (DwmSet)GetProcAddress(dwm, "DwmSetWindowAttribute")) set(w, 20, &dark, sizeof(dark));
    if (const char* foto = getenv("LAUNCHER_FOTO"))   // test aid: draws the (hidden) window into a .bmp and quits
    {
        if (getenv("LAUNCHER_SEL")) gSel = std::clamp(atoi(getenv("LAUNCHER_SEL")), 0, 3);
        if (getenv("LAUNCHER_HOVER")) gHover = atoi(getenv("LAUNCHER_HOVER"));
        if (getenv("LAUNCHER_BACKUPS")) AbrePainelBackups(w);   // (03/12) test aid: the restore panel
        RECT cr;
        GetClientRect(w, &cr);
        HDC sdc2 = GetDC(nullptr);
        HDC dc = CreateCompatibleDC(sdc2);
        BITMAPINFO bi {};
        bi.bmiHeader = { sizeof(BITMAPINFOHEADER), cr.right, -cr.bottom, 1, 32, BI_RGB };
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(sdc2, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ ob = SelectObject(dc, bmp);
        Pintar(w, dc);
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
            if (IsWindow(w)) DestroyWindow(w);
        }
        // (03/12) a newer version on GitHub? (in the background; nothing happens without network)
        // (09/12) a folder installed by RecompLauncher (it has its recompdata\) is updated by it, never by this launcher
        if (!getenv("LAUNCHER_SEM_ATUALIZA") && !Jogos::SobRecompLauncher() && !Existe(gDir + L"recompdata"))
            if (HANDLE t = CreateThread(nullptr, 0, ChecaAtualizacao, w, 0, nullptr)) CloseHandle(t);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (gTeleThread) { WaitForSingleObject(gTeleThread, 5000); CloseHandle(gTeleThread); }   // (02/12) the game is already open
    return 0;
}
