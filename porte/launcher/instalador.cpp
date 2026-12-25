// (10/12, v0.6) Instalador.exe: the installer's WINDOW, with the Windows 11 look (fluent.h). The work is done by the
// engine next to it, instalador_motor.exe (instalador.py packed by PyInstaller), which this window runs as
// "--motor instalar <rom> <pasta>" / "--motor atualizar <pasta>" and reads line by line (P/L/OK/ERRO/CANCELADO).
// Every other way this exe is called (--prepare from RecompLauncher through the game's exe, --auto, --atualizar,
// --ferramenta) is handed to the engine as it is, with the same console / pipe, and its exit code is returned.
// It finds an install that is already on the PC (pasta_instalada.txt, the default folder, the desktop shortcut) and
// then offers "Atualizar" (no ROM needed); with a ROM chosen it installs that game.
// compilar: sh compilar_instalador.sh
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <fstream>
#include <string>
#include <vector>
#include <cstdio>
#include <atomic>
#include "../idiomas/idiomas.h"
#include "fluent.h"
#include <winhttp.h>
#include "../atualiza.h"   // (v0.6) LinkNosso: only this project's release links

namespace {

using namespace Fluent;

const wchar_t* kExe = L"PokemonUltraMoon-Recomp.exe";
const wchar_t* kLauncher = L"Pokemon Alola PC.exe";
const wchar_t* kMotor = L"instalador_motor.exe";
struct JogoInfo { unsigned long long pid; const wchar_t* nome; const wchar_t* cxi; };
const JogoInfo kJogos[4] = {
    { 0x00040000001B5100ull, L"Ultra Moon", L"momiji.cxi" }, { 0x00040000001B5000ull, L"Ultra Sun", L"ultrasun.cxi" },
    { 0x0004000000164800ull, L"Sun", L"sun.cxi" }, { 0x0004000000175E00ull, L"Moon", L"moon.cxi" } };

// (21/12) fifteen languages (idiomas/idiomas.h): the others are looked up by the English text
int gLang = Idiomas::EN;
bool EN() { return gLang != Idiomas::PT; }
const wchar_t* Tr(const wchar_t* t) { return Idiomas::AchaW(t, gLang); }   // (a text already chosen by EN() ? english : portuguese)
const wchar_t* T(const wchar_t* pt, const wchar_t* en) { return EN() ? Tr(en) : pt; }
std::wstring gDirExe;   // this exe's folder (with the final backslash)
float gDpi = 96;
HWND gJan = nullptr;
ID2D1HwndRenderTarget* gAlvoJanela = nullptr;

bool Existe(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
std::wstring SemBarra(std::wstring d) { while (!d.empty() && (d.back() == L'\\' || d.back() == L'/')) d.pop_back(); return d; }
std::wstring Wide(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}
std::string Utf8(const std::wstring& w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring AppData()
{
    wchar_t ad[MAX_PATH * 2] = L"";
    GetEnvironmentVariableW(L"APPDATA", ad, MAX_PATH * 2);
    return std::wstring(ad) + L"\\Pokemon Ultra Moon\\";
}
// (0, 5, 0) from a program's properties; empty = unknown (older than 0.5)
std::vector<int> VersaoExe(const std::wstring& p)
{
    DWORD lixo = 0;
    const DWORD n = GetFileVersionInfoSizeW(p.c_str(), &lixo);
    if (!n) return {};
    std::vector<BYTE> buf(n);
    if (!GetFileVersionInfoW(p.c_str(), 0, n, buf.data())) return {};
    VS_FIXEDFILEINFO* fi = nullptr;
    UINT ln = 0;
    if (!VerQueryValueW(buf.data(), L"\\", (void**)&fi, &ln) || !fi) return {};
    return { (int)HIWORD(fi->dwFileVersionMS), (int)LOWORD(fi->dwFileVersionMS), (int)HIWORD(fi->dwFileVersionLS), (int)LOWORD(fi->dwFileVersionLS) };
}
std::wstring VersaoTxt(const std::vector<int>& v)
{
    if (v.size() < 4) return T(L"anterior à 0.5", L"older than 0.5");
    std::wstring s = std::to_wstring(v[0]) + L"." + std::to_wstring(v[1]) + L"." + std::to_wstring(v[2]);
    if (v[3]) s += L"." + std::to_wstring(v[3]);
    return s;
}

// ---- an install already on the PC
struct Instalacao { bool existe = false; std::vector<int> versao; std::wstring jogos; };
Instalacao InstalacaoEm(const std::wstring& d0)
{
    Instalacao r;
    const std::wstring d = SemBarra(d0) + L"\\";
    if (d0.empty() || !Existe(d + L"jogo") || !(Existe(d + kExe) || Existe(d + kLauncher))) return r;
    for (const JogoInfo& j : kJogos)
        if (Existe(d + L"jogo\\" + j.cxi)) r.jogos += (r.jogos.empty() ? L"" : L", ") + std::wstring(j.nome);
    if (r.jogos.empty()) return r;
    r.existe = true;
    r.versao = VersaoExe(d + kExe);
    return r;
}
std::wstring AlvoDoAtalho()
{
    wchar_t desk[MAX_PATH] = L"";
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desk))) return {};
    const std::wstring lnk = std::wstring(desk) + L"\\Pokemon Alola PC.lnk";
    if (!Existe(lnk)) return {};
    std::wstring alvo;
    IShellLinkW* sl = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl)))
    {
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf)))
        {
            wchar_t p[MAX_PATH] = L"";
            if (SUCCEEDED(pf->Load(lnk.c_str(), STGM_READ)) && SUCCEEDED(sl->GetPath(p, MAX_PATH, nullptr, 0)))
            {
                alvo = p;
                alvo = alvo.substr(0, alvo.find_last_of(L"\\/"));
            }
            pf->Release();
        }
        sl->Release();
    }
    return alvo;
}
std::wstring Padrao()
{
    wchar_t up[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"USERPROFILE", up, MAX_PATH);
    return std::wstring(up) + L"\\Pokemon Alola PC";
}
std::wstring AcharInstalacao()
{
    std::vector<std::wstring> cands;
    {
        std::ifstream f((AppData() + L"pasta_instalada.txt").c_str());
        std::string l;
        if (std::getline(f, l)) { while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back(); cands.push_back(Wide(l)); }
    }
    cands.push_back(Padrao());
    cands.push_back(AlvoDoAtalho());
    for (const auto& c : cands) if (InstalacaoEm(c).existe) return c;
    return {};
}
// the ROM: a decrypted 3DS cartridge dump of one of the four games ("" = fine, else why not)
std::wstring ConfereRom(const std::wstring& p, std::wstring* nome = nullptr)
{
    FILE* f = _wfopen(p.c_str(), L"rb");
    if (!f) return T(L"Não consegui abrir esse arquivo.", L"Could not open that file.");
    unsigned char h[0x200] = {}, n[0x200] = {};
    std::wstring erro;
    const bool leu = fread(h, 1, 0x200, f) == 0x200;
    if (leu && memcmp(h + 0x100, "NCSD", 4) != 0)
    {
        // (v0.7) a .cia: a game update (the Ultra Moon 1.2, 0004000E001B5100, and - 11/12 - the Ultra Sun 1.2, 0004000E001B5000). Its NCCH comes after the header,
        // the certificates, the ticket and the TMD, each aligned to 64 bytes
        const unsigned* c = (const unsigned*)h;
        auto al = [](unsigned long long x) { return (x + 63) & ~63ull; };
        const unsigned long long off = al(c[0]) + al(c[2]) + al(c[3]) + al(c[4]);
        _fseeki64(f, (long long)off, SEEK_SET);
        if (c[0] != 0x2020 || fread(n, 1, 0x200, f) != 0x200 || memcmp(n + 0x100, "NCCH", 4))
            erro = T(L"Esse arquivo não é uma ROM de 3DS (.3ds) nem uma atualização (.cia).", L"That file is not a 3DS ROM (.3ds) or an update (.cia).");
        else if (*(unsigned long long*)(n + 0x118) != 0x0004000E001B5100ull && *(unsigned long long*)(n + 0x118) != 0x0004000E001B5000ull &&
                 *(unsigned long long*)(n + 0x118) != 0x0004000E00175E00ull && *(unsigned long long*)(n + 0x118) != 0x0004000E00164800ull)
            erro = T(L"Esse .cia não é uma atualização suportada. Por enquanto: a 1.2 do Pokémon Ultra Moon, Ultra Sun, Sun e Moon.",
                     L"That .cia is not a supported update. For now: the Pokémon Ultra Moon, Ultra Sun, Sun and Moon 1.2.");
        else if (!(n[0x18F] & 4))
            erro = T(L"Essa atualização está criptografada. Use a sua cópia descriptografada.", L"That update is encrypted. Use your decrypted copy.");
        else if (nome)
        {
            const unsigned long long up = *(unsigned long long*)(n + 0x118);
            *nome = up == 0x0004000E001B5000ull   ? T(L"Atualização 1.2 do Pokémon Ultra Sun", L"Pokémon Ultra Sun 1.2 update")
                    : up == 0x0004000E00175E00ull ? T(L"Atualização 1.2 do Pokémon Moon", L"Pokémon Moon 1.2 update")
                    : up == 0x0004000E00164800ull ? T(L"Atualização 1.2 do Pokémon Sun", L"Pokémon Sun 1.2 update")
                                                  : T(L"Atualização 1.2 do Pokémon Ultra Moon", L"Pokémon Ultra Moon 1.2 update");
        }
        fclose(f);
        return erro;
    }
    if (!leu)
        erro = T(L"Esse arquivo não é uma ROM de 3DS (.3ds).", L"That file is not a 3DS ROM (.3ds).");
    else
    {
        const unsigned off = *(unsigned*)(h + 0x120);
        _fseeki64(f, (long long)off * 0x200, SEEK_SET);
        if (fread(n, 1, 0x200, f) != 0x200 || memcmp(n + 0x100, "NCCH", 4))
            erro = T(L"A ROM parece danificada (a parte principal não foi encontrada).", L"The ROM looks damaged (its main part was not found).");
        else
        {
            const unsigned long long pid = *(unsigned long long*)(n + 0x118);
            const JogoInfo* j = nullptr;
            for (const JogoInfo& k : kJogos) if (k.pid == pid) j = &k;
            if (!j) erro = T(L"Essa ROM não é Pokémon Sun, Moon, Ultra Sun ou Ultra Moon.", L"That ROM is not Pokémon Sun, Moon, Ultra Sun or Ultra Moon.");
            else if (!(n[0x18F] & 4)) erro = T(L"Essa ROM está criptografada. Use a sua cópia descriptografada (extraída do seu console).",
                                               L"That ROM is encrypted. Use your decrypted copy (dumped from your console).");
            else if (nome) *nome = std::wstring(L"Pokémon ") + j->nome;
        }
    }
    fclose(f);
    return erro;
}

// ---- state
enum Estado { FORM, TRABALHO, PRONTO };
Estado gEstado = FORM;
std::wstring gRom, gRomNome, gDest, gErro, gEtapa;
bool gModoCia = false;   // (v0.7) the work running is a game update (.cia)
// (11/12, v0.7) the update has a field of its own: ROM + update in one go (the game, then its update), or the update
// alone on an install that has the game
std::wstring gCia, gCiaNome;
bool gCiaDepois = false;   // the game is being installed now and the update comes right after
bool gFase1Ok = false;     // the game's part ended well (the engine said OK) and the update is next
Instalacao gInst;
std::vector<int> gVerPac;
float gProg = 0;
bool gDetalhes = false, gAtualizando = false, gCancelando = false, gFecharDepois = false, gAuto = false;
std::vector<std::wstring> gLog;
HANDLE gProc = nullptr, gEntrada = nullptr;   // the engine and its stdin (write end)
enum { WM_LINHA = WM_APP + 1, WM_FIM, WM_PACOTE_PROG, WM_PACOTE_FIM };
// (10/12, v0.6) --atualizar-online (opened by the launcher's "Download and install"): this window downloads the new
// version's zip, opens it in a folder of its own and hands over to THAT version's installer (--auto-atualizar), which
// updates the install folder. So nothing replaces itself while it runs, and the launcher downloads nothing.
bool gBaixandoPacote = false, gIniciarSozinho = false;
std::atomic<bool> gParaDown { false };   // (v0.6.1, Astra J01: the stop asked by Cancel, final once set)
std::wstring gUrlNova, gVersaoNova, gPacoteNovo;

bool ModoAtualizar() { return gRom.empty() && gCia.empty() && gInst.existe; }
// (v0.7) the file chosen is a game update (.cia), not a ROM
bool EhCia(const std::wstring& p) { return p.size() > 4 && _wcsicmp(p.c_str() + p.size() - 4, L".cia") == 0; }
bool ModoCia() { return (!gRom.empty() && EhCia(gRom)) || (gRom.empty() && !gCia.empty()); }
// the game a 1.2 update is for (from the name ConfereRom gives it)
const wchar_t* JogoDaCia(const std::wstring& nome)
{
    return nome.find(L"Ultra Sun") != std::wstring::npos ? L"Ultra Sun" : nome.find(L"Ultra Moon") != std::wstring::npos ? L"Ultra Moon"
         : nome.find(L"Sun") != std::wstring::npos ? L"Sun" : L"Moon";
}
void RefazEstado() { gInst = InstalacaoEm(gDest); }
void Saida(const std::wstring& s)   // (test aid) INSTALADOR_SAIDA=<file>
{
    if (const char* p = getenv("INSTALADOR_SAIDA"))
        if (FILE* f = _wfopen(Wide(p).c_str(), L"ab")) { const std::string u = Utf8(s) + "\n"; fwrite(u.data(), 1, u.size(), f); fclose(f); }
}

// ---- the engine
// (v0.7, Astra J03/J04) each attempt has its number and its own handles: a message of an older attempt never touches
// the current one, and the reader exists (suspended) BEFORE the engine starts - no engine without someone reading it
unsigned gGer = 0;
struct CtxMotor { HANDLE out; HANDLE proc; unsigned ger; };
DWORD WINAPI Leitor(void* a)
{
    CtxMotor* c = (CtxMotor*)a;
    std::string buf;
    char b[4096];
    DWORD n = 0;
    while (ReadFile(c->out, b, sizeof(b), &n, nullptr) && n)
    {
        buf.append(b, n);
        size_t p;
        while ((p = buf.find('\n')) != std::string::npos)
        {
            std::string l = buf.substr(0, p);
            buf.erase(0, p + 1);
            if (!l.empty() && l.back() == '\r') l.pop_back();
            PostMessageW(gJan, WM_LINHA, c->ger, (LPARAM)new std::wstring(Wide(l)));
        }
    }
    CloseHandle(c->out);
    if (!c->proc) { delete c; return 0; }   // (the engine never started: nothing to report)
    WaitForSingleObject(c->proc, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(c->proc, &code);
    PostMessageW(gJan, WM_FIM, code, c->ger);
    delete c;
    return 0;
}
bool IniciaMotor()
{
    const std::wstring motor = gDirExe + kMotor;
    if (!Existe(motor))
    {
        gErro = T(L"Não achei o instalador_motor.exe ao lado do Instalador.exe. Baixe o pacote de novo e extraia tudo.",
                  L"instalador_motor.exe was not found next to Instalador.exe. Download the package again and extract everything.");
        return false;
    }
    std::wstring cmd = L"\"" + motor + L"\" --motor ";
    cmd += gAtualizando ? L"atualizar \"" + SemBarra(gDest) + L"\""
         : gModoCia ? L"atualizacao \"" + gCia + L"\" \"" + SemBarra(gDest) + L"\""   // (v0.7) the 1.2 update
                    : L"instalar \"" + gRom + L"\" \"" + SemBarra(gDest) + L"\"";
    SECURITY_ATTRIBUTES sa { sizeof(sa), nullptr, TRUE };
    HANDLE outR = nullptr, outW = nullptr, inR = nullptr, inW = nullptr;
    if (!CreatePipe(&outR, &outW, &sa, 0))
    {
        gErro = T(L"Não consegui preparar a comunicação com o instalador_motor.exe.", L"Could not set up the link with instalador_motor.exe.");
        return false;
    }
    if (!CreatePipe(&inR, &inW, &sa, 0))   // (Astra J03) the first pair is closed too
    {
        CloseHandle(outR);
        CloseHandle(outW);
        gErro = T(L"Não consegui preparar a comunicação com o instalador_motor.exe.", L"Could not set up the link with instalador_motor.exe.");
        return false;
    }
    SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si { sizeof(si) };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = outW;
    si.hStdError = outW;
    si.hStdInput = inR;
    CtxMotor* ctx = new CtxMotor { outR, nullptr, gGer + 1 };
    HANDLE leitor = CreateThread(nullptr, 0, Leitor, ctx, CREATE_SUSPENDED, nullptr);
    if (!leitor)
    {
        delete ctx;
        CloseHandle(outR); CloseHandle(outW); CloseHandle(inR); CloseHandle(inW);
        gErro = T(L"Não consegui iniciar a leitura do instalador_motor.exe. Feche outros programas e tente de novo.",
                  L"Could not start reading instalador_motor.exe. Close other programs and try again.");
        return false;
    }
    PROCESS_INFORMATION pi {};
    const BOOL ok = CreateProcessW(motor.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, gDirExe.c_str(), &si, &pi);
    CloseHandle(outW);
    CloseHandle(inR);
    if (!ok)
    {
        CloseHandle(inW);
        ResumeThread(leitor);   // (it finds the pipe closed at once, closes its end and goes, reporting nothing)
        CloseHandle(leitor);
        gErro = T(L"Não consegui iniciar o instalador_motor.exe (o antivírus bloqueou?).", L"Could not start instalador_motor.exe (blocked by an antivirus?).");
        return false;
    }
    CloseHandle(pi.hThread);
    ctx->proc = pi.hProcess;
    gGer = ctx->ger;
    gProc = pi.hProcess;
    gEntrada = inW;
    ResumeThread(leitor);
    CloseHandle(leitor);
    return true;
}
struct Baixa { std::wstring url; };
DWORD WINAPI BaixaPacote(void* arg)
{
    const std::wstring url = ((Baixa*)arg)->url;
    delete (Baixa*)arg;
    wchar_t tmp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring nome = std::wstring(tmp) + L"AlolaPC_pacote_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());
    const std::wstring zip = nome + L".zip", pasta = nome + L"\\";
    std::wstring erro;
    // 1. the download (WinHTTP follows GitHub's redirects), with progress
    bool ok = false;
    URL_COMPONENTS u { sizeof(u) };
    wchar_t host[256] = L"", path[4096] = L"";
    u.lpszHostName = host; u.dwHostNameLength = 256;
    u.lpszUrlPath = path; u.dwUrlPathLength = 4096;
    if (WinHttpCrackUrl(url.c_str(), 0, 0, &u))
        if (HINTERNET ss = WinHttpOpen(L"AlolaHawaiCpp-instalador", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0))
        {
            WinHttpSetTimeouts(ss, 10000, 10000, 20000, 30000);
            if (HINTERNET c = WinHttpConnect(ss, host, u.nPort, 0))
            {
                if (HINTERNET r = WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                     u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0))
                {
                    if (WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr))
                    {
                        DWORD st = 0, n = sizeof(st);
                        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &st, &n, WINHTTP_NO_HEADER_INDEX);
                        wchar_t lb[32] = L"";
                        DWORD ln = sizeof(lb);
                        unsigned long long total = 0, got = 0;
                        if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lb, &ln, WINHTTP_NO_HEADER_INDEX)) total = _wcstoui64(lb, nullptr, 10);
                        FILE* f = st == 200 ? _wfopen(zip.c_str(), L"wb") : nullptr;
                        if (f)
                        {
                            ok = true;
                            std::vector<char> buf(65536);
                            int last = -1;
                            for (;;)
                            {
                                if (gParaDown) { ok = false; erro = T(L"Atualização cancelada.", L"Update cancelled."); break; }
                                DWORD rd = 0;
                                if (!WinHttpReadData(r, buf.data(), (DWORD)buf.size(), &rd)) { ok = false; break; }
                                if (rd == 0) break;
                                if (fwrite(buf.data(), 1, rd, f) != rd) { ok = false; break; }
                                got += rd;
                                if (total) { const int pc = (int)(got * 1000 / total); if (pc != last) { last = pc; PostMessageW(gJan, WM_PACOTE_PROG, pc, 0); } }
                            }
                            if (total && got != total) ok = false;
                            if (fclose(f) != 0) ok = false;   // (v0.7, Astra J07) a zip not written whole is not opened
                        }
                        else if (st != 200) erro = std::wstring(T(L"O GitHub respondeu ", L"GitHub answered ")) + std::to_wstring(st) + L".";
                    }
                    WinHttpCloseHandle(r);
                }
                WinHttpCloseHandle(c);
            }
            WinHttpCloseHandle(ss);
        }
    if (ok && !gParaDown)
    {
        // 2. opened with Windows' own tar, in a folder of its own; it must be a whole package of this project
        CreateDirectoryW(pasta.c_str(), nullptr);
        wchar_t sys[MAX_PATH] = L"";
        GetSystemDirectoryW(sys, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(sys) + L"\\tar.exe\" -xf \"" + zip + L"\" -C \"" + SemBarra(pasta) + L"\"";
        STARTUPINFOW si { sizeof(si) };
        PROCESS_INFORMATION pi {};
        DWORD code = 1;
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        {
            if (WaitForSingleObject(pi.hProcess, 180000) == WAIT_TIMEOUT) { TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, INFINITE); }
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        ok = code == 0 && Existe(pasta + L"Instalador.exe") && Existe(pasta + kMotor) && Existe(pasta + kExe) && Existe(pasta + kLauncher);
        if (!ok) erro = T(L"O pacote baixado veio incompleto. Tente de novo.", L"The downloaded package is incomplete. Try again.");
        // (v0.7, Astra J07) the version inside must be the one offered (the tag "v0.7.0-alpha" vs the exe's 0.7.0.x)
        if (ok && !gVersaoNova.empty())
        {
            std::vector<int> tag;
            for (size_t i = 0; i < gVersaoNova.size() && tag.size() < 3;)
                if (iswdigit(gVersaoNova[i])) { int v = 0; while (i < gVersaoNova.size() && iswdigit(gVersaoNova[i])) v = v * 10 + (gVersaoNova[i++] - L'0'); tag.push_back(v); }
                else if (tag.empty() || gVersaoNova[i] == L'.') i++;
                else break;
            const std::vector<int> dentro = VersaoExe(pasta + kExe);
            if (tag.size() == 3 && (dentro.size() < 3 || !std::equal(tag.begin(), tag.end(), dentro.begin())))
            {
                ok = false;
                erro = std::wstring(T(L"O pacote baixado não é a versão ", L"The downloaded package is not version ")) + gVersaoNova +
                       T(L" (veio ", L" (it is ") + VersaoTxt(dentro) + T(L"). Nada foi instalado.", L"). Nothing was installed.");
            }
        }
        if (gParaDown) { ok = false; erro = T(L"Atualização cancelada.", L"Update cancelled."); }   // (asked during the unpacking)
    }
    else if (gParaDown) erro = T(L"Atualização cancelada.", L"Update cancelled.");
    else if (erro.empty()) erro = T(L"O download falhou. Confira a internet e tente de novo.", L"The download failed. Check your connection and try again.");
    DeleteFileW(zip.c_str());
    if (!ok)
    {
        SHFILEOPSTRUCTW op {};   // (a half-opened folder goes away)
        std::wstring dup = SemBarra(pasta) + L'\0';
        op.wFunc = FO_DELETE;
        op.pFrom = dup.c_str();
        op.fFlags = FOF_NO_UI;
        SHFileOperationW(&op);
    }
    PostMessageW(gJan, WM_PACOTE_FIM, ok, (LPARAM)new std::wstring(ok ? pasta : erro));
    return 0;
}
void ComecaPacote()
{
    if (gEstado != FORM) return;   // (v0.7, Astra J08) something already started (a manual action before the timer)
    if (!Atualiza::LinkNosso(Utf8(gUrlNova)) && !getenv("INSTALADOR_TESTE_URL"))   // (only this project's releases)
    {
        gErro = T(L"Link de atualização desconhecido: nada foi baixado.", L"Unknown update link: nothing was downloaded.");
        return;
    }
    gEstado = TRABALHO;
    gAtualizando = true;
    gBaixandoPacote = true;
    gProg = 0;
    gEtapa = std::wstring(T(L"Baixando a versão ", L"Downloading version ")) + gVersaoNova + L"…";
    if (HANDLE t = CreateThread(nullptr, 0, BaixaPacote, new Baixa { gUrlNova }, 0, nullptr)) CloseHandle(t);
    else { gEstado = FORM; gBaixandoPacote = false; gErro = T(L"Não consegui começar o download.", L"Could not start the download."); }
}
void Comecar()
{
    gErro.clear();
    if (gEstado != FORM) return;
    // (a .cia in the ROM field - the tests' INSTALADOR_ROM, or "All files" in the picker: it is the update)
    if (!gRom.empty() && EhCia(gRom)) { gCia = gRom; gCiaNome = gRomNome; gRom.clear(); gRomNome.clear(); }
    gAtualizando = ModoAtualizar();
    // (v0.7, Astra J05) the same rule as the greyed-out button: Enter / the timer reach here without the button
    if (gAtualizando && gInst.versao.size() == 4 && gVerPac.size() == 4 && gInst.versao > gVerPac)
    {
        gErro = std::wstring(T(L"Esta pasta já tem uma versão mais nova (", L"This folder already has a newer version (")) + VersaoTxt(gInst.versao) +
                T(L") que este pacote. Nada foi mudado.", L") than this package. Nothing was changed.");
        return;
    }
    gModoCia = !gAtualizando && gRom.empty() && !gCia.empty();   // (v0.7) the update alone
    gCiaDepois = !gAtualizando && !gRom.empty() && !gCia.empty();   // the game, then its update
    gFase1Ok = false;
    if (!gAtualizando)
    {
        if (gRom.empty() && gCia.empty()) { gErro = T(L"Escolha a ROM do jogo primeiro.", L"Choose the game's ROM first."); return; }
        if (!gRom.empty())
        {
            const std::wstring e = ConfereRom(gRom, &gRomNome);
            if (!e.empty()) { gErro = e; return; }
        }
        if (!gCia.empty())
        {
            const std::wstring e = ConfereRom(gCia, &gCiaNome);
            if (!e.empty()) { gErro = e; return; }
            const wchar_t* jogoCia = JogoDaCia(gCiaNome);
            if (!gRom.empty())
            {
                // (11/12) the update must be the chosen ROM's game
                if (gRomNome != std::wstring(L"Pokémon ") + jogoCia)
                {
                    gErro = std::wstring(T(L"A atualização escolhida é do Pokémon ", L"The update chosen is for Pokémon ")) + jogoCia +
                            T(L", mas a ROM é do ", L", but the ROM is ") + gRomNome + T(L". Escolha a atualização do mesmo jogo.", L". Choose the update of the same game.");
                    return;
                }
            }
            else
            {
                // (v0.7) the update's own game must be installed here (exact names: "Moon" is also inside "Ultra Moon")
                bool temJogo = false;
                for (size_t a = 0; a <= gInst.jogos.size();)
                {
                    size_t b = gInst.jogos.find(L", ", a);
                    if (b == std::wstring::npos) b = gInst.jogos.size();
                    if (gInst.jogos.compare(a, b - a, jogoCia) == 0) temJogo = true;
                    a = b + 2;
                }
                if (!gInst.existe || !temJogo)
                {
                    gErro = std::wstring(T(L"Instale primeiro o Pokémon ", L"Install Pokémon ")) + jogoCia +
                            T(L" nesta pasta, ou escolha também a ROM dele: o jogo e a atualização são instalados juntos.",
                              L" in this folder first, or choose its ROM too: the game and the update are installed together.");
                    return;
                }
            }
        }
    }
    gLog.clear();
    gProg = 0;
    gEtapa = T(L"Começando…", L"Starting…");
    gCancelando = false;
    if (!IniciaMotor()) return;
    gEstado = TRABALHO;
    Saida(gAtualizando ? L"modo atualizar" : L"modo instalar");
}
void Cancelar()
{
    if (gBaixandoPacote) { gParaDown = true; gCancelando = true; gEtapa = T(L"Cancelando…", L"Cancelling…"); return; }
    if (gEstado != TRABALHO || gCancelando) return;
    // (v0.7, Astra J10) "Cancelling" only when the request reached the engine; otherwise it is said, and Cancel stays
    DWORD n = 0;
    if (!gEntrada || !WriteFile(gEntrada, "cancelar\n", 9, &n, nullptr) || n != 9)
    {
        gErro = T(L"Não consegui pedir ao instalador para parar: ele continua até terminar (nada fica pela metade).",
                  L"Could not ask the installer to stop: it carries on until it ends (nothing is left half-done).");
        return;
    }
    gCancelando = true;
    gEtapa = T(L"Cancelando… (o que esta instalação copiou é apagado)", L"Cancelling… (what this installation copied is deleted)");
}

// ---- pickers
void EscolherRom(HWND w)
{
    wchar_t buf[MAX_PATH * 2] = L"";
    OPENFILENAMEW ofn { sizeof(ofn) };
    ofn.hwndOwner = w;
    ofn.lpstrFilter = EN() ? Tr(L"3DS ROM (*.3ds; *.cci)\0*.3ds;*.cci\0All files\0*.*\0")
                          : L"ROM de 3DS (*.3ds; *.cci)\0*.3ds;*.cci\0Todos os arquivos\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrTitle = T(L"Escolha a sua ROM de Pokémon Sun, Moon, Ultra Sun ou Ultra Moon (descriptografada)", L"Choose your Pokémon Sun, Moon, Ultra Sun or Ultra Moon ROM (decrypted)");
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    std::wstring nome;
    const std::wstring e = ConfereRom(buf, &nome);
    if (!e.empty()) { gErro = e; return; }
    if (EhCia(buf)) { gCia = buf; gCiaNome = nome; }   // (an update: to its own field)
    else { gRom = buf; gRomNome = nome; }
    gErro.clear();
}
void EscolherCia(HWND w)
{
    wchar_t buf[MAX_PATH * 2] = L"";
    OPENFILENAMEW ofn { sizeof(ofn) };
    ofn.hwndOwner = w;
    ofn.lpstrFilter = EN() ? Tr(L"3DS update (*.cia)\0*.cia\0All files\0*.*\0") : L"Atualização de 3DS (*.cia)\0*.cia\0Todos os arquivos\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrTitle = T(L"Escolha a atualização 1.2 do jogo (.cia, descriptografada)", L"Choose the game's 1.2 update (.cia, decrypted)");
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    std::wstring nome;
    const std::wstring e = ConfereRom(buf, &nome);
    if (!e.empty()) { gErro = e; return; }
    if (!EhCia(buf)) { gErro = T(L"Esse arquivo é uma ROM: escolha-o no campo de cima.", L"That file is a ROM: choose it in the field above."); return; }
    gCia = buf;
    gCiaNome = nome;
    gErro.clear();
}
void EscolherPasta(HWND w)
{
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    DWORD op = 0;
    d->GetOptions(&op);
    d->SetOptions(op | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    d->SetTitle(T(L"Onde instalar", L"Where to install"));
    if (SUCCEEDED(d->Show(w)))
    {
        IShellItem* it = nullptr;
        if (SUCCEEDED(d->GetResult(&it)))
        {
            PWSTR p = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p)))
            {
                std::wstring s = SemBarra(p);
                const std::wstring base = s.substr(s.find_last_of(L"\\/") + 1);
                // a folder that is an install keeps its name; another one gets "Pokemon Alola PC" inside it
                if (_wcsicmp(base.c_str(), L"Pokemon Alola PC") != 0 && !InstalacaoEm(s).existe) s += L"\\Pokemon Alola PC";
                gDest = s;
                RefazEstado();
                gErro.clear();
                CoTaskMemFree(p);
            }
            it->Release();
        }
    }
    d->Release();
}

// ---- drawing
// ids: 50 ROM, 51 folder, 52 forget the ROM, 60 details, 70 start, 71 close, 72 cancel, 73 open the launcher
void Caixa(float x, float y, float w, float h, const std::wstring& t, bool vazio)
{
    Ret(x, y, w, h, 4, Controle(), BordaClara());
    Ret(x + 1, y + h - 1, w - 2, 1, 0, LinhaForte());
    Txt(t, x + 12, y, w - 24, h, 13, NORMAL, vazio ? TxTer() : TxPri());
}
// what the balloon says over a text that ends in "…"
const wchar_t* ExplicaReticencias(const std::wstring& s)
{
    if (s == T(L"Procurar…", L"Browse…"))
        return T(L"Abre uma janela para você escolher o arquivo ou a pasta no seu PC.", L"Opens a window to choose the file or the folder on your PC.");
    return T(L"Em andamento: espere terminar.", L"In progress: wait for it to finish.");
}
void Desenha(float W, float H)
{
    gExplica = ExplicaReticencias;
    gAlvos.clear();
    gCortados.clear();
    if (gMica) RT->Clear(D2D1::ColorF(0, 0, 0, 0));
    else RT->Clear(F(Fundo()));
    RT->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    const float px = 32, pw = W - 64;
    float y = 22;
    Grad(px, y, 48, 48, 10, C(0xAA7DFF), C(0xFFA032));
    Icone(0xE7FC, px, y, 20, C(0xFFFFFF), 48);
    const bool atu = gEstado == FORM ? ModoAtualizar() : gAtualizando;
    const bool cia = gEstado == FORM ? ModoCia() : gModoCia;   // (the update alone, or its part of ROM + update)
    Txt(cia ? T(L"Instalar a atualização 1.2", L"Install the 1.2 update")
        : atu ? T(L"Atualizar o Pokémon Alola PC", L"Update Pokémon Alola PC") : T(L"Instalar o Pokémon Alola PC", L"Install Pokémon Alola PC"),
        px + 64, y - 2, pw - 64, 32, 20, SEMI, TxPri(), DWRITE_TEXT_ALIGNMENT_LEADING, &gFonteD);
    Txt(std::wstring(L"Sun · Moon · Ultra Sun · Ultra Moon  ·  ") + T(L"versão ", L"version ") + VersaoTxt(gVerPac) + L" alpha",
        px + 64, y + 28, pw - 64, 22, 13, NORMAL, TxSec());
    y += 72;
    Ret(16, y, W - 32, H - y - 76, 8, Camada(), BordaClara());
    float yy = y + 20;
    const float ix = px + 4, iw = pw - 8;

    if (gEstado == FORM)
    {
        if (!gErro.empty())
        {
            BarraAviso(ix, yy, iw, 52, 2, T(L"Não deu", L"Not possible"), gErro);
            yy += 64;
        }
        if (gInst.existe)
        {
            const bool mais = gInst.versao.size() == 4 && gVerPac.size() == 4 && gInst.versao > gVerPac;
            const bool igual = gInst.versao.size() == 4 && gInst.versao == gVerPac;
            const std::wstring tit = mais ? std::wstring(T(L"Esta pasta já tem uma versão mais nova", L"This folder already has a newer version"))
                                   : igual ? std::wstring(T(L"Esta pasta já está na versão ", L"This folder is already on version ")) + VersaoTxt(gInst.versao)
                                           : std::wstring(T(L"Encontrei o Alola PC ", L"Found Alola PC ")) + VersaoTxt(gInst.versao) + T(L" neste PC", L" on this PC");
            const std::wstring sub = std::wstring(T(L"Com ", L"With ")) + gInst.jogos + L". " +
                (gRom.empty() && !gCia.empty() ? T(L"A atualização é instalada no jogo dela, nesta pasta. Os saves continuam.", L"The update goes into its game, in this folder. Your saves stay.")
                 : gRom.empty() ? (igual ? T(L"\"Atualizar\" confere e repara a instalação.", L"\"Update\" checks and repairs the install.")
                                       : T(L"A ROM não é necessária e os seus saves continuam (é feito um backup antes).", L"No ROM needed and your saves stay (they are backed up first)."))
                              : T(L"Com a ROM escolhida, o jogo dela é adicionado.", L"With the ROM chosen, its game is added."));
            Ret(ix, yy, iw, 64, 4, InfoFundo(), BordaClara());
            Ret(ix + 16, yy + 22, 20, 20, 10, mais ? AvisoIc() : gAcc);
            Icone(mais ? 0xE814 : 0xE73E, ix + 16, yy + 22, 10, gEscuro ? C(0) : C(0xFFFFFF), 20);
            Txt(tit, ix + 50, yy + 10, iw - 66, 22, 14, SEMI, TxPri());
            Txt(sub, ix + 50, yy + 32, iw - 66, 22, 13, NORMAL, TxSec());
            yy += 80;
        }
        else if (gErro.empty())
        {
            Txt(T(L"Instala o jogo a partir da sua ROM (uma vez só) e compila o código nativo neste PC. Nada do jogo vem com o porte.",
                  L"Installs the game from your ROM (only once) and compiles the native code on this PC. Nothing from the game comes with the port."),
                ix, yy, iw, 40, 13, NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
            yy += 48;
        }
        auto linha = [&](wchar_t ic, const std::wstring& tit, const std::wstring& sub, const std::wstring& val, bool vazio, int id) {
            Ret(ix, yy, iw, 76, 4, gHover == id ? CartaoHv() : Cartao(), Borda());
            Icone(ic, ix + 16, yy + 22, 16, TxPri(), 32);
            const bool duas = Largura(sub, 12) > iw - 560;   // (22/12: the 1.2 update's explanation was cut)
            Txt(tit, ix + 62, yy + (duas ? 8 : 14), iw - 560, 22, 14, NORMAL, TxPri());
            if (duas) Txt(sub, ix + 62, yy + 31, iw - 560, 34, 12, NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
            else Txt(sub, ix + 62, yy + 36, iw - 560, 22, 12, NORMAL, TxSec());
            Caixa(ix + iw - 476, yy + 20, 340, 34, val, vazio);
            Botao(ix + iw - 124, yy + 20, 108, 34, T(L"Procurar…", L"Browse…"), false, id);
            yy += 80;
        };
        linha(0xE8E5, T(L"ROM do jogo", L"Game ROM"),
              gRom.empty() ? std::wstring(gInst.existe ? T(L"Opcional: adiciona outro jogo", L"Optional: adds another game") : T(L"Sua cópia, descriptografada (.3ds)", L"Your copy, decrypted (.3ds)"))
                           : gRomNome,
              gRom.empty() ? std::wstring(T(L"Nenhuma escolhida", L"None chosen")) : gRom, gRom.empty(), 50);
        if (!gRom.empty())
        {
            // (an "x" inside the ROM box: back to "no ROM" = update / nothing chosen)
            const float xx = ix + iw - 136 - 32, xy = yy - 80 + 22;
            Ret(xx, xy, 30, 30, 4, gHover == 52 ? ControleHv() : (gEscuro ? C(0x2D2D2D) : C(0xFBFBFB)));
            Icone(0xE711, xx, xy, 10, TxSec(), 30);
            Regiao(xx, xy, 30, 30, 52);
        }
        // (11/12, v0.7) the 1.2 update: its own field, optional
        linha(0xE777, T(L"Atualização 1.2 (opcional)", L"1.2 update (optional)"),
              gCia.empty() ? std::wstring(T(L"O .cia do mesmo jogo, descriptografado. Sem ele, o jogo fica na 1.0.", L"The same game's .cia, decrypted. Without it the game stays 1.0."))
                           : gCiaNome,
              gCia.empty() ? std::wstring(T(L"Nenhuma escolhida", L"None chosen")) : gCia, gCia.empty(), 53);
        if (!gCia.empty())
        {
            const float xx = ix + iw - 136 - 32, xy = yy - 80 + 22;
            Ret(xx, xy, 30, 30, 4, gHover == 54 ? ControleHv() : (gEscuro ? C(0x2D2D2D) : C(0xFBFBFB)));
            Icone(0xE711, xx, xy, 10, TxSec(), 30);
            Regiao(xx, xy, 30, 30, 54);
        }
        linha(0xE838, T(L"Instalar em", L"Install to"),
              gInst.existe ? T(L"A pasta que já tem o jogo", L"The folder that has the game") : T(L"Uma pasta nova ou que já tem o jogo", L"A new folder or one with the game"),
              gDest, false, 51);
        yy += 6;
        Icone(0xE946, ix - 6, yy, 12, TxSec(), 22);
        Txt(ModoAtualizar() ? T(L"Leva alguns segundos e precisa de uns 300 MB livres. Se o código nativo precisar ser recompilado: alguns minutos e uns 2 GB livres.",
                                L"Takes a few seconds and needs about 300 MB free. If the native code has to be rebuilt: a few minutes and about 2 GB free.")
                            : T(L"Precisa de cerca de 6 GB livres durante a instalação (3,6 GB depois). Leva uns 8 minutos por jogo.",
                                L"Needs about 6 GB free during the installation (3.6 GB afterwards). Takes about 8 minutes per game."),
            ix + 20, yy, iw - 20, 22, 12, NORMAL, TxSec());
    }
    else
    {
        const bool pronto = gEstado == PRONTO;
        Txt(pronto ? (atu ? T(L"Atualizado", L"Updated") : T(L"Instalado", L"Installed"))
                   : gCancelando ? T(L"Cancelando…", L"Cancelling…") : atu ? T(L"Atualizando…", L"Updating…") : T(L"Instalando…", L"Installing…"),
            ix, yy, iw, 30, 18, SEMI, TxPri(), DWRITE_TEXT_ALIGNMENT_LEADING, &gFonteD);
        yy += 38;
        Txt(gEtapa, ix, yy, iw - 70, 22, 14, NORMAL, TxSec());
        wchar_t pc[16];
        swprintf(pc, 16, L"%d%%", (int)(gProg * 100 + 0.5f));
        Txt(pc, ix + iw - 60, yy, 60, 22, 14, NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_TRAILING);
        yy += 32;
        Ret(ix, yy + 1, iw, 1, 0.5f, LinhaForte());
        Ret(ix, yy - 0.5f, std::max(6.f, iw * gProg), 3, 1.5f, pronto ? Ok() : gAcc);
        yy += 26;
        const float eh = gDetalhes ? H - yy - 110 : 52;
        Ret(ix, yy, iw, eh, 4, gHover == 60 ? CartaoHv() : Cartao(), Borda());
        Icone(0xE9D9, ix + 14, yy + 10, 14, TxPri(), 32);
        Txt(T(L"Detalhes", L"Details"), ix + 56, yy, 200, 52, 14, NORMAL, TxPri());
        Icone(gDetalhes ? 0xE70E : 0xE70D, ix + iw - 46, yy + 10, 11, TxSec(), 32);
        Regiao(ix, yy, iw, 52, 60);
        if (gDetalhes)
        {
            Ret(ix + 1, yy + 52, iw - 2, 1, 0, Borda());
            static const std::wstring mono = TemFonte(L"Cascadia Mono") ? L"Cascadia Mono" : L"Consolas";
            const int cabe = std::max(1, (int)((eh - 64) / 19));
            const int ini = std::max(0, (int)gLog.size() - cabe);
            for (int i = ini; i < (int)gLog.size(); i++)
                Txt(gLog[i], ix + 20, yy + 60 + (i - ini) * 19, iw - 40, 19, 11.5f, NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_LEADING, &mono);
        }
    }

    const float by = H - 60;
    Ret(0, by - 16, W, 1, 0, BordaClara());
    if (gEstado == FORM)
    {
        const bool mais = gInst.existe && gRom.empty() && gInst.versao.size() == 4 && gVerPac.size() == 4 && gInst.versao > gVerPac;
        Botao(W - 32 - 140, by, 140, 34, ModoAtualizar() ? T(L"Atualizar", L"Update") : T(L"Instalar", L"Install"), true, 70,
              ModoAtualizar() ? 0xE895 : 0xE896, !mais);
        Botao(W - 32 - 140 - 12 - 110, by, 110, 34, T(L"Fechar", L"Close"), false, 71);
    }
    else if (gEstado == TRABALHO) Botao(W - 32 - 120, by, 120, 34, T(L"Cancelar", L"Cancel"), false, 72, 0, !gCancelando);
    else
    {
        Botao(W - 32 - 170, by, 170, 34, T(L"Abrir o launcher", L"Open the launcher"), true, 73, 0xE768);
        Botao(W - 32 - 170 - 12 - 110, by, 110, 34, T(L"Fechar", L"Close"), false, 71);
    }
    if (const char* mo = getenv("INSTALADOR_MOUSE")) sscanf(mo, "%f,%f", &gMouseX, &gMouseY);   // (test aid)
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
        if (FAILED(gD2->CreateHwndRenderTarget(p, D2D1::HwndRenderTargetProperties(w, D2D1::SizeU(rc.right, rc.bottom)), &gAlvoJanela))) return;
    }
    gAlvoJanela->SetDpi(gDpi, gDpi);
    RT = gAlvoJanela;
    const D2D1_SIZE_F sz = gAlvoJanela->GetSize();
    gAlvoJanela->BeginDraw();
    Desenha(sz.width, sz.height);
    if (gAlvoJanela->EndDraw() == (HRESULT)D2DERR_RECREATE_TARGET) { gAlvoJanela->Release(); gAlvoJanela = nullptr; }
}
// (test aid) INSTALADOR_FOTO=<file.bmp>: the window drawn into a picture, then quit
void Foto(HWND w, const char* arq)
{
    RECT cr;
    GetClientRect(w, &cr);
    HDC sdc = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(sdc);
    BITMAPINFO bi {};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), cr.right, -cr.bottom, 1, 32, BI_RGB };
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ ob = SelectObject(dc, bmp);
    ID2D1DCRenderTarget* dcrt = nullptr;
    const D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), gDpi, gDpi);
    if (SUCCEEDED(gD2->CreateDCRenderTarget(&p, &dcrt)) && SUCCEEDED(dcrt->BindDC(dc, &cr)))
    {
        gMica = false;
        RT = dcrt;
        dcrt->BeginDraw();
        Desenha(cr.right * 96.f / gDpi, cr.bottom * 96.f / gDpi);
        dcrt->EndDraw();
    }
    if (dcrt) dcrt->Release();
    GdiFlush();
    const DWORD n = (DWORD)cr.right * cr.bottom * 4;
    BITMAPFILEHEADER fh { 0x4D42, (DWORD)(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + n), 0, 0, (DWORD)(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)) };
    if (FILE* f = fopen(arq, "wb")) { fwrite(&fh, sizeof(fh), 1, f); fwrite(&bi.bmiHeader, sizeof(BITMAPINFOHEADER), 1, f); fwrite(bits, 1, n, f); fclose(f); }
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, sdc);
}

void Fechar(HWND w)
{
    if (gEstado == TRABALHO)
    {
        if (!gAuto && MessageBoxW(w, T(L"A instalação ainda não terminou. Cancelar e fechar?\n\n(o que esta instalação já copiou é apagado; o que já estava na pasta fica como estava)",
                                      L"The installation has not finished yet. Cancel and close?\n\n(what this installation copied so far is deleted; what was already in the folder stays as it was)"),
                                    T(L"Instalador", L"Installer"), MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
        gFecharDepois = true;   // (Astra I1) the engine stops and cleans up by itself; the window closes when it has
        Cancelar();
        InvalidateRect(w, nullptr, FALSE);
        return;
    }
    DestroyWindow(w);
}

LRESULT CALLBACK Proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m)
    {
    case WM_CREATE:
        AplicaJanela(w);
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
    case WM_SIZE:
        if (gAlvoJanela) gAlvoJanela->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_DPICHANGED:
    {
        RECT r = { ((const RECT*)lp)->left, ((const RECT*)lp)->top, 0, 0 };   // (always the whole 880x700 at the new scale)
        r.right = r.left + MulDiv(880, HIWORD(wp), 96);
        r.bottom = r.top + MulDiv(700, HIWORD(wp), 96);
        gDpi = CabeNaTela(r, HIWORD(wp), 880, 700, false);
        SetWindowPos(w, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_SETTINGCHANGE:
        if (lp && lstrcmpW((LPCWSTR)lp, L"ImmersiveColorSet") == 0) { LeTema(); AplicaJanela(w); InvalidateRect(w, nullptr, FALSE); }
        return 0;
    case WM_MOUSEMOVE:
    {
        const float k = 96.f / gDpi;
        const int h = Acerta(GET_X_LPARAM(lp) * k, GET_Y_LPARAM(lp) * k);
        const bool balao = MouseEm(GET_X_LPARAM(lp) * k, GET_Y_LPARAM(lp) * k);
        if (h != gHover || balao) { gHover = h; InvalidateRect(w, nullptr, FALSE); }
        TRACKMOUSEEVENT t { sizeof(t), TME_LEAVE, w, 0 };
        static const bool semSaida = getenv("LAUNCHER_SEM_SAIDA") != nullptr;   // (test aid: mouse messages with the real cursor elsewhere)
        if (!semSaida) TrackMouseEvent(&t);
        return 0;
    }
    case WM_MOUSELEAVE: gHover = -1; MouseEm(-1, -1); gPress = -1; InvalidateRect(w, nullptr, FALSE); return 0;
    case WM_LBUTTONDOWN:
    {
        const float k = 96.f / gDpi;
        gPress = Acerta(GET_X_LPARAM(lp) * k, GET_Y_LPARAM(lp) * k);
        SetCapture(w);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP:
    {
        ReleaseCapture();
        const float k = 96.f / gDpi;
        const int h = Acerta(GET_X_LPARAM(lp) * k, GET_Y_LPARAM(lp) * k), p = gPress;
        gPress = -1;
        InvalidateRect(w, nullptr, FALSE);
        if (h < 0 || h != p) return 0;
        if (h == 50 && gEstado == FORM) EscolherRom(w);
        else if (h == 51 && gEstado == FORM) EscolherPasta(w);
        else if (h == 52) { gRom.clear(); gRomNome.clear(); }
        else if (h == 53 && gEstado == FORM) EscolherCia(w);
        else if (h == 54) { gCia.clear(); gCiaNome.clear(); }
        else if (h == 60) gDetalhes = !gDetalhes;
        else if (h == 70) Comecar();
        else if (h == 71) Fechar(w);
        else if (h == 72) Cancelar();
        else if (h == 73)
        {
            const std::wstring d = SemBarra(gDest) + L"\\";
            const std::wstring l = Existe(d + kLauncher) ? d + kLauncher : d + kExe;
            // (v0.7, Astra J09) closed only when it opened; otherwise the reason and the file, and the window stays
            if ((INT_PTR)ShellExecuteW(w, L"open", l.c_str(), nullptr, d.c_str(), SW_SHOWNORMAL) > 32) DestroyWindow(w);
            else
            {
                gErro = std::wstring(T(L"Não consegui abrir ", L"Could not open ")) + l +
                        T(L" (sumiu, ou o antivírus bloqueou). Abra a pasta e tente de novo.", L" (missing, or blocked by an antivirus). Open the folder and try again.");
                MessageBoxW(w, gErro.c_str(), T(L"Instalador", L"Installer"), MB_ICONERROR);
            }
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) Fechar(w);
        else if (wp == VK_RETURN && gEstado == FORM) { Comecar(); InvalidateRect(w, nullptr, FALSE); }
        return 0;
    case WM_LINHA:
    {
        std::wstring* l = (std::wstring*)lp;
        const std::wstring s = *l;
        delete l;
        if ((unsigned)wp != gGer) return 0;   // (Astra J04) an older attempt
        Saida(s);
        if (s.rfind(L"P ", 0) == 0)
        {
            const size_t e = s.find(L' ', 2);
            gProg = std::clamp((float)_wtof(s.substr(2, e - 2).c_str()), 0.f, 1.f);
            // (11/12) ROM + update: the game is the first half of the bar, the update the second
            if (gCiaDepois) gProg *= 0.5f;
            else if (gFase1Ok) gProg = 0.5f + gProg * 0.5f;
            if (!gCancelando && e != std::wstring::npos)
                gEtapa = (gCiaDepois ? std::wstring(L"1/2 · ") : gFase1Ok ? std::wstring(L"2/2 · ") : std::wstring()) + s.substr(e + 1);
        }
        else if (s.rfind(L"L ", 0) == 0) gLog.push_back(s.substr(2));
        else if (s.rfind(L"OK ", 0) == 0 && gCiaDepois) { gFase1Ok = true; gLog.push_back(T(L"Jogo instalado. Agora, a atualização 1.2.", L"Game installed. Now the 1.2 update.")); }
        else if (s.rfind(L"OK ", 0) == 0) { gEstado = PRONTO; gProg = 1; gEtapa = gAtualizando ? T(L"Pronto. Os saves continuam.", L"Done. Your saves stay.") : T(L"Pronto. A ROM original já pode ser guardada.", L"Done. The original ROM can now be stored away."); }
        else if (s.rfind(L"ERRO ", 0) == 0 || s.rfind(L"CANCELADO ", 0) == 0)
        {
            // (v0.7, Astra J11) the engine escapes "\" as "\\" and a line break as "\n": undone symmetrically, so a path
            // like D:\novo\nativo.dll stays whole
            const std::wstring cru = s.substr(s.find(L' ') + 1);
            std::wstring msg;
            for (size_t p = 0; p < cru.size(); p++)
            {
                if (cru[p] == L'\\' && p + 1 < cru.size() && cru[p + 1] == L'\\') { msg += L'\\'; p++; }
                else if (cru[p] == L'\\' && p + 1 < cru.size() && cru[p + 1] == L'n') { msg += L' '; p++; }
                else msg += cru[p];
            }
            gErro = msg;
            gLog.push_back(msg);
            // (Astra J04) the form comes back on WM_FIM, once the engine has really ended: no new attempt before that
        }
        else if (!s.empty()) gLog.push_back(s);   // (anything else the engine printed)
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_FIM:   // the engine ended
        if ((unsigned)lp != gGer) return 0;   // (Astra J04) an older attempt
        if (gEntrada) { CloseHandle(gEntrada); gEntrada = nullptr; }
        if (gProc) { CloseHandle(gProc); gProc = nullptr; }
        // (11/12) ROM + update: the game ended well - now the update, on the same folder
        if (gCiaDepois && gFase1Ok && gEstado == TRABALHO && !gCancelando && gErro.empty())
        {
            gCiaDepois = false;
            gModoCia = true;
            RefazEstado();
            Saida(L"fase 2: atualizacao");
            gEtapa = T(L"2/2 · Instalando a atualização 1.2…", L"2/2 · Installing the 1.2 update…");
            if (IniciaMotor()) { InvalidateRect(w, nullptr, FALSE); return 0; }
            gEstado = FORM;   // (could not start the engine: gErro says why)
        }
        // (24/12) cancelled just after the game was in: it is installed, only the update was not (it said "stopped before finishing (code 0)")
        if (gFase1Ok && gCiaDepois && gCancelando && gErro.empty() && gEstado == TRABALHO) gErro = T(L"Atualização cancelada.", L"Update cancelled.");
        gCiaDepois = false;
        if (gFase1Ok) { gRom.clear(); gRomNome.clear(); }   // (24/12) the game is in: trying the update again does not install the game again (8 minutes)
        if (gEstado == TRABALHO && !gErro.empty()) gEstado = FORM;   // (it said ERRO / CANCELADO)
        else if (gEstado == TRABALHO)   // it ended without saying how
        {
            gEstado = FORM;
            gErro = std::wstring(T(L"O instalador_motor.exe parou sem terminar (código ", L"instalador_motor.exe stopped before finishing (code ")) + std::to_wstring(wp) + L").";
        }
        gCancelando = false;
        RefazEstado();
        Saida(gEstado == PRONTO ? L"fim" : (L"erro " + gErro));
        if (gFecharDepois || gAuto) { DestroyWindow(w); return 0; }
        if (gEstado == FORM && !gErro.empty()) MessageBoxW(w, gErro.c_str(), T(L"Instalador", L"Installer"), MB_ICONERROR);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_PACOTE_PROG:
        gProg = wp / 1000.f;
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_PACOTE_FIM:
    {
        std::wstring* r = (std::wstring*)lp;
        const std::wstring v = *r;
        delete r;
        gBaixandoPacote = false;
        gCancelando = false;
        Saida(wp ? L"pacote " + v : L"erro " + v);
        if (wp && (gParaDown || gFecharDepois))   // (cancelled after all: the new installer is never opened, its folder goes)
        {
            SHFILEOPSTRUCTW op {};
            std::wstring dup = SemBarra(v) + L'\0';
            op.wFunc = FO_DELETE;
            op.pFrom = dup.c_str();
            op.fFlags = FOF_NO_UI;
            SHFileOperationW(&op);
            gErro = T(L"Atualização cancelada.", L"Update cancelled.");
            gEstado = FORM;
            gParaDown = false;
            if (gFecharDepois || gAuto) { DestroyWindow(w); return 0; }
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        gParaDown = false;
        if (wp)   // the new version's installer updates the folder (this one may be in it, and must not be running)
        {
            const std::wstring args = L"--pasta \"" + SemBarra(gDest) + L"\" --auto-atualizar";
            if ((INT_PTR)ShellExecuteW(w, L"open", (v + L"Instalador.exe").c_str(), args.c_str(), v.c_str(), SW_SHOWNORMAL) > 32)
            {
                DestroyWindow(w);
                return 0;
            }
            gErro = T(L"Não consegui abrir o instalador da versão nova.", L"Could not open the new version's installer.");
        }
        else gErro = v;
        gEstado = FORM;
        if (gFecharDepois || gAuto) { DestroyWindow(w); return 0; }
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_CLOSE:
        Fechar(w);
        return 0;
    case WM_TIMER:
        KillTimer(w, wp);
        if (wp == 1) { Comecar(); if (gEstado == FORM) { Saida(L"erro " + gErro); DestroyWindow(w); } }
        else if (wp == 3 && gEstado == FORM) { if (gUrlNova.empty()) Comecar(); else ComecaPacote(); if (gEstado == FORM && gAuto) { Saida(L"erro " + gErro); DestroyWindow(w); } }
        else if (wp == 2) Fechar(w);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

// every way this exe is called besides the window: handed to the engine as it is (same console / pipe, same code)
bool ModoDoMotor(int argc, wchar_t** argv)
{
    for (int i = 1; i < argc; i++)
        for (const wchar_t* a : { L"--prepare", L"--auto", L"--atualizar", L"--ferramenta", L"--motor" })
            if (wcscmp(argv[i], a) == 0) return true;
    return false;
}
int RepassaAoMotor()
{
    const std::wstring motor = gDirExe + kMotor;
    const wchar_t* cl = GetCommandLineW();   // this exe's own name out, the rest as it came
    const wchar_t* resto = cl;
    if (*resto == L'"') { resto = wcschr(resto + 1, L'"'); resto = resto ? resto + 1 : cl + wcslen(cl); }
    else while (*resto && *resto != L' ') resto++;
    std::wstring cmd = L"\"" + motor + L"\"" + resto;
    STARTUPINFOW si { sizeof(si) };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi {};
    if (!CreateProcessW(motor.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
    {
        const char* m = "The setup engine (instalador_motor.exe) was not found next to Instalador.exe. Download the package again.\n";
        DWORD n = 0;
        WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), m, (DWORD)strlen(m), &n, nullptr);
        return 1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}

}   // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show)
{
    wchar_t exe[MAX_PATH * 2] = L"";
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    gDirExe = exe;
    gDirExe = gDirExe.substr(0, gDirExe.find_last_of(L"\\/") + 1);
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (ModoDoMotor(argc, argv)) return RepassaAoMotor();

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // the language: the game's own setting (idioma=0 = Portuguese), as the launcher and the engine
    {
        gLang = Idiomas::DoSistema();
        std::ifstream f((AppData() + L"config.ini").c_str());
        for (std::string l; std::getline(f, l);)
            if (l.rfind("idioma=", 0) == 0) gLang = Idiomas::Valido(atoi(l.c_str() + 7));
        if (const char* lg = getenv("INSTALADOR_LANG")) gLang = Idiomas::DaSigla(lg);
        Fluent::gLocal = Idiomas::Local(gLang);
    }
    if (!Iniciar())
    {
        MessageBoxW(nullptr, T(L"Não consegui iniciar o Direct2D do Windows.", L"Could not start Windows' Direct2D."), L"Pokémon Alola PC", MB_ICONERROR);
        return 1;
    }
    gVerPac = VersaoExe(gDirExe + kExe);
    if (gVerPac.empty()) gVerPac = VersaoExe(gDirExe + L"bin\\" + kExe);
    for (int i = 1; i + 1 < argc; i++)
        if (wcscmp(argv[i], L"--pasta") == 0) gDest = argv[i + 1];   // (Astra 6ª #32) opened by the launcher's "Install game…"
    if (gDest.empty()) gDest = AcharInstalacao();
    if (gDest.empty()) gDest = Padrao();
    RefazEstado();
    if (const char* r = getenv("INSTALADOR_ROM")) { gRom = Wide(r); ConfereRom(gRom, &gRomNome); }
    if (const char* c = getenv("INSTALADOR_CIA")) { gCia = Wide(c); ConfereRom(gCia, &gCiaNome); }   // (test aid)
    gAuto = getenv("INSTALADOR_AUTO") != nullptr;
    // (v0.6) --atualizar-online --url <zip> --versao <tag> (from the launcher) / --auto-atualizar (the new version's
    // installer, handed over to): the work starts by itself
    for (int i = 1; i < argc; i++)
    {
        if (wcscmp(argv[i], L"--auto-atualizar") == 0) gIniciarSozinho = true;
        if (i + 1 < argc && wcscmp(argv[i], L"--url") == 0) gUrlNova = argv[i + 1];
        if (i + 1 < argc && wcscmp(argv[i], L"--versao") == 0) gVersaoNova = argv[i + 1];
    }
    if (!gUrlNova.empty()) gIniciarSozinho = true;

    WNDCLASSEXW wc { sizeof(wc) };
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"PokemonAlolaInstalador";
    RegisterClassExW(&wc);
    gDpi = (float)GetDpiForSystem();
    gJan = CreateWindowExW(0, wc.lpszClassName, T(L"Instalador — Pokémon Alola PC", L"Installer — Pokémon Alola PC"),
                           WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT,
                           MulDiv(880, (int)gDpi, 96), MulDiv(700, (int)gDpi, 96), nullptr, nullptr, inst, nullptr);
    {
        RECT r;
        GetWindowRect(gJan, &r);
        const float d = (float)GetDpiForWindow(gJan);
        r.right = r.left + MulDiv(880, (int)d, 96);
        r.bottom = r.top + MulDiv(700, (int)d, 96);
        gDpi = CabeNaTela(r, d, 880, 700, true);
        SetWindowPos(gJan, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (const char* foto = getenv("INSTALADOR_FOTO"))
    {
        if (const char* pr = getenv("INSTALADOR_FOTO_PROGRESSO"))   // the progress screen with some log lines
        {
            gEstado = TRABALHO;
            gAtualizando = ModoAtualizar();
            gProg = (float)atof(pr);
            gEtapa = T(L"Compilando: 97 de 164 partes", L"Compiling: 97 of 164 parts");
            gDetalhes = true;
            gLog = { L"ROM: Pokémon Moon (3.45 GB da parte principal)", L"Compilador: C:\\Users\\voce\\Pokemon Alola PC\\compilador\\bin\\gcc.exe", L"Jogo copiado." };
        }
        if (const char* e = getenv("INSTALADOR_FOTO_ERRO")) gErro = Wide(e);
        Foto(gJan, foto);
        return 0;
    }
    if (!getenv("INSTALADOR_OCULTO")) { ShowWindow(gJan, show); UpdateWindow(gJan); }
    if (gIniciarSozinho && !gAuto) SetTimer(gJan, 3, 300, nullptr);
    if (gAuto)
    {
        Saida(std::wstring(L"pasta ") + gDest + (gInst.existe ? L" | instalacao " + VersaoTxt(gInst.versao) + L" " + gInst.jogos : L" | nova"));
        SetTimer(gJan, gIniciarSozinho ? 3 : 1, 200, nullptr);
        if (const char* ms = getenv("INSTALADOR_FECHAR_MS")) SetTimer(gJan, 2, 200 + atoi(ms), nullptr);
    }
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    if (gProc) { WaitForSingleObject(gProc, 30000); }
    return 0;
}
