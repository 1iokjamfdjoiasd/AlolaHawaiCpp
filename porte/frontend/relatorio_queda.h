// (0.8.1) "Ai não, o Alola PC crashou!": the crash window.
//
// When the game crashes (CrashFinal), or ends with "A emulação parou" / the video card failing (ErroFatal), it writes a
// short summary (<data>\log\queda_<time>.txt) and starts ITSELF again as "--relatorio-queda <summary>": a clean process
// shows the window (drawing anything inside a crashed process is not safe). The window offers:
//   - Mandar para o GitHub: the report .zip on the Desktop (logs of THAT session + settings + system info), the GitHub
//     "new issue" page already filled in (game, version, error, GPU, driver, CPU, RAM, Windows; no paths, no names),
//     WITH the diagnosis in its text (27/12): nothing to drag;
//   - Só salvar o relatório: the .zip + Explorer;
//   - Fechar.
// A link opens the log folder. The memory dump (.dmp) goes in only when the player ticks it (it may hold folder names).
// Included by main.cpp right before CrashFinal (it uses gDataDir, T, Widen, Narrow, Jogos::gAtual, PORTE_VERSAO, gCfg).
// The game's short name ("Ultra Moon") and the bare version go out: no trademark in the issue titles.
//
// Test aids: PORTE_TESTE_QUEDA=<s> (main.cpp: crashes at s seconds), PORTE_TESTE_ERRO=<s> ("A emulação parou" at s s),
// PORTE_TESTE_RELATORIO=1 (the window also in hidden runs), PORTE_RELATORIO_AUTO=github|pasta|fechar (no window: does
// that and prints what it did), PORTE_RELATORIO_DESKTOP=<folder> (instead of the Desktop), PORTE_RELATORIO_SEM_ABRIR=1
// (no browser / Explorer: the URL and the .zip are printed), PORTE_RELATORIO_DMP=1 (the .dmp ticked)
#pragma once
#include <algorithm>
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <map>
#include <string>
#include <vector>
#include "common/zstd_compression.h"

namespace Queda {

inline const char* kRepoIssues = "https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp/issues/new";

inline std::wstring PastaLog() { return Widen(gDataDir + "log\\"); }

inline std::string Agora(const char* fmt)
{
    char b[48];
    const time_t t = time(nullptr);
    strftime(b, sizeof(b), fmt, localtime(&t));
    return b;
}

// a friendly name for the usual crash codes (the code itself goes along)
inline std::string NomeDoCodigo(unsigned long c)
{
    switch (c)
    {
    case 0xC0000005: return T("acesso inválido à memória", "invalid memory access");
    case 0xC00000FD: return T("estouro da pilha", "stack overflow");
    case 0xC0000409: return T("encerramento forçado (verificação de segurança)", "forced stop (security check)");
    case 0xC0000374: return T("memória corrompida", "corrupted memory");
    case 0xC000001D: return T("instrução não suportada pelo processador", "instruction not supported by the CPU");
    case 0xC0000094: case 0xC0000095: return T("divisão por zero", "division by zero");
    case 0xE06D7363: case 0x20474343: case 0xE0A1C0DE: return T("exceção do C++ não tratada", "unhandled C++ exception");
    case 0x80000003: return T("parada de depuração (abort)", "debug break (abort)");
    case 0xC0000017: case 0xC000012D: return T("memória insuficiente", "out of memory");
    default: return T("erro inesperado", "unexpected error");
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// In the game: the summary + the window's process
// ---------------------------------------------------------------------------------------------------------------------
inline void Escreve(const std::wstring& arq, const std::map<std::string, std::string>& kv)
{
    if (FILE* f = _wfopen(arq.c_str(), L"wb"))
    {
        for (const auto& [k, v] : kv)
        {
            std::string s = v;
            for (char& ch : s) if (ch == '\r' || ch == '\n') ch = ' ';   // (one line per key)
            fprintf(f, "%s=%s\n", k.c_str(), s.c_str());
        }
        fclose(f);
    }
}

inline void AbreJanela(const std::wstring& resumo)
{
    wchar_t exe[MAX_PATH * 2] = L"";
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --relatorio-queda \"" + resumo + L"\"";
    std::wstring dir = exe;
    dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
    STARTUPINFOW si { sizeof(si) };
    PROCESS_INFORMATION pi {};
    // (a launcher that keeps the game in a job could end the window with it: it leaves the job when allowed)
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_BREAKAWAY_FROM_JOB, nullptr, dir.c_str(), &si, &pi) &&
        !CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi))
        return;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

inline bool QuerJanela() { return !getenv("PORTE_HIDDEN") || getenv("PORTE_TESTE_RELATORIO"); }

// CrashFinal: where it crashed -> summary -> the window
inline void NaQueda(EXCEPTION_POINTERS* e, const char* thread, bool jogoConfirmado)
{
    if (gDataDir.empty() || !QuerJanela()) return;
    static bool feito = false;
    if (feito) return;
    feito = true;
    const auto at = (uintptr_t)e->ExceptionRecord->ExceptionAddress;
    HMODULE mod = nullptr;
    wchar_t name[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)at, &mod))
        GetModuleFileNameW(mod, name, MAX_PATH);
    std::wstring nm = name;
    nm = nm.substr(nm.find_last_of(L"\\/") + 1);
    char cod[16], off[24];
    snprintf(cod, sizeof(cod), "%08lX", e->ExceptionRecord->ExceptionCode);
    snprintf(off, sizeof(off), "0x%llx", (unsigned long long)(at - (uintptr_t)mod));
    CreateDirectoryW(PastaLog().c_str(), nullptr);
    const std::wstring resumo = PastaLog() + Widen("queda_" + Agora("%Y%m%d_%H%M%S") + ".txt");
    Escreve(resumo, { { "tipo", "queda" }, { "codigo", cod }, { "modulo", Narrow(nm) }, { "offset", off }, { "thread", thread },
                      { "jogo", jogoConfirmado && Jogos::gAtual ? Jogos::gAtual->nome : "?" }, { "versao", PORTE_VERSAO }, { "quando", Agora("%Y-%m-%d %H:%M:%S") } });
    AbreJanela(resumo);
}

// the session ended with an error the game itself reported ("A emulação parou", the video card)
// (27/12) mensagem = what the player reads; detalhe = the technical part, for the developer
inline void NoErro(const std::string& mensagem, const std::string& detalhe, int codigo, bool jogoConfirmado)
{
    if (gDataDir.empty() || !QuerJanela()) return;
    char cod[16];
    snprintf(cod, sizeof(cod), "%d", codigo);
    CreateDirectoryW(PastaLog().c_str(), nullptr);
    const std::wstring resumo = PastaLog() + Widen("queda_" + Agora("%Y%m%d_%H%M%S") + ".txt");
    Escreve(resumo, { { "tipo", "erro" }, { "codigo", cod }, { "mensagem", mensagem }, { "detalhe", detalhe }, { "jogo", jogoConfirmado && Jogos::gAtual ? Jogos::gAtual->nome : "?" },
                      { "versao", PORTE_VERSAO }, { "quando", Agora("%Y-%m-%d %H:%M:%S") } });
    AbreJanela(resumo);
}

// ---------------------------------------------------------------------------------------------------------------------
// The window's process
// ---------------------------------------------------------------------------------------------------------------------
inline std::map<std::string, std::string> Le(const std::wstring& arq)
{
    std::map<std::string, std::string> kv;
    if (FILE* f = _wfopen(arq.c_str(), L"rb"))
    {
        char b[4096];
        while (fgets(b, sizeof(b), f))
        {
            std::string l = b;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            const size_t p = l.find('=');
            if (p != std::string::npos) kv[l.substr(0, p)] = l.substr(p + 1);
        }
        fclose(f);
    }
    return kv;
}

inline std::wstring RegStr(HKEY raiz, const wchar_t* chave, const wchar_t* valor)
{
    wchar_t b[512] = L"";
    DWORD n = sizeof(b);
    if (RegGetValueW(raiz, chave, valor, RRF_RT_REG_SZ, nullptr, b, &n) != ERROR_SUCCESS) return L"";
    return b;
}

inline std::string Apara(std::string s)
{
    while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && s[i] == ' ') i++;
    return s.substr(i);
}

// the first line of a (UTF-8) file that has <marca>; what comes after it
inline std::string DepoisDe(const std::wstring& arq, const char* marca, const char* ate = nullptr)
{
    std::string r;
    if (FILE* f = _wfopen(arq.c_str(), L"rb"))
    {
        char b[2048];
        while (fgets(b, sizeof(b), f))
        {
            const char* p = strstr(b, marca);
            if (!p) continue;
            r = p + strlen(marca);
            if (ate) { const size_t q = r.find(ate); if (q != std::string::npos) r = r.substr(0, q); }
            r = Apara(r);
            break;
        }
        fclose(f);
    }
    return r;
}

struct Sistema { std::string windows, cpu, ram, gpu, driver; };

inline Sistema LeSistema(const std::wstring& logPorte, const std::wstring& logAzahar)
{
    Sistema s;
    // Windows: the build from the kernel (the "product name" in the registry still says 10 on 11)
    RTL_OSVERSIONINFOW v { sizeof(v) };
    typedef LONG(WINAPI * RGV)(PRTL_OSVERSIONINFOW);
    if (auto f = (RGV)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")) f(&v);
    const std::wstring ed = RegStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"EditionID");
    const std::wstring dv = RegStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion");
    char w[160];
    snprintf(w, sizeof(w), "Windows %s %s %s (%lu.%lu.%lu)", v.dwBuildNumber >= 22000 ? "11" : "10", Narrow(ed).c_str(), Narrow(dv).c_str(),
             v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    s.windows = w;
    s.cpu = Apara(Narrow(RegStr(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString")));
    MEMORYSTATUSEX m { sizeof(m) };
    if (GlobalMemoryStatusEx(&m)) { char r[32]; snprintf(r, sizeof(r), "%.0f GB", m.ullTotalPhys / 1073741824.0); s.ram = r; }
    // the GPU the game used (its log: "vídeo: <name> -> <screen>"), the driver from Azahar's log
    // (21/12) the card Vulkan really used (main.cpp EscolhePlacaVideo: "placa de vídeo usada: <name> (driver x, kind) [..]");
    // the "vídeo:" lines are the monitors' cards - on a notebook always the integrated one, even when the game ran on the other
    if (!logPorte.empty()) s.gpu = DepoisDe(logPorte, "placa de v\xC3\xAD" "deo usada: ", " [");
    if (s.gpu.empty() && !logAzahar.empty()) s.gpu = DepoisDe(logAzahar, "porte: placa de v\xC3\xAD" "deo usada: ", " [");
    const bool comDriver = !s.gpu.empty();
    if (s.gpu.empty() && !logPorte.empty()) s.gpu = DepoisDe(logPorte, "v\xC3\xAD" "deo: ", " -> ");
    if (s.gpu.empty())
    {
        DISPLAY_DEVICEW dd { sizeof(dd) };
        for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); i++, dd = { sizeof(dd) })
            if (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) { s.gpu = Narrow(dd.DeviceString); break; }
    }
    if (!logAzahar.empty() && !comDriver) s.driver = DepoisDe(logAzahar, "VK_DRIVER: ");
    return s;
}

inline std::string UrlCodifica(const std::string& s)
{
    std::string o;
    for (unsigned char c : s)
    {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
        else if (c == ' ') o += '+';
        else { char b[4]; snprintf(b, sizeof(b), "%%%02X", c); o += b; }
    }
    return o;
}

inline bool Existe(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// the newest file of the log folder matching <padrao>, written since <desde> (and at most <limite> bytes)
inline std::wstring MaisNovo(const wchar_t* padrao, const FILETIME& desde, unsigned long long limite)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((PastaLog() + padrao).c_str(), &fd);
    std::wstring melhor;
    FILETIME t = desde;
    if (h == INVALID_HANDLE_VALUE) return melhor;
    do {
        const unsigned long long sz = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        if (sz <= limite && CompareFileTime(&fd.ftLastWriteTime, &t) >= 0) { t = fd.ftLastWriteTime; melhor = fd.cFileName; }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return melhor.empty() ? melhor : PastaLog() + melhor;
}

// the report .zip (tar.exe of Windows, as the launcher does); "" when it failed
inline std::wstring FazZip(const std::vector<std::wstring>& arqs)
{
    std::wstring desk;
    if (const char* d = getenv("PORTE_RELATORIO_DESKTOP")) desk = Widen(d);
    else { wchar_t b[MAX_PATH] = L""; SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, b); desk = b; }
    if (!desk.empty() && desk.back() == L'\\') desk.pop_back();
    const std::wstring nomeBase = Widen(T("Relatorio Alola PC ", "Alola PC report ") + Agora("%Y-%m-%d %H-%M-%S"));
    std::wstring zip = desk + L"\\" + nomeBase + L".zip";
    for (int i = 2; Existe(zip) && i < 100; i++) zip = desk + L"\\" + nomeBase + L"_" + std::to_wstring(i) + L".zip";
    const std::wstring parcial = zip + L".parcial";
    DeleteFileW(parcial.c_str());
    wchar_t sys[MAX_PATH] = L"";
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring base = Widen(gDataDir);
    if (!base.empty() && base.back() == L'\\') base.pop_back();
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\tar.exe\" -a --format zip -c -f \"" + parcial + L"\" -C \"" + base + L"\"";
    for (const auto& a : arqs) cmd += L" \"" + a.substr(base.size() + 1) + L"\"";   // (relative to the data folder)
    STARTUPINFOW si { sizeof(si) };
    PROCESS_INFORMATION pi {};
    DWORD code = 1;
    if (!arqs.empty() && CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, base.c_str(), &si, &pi))
    {
        if (WaitForSingleObject(pi.hProcess, 60000) == WAIT_TIMEOUT) { TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, 10000); }
        else GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (code == 0 && Existe(parcial) && MoveFileExW(parcial.c_str(), zip.c_str(), 0)) return zip;
    DeleteFileW(parcial.c_str());
    return L"";
}

// ---------------------------------------------------------------------------------------------------------------------
// (27/12) the diagnosis goes INSIDE the text of the GitHub page: of three reports (#47, #49, #54) only one came with the
// .zip dragged into it. The page takes about 6,000 characters of address, counted twice encoded (who is not signed in
// goes through the login page first): the short log is readable there, and the end of the long ones goes compressed
// (testes/ler_diagnostico.py reads it)
// ---------------------------------------------------------------------------------------------------------------------
// the page is public: a path keeps only its last name (folders have people's names), the names of the user and of the PC
// and the network addresses go out
inline std::string SemPessoais(const std::string& s)
{
    const auto sep = [](char c) { return c == '\\' || c == '/'; };
    const auto alnum = [](char c) { return isalnum((unsigned char)c) != 0; };
    const auto disco = [&](size_t i) {
        return i + 2 < s.size() && isalpha((unsigned char)s[i]) && s[i + 1] == ':' && sep(s[i + 2]) && (i == 0 || !alnum(s[i - 1]));
    };
    std::string o;
    for (size_t i = 0; i < s.size();)
    {
        const bool rede = i + 2 < s.size() && s[i] == '\\' && s[i + 1] == '\\' && alnum(s[i + 2]) && (i == 0 || !sep(s[i - 1]));
        if (disco(i) || rede)
        {
            size_t j = i + 2;
            while (j < s.size() && !strchr("\"<>|*?\r\n\t", s[j]) && !disco(j)) j++;
            std::vector<std::string> partes(1);
            for (size_t k = i + 2; k < j; k++)
                if (sep(s[k])) { if (!partes.back().empty()) partes.emplace_back(); }
                else partes.back() += s[k];
            // C:\Users\<name> alone: the last name IS the person
            const bool pessoa = partes.size() <= 2 && _stricmp(partes[0].c_str(), "users") == 0;
            o += pessoa ? "..." : "...\\" + partes.back();
            i = j;
            continue;
        }
        if (isdigit((unsigned char)s[i]) && (i == 0 || (!alnum(s[i - 1]) && s[i - 1] != '.')))
        {
            int n = 0, v[4] = {};
            size_t j = i;
            for (; n < 4 && j < s.size() && isdigit((unsigned char)s[j]); n++)
            {
                const size_t ini = j;
                while (j < s.size() && isdigit((unsigned char)s[j]) && j - ini < 4) v[n] = v[n] * 10 + (s[j++] - '0');
                if (n < 3) { if (j < s.size() && s[j] == '.') j++; else { n = 9; break; } }
            }
            const bool driver = o.size() >= 7 && o.find("driver", o.size() - std::min<size_t>(o.size(), 12)) != std::string::npos;
            if (n == 4 && v[0] > 0 && v[0] < 256 && v[1] < 256 && v[2] < 256 && v[3] < 256 && !driver && (j >= s.size() || (!alnum(s[j]) && s[j] != '.')))
            {
                o += "<ip>";
                i = j;
                continue;
            }
        }
        o += s[i] == '`' ? '\'' : s[i];   // (the text goes between ``` in the page)
        i++;
    }
    const auto tira = [&](const std::string& nome) {
        if (nome.size() < 3) return;
        for (size_t i = 0; i + nome.size() <= o.size();)
            if (_strnicmp(o.c_str() + i, nome.c_str(), nome.size()) == 0 && (i == 0 || !alnum(o[i - 1])) && (i + nome.size() == o.size() || !alnum(o[i + nome.size()])))
                o.replace(i, nome.size(), "...");
            else i++;
    };
    wchar_t b[256];
    DWORD n = 256;
    if (GetUserNameW(b, &n)) tira(Narrow(b));
    n = 256;
    if (GetComputerNameW(b, &n)) tira(Narrow(b));
    return o;
}

inline std::string LeFim(const std::wstring& arq, size_t max)
{
    std::string s;
    if (FILE* f = arq.empty() ? nullptr : _wfopen(arq.c_str(), L"rb"))
    {
        _fseeki64(f, 0, SEEK_END);
        const long long t = _ftelli64(f);
        _fseeki64(f, t > (long long)max ? t - (long long)max : 0, SEEK_SET);
        s.resize((size_t)std::min<long long>(t, (long long)max));
        s.resize(fread(s.data(), 1, s.size(), f));
        fclose(f);
        if (t > (long long)max) { const size_t q = s.find('\n'); s = q == std::string::npos ? "" : s.substr(q + 1); }
    }
    s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
    return s;
}

// the room a text takes in the address, encoded twice
inline size_t Peso(const std::string& t)
{
    size_t n = 0;
    for (unsigned char c : t) n += isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' ? 1 : c == ' ' ? 3 : 5;
    return n;
}

inline std::string Base64Url(const std::vector<u8>& d)
{
    static const char* a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string o;
    for (size_t i = 0; i < d.size(); i += 3)
    {
        const u32 v = d[i] << 16 | (i + 1 < d.size() ? d[i + 1] << 8 : 0) | (i + 2 < d.size() ? d[i + 2] : 0);
        const size_t n = std::min<size_t>(3, d.size() - i);
        for (size_t k = 0; k <= n; k++) o += a[v >> (18 - 6 * k) & 63];
    }
    return o;
}

// the short log as it goes on the page: whole, or from the crash on; the lines cut are the ones farthest from the error
inline std::string Legivel(const std::string& curto, size_t cabe)
{
    std::string t = Apara(curto);
    if (Peso(t) <= cabe) return t;
    const size_t q = t.find("\n*** ");
    if (q != std::string::npos)
    {
        t = t.substr(q + 1);
        while (Peso(t) > cabe) { const size_t n = t.rfind('\n'); if (n == std::string::npos) return ""; t.resize(n); }
        return t;
    }
    while (Peso(t) > cabe) { const size_t n = t.find('\n'); if (n == std::string::npos) return ""; t = t.substr(n + 1); }
    return t;
}

// the end of the long logs, compressed into at most <cabe> characters
inline std::string Comprimido(const std::string& curto, const std::wstring& logPorte, const std::wstring& logAz, size_t cabe)
{
    const auto so = [](const std::string& s, auto serve) {
        std::string o;
        for (size_t i = 0; i < s.size();)
        {
            size_t q = s.find('\n', i);
            if (q == std::string::npos) q = s.size();
            const std::string l = s.substr(i, q - i);
            if (serve(l)) o += l + "\n";
            i = q + 1;
        }
        return o;
    };
    const std::string porte = SemPessoais(so(LeFim(logPorte, 200000), [](const std::string& l) { return l.find("seg: tela") == std::string::npos && l.rfind("interp:", 0) != 0; }));
    const std::string az = SemPessoais(so(LeFim(logAz, 200000), [](const std::string& l) { return l.find("<Info>") == std::string::npos && l.find("<Debug>") == std::string::npos; }));
    const auto fim = [](const std::string& s, size_t n) { return s.size() <= n ? s : s.substr(s.size() - n); };
    for (size_t k : { 48000, 32000, 24000, 16000, 12000, 9000, 6000, 4000, 2500, 1200, 0 })
    {
        const std::string t = curto + "\n===== azahar_log\n" + fim(az, k / 3) + "\n===== porte\n" + fim(porte, k - k / 3);
        const std::string b = "ALOLA1." + Base64Url(Common::Compression::CompressDataZSTD({ (const u8*)t.data(), t.size() }, 19));
        if (b.size() <= cabe) return b;
    }
    return "";
}

// (27/12) what the player can do about it, in plain words ("" = nothing known)
inline std::string Conselho(unsigned long cod, std::string modulo, const std::string& curto, bool semMemoriaDeVideo)
{
    for (char& c : modulo) c = (char)tolower((unsigned char)c);
    if (semMemoriaDeVideo)
        return T("A memória da placa de vídeo acabou. Diminua a Resolução interna (Gráficos) e abra o jogo de novo.",
                 "The graphics card ran out of memory. Lower the internal resolution (Graphics) and open the game again.");
    if (curto.find("ErrorDeviceLost") != std::string::npos)
        return T("A placa de vídeo parou de responder. Atualize o driver dela e, se você usa overclock, desligue para testar.",
                 "The graphics card stopped responding. Update its driver and, if you overclock it, turn that off to test.");
    for (const char* d : { "nvoglv", "nvwgf", "nvgpucomp", "amdvlk", "amdxx", "atio", "atidx", "igvk", "igc64", "intelocl", "vulkan-1" })
        if (modulo.find(d) != std::string::npos)
            return T("O erro aconteceu dentro do driver da placa de vídeo. Atualizar o driver costuma resolver.",
                     "The error happened inside the graphics card driver. Updating the driver usually fixes it.");
    if (cod == 0xC0000017 || cod == 0xC000012D)
        return T("A memória do PC acabou. Feche outros programas, como o navegador, e abra o jogo de novo.",
                 "The PC ran out of memory. Close other programs, such as the browser, and open the game again.");
    if (cod == 0xC000001D)
        return T("O processador deste PC não tem um recurso que o jogo usa. Infelizmente isso não tem conserto do seu lado.",
                 "This PC's processor lacks a feature the game uses. Unfortunately there is nothing to fix on your side.");
    if (cod == 0xC0000006)
        return T("O Windows não conseguiu ler um arquivo do jogo. Se ele fica num pendrive ou HD externo, veja se continua conectado.",
                 "Windows could not read one of the game's files. If it is on a USB stick or external drive, check that it is still connected.");
    const auto ligado = [&](const char* marca) {   // (the last one said in the short log)
        const size_t p = curto.rfind(marca);
        return p != std::string::npos && curto.compare(p + strlen(marca), 6, "nenhum") != 0;
    };
    if (ligado(" mods: ") || ligado(" mods ligados: "))
        return T("Você está com mods ligados. Desligue todos e veja se o erro volta.", "You have mods on. Turn them all off and see whether the error comes back.");
    return T("Abra o jogo de novo. Se acontecer outra vez, mande o relatório.", "Open the game again. If it happens once more, send the report.");
}

// sessao.txt "visto_<state>": the launcher (Pokemon Alola PC.exe) does not offer the same report again
inline void MarcaSessaoVista()
{
    const std::wstring p = Widen(gDataDir + "sessao.txt");
    auto kv = Le(p);
    if (kv.count("estado") && kv["estado"].rfind("visto_", 0) != 0)
    {
        std::string all;
        if (FILE* f = _wfopen(p.c_str(), L"rb"))
        {
            char b[1024];
            while (fgets(b, sizeof(b), f)) { std::string l = b; all += l.rfind("estado=", 0) == 0 ? "estado=visto_" + l.substr(7) : l; }
            fclose(f);
        }
        if (FILE* f = _wfopen(p.c_str(), L"wb")) { fwrite(all.data(), 1, all.size(), f); fclose(f); }
    }
}

struct Estado { std::wstring pastaLog; };

inline HRESULT CALLBACK Callback(HWND, UINT msg, WPARAM, LPARAM lp, LONG_PTR ref)
{
    if (msg == TDN_HYPERLINK_CLICKED)
        ShellExecuteW(nullptr, L"open", ((Estado*)ref)->pastaLog.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    (void)lp;
    return S_OK;
}

// the window (comctl32 v6 TaskDialog, through the manifest kept as resource 2 of the exe: the game itself has none);
// returns 1 = GitHub, 2 = only the report, 0 = close; dmp = the box ticked
inline int Janela(const std::wstring& titulo, const std::wstring& texto, const std::wstring& detalhes, bool temDmp, bool& dmp)
{
    wchar_t self[MAX_PATH * 2] = L"";
    GetModuleFileNameW(nullptr, self, MAX_PATH * 2);
    ACTCTXW ac { sizeof(ac) };
    ac.dwFlags = ACTCTX_FLAG_HMODULE_VALID | ACTCTX_FLAG_RESOURCE_NAME_VALID;
    ac.hModule = GetModuleHandleW(nullptr);
    ac.lpResourceName = MAKEINTRESOURCEW(2);
    ac.lpSource = self;
    HANDLE ctx = CreateActCtxW(&ac);
    ULONG_PTR cookie = 0;
    const bool ativo = ctx != INVALID_HANDLE_VALUE && ActivateActCtx(ctx, &cookie);
    typedef HRESULT(WINAPI * TDI)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);
    HMODULE cc = LoadLibraryW(L"comctl32.dll");
    TDI tdi = cc ? (TDI)(void*)GetProcAddress(cc, "TaskDialogIndirect") : nullptr;
    int escolha = 0;
    if (tdi)
    {
        const std::wstring b1 = Widen(T("Mandar para o GitHub\nAbre a página já preenchida, com o diagnóstico dentro: é só clicar em enviar. Precisa de uma conta do GitHub.",
                                        "Send to GitHub\nOpens the page already filled in, with the diagnosis inside: just click submit. It needs a GitHub account."));
        const std::wstring b2 = Widen(T("Só salvar o relatório\nMonta o .zip na Área de Trabalho e abre a pasta com ele selecionado.",
                                        "Only save the report\nBuilds the .zip on the Desktop and opens its folder."));
        const std::wstring b3 = Widen(T("Fechar", "Close"));
        TASKDIALOG_BUTTON bts[] = { { 1001, b1.c_str() }, { 1002, b2.c_str() }, { 1003, b3.c_str() } };
        const std::wstring chk = Widen(T("Guardar também o arquivo de memória da queda (.dmp) no .zip: ajuda a achar o erro, mas pode conter nomes de pastas do seu PC",
                                         "Also keep the crash memory file (.dmp) in the .zip: it helps to find the error, but it may contain folder names from your PC"));
        const std::wstring rodape = Widen(T("Os logs do jogo ficam guardados no seu PC: <a href=\"log\">abrir a pasta de logs</a>",
                                            "The game's logs stay on your PC: <a href=\"log\">open the log folder</a>"));
        const std::wstring verDet = Widen(T("Detalhes técnicos", "Technical details")), escDet = Widen(T("Esconder os detalhes", "Hide the details"));
        Estado est { PastaLog() };
        TASKDIALOGCONFIG c { sizeof(c) };
        c.dwFlags = TDF_USE_COMMAND_LINKS | TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT;
        c.hInstance = GetModuleHandleW(nullptr);
        c.pszWindowTitle = L"Alola PC";
        c.pszMainIcon = TD_ERROR_ICON;
        c.pszMainInstruction = titulo.c_str();
        c.pszContent = texto.c_str();
        c.cButtons = 3;
        c.pButtons = bts;
        c.nDefaultButton = 1001;
        if (temDmp) c.pszVerificationText = chk.c_str();
        c.pszExpandedInformation = detalhes.c_str();
        c.pszExpandedControlText = escDet.c_str();
        c.pszCollapsedControlText = verDet.c_str();
        c.pszFooter = rodape.c_str();
        c.pszFooterIcon = TD_INFORMATION_ICON;
        c.pfCallback = Callback;
        c.lpCallbackData = (LONG_PTR)&est;
        int bt = 0;
        BOOL marcado = FALSE;
        if (SUCCEEDED(tdi(&c, &bt, nullptr, &marcado)))
        {
            escolha = bt == 1001 ? 1 : bt == 1002 ? 2 : 0;
            dmp = marcado != FALSE;
        }
    }
    else   // (no TaskDialog: a plain box, Yes = GitHub)
    {
        const std::wstring t = texto + L"\n\n" + Widen(T("Sim = mandar para o GitHub   ·   Não = só salvar o relatório", "Yes = send to GitHub   ·   No = only save the report"));
        const int r = MessageBoxW(nullptr, (titulo + L"\n\n" + t).c_str(), L"Alola PC", MB_YESNOCANCEL | MB_ICONERROR | MB_SETFOREGROUND);
        escolha = r == IDYES ? 1 : r == IDNO ? 2 : 0;
    }
    if (ativo) DeactivateActCtx(0, cookie);
    if (ctx != INVALID_HANDLE_VALUE) ReleaseActCtx(ctx);
    return escolha;
}

// (24/12, issue #47: a report with nothing written and no file) before GitHub: what the player was doing. The button to go on works only
// with something written; giving up keeps the report on the PC. 'onde' = 0 yes, 1 no, 2 not sure (always in the same place?)
struct Pergunta
{
    enum { TEXTO = 10, SIM, NAO, TALVEZ, IR = 20, SO_SALVAR };
    std::wstring texto;
    int onde = 2;
    bool foi = false, fim = false;
    HWND edit = nullptr;
    static bool Basta(const std::wstring& t)   // (10 letters or numbers: "dkfj" or "..." do not tell anything)
    {
        int n = 0;
        for (wchar_t c : t) n += IsCharAlphaNumericW(c) || c > 0x2E7F;   // (Chinese, Japanese, Korean: one is worth more)
        for (wchar_t c : t) n += c > 0x2E7F ? 2 : 0;
        return n >= 10;
    }
    std::wstring Le() const
    {
        std::wstring t(GetWindowTextLengthW(edit) + 1, L'\0');
        t.resize(GetWindowTextW(edit, t.data(), (int)t.size()));
        return t;
    }
    static LRESULT CALLBACK Proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
    {
        auto* e = (Pergunta*)GetWindowLongPtrW(w, GWLP_USERDATA);
        if (m == WM_CTLCOLORSTATIC) { SetBkMode((HDC)wp, TRANSPARENT); return (LRESULT)GetSysColorBrush(COLOR_WINDOW); }
        if (m == WM_COMMAND && e)
        {
            const int id = LOWORD(wp);
            if (id == TEXTO && HIWORD(wp) == EN_CHANGE) EnableWindow(GetDlgItem(w, IR), Basta(e->Le()));
            else if (id == IR && Basta(e->Le()))
            {
                e->texto = e->Le();
                e->onde = IsDlgButtonChecked(w, SIM) ? 0 : IsDlgButtonChecked(w, NAO) ? 1 : 2;
                e->foi = true;
                DestroyWindow(w);
            }
            else if (id == SO_SALVAR || id == IDCANCEL) DestroyWindow(w);
            return 0;
        }
        if (m == WM_CLOSE) { DestroyWindow(w); return 0; }
        if (m == WM_DESTROY) { if (e) e->fim = true; return 0; }
        return DefWindowProcW(w, m, wp, lp);
    }
    bool Abre()
    {
        if (const wchar_t* t = _wgetenv(L"PORTE_RELATORIO_TEXTO")) { texto = t; return foi = Basta(texto); }   // (test aid)
        wchar_t self[MAX_PATH * 2] = L"";
        GetModuleFileNameW(nullptr, self, MAX_PATH * 2);
        ACTCTXW ac { sizeof(ac) };   // (the modern look of the controls, as in Janela)
        ac.dwFlags = ACTCTX_FLAG_HMODULE_VALID | ACTCTX_FLAG_RESOURCE_NAME_VALID;
        ac.hModule = GetModuleHandleW(nullptr);
        ac.lpResourceName = MAKEINTRESOURCEW(2);
        ac.lpSource = self;
        HANDLE ctx = CreateActCtxW(&ac);
        ULONG_PTR cookie = 0;
        const bool ativo = ctx != INVALID_HANDLE_VALUE && ActivateActCtx(ctx, &cookie);
        LoadLibraryW(L"comctl32.dll");
        HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSW wc {};
        wc.lpfnWndProc = Proc;
        wc.hInstance = inst;
        wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
        wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
        wc.lpszClassName = L"AlolaPCPergunta";
        RegisterClassW(&wc);
        const int d = (int)GetDpiForSystem();
        auto px = [d](int v) { return MulDiv(v, d, 96); };
        NONCLIENTMETRICSW nm { sizeof(nm) };
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(nm), &nm, 0);
        HFONT f = CreateFontIndirectW(&nm.lfMessageFont);
        nm.lfMessageFont.lfHeight = nm.lfMessageFont.lfHeight * 4 / 3;
        HFONT grande = CreateFontIndirectW(&nm.lfMessageFont);
        RECT r { 0, 0, px(560), px(392) };
        AdjustWindowRectEx(&r, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_CONTROLPARENT);
        const int W = r.right - r.left, H = r.bottom - r.top;
        HWND w = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, L"Alola PC", WS_CAPTION | WS_SYSMENU, (GetSystemMetrics(SM_CXSCREEN) - W) / 2,
                                 (GetSystemMetrics(SM_CYSCREEN) - H) / 2, W, H, nullptr, nullptr, inst, nullptr);
        if (w)
        {
            SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)this);
            auto poe = [&](const wchar_t* classe, const std::string& t, DWORD st, int x, int y, int l, int a, int id, HFONT fo) {
                HWND c = CreateWindowExW(st & ES_MULTILINE && classe[0] == L'E' ? WS_EX_CLIENTEDGE : 0, classe, Widen(t).c_str(), WS_CHILD | WS_VISIBLE | st, px(x), px(y), px(l), px(a), w,
                                         (HMENU)(INT_PTR)id, inst, nullptr);
                SendMessageW(c, WM_SETFONT, (WPARAM)fo, TRUE);
                return c;
            };
            poe(L"STATIC", T("O que você estava fazendo quando o jogo crashou?", "What were you doing when the game crashed?"), SS_NOPREFIX, 20, 16, 520, 26, 0, grande);
            poe(L"STATIC", T("Escreva com as suas palavras: andando, em batalha, num menu, depois de quanto tempo... Sem isso, quase nunca dá para achar o erro.",
                             "In your own words: walking, in a battle, in a menu, after how long... Without it, the error can almost never be found."), SS_NOPREFIX, 20, 46, 520, 36, 0, f);
            edit = poe(L"EDIT", "", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN, 20, 88, 520, 110, TEXTO, f);
            SendMessageW(edit, EM_SETLIMITTEXT, 800, 0);
            poe(L"STATIC", T("Acontece sempre no mesmo lugar?", "Does it always happen in the same place?"), SS_NOPREFIX, 20, 212, 520, 20, 0, f);
            poe(L"BUTTON", T("Sim", "Yes"), WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON, 20, 234, 110, 22, SIM, f);
            poe(L"BUTTON", T("Não", "No"), BS_AUTORADIOBUTTON, 140, 234, 110, 22, NAO, f);
            poe(L"BUTTON", T("Não sei", "Not sure"), BS_AUTORADIOBUTTON, 260, 234, 200, 22, TALVEZ, f);
            CheckRadioButton(w, SIM, TALVEZ, TALVEZ);
            poe(L"STATIC", T("O diagnóstico já vai junto, sem os nomes das suas pastas: na página do GitHub, é só conferir e clicar em enviar. A página é pública.",
                             "The diagnosis goes along by itself, without your folder names: on the GitHub page, just check it and click submit. The page is public."),
                SS_NOPREFIX, 20, 272, 520, 54, 0, f);
            HWND ir = poe(L"BUTTON", T("Continuar para o GitHub", "Go on to GitHub"), WS_TABSTOP | WS_GROUP | BS_DEFPUSHBUTTON, 336, 342, 204, 32, IR, f);
            EnableWindow(ir, FALSE);
            poe(L"BUTTON", T("Só salvar o relatório", "Only save the report"), WS_TABSTOP | BS_PUSHBUTTON, 120, 342, 204, 32, SO_SALVAR, f);
            ShowWindow(w, SW_SHOW);
            SetForegroundWindow(w);
            SetFocus(edit);
            MSG msg;
            while (!fim && GetMessageW(&msg, nullptr, 0, 0) > 0)
                if (!IsDialogMessageW(w, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
        DeleteObject(f);
        DeleteObject(grande);
        if (ativo) DeactivateActCtx(0, cookie);
        if (ctx != INVALID_HANDLE_VALUE) ReleaseActCtx(ctx);
        return foi;
    }
};

// "--relatorio-queda <summary>"
inline int Relator(const std::wstring& resumo)
{
    if (const char* sa = getenv("PORTE_RELATORIO_SAIDA")) _wfreopen(Widen(sa).c_str(), L"a", stderr);   // (test aid: what it did)
    auto kv = Le(resumo);
    const bool fechou = kv["tipo"] == "fechou";   // (27/12, from the launcher: the game ended without a word)
    const bool erro = kv["tipo"] == "erro" || fechou;
    const unsigned long cod = erro ? 0 : strtoul(kv["codigo"].c_str(), nullptr, 16);
    // only the files of THAT session: written at most 10 min before the summary (the crash)
    FILETIME desde {};
    {
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (GetFileAttributesExW(resumo.c_str(), GetFileExInfoStandard, &a))
        {
            ULARGE_INTEGER u { { a.ftLastWriteTime.dwLowDateTime, a.ftLastWriteTime.dwHighDateTime } };
            u.QuadPart -= 10ull * 60 * 10000000;
            desde.dwLowDateTime = u.LowPart; desde.dwHighDateTime = u.HighPart;
        }
    }
    const std::wstring logPorte = MaisNovo(L"porte_*.txt", desde, 200ull << 20);
    const std::wstring logAz = Existe(PastaLog() + L"azahar_log.txt") ? PastaLog() + L"azahar_log.txt" : L"";
    const std::wstring dmpArq = erro ? L"" : MaisNovo(L"queda_*.dmp", desde, 100ull << 20);
    const Sistema s = LeSistema(logPorte, logAz);
    const std::string jogo = kv["jogo"].empty() || kv["jogo"] == "?" ? T("(não identificado)", "(not identified)") : kv["jogo"];
    const std::string versao = kv["versao"];
    const std::string gpu = s.gpu.empty() ? "?" : s.gpu + (s.driver.empty() ? "" : " (driver " + s.driver + ")");
    // the error in one line (the window, the issue, the system file)
    std::string oque;
    if (fechou) oque = T("o jogo fechou sem deixar aviso", "the game closed without a word");
    else if (erro) oque = kv["mensagem"];
    else oque = NomeDoCodigo(cod) + " (" + kv["codigo"] + ") " + T("em ", "in ") + kv["modulo"] + " +" + kv["offset"] + " (thread " + kv["thread"] + ")";
    const std::string curto = SemPessoais(LeFim(PastaLog() + L"alola_pc.log", 60000));
    const std::string oqueDev = SemPessoais(fechou ? std::string(EN() ? "the game closed without a word" : "o jogo fechou sem deixar aviso") : erro ? (kv["detalhe"].empty() ? oque : kv["detalhe"]) : kv["codigo"] + (EN() ? " in " : " em ") + kv["modulo"] + " +" + kv["offset"] + " (thread " + kv["thread"] + ")");
    // the system file that goes into the .zip
    const std::wstring sistemaArq = PastaLog() + L"relatorio_sistema.txt";
    Escreve(sistemaArq, { { "1_jogo", jogo }, { "2_versao", versao }, { "3_erro", oque + (kv["detalhe"].empty() ? "" : " | " + kv["detalhe"]) }, { "4_gpu", gpu }, { "5_cpu", s.cpu }, { "6_ram", s.ram },
                          { "7_windows", s.windows }, { "8_quando", kv["quando"] } });

    const std::wstring titulo = Widen(T("Ai não, o Alola PC crashou!", "Oh no, Alola PC crashed!"));
    std::string texto = fechou ? std::string(T("O jogo fechou sozinho", "The game closed by itself")) + "\n\n"
                      : erro ? oque + "\n\n" : Apara(T("O jogo fechou por causa de um erro inesperado. ", "The game closed because of an unexpected error. ")) + "\n\n";
    // (21/12) the video memory ran out (relatório 222356: createSwapchainKHR ErrorOutOfHostMemory on an Intel UHD)
    const bool semVram = oque.find("ErrorOutOf") != std::string::npos || (!logAz.empty() && !DepoisDe(logAz, "ErrorOutOf").empty());
    if (!erro || fechou || semVram)   // (the messages of the game itself already say what to do)
        texto += std::string(T("O que tentar:", "What to try:")) + " " + Conselho(cod, kv["modulo"], curto, semVram) + "\n\n";
    texto += T("O que você salvou no jogo continua guardado; só o progresso desde o último save pode ter se perdido.\n\n"
               "Gostaria de mandar isso direto ao GitHub? Assim o dev consegue arrumar esse erro nas próximas versões.",
               "What you saved in the game is still there; only the progress since your last save may be lost.\n\n"
               "Would you like to send this straight to GitHub? That way the dev can fix this error in the next versions.");
    const std::string detalhes = (kv["detalhe"].empty() ? oque : kv["detalhe"]) + "\n" + jogo + "  ·  Alola PC " + versao + "\nGPU: " + gpu + "\nCPU: " + s.cpu + "  ·  RAM " + s.ram + "\n" + s.windows;

    bool dmp = getenv("PORTE_RELATORIO_DMP") != nullptr;
    int escolha;
    const char* autoEsc = getenv("PORTE_RELATORIO_AUTO");
    if (autoEsc) escolha = strcmp(autoEsc, "github") == 0 ? 1 : strcmp(autoEsc, "pasta") == 0 ? 2 : 0;
    else escolha = Janela(titulo, Widen(texto), Widen(detalhes), !dmpArq.empty(), dmp);
    Pergunta perg;
    if (escolha == 1 && !perg.Abre()) escolha = 2;   // (nothing written: the report is made, GitHub does not open)
    MarcaSessaoVista();
    fprintf(stderr, "relatorio-queda: %s | escolha %d | dmp %d\n", oque.c_str(), escolha, dmp && !dmpArq.empty());
    if (escolha == 0) return 0;

    std::vector<std::wstring> arqs;
    auto add = [&](const std::wstring& p) { if (!p.empty() && Existe(p)) arqs.push_back(p); };
    add(PastaLog() + L"alola_pc.log");   // (24/12) the short one, first
    add(logPorte);
    add(logAz);
    {   // (Azahar's previous log too, when written in this session)
        WIN32_FILE_ATTRIBUTE_DATA a;
        const std::wstring old = PastaLog() + L"azahar_log.old.txt";
        if (GetFileAttributesExW(old.c_str(), GetFileExInfoStandard, &a) && CompareFileTime(&a.ftLastWriteTime, &desde) >= 0) arqs.push_back(old);
    }
    add(resumo);
    add(sistemaArq);
    add(Widen(gDataDir + "config.ini"));
    add(Widen(gDataDir + "sessao.txt"));
    if (dmp) add(dmpArq);
    const std::wstring zip = FazZip(arqs);
    const bool semAbrir = getenv("PORTE_RELATORIO_SEM_ABRIR") != nullptr;
    fprintf(stderr, "relatorio-queda: zip %s (%zu arquivos)\n", zip.empty() ? "FALHOU" : Narrow(zip).c_str(), arqs.size());
    if (!zip.empty() && !semAbrir && escolha == 2)   // (27/12: on the way to GitHub the .zip only waits on the Desktop)
        ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + zip + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    else if (zip.empty() && !semAbrir && escolha == 2)
        ShellExecuteW(nullptr, L"open", PastaLog().c_str(), nullptr, nullptr, SW_SHOWNORMAL);   // (no .zip: at least the logs)
    if (escolha == 1)
    {
        std::string titulo70 = oqueDev.substr(0, 70);   // (never cut in the middle of an accented letter)
        while (titulo70.size() < oqueDev.size() && !titulo70.empty() && ((unsigned char)oqueDev[titulo70.size()] & 0xC0) == 0x80) titulo70.pop_back();
        const std::string tituloIssue = (erro ? "[Erro] " : "[Crash] ") + jogo + " " + versao + ": " +
                                        (erro ? titulo70 : kv["codigo"] + (EN() ? " in " : " em ") + kv["modulo"]);
        // (27/12) the address has a limit: a very long text (or one in letters that take more room) is cut, never in the middle of a letter
        std::string contou = Narrow(perg.texto);
        const bool cortou = Peso(contou) > 3000;
        while (Peso(contou) > 3000) { do contou.pop_back(); while (!contou.empty() && ((unsigned char)contou.back() & 0x80) && ((unsigned char)contou.back() & 0xC0) != 0xC0); if (!contou.empty() && (unsigned char)contou.back() >= 0xC0) contou.pop_back(); }
        if (cortou) contou += "...";
        std::string corpo = "**" + std::string(T("O que você estava fazendo quando o jogo crashou?", "What were you doing when the game crashed?")) + "**\n" + contou +
                            "\n\n**" + T("Acontece sempre no mesmo lugar?", "Does it always happen in the same place?") + "**\n" +
                            (perg.onde == 0 ? T("Sim", "Yes") : perg.onde == 1 ? T("Não", "No") : T("Não sei", "Not sure")) + "\n\n";
        // (21/12) the technical part is for the developer: Portuguese or English, never the other languages of the menu
        const auto Dev = [](const char* pt, const char* en) { return std::string(EN() ? en : pt); };
        corpo += Dev("---\n**Relatório automático do Alola PC**\n", "---\n**Automatic Alola PC report**\n");
        corpo += "- " + Dev("Jogo", "Game") + ": " + jogo + "\n- " + Dev("Versão", "Version") + ": " + versao + "\n- " + Dev("Erro", "Error") + ": " + oqueDev +
                 "\n- GPU: " + gpu + "\n- CPU: " + s.cpu + "\n- RAM: " + s.ram + "\n- Windows: " + s.windows + "\n\n";
        // the diagnosis, by itself: what fits in the address
        const size_t kCabe = 5700;
        const std::string ini = "<details><summary>" + Dev("Diagnóstico (já vai junto)", "Diagnosis (already included)") + "</summary>\n\n```\n", fim = "\n```\n</details>\n";
        const std::string pe = zip.empty() ? "" : "\n" + Dev("O relatório completo (.zip) ficou na Área de Trabalho de quem enviou.", "The full report (.zip) is on the sender's Desktop.");
        size_t usado = 80 + Peso(tituloIssue) + Peso(corpo) + Peso(pe);
        const auto sobra = [&](size_t mais) { return kCabe > usado + mais ? kCabe - usado - mais : 0; };
        const size_t moldura = Peso(ini) + Peso(fim);
        const std::string leg = Legivel(curto, std::min<size_t>(3400, sobra(moldura)));
        if (!leg.empty())
        {
            corpo += ini + leg + fim;
            usado += moldura + Peso(leg);
        }
        const std::string ini2 = "<details><summary>" + Dev("Resto do registro, comprimido (para o desenvolvedor)", "Rest of the log, compressed (for the developer)") + "</summary>\n\n```\n";
        if (const std::string b = Comprimido(leg == Apara(curto) ? "" : curto, logPorte, logAz, sobra(Peso(ini2) + Peso(fim))); !b.empty()) corpo += ini2 + b + fim;
        corpo += pe;
        const std::string url = std::string(kRepoIssues) + "?title=" + UrlCodifica(tituloIssue) + "&body=" + UrlCodifica(corpo);
        fprintf(stderr, "relatorio-queda: endereço %zu (duas vezes codificado: %zu)\n", url.size(), Peso(url));
        fprintf(stderr, "relatorio-queda: github %s\n", url.c_str());
        if (!semAbrir) ShellExecuteW(nullptr, L"open", Widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    return 0;
}

} // namespace Queda
