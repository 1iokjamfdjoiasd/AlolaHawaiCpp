// (0.9) the Shaders page of the launcher: what each game has in its shader cache, Pré-compilar (the game opens hidden,
// builds every pipeline its cache knows and closes: the driver's own cache is ready before playing), Exportar /
// Importar (a .zip with the game's transferable cache: it works on any graphics card) and Limpar (with a backup).
// Also the "new video driver" notice: the driver's pipeline cache of a game (shaders\vulkan\pipeline\<TID>-<V><D>.bin,
// a standard Vulkan header) no longer matches the card's pipelineCacheUUID = the next start compiles everything again.
// Included by launcher.cpp after the helpers.
//
// Hit ids: 500-503 precompile a game, 510-513 export, 520-523 import, 530-533 clear, 540 shaders folder,
// 541 precompile every game that needs it, 542 stop, 543 hide the notice on the Games page, 544 go to this page
#pragma once

#define WM_GPU (WM_APP + 41)
#define WM_PRECOMP_FIM (WM_APP + 42)

namespace Shaders {
namespace fs = std::filesystem;

// ------------------------------------------------------------------------------------------- the graphics card (Vulkan)
// asked once, in the background, straight to vulkan-1.dll (no headers: only the stable start of the structures)
struct Gpu { bool ok = false; uint32_t vendor = 0, device = 0, driver = 0; unsigned char uuid[16] {}; std::wstring nome, versao; };
inline Gpu gGpu;   // written by the thread before it posts WM_GPU; read only after it
inline bool gGpuPronto = false;

inline std::wstring VersaoDriver(uint32_t vendor, uint32_t v)
{
    wchar_t b[48];
    if (vendor == 0x10DE) swprintf(b, 48, L"%u.%02u", (v >> 22) & 0x3FF, (v >> 14) & 0xFF);              // NVIDIA 566.36
    else if (vendor == 0x8086) swprintf(b, 48, L"%u.%u", v >> 14, v & 0x3FFF);                            // Intel (Windows)
    else swprintf(b, 48, L"%u.%u.%u", v >> 22, (v >> 12) & 0x3FF, v & 0xFFF);                              // AMD and the rest
    return b;
}

inline DWORD WINAPI PerguntaGpu(void* w)
{
    Gpu g;
    const int escolhida = Placa::Escolhida(PlacasVideo::Lista());   // (21/12) the card the game will use (config.ini placa_video)
    if (HMODULE vk = LoadLibraryW(L"vulkan-1.dll"))
    {
        using PFN = void (*)();
        using GIPA = PFN (__stdcall*)(void*, const char*);
        struct AppInfo { int sType; const void* pNext; const char* app; uint32_t appV; const char* eng; uint32_t engV; uint32_t api; };
        struct InstInfo { int sType; const void* pNext; uint32_t flags; const AppInfo* app; uint32_t nl; const char* const* l; uint32_t ne; const char* const* e; };
        using Create = int (__stdcall*)(const InstInfo*, const void*, void**);
        using Destroy = void (__stdcall*)(void*, const void*);
        using Enum = int (__stdcall*)(void*, uint32_t*, void**);
        using Props = void (__stdcall*)(void*, void*);
        if (auto gipa = (GIPA)(void*)GetProcAddress(vk, "vkGetInstanceProcAddr"))
        {
            AppInfo ai { 0, nullptr, "Alola PC launcher", 1, "none", 1, (1u << 22) | (1u << 12) };   // (Vulkan 1.1)
            InstInfo ii { 1, nullptr, 0, &ai, 0, nullptr, 0, nullptr };
            void* inst = nullptr;
            auto create = (Create)gipa(nullptr, "vkCreateInstance");
            if (create && create(&ii, nullptr, &inst) == 0 && inst)
            {
                auto en = (Enum)gipa(inst, "vkEnumeratePhysicalDevices");
                auto pr = (Props)gipa(inst, "vkGetPhysicalDeviceProperties");
                uint32_t n = 0;
                if (en && pr && en(inst, &n, nullptr) == 0 && n > 0)
                {
                    std::vector<void*> d(n);
                    if (en(inst, &n, d.data()) >= 0 && n > 0)
                    {
                        // (21/12) the card the game uses: the one chosen in the launcher / the game, else the dedicated one
                        // (before: always the first of the list, Azahar's physical_device 0)
                        std::vector<unsigned char> p(8192, 0);
                        pr(d[escolhida >= 0 && escolhida < (int)n ? escolhida : 0], p.data());
                        memcpy(&g.driver, &p[4], 4);
                        memcpy(&g.vendor, &p[8], 4);
                        memcpy(&g.device, &p[12], 4);
                        g.nome = Wide(std::string((const char*)&p[20], strnlen((const char*)&p[20], 256)));
                        memcpy(g.uuid, &p[276], 16);
                        g.versao = VersaoDriver(g.vendor, g.driver);
                        g.ok = true;
                    }
                }
                if (auto ds = (Destroy)gipa(inst, "vkDestroyInstance")) ds(inst, nullptr);
            }
        }
        FreeLibrary(vk);
    }
    gGpu = g;
    PostMessageW((HWND)w, WM_GPU, 0, 0);
    return 0;
}

// --------------------------------------------------------------------------------------------------- each game's cache
struct Info
{
    bool tem = false;                  // the transferable cache is there
    int pipelines = 0, programas = 0;  // entries of _pl and _vs (each file's last footer has the id of its last entry)
    unsigned long long bytes = 0;
    FILETIME quando {};
    int driver = 0;                    // 0 unknown (no card yet), 1 ready for this card and driver, 2 must be built again
};
inline Info gInfo[4];
inline std::wstring gUltimo[4];        // the last result, shown under the game until the page is read again
inline bool gAvisoFechado = false;     // the notice on the Games page, hidden for this session

inline unsigned long long Tid(const Jogos::Jogo* j) { return 0x0004000000000000ull | j->tidLow; }
inline std::wstring Pasta() { return AppData() + L"shaders\\vulkan\\"; }
inline std::wstring Arq(const Jogos::Jogo* j, const wchar_t* tipo)
{
    wchar_t b[64];
    swprintf(b, 64, L"transferable\\%016llX_%ls.vkch", Tid(j), tipo);
    return Pasta() + b;
}
inline std::wstring ArqDriver(const Jogos::Jogo* j)
{
    wchar_t b[96];
    swprintf(b, 96, L"pipeline\\%016llX-%X%X.bin", Tid(j), gGpu.vendor, gGpu.device);
    return Pasta() + b;
}
// a cache file of the emulator: its magic after the first header, and the id of its last entry (-1 = not one)
inline int Entradas(const std::wstring& p, unsigned long long* tam = nullptr, FILETIME* quando = nullptr)
{
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER sz {};
    GetFileSizeEx(h, &sz);
    if (tam) *tam = sz.QuadPart;
    if (quando) GetFileTime(h, nullptr, nullptr, quando);
    int n = -1;
    unsigned char ini[20] {}, fim[16] {};
    DWORD rd = 0;
    if (sz.QuadPart >= 64 && ReadFile(h, ini, 20, &rd, nullptr) && rd == 20)
    {
        LARGE_INTEGER pos;
        pos.QuadPart = sz.QuadPart - 16;
        uint32_t magia = 0, w = 0;
        memcpy(&magia, ini + 16, 4);
        if (magia == 0x48434B56 && SetFilePointerEx(h, pos, nullptr, FILE_BEGIN) && ReadFile(h, fim, 16, &rd, nullptr) && rd == 16)
        {
            memcpy(&w, fim, 4);
            if ((w & 0xFF) == 0x24) n = (int)(w >> 8);
        }
    }
    CloseHandle(h);
    return n;
}
// the driver's pipeline cache of a game, for the card asked now: the Vulkan header (size, version 1, vendor, device, UUID)
inline int EstadoDriver(const Jogos::Jogo* j)
{
    if (!gGpu.ok) return 0;
    FILE* f = _wfopen(ArqDriver(j).c_str(), L"rb");
    if (!f) return 2;
    unsigned char h[32] {};
    const size_t n = fread(h, 1, 32, f);
    fclose(f);
    uint32_t tam = 0, ver = 0, ven = 0, dev = 0;
    memcpy(&tam, h, 4); memcpy(&ver, h + 4, 4); memcpy(&ven, h + 8, 4); memcpy(&dev, h + 12, 4);
    return n == 32 && tam >= 32 && ver == 1 && ven == gGpu.vendor && dev == gGpu.device && !memcmp(h + 16, gGpu.uuid, 16) ? 1 : 2;
}
inline void Carrega()
{
    for (int i = 0; i < 4; i++)
    {
        Info in;
        const Jogos::Jogo* j = gCards[i].jogo;
        unsigned long long t = 0;
        FILETIME q {};
        in.pipelines = Entradas(Arq(j, L"pl"), &t, &q);
        in.bytes += t;
        in.quando = q;
        in.programas = Entradas(Arq(j, L"vs"), &t);
        in.bytes += t;
        for (const wchar_t* k : { L"fs", L"gs" }) { t = 0; if (Entradas(Arq(j, k), &t) >= 0) in.bytes += t; }
        in.tem = in.pipelines > 0 && in.programas > 0;
        if (!in.tem) in.pipelines = in.programas = 0;
        in.driver = in.tem ? EstadoDriver(j) : 0;
        gInfo[i] = in;
    }
}
// some game has a cache the driver no longer has (a new driver, or another card)
inline bool DriverMudou()
{
    for (int i = 0; i < 4; i++) if (gInfo[i].driver == 2) return true;
    return false;
}

inline std::wstring Milhar(long long v)
{
    std::wstring s = std::to_wstring(v);
    for (int i = (int)s.size() - 3; i > 0; i -= 3) s.insert(i, !Idiomas::Virgula(gLang) ? L"," : gLang == Idiomas::FR ? L"\x202F" : L".");
    return s;
}
inline std::wstring Data(const FILETIME& ft)
{
    FILETIME l;
    SYSTEMTIME s;
    if (!FileTimeToLocalFileTime(&ft, &l) || !FileTimeToSystemTime(&l, &s)) return L"";
    wchar_t b[32];
    if (EN()) swprintf(b, 32, L"%04u-%02u-%02u", s.wYear, s.wMonth, s.wDay);
    else swprintf(b, 32, L"%02u/%02u/%04u", s.wDay, s.wMonth, s.wYear);
    return b;
}
inline std::wstring Mb(unsigned long long b)
{
    wchar_t t[32];
    swprintf(t, 32, L"%.1f MB", b / 1048576.0);
    std::wstring s = t;
    if (Idiomas::Virgula(gLang)) std::replace(s.begin(), s.end(), L'.', L',');
    return s;
}

// --------------------------------------------------------------------------------------------------------- precompile
inline int gRodando = -1;              // the game being precompiled (-1 none)
inline std::vector<int> gFila;         // the next ones ("Pré-compilar todos")
inline HANDLE gProc = nullptr, gParar = nullptr;
inline int gFase = 0, gRest = 0, gTotal = 0;
inline ULONGLONG gInicio = 0;
inline bool gParando = false;
inline bool Rodando() { return gRodando >= 0; }
inline std::wstring ArqProgresso() { return AppData() + L"precompilar_progresso.txt"; }

// what the game would open: the installed copy or the remembered ROM (empty: it cannot be opened)
inline std::wstring JogoDe(const Card& c)
{
    if (c.instalado && !c.incompleto && !c.recompilar) return gDir + L"jogo\\" + c.jogo->cxi;
    if (!c.instalado && !c.rom.empty() && Existe(c.rom)) return c.rom;
    return L"";
}

inline DWORD WINAPI EsperaJogo(void* p)
{
    auto* a = (std::pair<HWND, HANDLE>*)p;
    WaitForSingleObject(a->second, INFINITE);
    DWORD cod = 1;
    GetExitCodeProcess(a->second, &cod);
    PostMessageW(a->first, WM_PRECOMP_FIM, cod, 0);
    delete a;
    return 0;
}

inline bool Inicia(HWND w, int i)
{
    const Card& c = gCards[i];
    const std::wstring alvo = JogoDe(c);
    if (alvo.empty() || !gInfo[i].tem) return false;
    if (JogoAberto()) { Status(w, T(L"Feche o jogo antes de pré-compilar (ele usa os mesmos arquivos).", L"Close the game before precompiling (it uses the same files).")); return false; }
    const std::wstring exe = gDir + kExe;
    if (!Existe(exe)) { Status(w, std::wstring(T(L"Não achei o ", L"Could not find ")) + kExe + T(L" nesta pasta.", L" in this folder.")); return false; }
    DeleteFileW(ArqProgresso().c_str());
    if (!gParar) gParar = CreateEventW(nullptr, TRUE, FALSE, L"Local\\PokemonAlolaPC_precompilar_parar");
    if (gParar) ResetEvent(gParar);
    // the game reads these at start (main.cpp Precomp): hidden, this data folder, light (1x, no interpolation)
    const std::pair<const wchar_t*, std::wstring> vars[] = { { L"PORTE_HIDDEN", L"1" }, { L"PORTE_DATA", SemBarra(AppData()) },
        { L"PORTE_PRECOMPILAR", ArqProgresso() }, { L"PORTE_SCALE", L"1" }, { L"PORTE_INTERP", L"0" } };
    for (const auto& v : vars) SetEnvironmentVariableW(v.first, v.second.c_str());
    std::wstring cmd = L"\"" + exe + L"\" \"" + alvo + L"\"";
    STARTUPINFOW si { sizeof(si) };
    PROCESS_INFORMATION pi {};
    const BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                                   nullptr, gDir.c_str(), &si, &pi);
    for (const auto& v : vars) SetEnvironmentVariableW(v.first, nullptr);
    if (!ok)
    {
        Status(w, std::wstring(T(L"Não consegui abrir o jogo para pré-compilar (erro ", L"Could not start the game to precompile (error ")) + std::to_wstring(GetLastError()) + L").");
        return false;
    }
    CloseHandle(pi.hThread);
    gProc = pi.hProcess;
    gRodando = i;
    gFase = gRest = gTotal = 0;
    gParando = false;
    gInicio = GetTickCount64();
    gUltimo[i].clear();
    HANDLE dup = nullptr;
    DuplicateHandle(GetCurrentProcess(), gProc, GetCurrentProcess(), &dup, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 0);
    if (HANDLE t = CreateThread(nullptr, 0, EsperaJogo, new std::pair<HWND, HANDLE>(w, dup ? dup : gProc), 0, nullptr)) CloseHandle(t);
    SetTimer(w, 7, 250, nullptr);
    Status(w, std::wstring(T(L"Pré-compilando os shaders do ", L"Precompiling the shaders of ")) + c.nome + L"…");
    return true;
}
inline void Proximo(HWND w)
{
    while (!gFila.empty())
    {
        const int i = gFila.front();
        gFila.erase(gFila.begin());
        if (Inicia(w, i)) return;
    }
}
inline void Precompilar(HWND w, int i)
{
    if (Rodando()) return;
    gFila.clear();
    Inicia(w, i);
}
inline void PrecompilarTodos(HWND w)
{
    if (Rodando()) return;
    Carrega();
    gFila.clear();
    for (int i = 0; i < 4; i++) if (gInfo[i].driver == 2 && !JogoDe(gCards[i]).empty()) gFila.push_back(i);
    if (gFila.empty())
        for (int i = 0; i < 4; i++) if (gInfo[i].tem && !JogoDe(gCards[i]).empty()) gFila.push_back(i);
    if (gFila.empty()) { Status(w, T(L"Nenhum jogo tem shaders guardados ainda: jogue um pouco primeiro.", L"No game has saved shaders yet: play a little first.")); return; }
    Proximo(w);
}
inline void Parar(HWND w)
{
    if (!Rodando()) return;
    gFila.clear();
    gParando = true;
    if (gParar) SetEvent(gParar);
    Status(w, T(L"Parando…", L"Stopping…"));
}
inline void LeProgresso()
{
    std::ifstream f(ArqProgresso().c_str());
    int a = 0, b = 0, c = 0;
    if (f >> a >> b >> c) { gFase = a; gRest = b; gTotal = c; }
}
// WM_PRECOMP_FIM: the hidden game closed (its exit code: main.cpp Precomp)
inline void Terminou(HWND w, DWORD cod)
{
    KillTimer(w, 7);
    LeProgresso();
    DeleteFileW(ArqProgresso().c_str());
    const int i = gRodando;
    if (gProc) { CloseHandle(gProc); gProc = nullptr; }
    gRodando = -1;
    if (i < 0) return;
    wchar_t seg[32];
    swprintf(seg, 32, L"%.1f s", (GetTickCount64() - gInicio) / 1000.0);
    std::wstring s = seg;
    if (Idiomas::Virgula(gLang)) std::replace(s.begin(), s.end(), L'.', L',');
    std::wstring r;
    switch (cod)
    {
    case 0: r = std::wstring(T(L"Pronto em ", L"Done in ")) + s + T(L": tudo preparado para esta placa de vídeo.", L": everything prepared for this graphics card."); break;
    case 5: r = T(L"Parado antes do fim (o que já ficou pronto vale).", L"Stopped before the end (what was done is kept)."); break;
    case 6: r = T(L"Demorou demais e foi parado. Tente de novo com o PC mais livre.", L"Took too long and was stopped. Try again with the PC less busy."); break;
    case 7: r = T(L"O cache de shaders está desligado no menu do jogo (Gráficos > Avançado).", L"The shader cache is off in the game's menu (Graphics > Advanced)."); break;
    case 8: r = T(L"O jogo não chegou a carregar os shaders. Tente de novo.", L"The game did not get to load the shaders. Try again."); break;
    case 4: r = T(L"O jogo já estava aberto: feche-o e tente de novo.", L"The game was already open: close it and try again."); break;
    case 3: r = T(L"Não consegui carregar o jogo (veja Verificar instalação).", L"Could not load the game (see Check installation)."); break;
    default: r = std::wstring(T(L"O jogo fechou com erro (código ", L"The game closed with an error (code ")) + std::to_wstring((long)cod) + L")."; break;
    }
    gUltimo[i] = r;
    Carrega();
    Status(w, std::wstring(gCards[i].nome) + L": " + r);
    if (cod == 0 && !gParando) Proximo(w);
    else gFila.clear();
}

// ----------------------------------------------------------------------------------------- export / import / clear
inline int Roda(std::wstring cmd, DWORD espera)
{
    STARTUPINFOW si { sizeof(si) };
    PROCESS_INFORMATION pi {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return -1;
    CloseHandle(pi.hThread);
    DWORD cod = (DWORD)-2;
    if (WaitForSingleObject(pi.hProcess, espera) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &cod);
    else TerminateProcess(pi.hProcess, 1);   // (only tar, started here, by its own handle)
    CloseHandle(pi.hProcess);
    return (int)cod;
}
inline std::wstring Tar()
{
    wchar_t sys[MAX_PATH] = L"";
    GetSystemDirectoryW(sys, MAX_PATH);
    return std::wstring(sys) + L"\\tar.exe";
}
inline bool Ocupado(HWND w)
{
    if (Rodando()) { Status(w, T(L"Espere a pré-compilação terminar.", L"Wait for the precompile to finish.")); return true; }
    if (JogoAberto()) { Status(w, T(L"Feche o jogo antes (ele usa estes arquivos).", L"Close the game first (it uses these files).")); return true; }
    return false;
}
inline std::wstring NomeArquivo(const std::wstring& s)
{
    std::wstring r;
    for (wchar_t c : s) r += wcschr(L"<>:\"/\\|?*", c) ? L'_' : c;
    return r;
}

inline void Exportar(HWND w, int i)
{
    if (Ocupado(w)) return;
    const Jogos::Jogo* j = gCards[i].jogo;
    if (!gInfo[i].tem) { Status(w, T(L"Esse jogo ainda não tem shaders guardados.", L"This game has no saved shaders yet.")); return; }
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t nome[MAX_PATH * 4];
    swprintf(nome, MAX_PATH * 4, L"Shaders %ls %04u-%02u-%02u.zip", NomeArquivo(gCards[i].nome).c_str(), st.wYear, st.wMonth, st.wDay);
    OPENFILENAMEW ofn { sizeof(ofn) };
    ofn.hwndOwner = w;
    ofn.lpstrFilter = L"Zip (*.zip)\0*.zip\0";
    ofn.lpstrFile = nome;
    ofn.nMaxFile = (DWORD)std::size(nome);
    ofn.lpstrDefExt = L"zip";
    ofn.lpstrTitle = T(L"Salvar o cache de shaders", L"Save the shader cache");
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    const wchar_t* teste = _wgetenv(L"LAUNCHER_TESTE_ZIP");   // (test aid: this zip, no dialog)
    if (teste) wcsncpy(nome, teste, MAX_PATH * 4 - 1);
    else if (!GetSaveFileNameW(&ofn)) return;
    const std::wstring zip = nome, tmp = zip + L".gravando.zip";
    std::wstring arqs;
    for (const wchar_t* k : { L"vs", L"fs", L"gs", L"pl" })
        if (Entradas(Arq(j, k)) >= 0) arqs += L" \"" + fs::path(Arq(j, k)).filename().wstring() + L"\"";
    DeleteFileW(tmp.c_str());
    const int r = Roda(L"\"" + Tar() + L"\" -a -c -f \"" + tmp + L"\" -C \"" + Pasta() + L"transferable\"" + arqs, 60000);
    if (r != 0 || !MoveFileExW(tmp.c_str(), zip.c_str(), MOVEFILE_REPLACE_EXISTING))
    {
        DeleteFileW(tmp.c_str());
        Status(w, T(L"Não consegui criar o zip (pasta sem permissão?).", L"Could not create the zip (folder without permission?)."));
        return;
    }
    Status(w, std::wstring(T(L"Cache exportado: ", L"Cache exported: ")) + fs::path(zip).filename().wstring());
    if (!teste) ShellExecuteW(w, L"open", L"explorer.exe", (L"/select,\"" + zip + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

// the current files of a game go to shaders\backup\<game> <date>\ (the last 3 per game are kept)
inline bool Guarda(const Jogos::Jogo* j, const wchar_t* nomeJogo)
{
    const std::wstring base = AppData() + L"shaders\\backup\\";
    const std::wstring dir = base + NomeArquivo(nomeJogo) + L" " + Agora() + L"\\";
    bool algum = false;
    for (const wchar_t* k : { L"vs", L"fs", L"gs", L"pl" })
    {
        const std::wstring a = Arq(j, k);
        if (!Existe(a)) continue;
        if (!algum) { SHCreateDirectoryExW(nullptr, SemBarra(dir).c_str(), nullptr); algum = true; }
        if (!CopyFileW(a.c_str(), (dir + fs::path(a).filename().wstring()).c_str(), FALSE)) return false;
    }
    std::vector<fs::path> velhos;
    std::error_code ec;
    const std::wstring pre = NomeArquivo(nomeJogo) + L" ";
    for (auto it = fs::directory_iterator(base, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
        if (it->is_directory(ec) && it->path().filename().wstring().rfind(pre, 0) == 0) velhos.push_back(it->path());
    std::sort(velhos.begin(), velhos.end());
    for (size_t k = 0; k + 3 < velhos.size(); k++) fs::remove_all(velhos[k], ec);
    return true;
}

inline void Limpar(HWND w, int i)
{
    if (Ocupado(w)) return;
    const Jogos::Jogo* j = gCards[i].jogo;
    const std::wstring q = std::wstring(T(L"Apagar o cache de shaders do ", L"Delete the shader cache of ")) + gCards[i].nome +
        T(L"?\n\nUse só se o jogo estiver com gráficos estranhos ou fechando ao abrir. Ele vai engasgar de novo na primeira vez de cada efeito. "
          L"Uma cópia fica guardada em shaders\\backup.",
          L"?\n\nOnly use it if the game shows strange graphics or closes when it opens. It will stutter again the first time of each effect. "
          L"A copy is kept in shaders\\backup.");
    if (Mensagem(w, q, T(L"Limpar cache de shaders", L"Clear shader cache"), MB_YESNO | MB_ICONWARNING) != IDYES) return;
    if (Ocupado(w)) return;   // (24/12: the game may have been opened while the question was on the screen)
    if (!Guarda(j, gCards[i].nome)) { Status(w, T(L"Não consegui guardar a cópia: nada foi apagado.", L"Could not keep the copy: nothing was deleted.")); return; }
    for (const wchar_t* k : { L"vs", L"fs", L"gs", L"pl" }) { DeleteFileW(Arq(j, k).c_str()); DeleteFileW((Pasta() + L"transferable\\" + fs::path(Arq(j, k)).stem().wstring() + L"_temp.vkch").c_str()); }
    // the driver's pipelines of this game, for every card
    wchar_t pre[40];
    swprintf(pre, 40, L"%016llX-", Tid(j));
    std::error_code ec;
    for (auto it = fs::directory_iterator(Pasta() + L"pipeline", ec); !ec && it != fs::directory_iterator(); it.increment(ec))
        if (it->path().filename().wstring().rfind(pre, 0) == 0) { std::error_code e2; fs::remove(it->path(), e2); }
    gUltimo[i] = T(L"Cache apagado (cópia em shaders\\backup).", L"Cache deleted (copy in shaders\\backup).");
    Carrega();
    Status(w, std::wstring(gCards[i].nome) + L": " + gUltimo[i]);
}

inline void Importar(HWND w, int i)
{
    if (Ocupado(w)) return;
    const Jogos::Jogo* j = gCards[i].jogo;
    wchar_t buf[MAX_PATH * 4] = L"";
    OPENFILENAMEW ofn { sizeof(ofn) };
    ofn.hwndOwner = w;
    ofn.lpstrFilter = L"Zip (*.zip)\0*.zip\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = (DWORD)std::size(buf);
    ofn.lpstrTitle = T(L"Escolha o zip de shaders exportado pelo Alola PC", L"Choose the shader zip exported by Alola PC");
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (const wchar_t* teste = _wgetenv(L"LAUNCHER_TESTE_ZIP")) wcsncpy(buf, teste, MAX_PATH * 4 - 1);   // (test aid)
    else if (!GetOpenFileNameW(&ofn)) return;
    std::error_code ec;
    const auto tamZip = fs::file_size(buf, ec);
    if (ec) { Status(w, T(L"Não consegui ler esse zip.", L"Could not read that zip.")); return; }
    if (tamZip > 300ull * 1048576) { Status(w, T(L"Esse zip é grande demais para ser um cache de shaders.", L"That zip is too big to be a shader cache.")); return; }
    // unpacked into a fresh folder (tar refuses absolute paths and ".."), then only the expected names are taken
    const std::wstring tmp = AppData() + L"shaders\\importando_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
    fs::remove_all(tmp, ec);
    SHCreateDirectoryExW(nullptr, SemBarra(tmp).c_str(), nullptr);
    auto fim = [&](const std::wstring& msg) { std::error_code e2; fs::remove_all(tmp, e2); Status(w, msg); };
    if (Roda(L"\"" + Tar() + L"\" -x -f \"" + std::wstring(buf) + L"\" -C \"" + SemBarra(tmp) + L"\"", 60000) != 0)
        return fim(T(L"Não consegui abrir esse zip.", L"Could not open that zip."));
    // the files may be at the top or inside one folder; another game's cache is named, not taken
    std::map<std::wstring, fs::path> achados;
    unsigned long long outro = 0;
    for (auto it = fs::recursive_directory_iterator(tmp, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
    {
        if (it.depth() > 1 || !it->is_regular_file(ec)) continue;
        const std::wstring n = it->path().filename().wstring();
        // <16 hex digits>_<vs|fs|gs|pl>.vkch
        if (n.size() != 24 || n[16] != L'_' || _wcsicmp(n.c_str() + 19, L".vkch") != 0 ||
            n.substr(0, 16).find_first_not_of(L"0123456789abcdefABCDEF") != std::wstring::npos) continue;
        const unsigned long long tid = wcstoull(n.substr(0, 16).c_str(), nullptr, 16);
        const std::wstring t = n.substr(17, 2);
        if (t != L"vs" && t != L"fs" && t != L"gs" && t != L"pl") continue;
        if (tid != Tid(j)) { outro = tid; continue; }
        if (Entradas(it->path().wstring()) < 0) return fim(T(L"Um arquivo desse zip está danificado: nada foi trocado.", L"A file in that zip is damaged: nothing was replaced."));
        achados[t] = it->path();
    }
    if (!achados.count(L"vs") || !achados.count(L"fs") || !achados.count(L"pl"))
    {
        if (outro)
            for (const Card& c : gCards)
                if (Tid(c.jogo) == outro) return fim(std::wstring(T(L"Esse cache é do ", L"That cache is for ")) + c.nome + T(L": importe na linha dele.", L": import it on its line."));
        return fim(T(L"Esse zip não tem um cache de shaders do Alola PC.", L"That zip has no Alola PC shader cache."));
    }
    if (Ocupado(w)) { std::error_code e2; fs::remove_all(tmp, e2); return; }   // (24/12: opened while the file was being chosen)
    if (!Guarda(j, gCards[i].nome)) return fim(T(L"Não consegui guardar uma cópia do cache atual: nada foi trocado.", L"Could not keep a copy of the current cache: nothing was replaced."));
    SHCreateDirectoryExW(nullptr, (Pasta() + L"transferable").c_str(), nullptr);
    for (const wchar_t* k : { L"vs", L"fs", L"gs", L"pl" })
    {
        const std::wstring dst = Arq(j, k);
        if (!achados.count(k)) { DeleteFileW(dst.c_str()); continue; }
        if (!CopyFileW(achados[k].c_str(), dst.c_str(), FALSE)) return fim(T(L"Não consegui copiar os arquivos (use o backup em shaders\\backup).", L"Could not copy the files (use the backup in shaders\\backup)."));
    }
    std::error_code e2;
    fs::remove_all(tmp, e2);
    Carrega();
    gUltimo[i] = std::wstring(T(L"Importado: ", L"Imported: ")) + Milhar(gInfo[i].pipelines) + T(L" shaders.", L" shaders.");
    Status(w, std::wstring(gCards[i].nome) + L": " + gUltimo[i]);
    if (!JogoDe(gCards[i]).empty() &&
        Mensagem(w, std::wstring(gUltimo[i]) + T(L"\n\nPré-compilar agora? Assim o jogo já abre com tudo pronto para esta placa de vídeo.",
                                                L"\n\nPrecompile now? Then the game opens with everything ready for this graphics card."),
                 T(L"Importar shaders", L"Import shaders"), MB_YESNO | MB_ICONQUESTION) == IDYES)
        Precompilar(w, i);
}

// --------------------------------------------------------------------------------------------------------------- page
inline void Pagina(float px, float pw, float y, float H)
{
    using namespace Fluent;
    const bool mudou = DriverMudou();
    std::wstring placa = gGpuPronto ? (gGpu.ok ? gGpu.nome + T(L" · driver ", L" · driver ") + gGpu.versao : std::wstring(T(L"não consegui consultar o Vulkan", L"could not ask Vulkan")))
                                    : std::wstring(T(L"consultando…", L"asking…"));
    if (mudou)
    {
        BarraAviso(px, y, pw, 52, 1, T(L"Driver de vídeo novo", L"New video driver"),
                   T(L"Pré-compile para o começo do jogo não engasgar.", L"Precompile so the start of the game does not stutter."), 230);
        Botao(px + pw - 222, y + 10, 206, 32, T(L"Pré-compilar todos", L"Precompile all"), true, 541, 0, !Rodando());
    }
    else
    {
        BarraAviso(px, y, pw, 52, 0, T(L"Placa de vídeo", L"Graphics card"), placa, 230);
        Botao(px + pw - 222, y + 10, 206, 32, T(L"Pré-compilar todos", L"Precompile all"), false, 541, 0, !Rodando());
    }
    y += 64;
    const std::wstring expl = T(L"O jogo guarda cada shader que já usou e o monta de novo ao abrir. Depois de atualizar o driver de vídeo, essa montagem recomeça do zero: "
                                L"pré-compilar faz isso agora, antes de jogar. Um efeito que você nunca viu ainda engasga uma vez; importar o cache de um amigo que já jogou resolve.",
                                L"The game keeps every shader it has used and builds them again when it opens. After a video driver update that work starts over: "
                                L"precompiling does it now, before you play. An effect you have never seen still stutters once; importing the cache of a friend who played further fixes that.");
    const float eh = Altura(expl, pw, 13);
    Txt(expl, px, y, pw, eh, 13, NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
    y += eh + 16;
    for (int i = 0; i < 4; i++)
    {
        const Card& c = gCards[i];
        const Info& in = gInfo[i];
        const bool abre = !JogoDe(c).empty();
        const float rh = 76;
        Ret(px, y, pw, rh, 4, Cartao(), Borda());
        Ret(px + 18, y + 22, 32, 32, 6, CRef(c.cor, (in.tem || abre) ? 0.95f : 0.35f));
        Icone(0xEC4A, px + 18, y + 22, 14, C(0xFFFFFF, 0.95f), 32);
        Txt(c.nome, px + 66, y + 14, pw - 66 - 316, 22, 14, NORMAL, (in.tem || abre) ? TxPri() : TxTer());
        std::wstring sub;
        Cor sc = TxSec();
        if (gRodando == i)
        {
            sub = gFase == 0 ? std::wstring(T(L"Abrindo o jogo escondido…", L"Opening the game hidden…"))
                : gFase == 1 && gTotal > 0 ? std::wstring(T(L"Preparando ", L"Preparing ")) + Milhar(gTotal - gRest) + T(L" de ", L" of ") + Milhar(gTotal)
                : std::wstring(T(L"Fechando e gravando…", L"Closing and saving…"));
            if (gParando) sub = T(L"Parando…", L"Stopping…");
        }
        else if (!gUltimo[i].empty()) { sub = gUltimo[i]; sc = TxPri(); }
        else if (!in.tem) sub = abre ? T(L"Ainda sem shaders guardados: eles aparecem conforme você joga.", L"No saved shaders yet: they show up as you play.")
                                     : T(L"Não instalado", L"Not installed");
        else
        {
            sub = Milhar(in.pipelines) + T(L" shaders · ", L" shaders · ") + Mb(in.bytes) + T(L" · atualizado em ", L" · updated ") + Data(in.quando);
            if (in.driver == 1) sub += T(L" · pronto para esta placa", L" · ready for this card");
            else if (in.driver == 2) { sub += T(L" · precisa pré-compilar", L" · needs a precompile"); sc = AvisoIc(); }
        }
        Txt(sub, px + 66, y + 38, pw - 66 - 316, 22, 12, NORMAL, sc);
        // the right side: progress + Parar while it runs, else Pré-compilar and the three icons
        const float bx = px + pw - 16;
        if (gRodando == i)
        {
            const float bw = 220, by = y + 34;
            Ret(bx - 112 - bw, by, bw, 6, 3, Sutil());
            const float f = gFase >= 1 && gTotal > 0 ? std::clamp((gTotal - gRest) / (float)gTotal, 0.f, 1.f) : 0.03f;
            Ret(bx - 112 - bw, by, std::max(6.f, bw * f), 6, 3, gAcc);
            Botao(bx - 100, y + 22, 100, 32, T(L"Parar", L"Stop"), false, 542, 0xE71A, !gParando);
        }
        else
        {
            const bool pode = in.tem && abre && !Rodando();
            Botao(bx - 40, y + 22, 40, 32, L"", false, 530 + i, 0xE74D, in.tem && !Rodando());
            if (gHover == 530 + i) gDicaIcone = T(L"Limpar o cache deste jogo (fica uma cópia)", L"Clear this game's cache (a copy is kept)");
            Botao(bx - 88, y + 22, 40, 32, L"", false, 520 + i, 0xE896, !Rodando());
            if (gHover == 520 + i) gDicaIcone = T(L"Importar um zip de shaders", L"Import a shader zip");
            Botao(bx - 136, y + 22, 40, 32, L"", false, 510 + i, 0xE898, in.tem && !Rodando());
            if (gHover == 510 + i) gDicaIcone = T(L"Exportar os shaders deste jogo (zip para você ou um amigo)", L"Export this game's shaders (a zip for you or a friend)");
            Botao(bx - 290, y + 22, 146, 32, T(L"Pré-compilar", L"Precompile"), in.driver == 2, 500 + i, 0xE768, pode);
        }
        y += rh + 4;
    }
    y += 10;
    Botao(px, y, 230, 34, T(L"Abrir a pasta dos shaders", L"Open the shaders folder"), false, 540, 0xE838);
    Txt(T(L"O zip exportado tem dados do jogo: passe só para quem também tem o jogo e nunca publique (nem em issues do GitHub).",
          L"An exported zip holds game data: only give it to someone who also owns the game and never publish it (not in GitHub issues either)."),
        px + 246, y - 2, pw - 246, 38, 12, NORMAL, TxTer(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
    (void)H;
}

}   // namespace Shaders
