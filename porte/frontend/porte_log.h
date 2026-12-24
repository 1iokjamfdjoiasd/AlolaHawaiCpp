#pragma once
// Log avançado (22/11/2026): Sistema > Log avançado (config "log_avancado") ou PORTE_LOG=1.
// Tudo vai para <dados>\log\porte_<data>_<hora>.txt (guarda os 8 mais novos):
//  - tudo o que o porte escreve no stderr (cena, foco, tela cheia, interpolação, quedas...), que sem o log se perde
//  - cabeçalho: versão, exe, Windows, CPU, RAM, placas de vídeo, monitores, variáveis PORTE_*, config.ini inteiro
//  - uma linha por segundo: FPS da tela e do jogo, tempo entre imagens (média/mín/máx/p99, quantas passaram de 20/33/50 ms),
//    CPU do processo, RAM (em uso / privada / do sistema), pipelines compilados, superfícies criadas/recicladas
//  - ENGASGOS na hora em que acontecem (tela sem imagem nova > 50 ms; núcleo demorando > 60 ms)
//  - módulos de outros programas injetados no jogo (RTSS/Afterburner, OBS, Overwolf, Discord, Steam, Medal, ReShade...)
//  - teclas, controles, janela, opções trocadas no menu (o que mudou no config.ini)
//  - F12: marca no log + os últimos ~3 s de imagens (tempos) e de reexecuções da interpolação
//  - queda: código, módulo+deslocamento, pilha de chamadas e um minidump (log\queda_*.dmp) para abrir no Visual Studio/WinDbg
#include <windows.h>
#include <psapi.h>
#include <share.h>
#include <tlhelp32.h>
#include <dbghelp.h>
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace PorteLog
{
inline std::atomic<bool> on{false};
inline std::string Anon(std::string s);   // (12/12) a pasta do usuário -> %USERPROFILE% (definida mais abaixo)
// (23/12, Astra) nunca destruídas: numa queda ao FECHAR elas já tinham sumido, e o minidump saía com nome de lixo na pasta do jogo
inline std::string& dir = *new std::string;            // <dados>\log\ (UTF-8)
inline std::wstring& wdir = *new std::wstring;
inline double t0 = 0;
inline double Now()
{
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
inline double T() { return Now() - t0; }

// counters other files bump (interp_rec.cpp, the cache, the pipeline cache read them through porte_counters.h)
struct RingItem { double t; float a, b; int c, d; char kind; };
template <int N> struct Ring
{
    std::mutex m; RingItem it[N]{}; int head = 0, count = 0;
    void Push(const RingItem& x) { std::lock_guard<std::mutex> l(m); it[head] = x; head = (head + 1) % N; if (count < N) count++; }
    std::vector<RingItem> Last(int n) { std::lock_guard<std::mutex> l(m); std::vector<RingItem> v; n = std::min(n, count);
        for (int i = n; i > 0; i--) v.push_back(it[(head - i + N) % N]); return v; }
};
inline Ring<1024> presRing;     // 'P' real / 'G' in-between picture: a = ms since the previous one
inline Ring<512> replayRing;    // 'R': a = t, b = ms, c = mixed draws, d = jumped draws

// presentation timing (presenter thread)
struct PresStats { std::mutex m; int n = 0, gen = 0, o20 = 0, o33 = 0, o50 = 0, o100 = 0; double sum = 0, mn = 1e9, mx = 0; std::vector<float> all; };
inline PresStats ps;
inline double lastPresent = 0;
// (24/12/2026) log\alola_pc.log: o registro CURTO, para ler. O RecompLauncher manda com o relatório o .log mais novo da pasta log; sem nenhum
// .log nosso, chegava só o azahar_log.txt (o do motor), que não diz quase nada. Aqui: o PC, as opções que importam, um resumo a cada 30 s de jogo,
// o que aconteceu (controle, avisos, foco, engasgos grandes) e, numa queda, a pilha e os últimos instantes. Gravado na hora: vale também se cair
inline FILE* rel = nullptr;
inline std::recursive_mutex& relM = *new std::recursive_mutex;   // (nunca destruídos: uma queda ao fechar ainda escreve)
inline std::deque<std::string>& relUlt = *new std::deque<std::string>;   // the last lines of the long log
inline std::string RelHora() { char b[24]; const double t = T(); snprintf(b, sizeof(b), "[%02d:%04.1f]", (int)(t / 60), t - 60 * (int)(t / 60)); return b; }
inline void Rel(const char* fmt, ...)
{
    std::unique_lock<std::recursive_mutex> l(relM, std::try_to_lock);   // (never waits: a crash may come from anywhere)
    if (!l || !rel) return;
    static int linhas = 0;
    if (++linhas > 6000) return;
    char b[2048];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    fprintf(rel, "%s\n", Anon(b).c_str());
    fflush(rel);
}
struct RelConta { int n = 0, velMin = 999, telaMin = 9999, lentos = 0, eng = 0; double vel = 0, tela = 0, cpu = 0, engMax = 0; size_t ram = 0; };
inline RelConta relC;
inline void RelLinha(const std::string& s)   // every line of the long log: which ones go to the short one
{
    std::unique_lock<std::recursive_mutex> l(relM, std::try_to_lock);
    if (!l || !rel || s.rfind("seg:", 0) == 0 || s.rfind("módulos", 0) == 0) return;
    relUlt.push_back(RelHora() + " " + s.substr(0, 200));
    if (relUlt.size() > 50) relUlt.pop_front();
    if (s.rfind("ENGASGO", 0) == 0)
    {
        double ms = 0;
        for (size_t i = 0; i < s.size(); i++) if (isdigit((unsigned char)s[i])) { ms = atof(s.c_str() + i); break; }
        relC.eng++;
        relC.engMax = std::max(relC.engMax, ms);
        if (ms >= 500) Rel("%s %s", RelHora().c_str(), s.c_str());
        return;
    }
    for (const char* k : { "controle conectado", "controle desconectado", "atalho pelo controle", "opções trocadas", "AVISO", "MARCA", "janela: perdeu foco", "janela: ganhou foco",
                           "janela: minimizada", "janela: fechar" })
        if (s.rfind(k, 0) == 0) { Rel("%s %s", RelHora().c_str(), s.substr(0, 400).c_str()); return; }
}
// one second of the game: each 30 of them (playing, not in the menu) make a line
inline void RelSegundo(int tela, int vel, double cpu, size_t ram, const std::string& extra)
{
    if (!rel || T() < 12) return;
    for (const char* k : { " menu", "pausado", "ACELERANDO", "modo-foto" }) if (extra.find(k) != std::string::npos) return;
    RelConta c;
    {
        std::lock_guard<std::recursive_mutex> l(relM);
        relC.n++; relC.vel += vel; relC.tela += tela; relC.cpu += cpu; relC.ram = std::max(relC.ram, ram); relC.lentos += vel < 95;
        relC.velMin = std::min(relC.velMin, vel); relC.telaMin = std::min(relC.telaMin, tela);
        if (relC.n < 30) return;
        c = relC;
        relC = RelConta {};
    }
    char e[64] = "nenhum engasgo";
    if (c.eng) snprintf(e, sizeof(e), "%d engasgos (maior %.0f ms)", c.eng, c.engMax);
    Rel("%s 30 s de %s: velocidade %.0f%% (pior %d%%), tela %.0f FPS (pior %d), %s, CPU %.0f%%, RAM %zu MB%s", RelHora().c_str(), extra.substr(0, extra.find_first_of(" |")).c_str(),
        c.vel / c.n, c.velMin, c.tela / c.n, c.telaMin, e, c.cpu / c.n, c.ram, c.lentos >= 5 ? "  <<< LENTO" : "");
}
inline std::atomic<double> holdT{0};   // the last moment the game was paused
inline std::atomic<bool> holdFlag{false};   // game paused (menu / no focus / photo): a long gap is no hitch

inline void Line(const char* fmt, ...)   // (Rel, above, is the short log)
{
    if (!on) return;
    char b[2048];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    const std::string s = Anon(b);
    fprintf(stderr, "[%9.3f] %s\n", T(), s.c_str());
    RelLinha(s);
}

inline void Present(bool generated)
{
    const double now = Now();
    if (!on) { lastPresent = now; return; }
    if (lastPresent > 0)
    {
        const double ms = (now - lastPresent) * 1000.0;
        {
            std::lock_guard<std::mutex> l(ps.m);
            ps.n++; ps.gen += generated; ps.sum += ms; ps.mn = std::min(ps.mn, ms); ps.mx = std::max(ps.mx, ms);
            ps.o20 += ms > 20; ps.o33 += ms > 33.4; ps.o50 += ms > 50; ps.o100 += ms > 100;
            if (ps.all.size() < 4096) ps.all.push_back((float)ms);
        }
        presRing.Push({ T(), (float)ms, 0, generated, 0, generated ? 'G' : 'P' });
        // (02/12) the "ENGASGO" warning moved to the frontend (OnPresented): it now tells a still picture from a late one
    }
    lastPresent = now;
}

inline void Replay(float t, double ms, int mixed, int jumped)
{
    if (on) replayRing.Push({ T(), t, (float)ms, mixed, jumped, 'R' });
}

// (02/12) fast-forward (Tab) on, or switched off less than 1.5 s ago (the resolution goes back): the core runs flat out
// and its slow steps are expected - no hitch warnings then
inline std::atomic<double> turboUntil{0};
inline bool Turbo() { return Now() < turboUntil.load(); }

inline void CoreSlow(double ms)
{
    if (on && ms > 60 && T() > 8 && !holdFlag && !Turbo()) Line("ENGASGO no núcleo: um passo do jogo levou %.0f ms", ms);
}

inline std::string Narrow(const std::wstring& w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr); return s;
}

// (12/12) o log avançado vem LIGADO por padrão e vai nos relatórios do RecompLauncher (pasta log): a pasta do usuário
// (C:\Users\<nome>, com / ou \, qualquer caixa) sai como %USERPROFILE% - o nome do jogador não vai junto
inline std::string Anon(std::string s)
{
    static const std::string& prof = *new std::string([] { wchar_t b[MAX_PATH]; DWORD n = GetEnvironmentVariableW(L"USERPROFILE", b, MAX_PATH);
                                         return n && n < MAX_PATH ? Narrow(b) : std::string(); }());
    if (prof.size() < 4) return s;
    auto low = [](std::string x) { for (char& c : x) { c = (char)tolower((unsigned char)c); if (c == '/') c = '\\'; } return x; };
    const std::string lp = low(prof);
    std::string ls = low(s);
    for (size_t p = ls.find(lp); p != std::string::npos; p = ls.find(lp, p + 13))
    {
        s.replace(p, prof.size(), "%USERPROFILE%");
        ls.replace(p, prof.size(), "%userprofile%");
    }
    return s;
}

// one line per second (main thread); extra = what the frontend knows (scene, menu, turbo...)
inline void Second(int shown, int fps, int speed, const std::string& extra, unsigned long long pipes, double pipeMs,
                   unsigned long long surfNew, unsigned long long surfRec, unsigned long long surfRecBig)
{
    if (!on) return;
    int n, gen, o20, o33, o50, o100; double avg, mn, mx, p99 = 0;
    {
        std::lock_guard<std::mutex> l(ps.m);
        n = ps.n; gen = ps.gen; o20 = ps.o20; o33 = ps.o33; o50 = ps.o50; o100 = ps.o100;
        avg = n ? ps.sum / n : 0; mn = n ? ps.mn : 0; mx = ps.mx;
        if (!ps.all.empty())
        {
            const size_t k = std::min(ps.all.size() - 1, (size_t)(ps.all.size() * 0.99));
            std::nth_element(ps.all.begin(), ps.all.begin() + k, ps.all.end());
            p99 = ps.all[k];
        }
        ps.n = ps.gen = ps.o20 = ps.o33 = ps.o50 = ps.o100 = 0; ps.sum = 0; ps.mn = 1e9; ps.mx = 0; ps.all.clear();
    }
    // CPU of the process (all threads, % of the whole machine) and memory
    static ULONGLONG lastK = 0, lastU = 0; static double lastT = 0;
    FILETIME c, e, k, u;
    double cpu = 0;
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u))
    {
        const ULONGLONG K = ((ULONGLONG)k.dwHighDateTime << 32) | k.dwLowDateTime, U = ((ULONGLONG)u.dwHighDateTime << 32) | u.dwLowDateTime;
        const double now = Now();
        static const DWORD ncpu = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        if (lastT > 0) cpu = (double)((K - lastK) + (U - lastU)) / 1e7 / (now - lastT) / ncpu * 100.0;
        lastK = K; lastU = U; lastT = now;
    }
    PROCESS_MEMORY_COUNTERS_EX pm{}; pm.cb = sizeof(pm);
    K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof(pm));
    MEMORYSTATUSEX ms{}; ms.dwLength = sizeof(ms); GlobalMemoryStatusEx(&ms);
    Line("seg: tela %d/s (%d do gerador) jogo %d %d%% | entre imagens ms méd %.1f mín %.1f máx %.1f p99 %.1f | >20ms %d >33 %d >50 %d >100 %d | "
         "CPU %.0f%% | RAM %zu MB (privada %zu) sistema %lu%% | pipelines %llu (%.0f ms) | superfícies novas %llu recicladas %llu (maiores %llu) | %s",
         shown, gen, fps, speed, avg, mn, mx, p99, o20, o33, o50, o100, cpu, (size_t)(pm.WorkingSetSize >> 20), (size_t)(pm.PrivateUsage >> 20),
         ms.dwMemoryLoad, pipes, pipeMs, surfNew, surfRec, surfRecBig, extra.c_str());
    RelSegundo(shown, speed, cpu, (size_t)(pm.WorkingSetSize >> 20), extra);
}

// programs that put their code inside the game (overlays, recorders, injectors)
inline void Modules(const char* when)
{
    if (!on) return;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) return;
    MODULEENTRY32W me{}; me.dwSize = sizeof(me);
    std::string third, known;
    int total = 0;
    static const char* kKnown[] = { "rtss", "afterburner", "obs", "graphics-hook", "overwolf", "ow-", "discord", "steam", "gameoverlay",
                                    "medal", "reshade", "nvspcap", "eos", "fraps", "bandicam", "action", "xsplit", "dxtory", "specialk", "vkbasalt", "layer" };
    if (Module32FirstW(snap, &me))
        do
        {
            total++;
            std::string path = Narrow(me.szExePath), low = path;
            std::transform(low.begin(), low.end(), low.begin(), [](unsigned char ch) { return (char)tolower(ch); });
            const bool win = low.find("\\windows\\") != std::string::npos;
            const std::string name = Narrow(me.szModule);
            std::string lname = name; std::transform(lname.begin(), lname.end(), lname.begin(), [](unsigned char ch) { return (char)tolower(ch); });
            for (const char* kk : kKnown) if (lname.find(kk) != std::string::npos) { known += " " + name; break; }
            if (!win && low.find("pokemon") == std::string::npos && low.find("porte") == std::string::npos) third += "\n      " + path;
        } while (Module32NextW(snap, &me));
    CloseHandle(snap);
    Line("módulos (%s): %d carregados; de outros programas / ganchos:%s%s", when, total, known.empty() ? " (nenhum conhecido)" : known.c_str(),
         third.empty() ? "" : ("\n    fora do Windows:" + third).c_str());
}

inline void Mark(const std::string& what)
{
    if (!on) return;
    Line("MARCA (%s)", what.c_str());
    auto pr = presRing.Last(400);
    std::string s = "    últimas imagens (ms desde a anterior; * = do gerador de quadros):";
    for (size_t i = 0; i < pr.size(); i++)
    {
        if (i % 25 == 0) s += "\n     ";
        char b[24]; snprintf(b, sizeof(b), " %.1f%s", pr[i].a, pr[i].c ? "*" : ""); s += b;
    }
    fprintf(stderr, "%s\n", s.c_str());
    auto rr = replayRing.Last(120);
    s = "    últimas reexecuções da interpolação (t mistura / ms / desenhos misturados / com salto):";
    for (size_t i = 0; i < rr.size(); i++)
    {
        if (i % 6 == 0) s += "\n     ";
        char b[64]; snprintf(b, sizeof(b), "  [%.3f] t%.2f %.2fms m%d s%d", rr[i].t, rr[i].a, rr[i].b, rr[i].c, rr[i].d); s += b;
    }
    fprintf(stderr, "%s\n", s.c_str());
}

// what changed in config.ini since the last look
inline void ConfigChanged(const std::wstring& path)
{
    if (!on) return;
    static std::vector<std::string> last;
    std::ifstream f{ std::filesystem::path(path) };
    std::vector<std::string> now; std::string l;
    while (std::getline(f, l)) if (!l.empty() && l[0] != '#') now.push_back(l);
    if (!last.empty())
    {
        std::string ch;
        for (const auto& x : now) if (std::find(last.begin(), last.end(), x) == last.end()) ch += " " + x;
        if (!ch.empty()) Line("opções trocadas:%s", ch.c_str());
    }
    last = now;
}

inline void Header(const char* version, const char* game, const std::wstring& cfgPath)
{
    if (!on) return;
    time_t tt = time(nullptr); char tb[64]; strftime(tb, sizeof(tb), "%d/%m/%Y %H:%M:%S", localtime(&tt));
    fprintf(stderr, "==================== LOG AVANÇADO - %s - %s ====================\n", game, tb);
    fprintf(stderr, "versão: %s\n", version);
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    WIN32_FILE_ATTRIBUTE_DATA fa{}; GetFileAttributesExW(exe, GetFileExInfoStandard, &fa);
    SYSTEMTIME st{}; FILETIME lft; FileTimeToLocalFileTime(&fa.ftLastWriteTime, &lft); FileTimeToSystemTime(&lft, &st);
    fprintf(stderr, "exe: %s (compilado %02d/%02d/%04d %02d:%02d)\n", Anon(Narrow(exe)).c_str(), st.wDay, st.wMonth, st.wYear, st.wHour, st.wMinute);
    // Windows (RtlGetVersion: the real build, not the compatibility one)
    typedef LONG(WINAPI * RGV)(PRTL_OSVERSIONINFOW);
    if (auto f = (RGV)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))
    {
        RTL_OSVERSIONINFOW v{}; v.dwOSVersionInfoSize = sizeof(v); f(&v);
        fprintf(stderr, "Windows: %lu.%lu build %lu\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    }
    int r[4]; char brand[49] = {};
    __cpuid(r, 0x80000000);
    if ((unsigned)r[0] >= 0x80000004) for (int i = 0; i < 3; i++) { __cpuid(r, 0x80000002 + i); memcpy(brand + i * 16, r, 16); }
    MEMORYSTATUSEX ms{}; ms.dwLength = sizeof(ms); GlobalMemoryStatusEx(&ms);
    fprintf(stderr, "CPU: %s (%lu núcleos lógicos) | RAM: %llu MB (livre %llu MB)\n", brand, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS),
            ms.ullTotalPhys >> 20, ms.ullAvailPhys >> 20);
    DISPLAY_DEVICEW dd{}; dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); i++, dd.cb = sizeof(dd))
    {
        DEVMODEW dm{}; dm.dmSize = sizeof(dm);
        const bool act = dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP;
        if (act && EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm))
            fprintf(stderr, "vídeo: %s -> %s %lux%lu @ %lu Hz%s\n", Narrow(dd.DeviceString).c_str(), Narrow(dd.DeviceName).c_str(), dm.dmPelsWidth,
                    dm.dmPelsHeight, dm.dmDisplayFrequency, (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) ? " (principal)" : "");
    }
    // PORTE_* variables (tests / aids)
    if (LPWCH env = GetEnvironmentStringsW())
    {
        for (LPWCH p = env; *p; p += wcslen(p) + 1)
            if (wcsncmp(p, L"PORTE_", 6) == 0 || wcsncmp(p, L"VK_", 3) == 0) fprintf(stderr, "env: %s\n", Anon(Narrow(p)).c_str());
        FreeEnvironmentStringsW(env);
    }
    std::ifstream f{ std::filesystem::path(cfgPath) };
    std::stringstream ss; ss << f.rdbuf();
    fprintf(stderr, "---- config.ini ----\n%s\n---- fim do config.ini ----\n", Anon(ss.str()).c_str());
    ConfigChanged(cfgPath);
    fprintf(stderr, "(o log do núcleo Azahar fica ao lado: log\\azahar_log.txt)\n");
}

// stderr -> the log file; the 8 newest are kept
inline bool Start(const std::wstring& dataDirW)
{
    wdir = dataDirW + L"log\\";
    CreateDirectoryW(wdir.c_str(), nullptr);
    dir = Narrow(wdir);
    std::vector<std::filesystem::path> old;
    std::error_code ec;
    for (auto& e : std::filesystem::directory_iterator(wdir, ec))
    {
        const auto n = e.path().filename().wstring();
        if (n.rfind(L"porte_", 0) == 0 && e.path().extension() == L".txt") old.push_back(e.path());
    }
    std::sort(old.begin(), old.end());
    while (old.size() >= 8) { std::filesystem::remove(old.front(), ec); old.erase(old.begin()); }
    time_t tt = time(nullptr); wchar_t nb[64]; wcsftime(nb, 64, L"porte_%Y%m%d_%H%M%S.txt", localtime(&tt));
    const std::wstring file = wdir + nb;
    if (!_wfreopen(file.c_str(), L"w", stderr)) return false;
    setvbuf(stderr, nullptr, _IONBF, 0);   // nothing lost if the game falls
    t0 = Now();
    on = true;
    return true;
}

// a crash: the call stack (x64 unwind from the faulting context) and a minidump
inline void CrashStack(EXCEPTION_POINTERS* e, FILE* out = stderr)
{
    CONTEXT ctx = *e->ContextRecord;
    fprintf(out, "    pilha:\n");
    for (int i = 0; i < 32 && ctx.Rip; i++)
    {
        HMODULE mod = nullptr; wchar_t name[MAX_PATH] = L"?";
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)ctx.Rip, &mod))
            GetModuleFileNameW(mod, name, MAX_PATH);
        const wchar_t* base = wcsrchr(name, L'\\');
        fprintf(out, "      #%02d %s +0x%llx\n", i, Narrow(base ? base + 1 : name).c_str(), (unsigned long long)(ctx.Rip - (DWORD64)mod));
        DWORD64 imageBase = 0;
        PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr);
        if (!fe)
        {
            if (!mod) break;   // nowhere known: stop (reading the stack further would guess)
            ctx.Rip = *(DWORD64*)ctx.Rsp; ctx.Rsp += 8;   // a leaf function
            continue;
        }
        PVOID hd = nullptr; DWORD64 ef = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, fe, &ctx, &hd, &ef, nullptr);
    }
}
inline void CrashDump(EXCEPTION_POINTERS* e)
{
    if (!on) return;
    typedef BOOL(WINAPI * MDWD)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION, PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
    HMODULE dbg = LoadLibraryW(L"dbghelp.dll");
    auto f = dbg ? (MDWD)(void*)GetProcAddress(dbg, "MiniDumpWriteDump") : nullptr;
    if (!f) return;
    time_t tt = time(nullptr); wchar_t nb[64]; wcsftime(nb, 64, L"queda_%Y%m%d_%H%M%S.dmp", localtime(&tt));
    const std::wstring file = wdir + nb;
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    MINIDUMP_EXCEPTION_INFORMATION mei{ GetCurrentThreadId(), e, FALSE };
    const BOOL ok = f(GetCurrentProcess(), GetCurrentProcessId(), h, (MINIDUMP_TYPE)(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory), &mei, nullptr, nullptr);
    CloseHandle(h);
    fprintf(stderr, "    minidump: %s (%s)\n", Narrow(nb).c_str(), ok ? "gravado" : "falhou");
}

// ---- the short log (Rel): how it starts and how it ends
inline void RelInicio(const std::wstring& dataDirW, const char* version, const std::wstring& cfgPath)
{
    if (wdir.empty()) { wdir = dataDirW + L"log\\"; CreateDirectoryW(wdir.c_str(), nullptr); dir = Narrow(wdir); }
    if (t0 == 0) t0 = Now();
    const std::wstring arq = wdir + L"alola_pc.log", ant = wdir + L"alola_pc_anterior.txt";
    // the session before ended badly and nobody sent it yet: its end comes along (the report takes only the newest .log)
    std::vector<std::string> velho;
    {
        std::ifstream f{ std::filesystem::path(arq) };
        for (std::string l; std::getline(f, l);) { velho.push_back(l.substr(0, 400)); if (velho.size() > 7000) break; }
    }
    MoveFileExW(arq.c_str(), ant.c_str(), MOVEFILE_REPLACE_EXISTING);
    FILE* f = _wfsopen(arq.c_str(), L"wb", _SH_DENYWR);   // (a second copy of the game never writes over the first one's)
    if (!f) return;
    { std::lock_guard<std::recursive_mutex> l(relM); rel = f; }
    time_t tt = time(nullptr); char tb[64]; strftime(tb, sizeof(tb), "%d/%m/%Y %H:%M:%S", localtime(&tt));
    Rel("ALOLA PC - REGISTRO CURTO (o completo e o porte_*.txt, na mesma pasta)\n%s | %s%s", version, tb, on ? "" : " | log avançado DESLIGADO pelo jogador: sem detalhes");
    int r[4]; char brand[49] = {};
    __cpuid(r, 0x80000000);
    if ((unsigned)r[0] >= 0x80000004) for (int i = 0; i < 3; i++) { __cpuid(r, 0x80000002 + i); memcpy(brand + i * 16, r, 16); }
    std::string cpu = brand;
    while (!cpu.empty() && cpu.back() == ' ') cpu.pop_back();
    MEMORYSTATUSEX ms{}; ms.dwLength = sizeof(ms); GlobalMemoryStatusEx(&ms);
    RTL_OSVERSIONINFOW v{}; v.dwOSVersionInfoSize = sizeof(v);
    typedef LONG(WINAPI * RGV)(PRTL_OSVERSIONINFOW);
    if (auto g = (RGV)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")) g(&v);
    Rel("PC: %s | RAM %llu MB (livre %llu) | Windows build %lu%s", cpu.c_str(), ms.ullTotalPhys >> 20, ms.ullAvailPhys >> 20, v.dwBuildNumber, _wgetenv(L"RECOMPLAUNCHER_DATA") ? " | pelo RecompLauncher" : "");
    std::string op;
    {
        std::ifstream c{ std::filesystem::path(cfgPath) };
        static const char* const kOp[] = { "idioma", "resolucao", "interpolacao_fps", "gerar_quadros", "tela_16_9", "vsync", "tela_cheia", "modo_tela_cheia", "tela_unica", "duas_janelas", "filtro_texturas",
                                           "texturas_custom", "fxaa", "remover_borrao", "remover_contornos", "limite_velocidade", "velocidade_turbo", "clock_cpu", "acelerar_batalhas", "pausar_sem_foco",
                                           "continuar_ao_abrir", "salvar_ao_sair", "prioridade", "touchpad_toque", "giroscopio", "zona_morta" };
        for (std::string l; std::getline(c, l);)
        {
            while (!l.empty() && l.back() == '\r') l.pop_back();
            const std::string k = l.substr(0, l.find('='));
            bool quer = k.rfind("atalho_controle_", 0) == 0 && l.size() > k.size() + 1 && l.substr(k.size()) != "=0";
            for (const char* x : kOp) quer |= k == x;
            if (quer) op += " " + l;
        }
    }
    Rel("Opções:%s", op.empty() ? " (primeira vez: as de fábrica)" : op.c_str());
    bool bem = velho.empty();
    for (const std::string& l : velho) bem |= l.rfind("FIM: fechou normalmente", 0) == 0;
    if (!bem)
    {
        Rel("\n--- A SESSÃO ANTERIOR TERMINOU MAL (caiu, travou ou foi fechada à força). O começo e o fim dela:");
        for (size_t i = 0; i < velho.size(); i++) if ((i > 0 && i < 4) || i + 70 >= velho.size()) Rel("  | %s", velho[i].c_str());
    }
    Rel("\n--- O QUE ACONTECEU (minuto:segundo)");
}
inline void RelMotor()   // the serious lines of the core's own log
{
    if (!rel) return;
    FILE* f = _wfsopen((wdir + L"azahar_log.txt").c_str(), L"rb", _SH_DENYNO);
    if (!f) return;
    std::deque<std::string> g;
    char b[1024];
    while (fgets(b, sizeof(b), f))
        if (strstr(b, "<Critical>") || strstr(b, "ErrorOutOf") || strstr(b, "DeviceLost"))
        {
            std::string l = b;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            g.push_back(l.substr(0, 300));
            if (g.size() > 12) g.pop_front();
        }
    fclose(f);
    if (!g.empty()) Rel("\n--- ERROS GRAVES DO MOTOR");
    for (const std::string& l : g) Rel("%s", l.c_str());
}
inline void RelUltimos()
{
    std::unique_lock<std::recursive_mutex> l(relM, std::try_to_lock);
    if (!l || !rel) return;
    Rel("\n--- ÚLTIMOS INSTANTES (botões, avisos, engasgos)");
    for (const std::string& s : relUlt) Rel("%s", s.c_str());
}
inline void RelFim(const char* como)   // "fechou normalmente" / the error
{
    if (!rel) return;
    if (strcmp(como, "fechou normalmente") != 0) RelUltimos();
    RelMotor();
    Rel("\nFIM: %s (%s de jogo)", como, RelHora().c_str());
}
inline void RelQueda(EXCEPTION_POINTERS* e, const char* thread)
{
    if (!rel) return;
    HMODULE mod = nullptr; wchar_t name[MAX_PATH] = L"?";
    const auto at = (uintptr_t)e->ExceptionRecord->ExceptionAddress;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)at, &mod)) GetModuleFileNameW(mod, name, MAX_PATH);
    const wchar_t* b = wcsrchr(name, L'\\');
    Rel("\n*** QUEDA aos %s: código %08lX em %s +0x%llx (thread %s)", RelHora().c_str(), e->ExceptionRecord->ExceptionCode, Narrow(b ? b + 1 : name).c_str(),
        (unsigned long long)(at - (uintptr_t)mod), thread);
    CrashStack(e, rel);
    fflush(rel);
    RelUltimos();
    RelMotor();
    Rel("\nFIM: QUEDA");
}
}
