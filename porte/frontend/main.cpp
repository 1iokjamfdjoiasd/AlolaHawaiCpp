// Pokémon X PC (teste de porte) - a small frontend around the Azahar core (GPLv2+).
// One SDL window with both 3DS screens, the player's own decrypted ROM, keyboard,
// game controller and mouse touch, and an in-game menu (F1 / Esc) with the
// Azahar graphics settings, screen layout, sound, speed, controls, save states,
// the game's own progress (Saves tab), themes and Portuguese / English.

#include <typeinfo>
#include <exception>
#include <algorithm>
#include <unordered_map>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <deque>
#include <condition_variable>
#include <functional>
#include <map>
#include <bitset>
#include <array>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <mutex>
#include <thread>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwmapi.h>   // (12/12) DWM_TIMING_INFO, para a grade da interpolação presa ao monitor (PorteVblank)
#include <timeapi.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <SDL.h>
#include <SDL_syswm.h>

#include "audio_core/sink_details.h"
#include "audio_core/sink.h"
#include "audio_core/input_details.h"
namespace AudioCore { extern std::atomic<int> g_porte_audio_falhas; }   // (16/12, cubeb_sink.cpp: the output failed after opening)
#include "audio_core/dsp_interface.h"
#include "common/file_util.h"
#include "common/logging/backend.h"
#include "common/logging/log.h"
#include "common/settings.h"
#include "core/core.h"
#include "video_core/custom_textures/custom_tex_manager.h"
#include "core/frontend/applets/default_applets.h"
#include "core/frontend/emu_window.h"
#include "core/frontend/image_interface.h"
#include "core/hle/service/service.h"
#include "core/hle/service/cfg/cfg.h"   // (20/12, issue #34: the system language for tests)
#include "core/loader/loader.h"
#include "core/savestate.h"
#include "core/core_timing.h"
#include "core/hle/service/apt/apt.h"
#include "core/hle/service/apt/applet_manager.h"
#include "core/hle/service/hid/hid.h"
#include "audio_core/dsp_interface.h"
#include "input_common/keyboard.h"
#include "input_common/main.h"
#include "video_core/gpu.h"
#include "video_core/renderer_base.h"
#include "core/perf_stats.h"
#include "core/memory.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/process.h"
// (0.5) the menu fonts come from the exe resource 2 (InitUi); font_atlas.h (DejaVu) is no longer used
#include "geocap.h"
#include "interp_rec.h"
#include "porte_log.h"
#include "placas_video.h"   // (21/12) the graphics cards: log, choice, low video memory notices
#include "core/hle/service/am/am.h"   // (v0.7) PORTE_INSTALAR_CIA: the 1.2 update into the game's data folder (installer)
#include "discord_rpc.h"   // (22/11) Sistema > Discord   // (22/11) Sistema > Log avançado
#include "common/porte_counters.h"
namespace Common { extern std::atomic<unsigned long long> g_porte_efeitos_recusados; extern char g_porte_efeito_erro[160]; }   // (30/12, issue #57) vk_graphics_pipeline.cpp
#include "porte_bridge.h"

// The same program builds Pokémon X and Pokémon Y (target PokemonYVulkan defines PORTE_GAME_Y):
// only the name, the data folder, the menu's default colours and the expected ROM change.
#if defined(PORTE_GAME_UM)
// Ultra Moon: the basic menu is on (everything the code already had); the geometric frame generator
// of X / Y stays off -- the in-game interpolation (interp_rec.cpp, Gráficos > Fluidez) replaces it
#define PORTE_SEM_GERADOR 1
// Pokémon Ultra Moon (7th generation). With PORTE_RECOMP_ON (target PokemonUltraMoonRecomp, in
// PORTE OFICIAL DO SUN & MOON) the game's code translated to C (momiji_nativo.dll) also runs
// natively inside the core; the normal target is the same as X / Y
#define PORTE_GAME_LETTER "Ultra Moon"
#define PORTE_GAME_WLETTER L"Ultra Moon"
static const unsigned kGameTitleLow = 0x001B5100;   // Pokémon Ultra Moon
static const int kDefaultTheme = 6;                  // the "Ultra Moon" theme
#ifdef PORTE_RECOMP_ON
#include "recomp_host.h"
#endif
#include "jogos.h"   // the four Alola games in one exe (Ultra Moon, Ultra Sun, Sun, Moon)
#include "versao.h"     // (03/12) the port's version (shared with the launcher)
#include "common/quaternion.h"
#include "core/frontend/input.h"
#include "tela_unica.h"   // (v0.8) Tela única: what the game's UI waits for
#include "atualiza.h"   // (03/12) a newer release on GitHub?
#include "novidades_jogo.h"   // (21/12, 0.9) the posts of GitHub Discussions > Announcements in the menu
#include <winhttp.h>
#elif defined(PORTE_GAME_Y)
#define PORTE_GAME_LETTER "Y"
#define PORTE_GAME_WLETTER L"Y"
static const unsigned kGameTitleLow = 0x00055E00;   // Pokémon Y
static const int kDefaultTheme = 1;                 // the red "Y" theme
#else
#define PORTE_GAME_LETTER "X"
#define PORTE_GAME_WLETTER L"X"
static const unsigned kGameTitleLow = 0x00055D00;   // Pokémon X
static const int kDefaultTheme = 0;                 // the blue "X" theme
#endif
#include "../idiomas/idiomas.h"   // (after PORTE_GAME_LETTER: one of the texts has the name of the game)
static const char* kGameName = "Pokémon " PORTE_GAME_LETTER;
#if defined(PORTE_RECOMP_ON)
static const char* kVersion = "Pokémon Alola PC " PORTE_VERSAO " (recompiled code)";   // (04/12, v0.3) versao.h
#elif defined(PORTE_GAME_UM)
static const char* kVersion = "Pokémon Alola PC " PORTE_VERSAO " Vulkan (JIT)";
#else
static const char* kVersion = "Pokémon " PORTE_GAME_LETTER " PC 0.3 Vulkan (teste)";
#endif

// ---------------------------------------------------------------------------
// small helpers
// ---------------------------------------------------------------------------
static std::string Narrow(const std::wstring& w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
static std::wstring Widen(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

// file streams need a path object for non-ASCII names on Windows
static std::filesystem::path P(const std::string& s) { return std::filesystem::path(Widen(s)); }

// ends with a backslash. (23/12, found by Astra) never destroyed: a crash while the program closes still needs it for the report
static std::string& gDataDir = *new std::string;
// (23/12, testing aid) PORTE_TESTE_QUEDA_FIM: a crash at the very end, after the program's own variables are gone (made first = undone last)
struct QuedaNoFim
{
    ~QuedaNoFim()
    {
        if (!getenv("PORTE_TESTE_QUEDA_FIM")) return;
        for (int i = 0; i < 400000; i++) { const size_t n = 32 + i % 60 * 16; if (void* m = malloc(n)) memset(m, 'Z', n); }   // (the memory given back is used by others)
        *(volatile int*)8 = 1;
    }
};
static QuedaNoFim gQuedaNoFim __attribute__((init_priority(101)));
static std::string DataDir()
{
    // testing aid, and (0.9) the launcher's precompile: read as UTF-16 (a "C:\Users\João" stays right)
    if (const wchar_t* over = _wgetenv(L"PORTE_DATA"); over && *over) return Narrow(over) + "\\";
    // (09/12) RecompLauncher: everything the game writes (config, saves, states, logs) goes in the data folder it gives
    // (it moves, backs up and uninstalls the game as one folder)
    if (const wchar_t* rl = _wgetenv(L"RECOMPLAUNCHER_DATA"); rl && *rl)
    {
        std::wstring d = rl;
        if (d.back() != L'\\' && d.back() != L'/') d += L'\\';
        CreateDirectoryW(d.c_str(), nullptr);
        return Narrow(d);
    }
    PWSTR roaming = nullptr;
    std::wstring base = L".";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) base = roaming;
    CoTaskMemFree(roaming);
    std::wstring full = base + L"\\Pokemon " PORTE_GAME_WLETTER L"\\";
    CreateDirectoryW(full.c_str(), nullptr);
    return Narrow(full);
}

static void OpenPath(const std::string& p)
{
    if (getenv("PORTE_HIDDEN")) { fprintf(stderr, "teste: abriria %s\n", p.c_str()); return; }   // (background tests never open windows)
    ShellExecuteW(nullptr, L"open", Widen(p).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ---------------------------------------------------------------------------
// settings of this frontend (config.ini, key=value) + the Azahar ones we expose
// ---------------------------------------------------------------------------
enum Btn { B_A, B_B, B_X, B_Y, B_Up, B_Down, B_Left, B_Right, B_L, B_R, B_ZL, B_ZR, B_Start, B_Select, B_Home,
           B_CUp, B_CDown, B_CLeft, B_CRight, B_CSlow, B_Count };
// configurable shortcuts (Controles > Atalhos); Esc and F1 always open the menu
// (22/11) the rewind stays in the code but OFF; 1 = back in the menu / shortcuts / config
#ifndef PORTE_REWIND_HABILITADO
#define PORTE_REWIND_HABILITADO 0
#endif
enum Hot { H_Save, H_Load, H_Layout, H_Swap, H_Fps, H_Full, H_Shot, H_Turbo, H_Photo, H_Rewind, H_Espiar, H_Count };
static const int kDefaultHot[H_Count] = { SDL_SCANCODE_F5, SDL_SCANCODE_F8, SDL_SCANCODE_F6, SDL_SCANCODE_F7,
                                          SDL_SCANCODE_F10, SDL_SCANCODE_F11, SDL_SCANCODE_F12, SDL_SCANCODE_TAB, SDL_SCANCODE_F9,
                                          SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_E };
// (20/12, issue #34) the keys of the screen editor and of the photo mode: every one can be changed in Controles (only Esc
// is fixed: it always cancels / leaves). By the key's place (scancode); left and right Shift / Ctrl / Alt count as one.
// The defaults are keys every keyboard has (the opacity was [ ], which is another key outside the US layout)
enum Tecla { TE_Cima, TE_Baixo, TE_Esq, TE_Dir, TE_Rapido, TE_Tela, TE_CentroH, TE_CentroV, TE_OpacMenos, TE_OpacMais,
             TE_Encher, TE_Camada, TE_Ocultar, TE_Recorte, TE_SemRecorte, TE_Ajuda, TE_Salvar,
             TF_Frente, TF_Tras, TF_Esq, TF_Dir, TF_Subir, TF_Descer, TF_Rapido, TF_GiraEsq, TF_GiraDir, TF_GiraCima, TF_GiraBaixo,
             TF_Interface, TF_Camera, T_Count };
static const int kDefaultTecla[T_Count] = {
    SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_TAB,
    SDL_SCANCODE_H, SDL_SCANCODE_V, SDL_SCANCODE_PAGEDOWN, SDL_SCANCODE_PAGEUP, SDL_SCANCODE_F, SDL_SCANCODE_C, SDL_SCANCODE_O,
    SDL_SCANCODE_R, SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_F1, SDL_SCANCODE_RETURN,
    SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_A, SDL_SCANCODE_D, SDL_SCANCODE_SPACE, SDL_SCANCODE_LCTRL, SDL_SCANCODE_LSHIFT,
    SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_H, SDL_SCANCODE_BACKSPACE };
static const char* const kTeclaId[T_Count] = {
    "editor_cima", "editor_baixo", "editor_esquerda", "editor_direita", "editor_rapido", "editor_qual_tela", "editor_centro_h",
    "editor_centro_v", "editor_opacidade_menos", "editor_opacidade_mais", "editor_janela_inteira", "editor_camada", "editor_esconder",
    "editor_recorte", "editor_sem_recorte", "editor_ajuda", "editor_salvar",
    "foto_frente", "foto_tras", "foto_esquerda", "foto_direita", "foto_subir", "foto_descer", "foto_rapido", "foto_gira_esquerda",
    "foto_gira_direita", "foto_gira_cima", "foto_gira_baixo", "foto_interface", "foto_camera_do_jogo" };
static const char* const kTeclaPt[T_Count] = {
    "Mover para cima", "Mover para baixo", "Mover para a esquerda", "Mover para a direita", "Passo maior (segurar)",
    "Qual tela as setas movem", "Centralizar na horizontal", "Centralizar na vertical", "Tela de baixo mais transparente",
    "Tela de baixo mais opaca", "Tela sob o mouse na janela inteira", "Qual tela fica por cima", "Esconder uma das telas",
    "Recorte (segurar e arrastar)", "Tirar o recorte", "Lista de controles", "Salvar",
    "Andar para a frente", "Andar para trás", "Andar para a esquerda", "Andar para a direita", "Subir", "Descer",
    "Mais rápido (segurar)", "Girar para a esquerda", "Girar para a direita", "Girar para cima", "Girar para baixo",
    "Mostrar / esconder a interface", "Voltar à câmera do jogo" };
static const char* const kTeclaEn[T_Count] = {
    "Move up", "Move down", "Move left", "Move right", "Bigger step (hold)", "Which screen the arrows move", "Centre across",
    "Centre up and down", "Bottom screen more transparent", "Bottom screen more opaque", "Screen under the mouse fills the window",
    "Which screen is on top", "Hide one of the screens", "Crop (hold and drag)", "Remove the crop", "Controls list", "Save",
    "Move forward", "Move back", "Move left", "Move right", "Up", "Down", "Faster (hold)", "Turn left", "Turn right", "Turn up",
    "Turn down", "Show / hide the interface", "Back to the game's camera" };
static const char* kBtnName[B_Count] = { "A", "B", "X", "Y", "↑", "↓", "←", "→", "L", "R", "ZL", "ZR", "Start", "Select", "Home",
                                         "Circle Pad ↑", "Circle Pad ↓", "Circle Pad ←", "Circle Pad →", "Circle Pad devagar" };
static const int kDefaultKeys[B_Count] = {
    SDL_SCANCODE_X, SDL_SCANCODE_Z, SDL_SCANCODE_S, SDL_SCANCODE_A, SDL_SCANCODE_UP, SDL_SCANCODE_DOWN,
    SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_1, SDL_SCANCODE_2,
    SDL_SCANCODE_RETURN, SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_H,
    SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L, SDL_SCANCODE_LSHIFT };
// game controller: which SDL controller button each 3DS button (A .. Home) is on.
// kPadLT / kPadRT = the triggers, -1 = none. SDL names buttons by position (A = bottom).
constexpr int kPadLT = 0x40, kPadRT = 0x41, kPadBtns = B_Home + 1;
static const int kDefaultPad[kPadBtns] = {
    SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_X,   // 3DS positions
    SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
    SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, kPadLT, kPadRT,
    SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_BACK, -1 };
static std::string HotNome(int h);   // the shortcut's name, in the menu's language
static u32 PadBit(int c) { return c == kPadLT ? 1u << 30 : c == kPadRT ? 1u << 31 : c >= 0 && c < 30 ? 1u << c : 0; }   // (24/12) a set of controller buttons
static bool ValidPadCode(int c) { return c == -1 || c == kPadLT || c == kPadRT || (c >= 0 && c < SDL_CONTROLLER_BUTTON_MAX); }

struct Config
{
    int lang = -1;           // 0 = Português, 1 = English, -1 = follow Windows
    int theme = kDefaultTheme;
    int glass = 2;           // how much of the game shows behind the menu: 0..3
    bool showFps = false;
    bool turboToggle = false;
    bool frameGen = false;   // in-between frames when the game draws at 30 FPS
    int fgRate = 0;          // how many frames a second the generator shows (0 = the monitor's rate)
    bool widescreen = false; // real 16:9: more of the scene on the sides (the game draws a wider view)
    int interpFps = 200;     // Ultra Moon: interpolation inside the game -- 0 = off (original 30), 60..240, -1 = the monitor's rate
    bool vsync = true;       // wait for the monitor when showing a frame (no tearing line)
    bool pauseInMenu = false; // the game keeps running behind the menu unless this is on
    int achAviso = 0;          // (0.9) achievement notices: 0 = full (card + sound), 1 = quiet (no sound), 2 = off
    bool pauseUnfocused = false; // pause the game while another program has the focus
    bool muteUnfocused = false;  // no sound while another program has the focus
    bool muteTurbo = false;      // no sound while fast-forwarding
    int fsMode = 0;              // full screen: 0 = borderless (desktop), 1 = exclusive
    int deadzone = 45;           // controller stick: % of the way before the Circle Pad moves
    int priority = 0;            // process priority: 0 normal, 1 above normal, 2 high
    int brightness = 100;        // picture brightness, % (50..150)
    int gamma = 100;             // picture gamma x100 (50..250; 100 = unchanged)
    int saturation = 100;        // picture saturation, % (0..200)
    int sharpness = 0;           // picture sharpening, % (0..100)
    bool fxaa = false;           // FXAA on the game picture
    bool semBorrao = true;       // (04/12) Gráficos > Remover borrão (Ultra Sun / Ultra Moon)
    bool viuControles = false;   // (23/12) the page with the controls, before the first game, was seen (aviso_controles.h)
    bool semContorno = false;    // (22/12) Gráficos > Remover contornos
    bool textosNitidos = true;   // (21/12, 0.9) Gráficos > Texturas > Textos nítidos: the filters skip the font sheet
    bool autoBudget = true;      // interpolation: lower the extra pictures when the game falls behind
    bool maximizada = false;    // (22/12) the main window was maximized
    bool autoSaveExit = false;   // save state "automático" (slot 11) when the game is closed
    bool autoLoadStart = false;  // ... and load it when the game opens
    bool saveBackup = true;      // copy the game's save to backups\<game> when the game opens
    int uiScale = 100;           // menu size, %
    int accent = 0;              // menu accent colour (0 = the theme's)
    int temaMenu = 0;            // (0.5) menu theme: 0 light (sun), 1 dark (moon)
    int destaque = 0;            // (0.5) menu accent colour (kDestaques)
    bool menuAnim = true;        // menu animations
    bool shotHiRes = false;      // screenshots: the top screen at the internal resolution
    bool padTouch = true;        // the PS4 / PS5 controller's touchpad touches the bottom screen
    int gyro = 0;                // (03/12) Controles > Giroscópio: 0 sensor of the controller (when it has one), 1 right stick, 2 off
    bool telaUnica = false;
    bool rotomMinimapa = true;   // (v0.8) with Tela única: walking shows the Rotom map as a minimap in a corner      // (v0.8) Tela única: the layout follows what the game waits for (tela_unica.h)
    bool discord = true;         // Sistema > Discord: shows the game / scene on the Discord profile
    std::string discordId;       // config.ini "discord_id" (Application ID of the Discord developer portal)
    // (21/12) Gráficos > Placa de vídeo: the card chosen (its Vulkan UUID; the name when the UUID changes, e.g. a new
    // driver); empty = automatic (the dedicated one). Read when the game opens (the launcher asks it on PCs with 2+ cards)
    std::string placaUuid, placaNome;
    std::string placaAvisada;    // the card whose "low video memory" notice was already shown (once per card)
    bool placaPerguntada = false; // the launcher asked (or the player chose here): the launcher does not ask again
    bool logAdv = true;          // Sistema > Log avançado (vale ao reiniciar). (12/12) LIGADO por padrão: os relatórios do
                                 // RecompLauncher (pasta log) chegavam só com o log do Azahar, sem FPS/engasgos/configuração
    bool rewindOn = false;       // rewind: states kept in memory every rewindEvery seconds (off by default: each point stops the game ~0.2 s)
    int rewindEvery = 5;         // seconds between rewind points (2 / 5 / 10)
    int rewindKeep = 60;         // seconds kept (30 / 60 / 120)
    bool turboBattle = false;    // battles fast-forwarded by themselves
    bool turboOnlyBattle = false;// Tab (fast-forward) only works in battles
    int hot[H_Count];            // shortcuts
    u32 hotPad[H_Count] = {};    // (24/12) the same shortcuts on the controller: the buttons pressed together (PadBit), 0 = none
    int turboRes = 2;        // internal resolution while fast-forwarding (0 = unchanged): high resolutions cap the speed
    int stateSlot = 1;
    int winW = 800, winH = 960;
    bool fullscreen = false;
    int bgColor = 0;
    // two monitors: the other 3DS screen in a second window (shown at 60 FPS, real frames)
    bool dualWindow = false;
    int layoutBeforeDual = 0;                                // the layout to go back to
    int win2x = -100000, win2y = 0, win2w = 0, win2h = 0;    // where the second window was
    int keys[B_Count];
    int pad[kPadBtns];
    int padNames = 0;        // how controller buttons are shown: 0 = like the connected one, 1 Xbox, 2 PlayStation, 3 Nintendo
    Config()
    {
        std::copy(std::begin(kDefaultKeys), std::end(kDefaultKeys), keys);
        std::copy(std::begin(kDefaultPad), std::end(kDefaultPad), pad);
        std::copy(std::begin(kDefaultHot), std::end(kDefaultHot), hot);
        std::copy(std::begin(kDefaultTecla), std::end(kDefaultTecla), tecla);
    }
    int tecla[T_Count];      // (20/12) the editor's and the photo mode's keys
};
static Config gCfg;
// (20/12) is this key the one set for <t>? (left / right Shift, Ctrl, Alt and the two Enters as one)
static int TeclaPar(int sc)
{
    switch (sc)
    {
    case SDL_SCANCODE_LSHIFT: return SDL_SCANCODE_RSHIFT;
    case SDL_SCANCODE_RSHIFT: return SDL_SCANCODE_LSHIFT;
    case SDL_SCANCODE_LCTRL: return SDL_SCANCODE_RCTRL;
    case SDL_SCANCODE_RCTRL: return SDL_SCANCODE_LCTRL;
    case SDL_SCANCODE_LALT: return SDL_SCANCODE_RALT;
    case SDL_SCANCODE_RALT: return SDL_SCANCODE_LALT;
    case SDL_SCANCODE_RETURN: return SDL_SCANCODE_KP_ENTER;
    case SDL_SCANCODE_KP_ENTER: return SDL_SCANCODE_RETURN;
    default: return -1;
    }
}
static bool EhTecla(int t, int sc) { const int k = gCfg.tecla[t]; return sc == k || sc == TeclaPar(k); }
static bool TeclaSegura(int t)
{
    const Uint8* ks = SDL_GetKeyboardState(nullptr);
    const int k = gCfg.tecla[t], p = TeclaPar(k);
    return (k > 0 && k < SDL_NUM_SCANCODES && ks[k]) || (p > 0 && ks[p]);
}
static std::string T(const char* pt, const char* en);
// (27/12) the name of a key in any language: SDL's own are in English ("Left", "Return", "Left Shift", "Keypad 5")
static std::string NomeTecla(int sc)
{
    switch (sc)
    {
    case SDL_SCANCODE_UP: return "↑";
    case SDL_SCANCODE_DOWN: return "↓";
    case SDL_SCANCODE_LEFT: return "←";
    case SDL_SCANCODE_RIGHT: return "→";
    case SDL_SCANCODE_RETURN: return "Enter";
    case SDL_SCANCODE_ESCAPE: return "Esc";
    case SDL_SCANCODE_SPACE: return T("Espaço", "Space");
    case SDL_SCANCODE_LSHIFT: return "Shift ←";
    case SDL_SCANCODE_RSHIFT: return "Shift →";
    case SDL_SCANCODE_LCTRL: return "Ctrl ←";
    case SDL_SCANCODE_RCTRL: return "Ctrl →";
    case SDL_SCANCODE_LALT: return "Alt";
    case SDL_SCANCODE_RALT: return "Alt Gr";
    case SDL_SCANCODE_LGUI: return "Win ←";
    case SDL_SCANCODE_RGUI: return "Win →";
    case SDL_SCANCODE_PAGEUP: return "Page Up";
    case SDL_SCANCODE_PAGEDOWN: return "Page Down";
    default: break;
    }
    const char* n = SDL_GetScancodeName((SDL_Scancode)sc);
    if (!n) return "";
    return strncmp(n, "Keypad ", 7) == 0 ? std::string("Num ") + (n + 7) : n;
}
static std::string TeclaNome(int t)   // (friendly names: arrows, Enter, Shift, Espaço, Page Up)
{
    switch (gCfg.tecla[t])
    {
    case SDL_SCANCODE_UP: return "↑";
    case SDL_SCANCODE_DOWN: return "↓";
    case SDL_SCANCODE_LEFT: return "←";
    case SDL_SCANCODE_RIGHT: return "→";
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return "Enter";
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return "Shift";
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return "Ctrl";
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return "Alt";
    case SDL_SCANCODE_SPACE: return T("Espaço", "Space");
    case SDL_SCANCODE_PAGEUP: return "Page Up";
    case SDL_SCANCODE_PAGEDOWN: return "Page Down";
    default: break;
    }
    const std::string n = NomeTecla(gCfg.tecla[t]);
    return n.empty() ? "?" : n;
}

// (21/12) English, or one of the languages looked up from the English text (idiomas/idiomas.h)
static bool EN() { return gCfg.lang != Idiomas::PT; }
static std::string Tr(const char* t)   // (a text already chosen by EN() ? english : portuguese)
{
    if (const std::string_view* x = Idiomas::Acha(t, gCfg.lang)) return std::string(*x);
    return t;
}
static std::string BtnName(int b) { return b == B_Count - 1 && EN() ? Tr("Circle Pad slow") : std::string(kBtnName[b]); }
static std::string HotNome(int h)
{
    static const char* hp[H_Count] = { "Salvar estado", "Carregar estado", "Disposição das telas", "Inverter telas", "Mostrar FPS", "Tela cheia", "Captura de tela", "Acelerar", "Modo foto", "Voltar no tempo (rewind)", "Espiar a tela de baixo (segurar)" };
    static const char* he[H_Count] = { "Save state", "Load state", "Screen layout", "Swap screens", "Show FPS", "Fullscreen", "Screenshot", "Fast-forward", "Photo mode", "Rewind", "Peek at the bottom screen (hold)" };
    return Tr(EN() ? he[h] : hp[h]);
}
// (22/12, Astra F05) a 3DS button and a shortcut on the same key: the shortcut takes it and the button never gets there.
// -1 = none
static int HotNaTecla(int sc)
{
    for (int h = 0; h < H_Count; h++) if ((h != H_Rewind || PORTE_REWIND_HABILITADO) && gCfg.hot[h] == sc) return h;
    return -1;
}
static int BotaoNaTecla(int sc)
{
    for (int b = 0; b < B_Count; b++) if (gCfg.keys[b] == sc) return b;
    return -1;
}
static float gMuteSaved = -1;      // the player's volume while a "mute" option silences the game (-1 = not muted)
static int gResBeforeTurbo = -1;
// (v0.8) Tela única active: the player's own layout is kept in gTelaAntes (config.ini saves THAT one, never the
// Tela única's rectangles, and "Inverter telas" changes that one)
static bool gTelaUnicaAtiva = false;
static struct { int layout; bool swap; u16 c[8]; u16 opac; } gTelaAntes {};
// (22/12, Astra F06) the screen editor's preview: config.ini keeps what was there before it until the player saves
// (closing the game in the middle of the edit used to keep the preview)
static struct { bool on; int layout; u16 c[8]; u16 opac; } gPrevia {};
static int gLayoutKeep = -1;       // the player's layout while a temporary one is shown (modo foto)   // the player's resolution while fast-forward lowers it (-1 = not lowered)
static std::string T(const char* pt, const char* en) { return EN() ? Tr(en) : pt; }
static std::string TF(const char* pt, const char* en, std::initializer_list<std::string> v)   // texts with names in them: {1}, {2}
{
    std::string s = T(pt, en);
    int n = 0;
    for (const std::string& x : v)
    {
        const std::string marca = "{" + std::to_string(++n) + "}";
        if (const size_t p = s.find(marca); p != std::string::npos) s.replace(p, marca.size(), x);
    }
    return s;
}

// Azahar settings stored as numbers: name, read, write
struct NumSetting { const char* key; std::function<int()> get; std::function<void(int)> set; };
static std::vector<NumSetting> AzaharSettings()
{
    using namespace Settings;
    auto& v = values;
    return {
        { "resolucao", [&] { return gResBeforeTurbo >= 0 ? gResBeforeTurbo : (int)v.resolution_factor.GetValue(); }, [&](int x) { v.resolution_factor.SetValue(std::clamp(x, 0, 10)); } },
        { "filtro_texturas", [&] { return (int)v.texture_filter.GetValue(); }, [&](int x) { v.texture_filter.SetValue((TextureFilter)std::clamp(x, 0, 5)); } },
        { "amostragem", [&] { return (int)v.texture_sampling.GetValue(); }, [&](int x) { v.texture_sampling.SetValue((TextureSampling)std::clamp(x, 0, 2)); } },
        { "filtro_linear", [&] { return (int)v.filter_mode.GetValue(); }, [&](int x) { v.filter_mode.SetValue(x != 0); } },
        { "mult_precisa", [&] { return (int)v.shaders_accurate_mul.GetValue(); }, [&](int x) { v.shaders_accurate_mul.SetValue(x != 0); } },
        { "cache_shaders", [&] { return (int)v.use_disk_shader_cache.GetValue(); }, [&](int x) { v.use_disk_shader_cache.SetValue(x != 0); } },
        { "shaders_async", [&] { return (int)v.async_shader_compilation.GetValue(); }, [&](int x) { v.async_shader_compilation.SetValue(x != 0); } },
        { "pular_repetidos", [&] { return (int)v.use_skip_duplicate_frames.GetValue(); }, [&](int x) { v.use_skip_duplicate_frames.SetValue(x != 0); } },
        { "escala_inteira", [&] { return (int)v.use_integer_scaling.GetValue(); }, [&](int x) { v.use_integer_scaling.SetValue(x != 0); } },
        { "modo_3d", [&] { return (int)v.render_3d.GetValue(); }, [&](int x) { v.render_3d.SetValue((StereoRenderOption)std::clamp(x, 0, 5)); } },
        { "intensidade_3d", [&] { return (int)v.factor_3d.GetValue(); }, [&](int x) { v.factor_3d.SetValue((u32)std::clamp(x, 0, 100)); } },
        { "texturas_custom", [&] { return (int)v.custom_textures.GetValue(); }, [&](int x) { v.custom_textures.SetValue(x != 0); } },
        { "precarregar_texturas", [&] { return (int)v.preload_textures.GetValue(); }, [&](int x) { v.preload_textures.SetValue(x != 0); } },
        // (with two windows the file keeps the layout to go back to, never "separate windows")
        { "layout", [&] { return gCfg.dualWindow ? gCfg.layoutBeforeDual : gTelaUnicaAtiva ? gTelaAntes.layout : gPrevia.on ? gPrevia.layout : gLayoutKeep >= 0 ? gLayoutKeep : (int)v.layout_option.GetValue(); },
          [&](int x) { v.layout_option.SetValue(x == (int)LayoutOption::SeparateWindows ? LayoutOption::Default : (LayoutOption)x); } },
        { "tela_cima_x", [&] { return gTelaUnicaAtiva ? (int)gTelaAntes.c[0] : gPrevia.on ? (int)gPrevia.c[0] : (int)v.custom_top_x.GetValue(); }, [&](int x) { v.custom_top_x.SetValue((u16)std::clamp(x, 0, 16000)); } },
        { "tela_cima_y", [&] { return gTelaUnicaAtiva ? (int)gTelaAntes.c[1] : gPrevia.on ? (int)gPrevia.c[1] : (int)v.custom_top_y.GetValue(); }, [&](int x) { v.custom_top_y.SetValue((u16)std::clamp(x, 0, 16000)); } },
        { "tela_cima_largura", [&] { return gTelaUnicaAtiva ? (int)gTelaAntes.c[2] : gPrevia.on ? (int)gPrevia.c[2] : (int)v.custom_top_width.GetValue(); }, [&](int x) { v.custom_top_width.SetValue((u16)std::clamp(x, 40, 16000)); } },
        { "tela_cima_altura", [&] { return gTelaUnicaAtiva ? (int)gTelaAntes.c[3] : gPrevia.on ? (int)gPrevia.c[3] : (int)v.custom_top_height.GetValue(); }, [&](int x) { v.custom_top_height.SetValue((u16)std::clamp(x, 24, 16000)); } },
        { "tela_baixo_x", [&] { return gTelaUnicaAtiva ? (int)gTelaAntes.c[4] : gPrevia.on ? (int)gPrevia.c[4] : (int)v.custom_bottom_x.GetValue(); }, [&](int x) { v.custom_bottom_x.SetValue((u16)std::clamp(x, 0, 16000)); } },
        { "tela_baixo_y", [&] { return gTelaUnicaAtiva ? (int)gTelaAntes.c[5] : gPrevia.on ? (int)gPrevia.c[5] : (int)v.custom_bottom_y.GetValue(); }, [&](int x) { v.custom_bottom_y.SetValue((u16)std::clamp(x, 0, 16000)); } },
        { "tela_baixo_largura", [&] { return gTelaUnicaAtiva ? (int)gTelaAntes.c[6] : gPrevia.on ? (int)gPrevia.c[6] : (int)v.custom_bottom_width.GetValue(); }, [&](int x) { v.custom_bottom_width.SetValue((u16)std::clamp(x, 32, 16000)); } },
        { "tela_baixo_altura", [&] { return gTelaUnicaAtiva ? (int)gTelaAntes.c[7] : gPrevia.on ? (int)gPrevia.c[7] : (int)v.custom_bottom_height.GetValue(); }, [&](int x) { v.custom_bottom_height.SetValue((u16)std::clamp(x, 24, 16000)); } },
        { "tela_baixo_opacidade", [&] { return gTelaUnicaAtiva ? (int)gTelaAntes.opac : gPrevia.on ? (int)gPrevia.opac : (int)v.custom_second_layer_opacity.GetValue(); }, [&](int x) { v.custom_second_layer_opacity.SetValue((u16)std::clamp(x, 10, 100)); } },
        { "inverter_telas", [&] { return gTelaUnicaAtiva ? (int)gTelaAntes.swap : (int)v.swap_screen.GetValue(); }, [&](int x) { v.swap_screen.SetValue(x != 0); } },
        { "tela_em_pe", [&] { return (int)v.upright_screen.GetValue(); }, [&](int x) { v.upright_screen.SetValue(x != 0); } },
        { "proporcao", [&] { return (int)v.aspect_ratio.GetValue(); }, [&](int x) { v.aspect_ratio.SetValue((AspectRatio)std::clamp(x, 0, 5)); } },
        { "tela_grande_x10", [&] { return (int)std::lround(v.large_screen_proportion.GetValue() * 10); }, [&](int x) { v.large_screen_proportion.SetValue(std::clamp(x, 10, 160) / 10.f); } },
        { "tela_pequena", [&] { return (int)v.small_screen_position.GetValue(); }, [&](int x) { v.small_screen_position.SetValue((SmallScreenPosition)std::clamp(x, 0, 7)); } },
        { "espaco_telas", [&] { return v.screen_gap.GetValue(); }, [&](int x) { v.screen_gap.SetValue(std::clamp(x, 0, 200)); } },
        { "volume", [&] { return (int)std::lround((gMuteSaved >= 0 ? gMuteSaved : v.volume.GetValue()) * 100); }, [&](int x) { v.volume.SetValue(std::clamp(x, 0, 100) / 100.f); } },
        { "emulacao_som", [&] { return (int)v.audio_emulation.GetValue(); }, [&](int x) { v.audio_emulation.SetValue((AudioEmulation)std::clamp(x, 0, 2)); } },
        { "esticar_som", [&] { return (int)v.enable_audio_stretching.GetValue(); }, [&](int x) { v.enable_audio_stretching.SetValue(x != 0); } },
        { "som_tempo_real", [&] { return (int)v.enable_realtime_audio.GetValue(); }, [&](int x) { v.enable_realtime_audio.SetValue(x != 0); } },
        { "limite_velocidade", [&] { return (int)std::lround(v.frame_limit.GetValue()); }, [&](int x) { v.frame_limit.SetValue(std::clamp(x, 0, 1000)); } },
        { "velocidade_turbo", [&] { return (int)std::lround(v.turbo_limit.GetValue()); }, [&](int x) { v.turbo_limit.SetValue(std::clamp(x, 0, 1000)); } },
        { "clock_cpu", [&] { return v.cpu_clock_percentage.GetValue(); }, [&](int x) { v.cpu_clock_percentage.SetValue(std::clamp(x, 25, 400)); } },
        { "new_3ds", [&] { return (int)v.is_new_3ds.GetValue(); }, [&](int x) { v.is_new_3ds.SetValue(x != 0); } },
    };
}

static std::string ConfigPath() { return gDataDir + "config.ini"; }

// (22/12) a small file written whole: to a temporary, forced to the disk, and only then given its name (before, the file
// itself was cut to zero and written again: a power cut or a full disk in the middle lost the settings / achievements)
static bool GravaInteiro(const std::string& path, const std::string& dados)
{
    const std::wstring fin = Widen(path), tmp = fin + L".gravando";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { fprintf(stderr, "gravar: não consegui criar %s.gravando (erro %lu)\n", path.c_str(), GetLastError()); return false; }
    DWORD n = 0;
    bool ok = WriteFile(h, dados.data(), (DWORD)dados.size(), &n, nullptr) && n == dados.size() && FlushFileBuffers(h);
    ok = CloseHandle(h) && ok;
    for (int i = 0; ok && !MoveFileExW(tmp.c_str(), fin.c_str(), MOVEFILE_REPLACE_EXISTING); i++)
        if (i == 5) ok = false; else Sleep(4);   // (somebody reading it: the launcher, an antivirus)
    if (!ok)
    {
        fprintf(stderr, "gravar: %s NÃO foi gravado (erro %lu); o anterior continua\n", path.c_str(), GetLastError());
        DeleteFileW(tmp.c_str());
    }
    return ok;
}

static int gIdiomaDisco = -1;
// (v0.8) Tela única > Personalizar esta cena: the player's layout per scene key (top x y w h, bottom x y w h in 1/1000
// of the window, then the bottom screen's opacity in %, the layer - 1 = the top screen over the bottom one - and the
// screen hidden - 1 bottom, 2 top), then (16/12) the part of the bottom screen shown (crop: x0 y0 x1 y1 in 1/1000 of
// it; 0,0,1000,1000 = whole); config.ini "cena_<key>=..." (the first 9 numbers are enough: older lines)
static std::map<std::string, std::array<int, 15>> gCenas;
// (16/12, noite 6) the scenes that come with the game (the user's own, set up on a 1920x1080 screen): used when the
// player has not customized that scene. Same 15 numbers as cena_ in config.ini; TelaUnicaAplica fits each screen to
// its real shape, so they are not stretched on other window shapes
static const std::map<std::string, std::array<int, 15>> kCenasPadrao = {
    { "App::FieldMenu::QuickMatchDraw", { 0, 0, 999, 1000, 262, 182, 470, 627, 92, 0, 0, 0, 0, 1000, 1000 } },
    { "NetApp::BattleVideoPlayer::UppGameResultView", { 0, 0, 999, 1000, 825, 772, 169, 223, 92, 0, 0, 0, 0, 1000, 1000 } },
    { "app::config::ConfigUpperUIDraw", { 0, 0, 999, 1000, 1, 276, 396, 528, 92, 0, 0, 0, 0, 1000, 1000 } },
    { "app::photo::TrainerPhotoUppShootFrameView", { 0, 0, 999, 1000, 0, 606, 295, 394, 50, 0, 0, 0, 0, 1000, 1000 } },
    { "app::tool::InfoWindowBookType", { 0, 0, 999, 1000, 0, 298, 294, 390, 50, 0, 0, 0, 0, 1000, 1000 } },
    { "app::tool::InfoWindowSheetType", { 0, 0, 999, 1000, 807, 669, 190, 244, 92, 0, 0, 0, 0, 1000, 1000 } },
    { "app::tool::MenuWindow", { 0, 0, 999, 1000, 254, 175, 481, 630, 92, 0, 0, 0, 0, 1000, 1000 } },   // (21/12, do dono: centralizada e maior)
    { "app::tool::PaneListView", { 0, 0, 999, 1000, 634, 514, 365, 486, 92, 0, 0, 0, 0, 1000, 1000 } },
    { "app::tool::TimerIconUIView", { 0, 0, 999, 1000, 0, 350, 232, 306, 50, 0, 0, 0, 0, 1000, 1000 } },
    { "campo", { 0, 0, 999, 1000, 5, 9, 173, 160, 92, 0, 0, 0, 0, 1000, 1000 } },
    { "equipe", { 0, 0, 999, 1000, 202, 103, 595, 793, 100, 0, 0, 0, 0, 1000, 1000 } },
    { "menu X", { 0, 0, 999, 1000, 224, 125, 551, 733, 100, 0, 0, 0, 0, 1000, 1000 } },
    { "mochila", { 0, 0, 999, 1000, 0, 0, 229, 300, 100, 0, 0, 0, 0, 1000, 1000 } },
    { "pelago", { 644, 0, 357, 354, 0, 73, 644, 857, 100, 0, 0, 0, 0, 1000, 1000 } },
    { "plaza", { 0, 0, 999, 1000, 0, 0, 158, 209, 100, 0, 0, 0, 0, 1000, 1000 } },
    { "pokédex", { 0, 0, 999, 1000, 852, 630, 146, 193, 100, 0, 0, 0, 0, 1000, 1000 } },
    { "rotom falando", { 0, 0, 999, 1000, 761, 11, 230, 306, 92, 0, 0, 0, 0, 1000, 1000 } },
};
// the scene's layout: the player's own, else the one that comes with the game, else none (the automatic layout)
static const std::array<int, 15>* CenaDe(const std::string& k)
{
    if (const auto it = gCenas.find(k); it != gCenas.end()) return &it->second;
    if (const auto it = kCenasPadrao.find(k); it != kCenasPadrao.end()) return &it->second;
    return nullptr;
}
static std::string gCenaAtual;   // the scene key now (tela_unica.h: Chave)   // (v0.7, Astra L05) the language as last read from / written to config.ini
static void LoadConfig()
{
    // defaults that differ from Azahar's
    Settings::values.resolution_factor.SetValue(0);   // automatic: only what the window needs
    // (03/12) shaders compiled BEFORE drawing (Astra's choice B): the first time an effect shows up there is a short
    // stutter instead of half a second of wrong textures (the async mode skips the draws whose shader is not ready)
    Settings::values.async_shader_compilation.SetValue(true);   // (12/12: padrão ligado, ver shaders_padrao_v3)
    Settings::values.graphics_api.SetValue(Settings::GraphicsAPI::Vulkan);
    gCfg.fgRate = 200;   // the frame generator's default: 200 FPS
    gCfg.frameGen = true;

    std::ifstream f(P(ConfigPath()));
    std::map<std::string, std::string> kv;
    for (std::string line; std::getline(f, line);)
    {
        auto eq = line.find('=');
        if (eq != std::string::npos && line[0] != '#') kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    auto num = [&](const char* k, int def) { auto it = kv.find(k); return it == kv.end() ? def : atoi(it->second.c_str()); };
    gCfg.lang = num("idioma", gCfg.lang);
    gIdiomaDisco = gCfg.lang;
    gCfg.theme = num("tema", gCfg.theme);
    gCfg.temaMenu = std::clamp(num("tema_menu", gCfg.temaMenu), 0, 1);
    gCfg.destaque = std::clamp(num("destaque_menu", gCfg.destaque), 0, 6);
    gCfg.glass = std::clamp(num("transparencia_menu", gCfg.glass), 0, 3);
    gCfg.showFps = num("mostrar_fps", gCfg.showFps) != 0;
    gCfg.turboToggle = num("turbo_alterna", gCfg.turboToggle) != 0;
    gCfg.frameGen = num("gerar_quadros", gCfg.frameGen) != 0;
    gCfg.fgRate = std::clamp(num("fps_gerador", gCfg.fgRate), 0, 500);
    gCfg.interpFps = std::clamp(num("interpolacao_fps", gCfg.interpFps), -1, 400);
    gCfg.widescreen = num("tela_16_9", gCfg.widescreen) != 0;
    gCfg.vsync = num("vsync", gCfg.vsync) != 0;
    gCfg.pauseInMenu = num("pausar_no_menu", gCfg.pauseInMenu) != 0;
    gCfg.achAviso = std::clamp(num("avisos_conquista", gCfg.achAviso), 0, 2);
    gCfg.pauseUnfocused = num("pausar_sem_foco", gCfg.pauseUnfocused) != 0;
    gCfg.muteUnfocused = num("mudo_sem_foco", gCfg.muteUnfocused) != 0;
    gCfg.muteTurbo = num("mudo_ao_acelerar", gCfg.muteTurbo) != 0;
    gCfg.fsMode = std::clamp(num("modo_tela_cheia", gCfg.fsMode), 0, 1);
    gCfg.deadzone = std::clamp(num("zona_morta", gCfg.deadzone), 10, 90);
    gCfg.priority = std::clamp(num("prioridade", gCfg.priority), 0, 2);
    gCfg.brightness = std::clamp(num("brilho", gCfg.brightness), 50, 150);
    gCfg.gamma = std::clamp(num("gama", gCfg.gamma), 50, 250);
    gCfg.saturation = std::clamp(num("saturacao", gCfg.saturation), 0, 200);
    gCfg.sharpness = std::clamp(num("nitidez", gCfg.sharpness), 0, 100);
    gCfg.fxaa = num("fxaa", gCfg.fxaa) != 0;
    gCfg.semBorrao = num("remover_borrao", gCfg.semBorrao) != 0;
    gCfg.semContorno = num("remover_contornos", gCfg.semContorno) != 0;
    // (only the very first time the game is opened: a config.ini the GAME has written - turbo_alterna; the launcher and the installer only
    // put the language and the card in it - without this key = somebody who already played an older version)
    gCfg.viuControles = num("aviso_controles", kv.count("turbo_alterna") != 0) != 0;
    gCfg.textosNitidos = num("textos_nitidos", gCfg.textosNitidos) != 0;
    Common::g_porte_textos_nitidos = gCfg.textosNitidos;
    gCfg.autoBudget = num("orcamento_auto", gCfg.autoBudget) != 0;
    gCfg.autoSaveExit = num("salvar_ao_sair", gCfg.autoSaveExit) != 0;
    gCfg.autoLoadStart = num("continuar_ao_abrir", gCfg.autoLoadStart) != 0;
    gCfg.saveBackup = num("backup_save", gCfg.saveBackup) != 0;
    gCfg.uiScale = std::clamp(num("escala_menu", gCfg.uiScale), 70, 130);
    gCfg.accent = std::clamp(num("cor_destaque", gCfg.accent), 0, 7);
    gCfg.menuAnim = num("animacoes_menu", gCfg.menuAnim) != 0;
    gCfg.shotHiRes = num("captura_alta", gCfg.shotHiRes) != 0;
    gCfg.padTouch = num("touchpad_toque", gCfg.padTouch) != 0;
    gCfg.gyro = std::clamp(num("giroscopio", gCfg.gyro), 0, 2);
    gCfg.telaUnica = num("tela_unica", gCfg.telaUnica) != 0;
    gCfg.rotomMinimapa = num("rotom_minimapa", gCfg.rotomMinimapa) != 0;
    gCenas.clear();
    for (const auto& [k, val] : kv)
        if (k.rfind("cena_", 0) == 0)
        {
            std::array<int, 15> a {};
            const int n = sscanf(val.c_str(), "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6], &a[7],
                                 &a[8], &a[9], &a[10], &a[11], &a[12], &a[13], &a[14]);
            if (n < 15) { a[11] = 0; a[12] = 0; a[13] = 1000; a[14] = 1000; }   // (16/12: older lines have no crop = the whole screen)
            if (n >= 9) gCenas[k.substr(5)] = a;
        }
    gCfg.rewindOn = num("rewind", gCfg.rewindOn) != 0;
    gCfg.logAdv = num("log_avancado", gCfg.logAdv) != 0;
    gCfg.discord = num("discord", gCfg.discord) != 0;
    if (auto it = kv.find("discord_id"); it != kv.end()) gCfg.discordId = it->second;
    {   // (21/12)
        auto str = [&](const char* k) { auto it = kv.find(k); std::string v = it == kv.end() ? "" : it->second; while (!v.empty() && (v.back() == 13 || v.back() == 32)) v.pop_back(); return v; };
        gCfg.placaUuid = str("placa_video");
        gCfg.placaNome = str("placa_video_nome");
        gCfg.placaAvisada = str("placa_video_avisada");
        gCfg.placaPerguntada = num("placa_video_perguntada", 0) != 0;
    }
#if !PORTE_REWIND_HABILITADO
    gCfg.rewindOn = false;   // (disabled in the code: a "rewind=1" left in config.ini does nothing)
#endif
    gCfg.rewindEvery = std::clamp(num("rewind_intervalo", gCfg.rewindEvery), 2, 10);
    gCfg.rewindKeep = std::clamp(num("rewind_segundos", gCfg.rewindKeep), 20, 120);
    gCfg.turboBattle = num("acelerar_batalhas", gCfg.turboBattle) != 0;
    gCfg.turboOnlyBattle = num("acelerar_so_batalha", gCfg.turboOnlyBattle) != 0;
    Settings::values.input_type.SetValue((AudioCore::InputType)std::clamp(num("microfone", (int)Settings::values.input_type.GetValue()), 0, 4));
    if (auto it = kv.find("microfone_aparelho"); it != kv.end() && !it->second.empty()) Settings::values.input_device.SetValue(it->second);
    for (int i = 0; i < H_Count; i++) gCfg.hot[i] = num(("atalho_" + std::to_string(i)).c_str(), gCfg.hot[i]);
    for (int i = 0; i < H_Count; i++)   // (24/12; not num(): LT / RT are the high bits)
        if (const auto k = kv.find("atalho_controle_" + std::to_string(i)); k != kv.end())
            gCfg.hotPad[i] = (u32)strtoul(k->second.c_str(), nullptr, 10) & (PadBit(kPadLT) | PadBit(kPadRT) | ((1u << SDL_CONTROLLER_BUTTON_MAX) - 1));
    for (int i = 0; i < T_Count; i++) gCfg.tecla[i] = num(("tecla_" + std::string(kTeclaId[i])).c_str(), gCfg.tecla[i]);   // (20/12)
    if (auto it = kv.find("saida_som"); it != kv.end() && !it->second.empty()) Settings::values.output_device.SetValue(it->second);   // Som > Saída de som
    gCfg.turboRes = std::clamp(num("resolucao_acelerar", gCfg.turboRes), 0, 4);
    gCfg.stateSlot = std::clamp(num("slot_estado", gCfg.stateSlot), 1, 10);
    gCfg.winW = std::max(320, num("janela_w", gCfg.winW));
    gCfg.winH = std::max(240, num("janela_h", gCfg.winH));
    gCfg.fullscreen = num("tela_cheia", gCfg.fullscreen) != 0;
    gCfg.maximizada = num("janela_maximizada", gCfg.maximizada) != 0;
    gCfg.bgColor = num("cor_fundo", gCfg.bgColor);
    gCfg.dualWindow = num("duas_janelas", gCfg.dualWindow) != 0;
    gCfg.win2x = num("janela2_x", gCfg.win2x);
    gCfg.win2y = num("janela2_y", gCfg.win2y);
    gCfg.win2w = num("janela2_w", gCfg.win2w);
    gCfg.win2h = num("janela2_h", gCfg.win2h);
    for (int i = 0; i < B_Count; i++) gCfg.keys[i] = num(("tecla_" + std::to_string(i)).c_str(), gCfg.keys[i]);
    for (int i = 0; i < kPadBtns; i++)
    {
        const int c = num(("controle_" + std::to_string(i)).c_str(), gCfg.pad[i]);
        if (ValidPadCode(c)) gCfg.pad[i] = c;
        if (gCfg.pad[i] == SDL_CONTROLLER_BUTTON_RIGHTSTICK || gCfg.pad[i] == SDL_CONTROLLER_BUTTON_GUIDE) gCfg.pad[i] = kDefaultPad[i];   // (23/12, Astra F2: these open the menu; saved by an older version)
    }
    gCfg.padNames = std::clamp(num("nomes_botoes", gCfg.padNames), 0, 3);
    for (auto& s : AzaharSettings())
        if (kv.count(s.key)) s.set(atoi(kv[s.key].c_str()));
    // (03/12) the new default (no async shaders) once for configs written before it - they all saved shaders_async=1,
    // chosen or not; after this the player's own choice is kept (SaveConfig writes shaders_padrao_v2=1)
    if (num("shaders_padrao_v2", 0) == 0) Settings::values.async_shader_compilation.SetValue(false);
    // (12/12) decisão do dono: "sem travadinha" - os modelos 3D compilam em segundo plano por padrão (os 2D continuam
    // esperando: vk_rasterizer.cpp). Uma vez para todo config antigo; depois vale a escolha do jogador
    if (num("shaders_padrao_v3", 0) == 0) Settings::values.async_shader_compilation.SetValue(true);
    // (12/12) o log avançado LIGADO uma vez para quem já tinha config (todos salvaram log_avancado=0, escolhido ou não)
    if (num("log_padrao_v1", 0) == 0) gCfg.logAdv = true;
}

// (12/12, partida do dono com o log avançado) arrastar/redimensionar a tela no "Personalizar esta cena" chamava
// ApplyLive -> SaveConfig a CADA movimento do mouse (até ~200 gravações do config.ini por segundo, cada uma relida pelo
// log avançado), na thread do jogo: velocidade 46-80% enquanto arrastava. Agora: uma mudança isolada grava na hora; uma
// rajada grava no máximo a cada 0,5 s (SaveConfigFlush no laço e ao sair grava o que ficou pendente)
static void SaveConfigNow();
static bool gCfgPendente = false;
static double gCfgGravadoEm = -10;
static double CfgNow() { return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency(); }
static void SaveConfig()
{
    if (CfgNow() - gCfgGravadoEm >= 0.5) { SaveConfigNow(); gCfgPendente = false; }
    else gCfgPendente = true;
}
static void SaveConfigFlush(bool sair = false)
{
    if (gCfgPendente && (sair || CfgNow() - gCfgGravadoEm >= 0.5)) { SaveConfigNow(); gCfgPendente = false; }
}
static void SaveConfigNow()
{
    gCfgGravadoEm = CfgNow();
    const char* avisoTeste = getenv("PORTE_AVISO_CONTROLES");   // (=4: the test of the page with the controls, which is about what gets written)
    if (getenv("PORTE_HIDDEN") && !(avisoTeste && atoi(avisoTeste) == 4)) return;   // background tests never write the settings (they mute the sound)
    // (v0.7, Astra L05) the launcher (kept open) may have changed the language in the file since it was read: when the
    // game itself did not change it, the file's choice is kept (before: any save of the game put the old one back)
    {
        std::ifstream g(P(ConfigPath()));
        for (std::string line; std::getline(g, line);)
            if (line.rfind("idioma=", 0) == 0)
            {
                const int d = atoi(line.c_str() + 7);
                if (d != gIdiomaDisco && gCfg.lang == gIdiomaDisco && d >= 0 && d < Idiomas::N) gCfg.lang = d;
                break;
            }
    }
    gIdiomaDisco = gCfg.lang;
    std::ostringstream f;
    f << "# " << kVersion << "\n"
      << "idioma=" << gCfg.lang << "\n" << "tema=" << gCfg.theme << "\n" << "tema_menu=" << gCfg.temaMenu << "\n" << "destaque_menu=" << gCfg.destaque << "\n" << "transparencia_menu=" << gCfg.glass << "\n"
      << "mostrar_fps=" << gCfg.showFps << "\n" << "turbo_alterna=" << gCfg.turboToggle << "\n"
      << "gerar_quadros=" << gCfg.frameGen << "\n" << "fps_gerador=" << gCfg.fgRate << "\n" << "interpolacao_fps=" << gCfg.interpFps << "\n" << "tela_16_9=" << gCfg.widescreen << "\n" << "vsync=" << gCfg.vsync << "\n" << "pausar_no_menu=" << gCfg.pauseInMenu << "\n" << "avisos_conquista=" << gCfg.achAviso << "\n" << "resolucao_acelerar=" << gCfg.turboRes << "\n"
      << "slot_estado=" << gCfg.stateSlot << "\n" << "janela_w=" << gCfg.winW << "\n" << "janela_h=" << gCfg.winH << "\n"
      << "tela_cheia=" << gCfg.fullscreen << "\n" << "janela_maximizada=" << gCfg.maximizada << "\n" << "cor_fundo=" << gCfg.bgColor << "\n"
      << "duas_janelas=" << gCfg.dualWindow << "\n" << "janela2_x=" << gCfg.win2x << "\n" << "janela2_y=" << gCfg.win2y << "\n"
      << "janela2_w=" << gCfg.win2w << "\n" << "janela2_h=" << gCfg.win2h << "\n"
      << "pausar_sem_foco=" << gCfg.pauseUnfocused << "\n" << "mudo_sem_foco=" << gCfg.muteUnfocused << "\n"
      << "mudo_ao_acelerar=" << gCfg.muteTurbo << "\n" << "modo_tela_cheia=" << gCfg.fsMode << "\n"
      << "zona_morta=" << gCfg.deadzone << "\n" << "prioridade=" << gCfg.priority << "\n"
      << "brilho=" << gCfg.brightness << "\n" << "gama=" << gCfg.gamma << "\n"
      << "saturacao=" << gCfg.saturation << "\n" << "nitidez=" << gCfg.sharpness << "\n" << "fxaa=" << gCfg.fxaa << "\n" << "remover_borrao=" << gCfg.semBorrao << "\n" << "remover_contornos=" << gCfg.semContorno << "\n" << "aviso_controles=" << gCfg.viuControles << "\n" << "textos_nitidos=" << gCfg.textosNitidos << "\n"
      << "orcamento_auto=" << gCfg.autoBudget << "\n" << "salvar_ao_sair=" << gCfg.autoSaveExit << "\n"
      << "continuar_ao_abrir=" << gCfg.autoLoadStart << "\n" << "backup_save=" << gCfg.saveBackup << "\n"
      << "escala_menu=" << gCfg.uiScale << "\n" << "cor_destaque=" << gCfg.accent << "\n" << "animacoes_menu=" << gCfg.menuAnim << "\n"
      << "captura_alta=" << gCfg.shotHiRes << "\n" << "shaders_padrao_v2=1\n" << "shaders_padrao_v3=1\n" << "log_padrao_v1=1\n";
    for (int i = 0; i < H_Count; i++) f << "atalho_" << i << "=" << gCfg.hot[i] << "\n";
    for (int i = 0; i < H_Count; i++) f << "atalho_controle_" << i << "=" << gCfg.hotPad[i] << "\n";
    for (int i = 0; i < T_Count; i++) f << "tecla_" << kTeclaId[i] << "=" << gCfg.tecla[i] << "\n";   // (20/12)
    f << "saida_som=" << Settings::values.output_device.GetValue() << "\n";
    f << "log_avancado=" << gCfg.logAdv << "\n";
    f << "discord=" << gCfg.discord << "\n" << "discord_id=" << gCfg.discordId << "\n";
    f << "placa_video=" << gCfg.placaUuid << "\n" << "placa_video_nome=" << gCfg.placaNome << "\n" << "placa_video_avisada=" << gCfg.placaAvisada << "\n"
      << "placa_video_perguntada=" << gCfg.placaPerguntada << "\n";   // (21/12)
    f << "rewind=" << gCfg.rewindOn << "\n" << "rewind_intervalo=" << gCfg.rewindEvery << "\n" << "rewind_segundos=" << gCfg.rewindKeep << "\n";
    f << "tela_unica=" << gCfg.telaUnica << "\n" << "rotom_minimapa=" << gCfg.rotomMinimapa << "\n" << "acelerar_batalhas=" << gCfg.turboBattle << "\n" << "acelerar_so_batalha=" << gCfg.turboOnlyBattle << "\n";
    for (const auto& [k, a] : gCenas)
    {
        f << "cena_" << k << "=";
        for (int i = 0; i < 15; i++) f << a[i] << (i < 14 ? "," : "\n");   // (16/12: + the bottom screen's crop, 1/1000)
    }
    f << "touchpad_toque=" << gCfg.padTouch << "\n" << "giroscopio=" << gCfg.gyro << "\n" << "microfone=" << (int)Settings::values.input_type.GetValue() << "\n"
      << "microfone_aparelho=" << Settings::values.input_device.GetValue() << "\n";
    for (int i = 0; i < B_Count; i++) f << "tecla_" << i << "=" << gCfg.keys[i] << "\n";
    for (int i = 0; i < kPadBtns; i++) f << "controle_" << i << "=" << gCfg.pad[i] << "\n";
    f << "nomes_botoes=" << gCfg.padNames << "\n";
    for (auto& s : AzaharSettings()) f << s.key << "=" << s.get() << "\n";
    GravaInteiro(ConfigPath(), f.str());
    PorteLog::ConfigChanged(Widen(ConfigPath()));   // (log avançado: what changed)
}

// keyboard -> 3DS buttons (codes are SDL scancodes; the controller presses the same codes)
static void ApplyKeys()
{
    using namespace Settings::NativeButton;
    auto key = [](int b) { return InputCommon::GenerateKeyboardParam(gCfg.keys[b]); };
    auto& p = Settings::values.current_input_profile;
    p.buttons[A] = key(B_A);         p.buttons[B] = key(B_B);
    p.buttons[X] = key(B_X);         p.buttons[Y] = key(B_Y);
    p.buttons[Up] = key(B_Up);       p.buttons[Down] = key(B_Down);
    p.buttons[Left] = key(B_Left);   p.buttons[Right] = key(B_Right);
    p.buttons[L] = key(B_L);         p.buttons[R] = key(B_R);
    p.buttons[ZL] = key(B_ZL);       p.buttons[ZR] = key(B_ZR);
    p.buttons[Start] = key(B_Start); p.buttons[Select] = key(B_Select);
    p.buttons[Home] = key(B_Home);
    p.touch_device = "engine:emu_window";   // mouse on the bottom screen (empty = no touch at all)
    p.motion_device = "engine:porte_motion";   // (03/12) the controller's gyro / the right stick (PorteMotion)
    p.analogs[Settings::NativeAnalog::CirclePad] = InputCommon::GenerateAnalogParamFromKeys(
        gCfg.keys[B_CUp], gCfg.keys[B_CDown], gCfg.keys[B_CLeft], gCfg.keys[B_CRight], gCfg.keys[B_CSlow], 0.5f);
    {   // (24/12, issue #50) the same keys, and the controller's stick with its real angle and strength (PorteAnalogico)
        Common::ParamPackage teclas(p.analogs[Settings::NativeAnalog::CirclePad]);
        teclas.Set("engine", "porte_analogico");
        p.analogs[Settings::NativeAnalog::CirclePad] = teclas.Serialize();
    }
}

static const float kBgColors[][3] = { { 0, 0, 0 }, { 0.08f, 0.08f, 0.10f }, { 0.05f, 0.09f, 0.18f }, { 0.16f, 0.05f, 0.07f } };
static void ApplyBgColor()
{
    int i = std::clamp(gCfg.bgColor, 0, (int)std::size(kBgColors) - 1);
    Settings::values.bg_red.SetValue(kBgColors[i][0]);
    Settings::values.bg_green.SetValue(kBgColors[i][1]);
    Settings::values.bg_blue.SetValue(kBgColors[i][2]);
}

// ---------------------------------------------------------------------------
// the window the core draws into
// ---------------------------------------------------------------------------

// Vulkan: the core's renderer creates its surface on this window (its Win32 handle) and
// the presenter (vk_present_window.cpp) shows every frame. Nothing is drawn here.
class SdlWindow : public Frontend::EmuWindow
{
public:
    SDL_Window* win = nullptr;
    HWND hwnd = nullptr;

    // secondary = the second window (two monitors): the core draws the other screen there
    explicit SdlWindow(bool secondary = false) : Frontend::EmuWindow(secondary) {}

    bool Create(int w, int h, bool hidden, const char* title = kGameName, int x = SDL_WINDOWPOS_CENTERED, int y = SDL_WINDOWPOS_CENTERED)
    {
        win = SDL_CreateWindow(title, x, y, w, h,
                               SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (hidden ? SDL_WINDOW_HIDDEN : 0));
        if (!win) return false;
        SDL_SysWMinfo wm;
        SDL_VERSION(&wm.version);
        if (!SDL_GetWindowWMInfo(win, &wm)) return false;
        hwnd = wm.info.win.window;
        window_info.type = Frontend::WindowSystemType::Windows;
        window_info.render_surface = hwnd;
        window_info.render_surface_scale = 1.0f;
        Resized();
        return true;
    }
    void Resized()
    {
        int w, h;
        DrawableSize(w, h);
        UpdateCurrentFramebufferLayout(w, h);
    }
    // the client area in pixels (the process is DPI aware)
    void DrawableSize(int& w, int& h)
    {
        RECT r{};
        GetClientRect(hwnd, &r);
        w = std::max(1, (int)(r.right - r.left));
        h = std::max(1, (int)(r.bottom - r.top));
    }
    // window pixels -> drawable pixels (high DPI)
    void ToDrawable(int x, int y, float& ox, float& oy)
    {
        int ww, wh, dw, dh;
        SDL_GetWindowSize(win, &ww, &wh);
        DrawableSize(dw, dh);
        ox = (float)x * dw / std::max(1, ww);
        oy = (float)y * dh / std::max(1, wh);
    }

    void SwapBuffers() override {}   // the presenter shows the frames
    void PollEvents() override {}
    void MakeCurrent() override {}
    void DoneCurrent() override {}
};

// ---------------------------------------------------------------------------
// drawing the menu (a list of quads the presenter draws with Vulkan)
// ---------------------------------------------------------------------------
struct Rect
{
    float x, y, w, h;
    bool Contains(float px, float py) const { return w > 0 && px >= x && px < x + w && py >= y && py < y + h; }
};
struct Color { float r, g, b, a; };
static Color WithAlpha(Color c, float a) { c.a = a; return c; }

struct Theme { const char* name; Color accent, bg, panel, card, text, dim; };
static const Theme kThemes[] = {
    { "X",       { 0.35f, 0.62f, 1.00f, 1 }, { 0.02f, 0.03f, 0.07f, 1 }, { 0.05f, 0.08f, 0.16f, 1 }, { 0.03f, 0.06f, 0.17f, 1 }, { 0.95f, 0.96f, 0.98f, 1 }, { 0.62f, 0.66f, 0.74f, 1 } },
    { "Y",       { 1.00f, 0.38f, 0.40f, 1 }, { 0.06f, 0.02f, 0.03f, 1 }, { 0.14f, 0.05f, 0.07f, 1 }, { 0.18f, 0.03f, 0.05f, 1 }, { 0.97f, 0.95f, 0.95f, 1 }, { 0.72f, 0.64f, 0.66f, 1 } },
    { "Kalos",   { 0.30f, 0.85f, 0.75f, 1 }, { 0.02f, 0.05f, 0.05f, 1 }, { 0.05f, 0.11f, 0.11f, 1 }, { 0.02f, 0.13f, 0.12f, 1 }, { 0.94f, 0.98f, 0.97f, 1 }, { 0.60f, 0.72f, 0.70f, 1 } },
    { "Gold",    { 0.98f, 0.80f, 0.30f, 1 }, { 0.04f, 0.035f, 0.03f, 1 }, { 0.10f, 0.085f, 0.06f, 1 }, { 0.12f, 0.08f, 0.02f, 1 }, { 0.97f, 0.96f, 0.93f, 1 }, { 0.72f, 0.69f, 0.62f, 1 } },
    { "Black",   { 0.78f, 0.80f, 0.84f, 1 }, { 0.008f, 0.008f, 0.01f, 1 }, { 0.055f, 0.055f, 0.065f, 1 }, { 0.04f, 0.04f, 0.05f, 1 }, { 0.95f, 0.95f, 0.96f, 1 }, { 0.60f, 0.61f, 0.65f, 1 } },
    { "White",   { 0.20f, 0.23f, 0.30f, 1 }, { 0.90f, 0.91f, 0.93f, 1 }, { 0.97f, 0.97f, 0.98f, 1 }, { 0.97f, 0.97f, 0.98f, 1 }, { 0.10f, 0.11f, 0.14f, 1 }, { 0.40f, 0.42f, 0.48f, 1 } },
    { "Ultra Moon", { 0.66f, 0.48f, 1.00f, 1 }, { 0.03f, 0.02f, 0.07f, 1 }, { 0.08f, 0.06f, 0.17f, 1 }, { 0.07f, 0.04f, 0.18f, 1 }, { 0.96f, 0.95f, 0.99f, 1 }, { 0.68f, 0.64f, 0.78f, 1 } },
};
// Aparência > Cor de destaque: 0 = the theme's own, then fixed colours
static const Color kAccents[] = { { 0, 0, 0, 1 }, { 0.35f, 0.62f, 1.00f, 1 }, { 0.66f, 0.48f, 1.00f, 1 }, { 0.30f, 0.85f, 0.55f, 1 },
                                  { 1.00f, 0.40f, 0.40f, 1 }, { 0.98f, 0.78f, 0.28f, 1 }, { 1.00f, 0.50f, 0.78f, 1 }, { 0.30f, 0.85f, 0.85f, 1 } };
// (0.5) the A2 menu: a light theme (sun) and a dark one (moon), plus the accent colour (Aparência)
static Color Hex(unsigned v, float a = 1) { return { ((v >> 16) & 255) / 255.f, ((v >> 8) & 255) / 255.f, (v & 255) / 255.f, a }; }
static const unsigned kDestaques[] = { 0x0b8a83, 0xc8553d, 0x3a6fd8, 0x7a4fc9, 0x2f9e5b, 0xd6457a, 0xd99a1e };
static const char* kDestaquesPt[] = { "Verde-água", "Coral", "Azul", "Roxo", "Verde", "Rosa", "Dourado" };
static const char* kDestaquesEn[] = { "Teal", "Coral", "Blue", "Purple", "Green", "Pink", "Gold" };
struct A2Pal
{
    Color accent, onHeader, card, row, rowSel, chip, text, dim, h2, value, aside, asideTitle, asideText, presetSel, presetLine, yellow, danger;
    bool dark;
};
static const A2Pal& Pal()
{
    static A2Pal p;
    const Color acc = Hex(kDestaques[std::clamp(gCfg.destaque, 0, (int)std::size(kDestaques) - 1)]);
    const bool claroNoTopo = acc.r * 0.3f + acc.g * 0.59f + acc.b * 0.11f > 0.62f;   // light accent: dark text on it
    if (gCfg.temaMenu == 1)
        p = { acc, claroNoTopo ? Hex(0x0b1b27) : Hex(0xf3ead9), Hex(0x13283a), Hex(0x18304a), Hex(0x24456a), Hex(0x24456a), Hex(0xf3ead9),
              Hex(0xa9c2c9), Hex(0xff9b7a), Hex(0xffd166), Hex(0x1c3650), Hex(0xffd166), Hex(0xcfdde2), Hex(0x24456a), Hex(0xff9b7a),
              Hex(0xffd166), Hex(0xff8a7a), true };
    else
        p = { acc, claroNoTopo ? Hex(0x1f2a2e) : Hex(0xfff8ec), Hex(0xfff8ec), Hex(0xfbf0dc), Hex(0xffffff), Hex(0xf3e6cf), Hex(0x1f2a2e),
              Hex(0x5b6b6e), Hex(0xc8553d), Hex(0x0b6e69), Hex(0xfde4cf), Hex(0x0b4f4b), Hex(0x3d4a4d), Hex(0xffe2b8), Hex(0xc8553d),
              Hex(0xffd166), Hex(0xc8553d), false };
    return p;
}
static const Theme& Th()
{
    static Theme t;
    const A2Pal& p = Pal();
    t = { p.dark ? "Escuro" : "Claro", p.accent, p.dark ? Hex(0x0b1b27) : Hex(0x1d3b45), p.card, p.row, p.text, p.dim };
    return t;
}

// The menu is drawn by the presenter (Vulkan, framegen_vk.cpp); here it only becomes a
// list of vertices (pixels, y down), built on the presenter thread under gUiMutex.
struct Ui
{
    int glyph[256];
    float w = 1, h = 1;
    std::vector<Porte::UiVert>* out = nullptr;
    float rw = 0, rh = 0, radius = 0;   // the rounded rectangle being drawn
    float shape = 0;                    // the controller symbol being drawn (mode 3)
    float ox = 0, oy = 0, alpha = 1;    // animations: everything drawn is moved by (ox, oy) and faded by alpha
};
static Ui gUi;

// (0.5) the menu fonts, in the exe as resource 2 (fontes/ui_fontes.bin, made by fontes/gerar_fontes.py): a distance-field
// atlas of three styles - F_Text Nunito ExtraBold, F_Bold Nunito Black, F_Title Anton. A letter a style lacks (arrows...)
// is taken from another style
enum FontFace { F_Text = 0, F_Bold = 1, F_Title = 2, F_Count = 3 };
struct FontGlyph { u32 cp; u16 x, y, w, h; float ox, oy, adv; };
struct FontFaceData { std::vector<FontGlyph> g; int low[256]; std::unordered_map<u32, int> high; };
static FontFaceData gFaces[F_Count];
static float gFontBase = 48.f;
static int gFontAtlasW = 1, gFontAtlasH = 1;
static int gFace = F_Text;   // the style Text / TextWidth use when none is given (FaceScope changes it for a block)
#include "fonte_sistema.h"
struct FaceScope { int old; explicit FaceScope(int f) : old(gFace) { gFace = f; } ~FaceScope() { gFace = old; } };

static bool InitUi()
{
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(2), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    HGLOBAL hg = r ? LoadResource(nullptr, r) : nullptr;
    const u8* p = hg ? (const u8*)LockResource(hg) : nullptr;
    const size_t size = r ? SizeofResource(nullptr, r) : 0;
    if (!p || size < 20 || memcmp(p, "AFN1", 4) != 0) { fprintf(stderr, "menu: fontes não encontradas no exe\n"); return false; }
    auto rd = [&](size_t& o, void* d, size_t n) { if (o + n <= size) memcpy(d, p + o, n); o += n; };
    size_t o = 4;
    u16 w = 0, h = 0, faces = 0;
    float range = 0;
    rd(o, &w, 2); rd(o, &h, 2); rd(o, &faces, 2); rd(o, &gFontBase, 4); rd(o, &range, 4);
    for (int f = 0; f < (int)faces && f < F_Count; f++)
    {
        u16 n = 0;
        rd(o, &n, 2);
        FontFaceData& fd = gFaces[f];
        std::fill(std::begin(fd.low), std::end(fd.low), -1);
        fd.g.resize(n);
        for (int i = 0; i < n; i++)
        {
            FontGlyph& g = fd.g[i];
            rd(o, &g.cp, 4); rd(o, &g.x, 2); rd(o, &g.y, 2); rd(o, &g.w, 2); rd(o, &g.h, 2);
            rd(o, &g.ox, 4); rd(o, &g.oy, 4); rd(o, &g.adv, 4);
            if (g.cp < 256) fd.low[g.cp] = i; else fd.high[g.cp] = i;
        }
    }
    if (o + (size_t)w * h > size) { fprintf(stderr, "menu: atlas das fontes incompleto\n"); return false; }
    // (21/12) a copy with free rows below, for the letters taken from the fonts of Windows (fonte_sistema.h)
    constexpr int kAlto = 6144;   // (22/12: 4096 before; room for Japanese and Chinese in the same session)
    static std::vector<u8>& mem = *new std::vector<u8>;   // (never freed: the thread of the letters may still write on the way out)
    mem.assign((size_t)w * kAlto, 0);
    memcpy(mem.data(), p + o, (size_t)w * std::min<int>(h, kAlto));
    gFontAtlasW = w;
    gFontAtlasH = kAlto;
    FonteSistema::gMem = mem.data();
    FonteSistema::gW = w;
    FonteSistema::gH = kAlto;
    FonteSistema::gY = h + 2;
    FonteSistema::gLang = gCfg.lang;
    Porte::gAtlas = mem.data();
    Porte::gAtlasW = w;
    Porte::gAtlasH = kAlto;
    return true;
}

static void BeginUi(int w, int h, std::vector<Porte::UiVert>& out)
{
    gUi.w = (float)w;
    gUi.h = (float)h;
    gUi.out = &out;
    FonteSistema::Idioma(gCfg.lang);
}

static void Quad(const Rect& r0, int mode, Color c, float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1)
{
    if (r0.w <= 0 || r0.h <= 0 || !gUi.out) return;
    const Rect r { r0.x + gUi.ox, r0.y + gUi.oy, r0.w, r0.h };
    c.a *= gUi.alpha;
    const float sw = mode == 2 ? gUi.rw : r.w, sh = mode == 2 ? gUi.rh : r.h;
    const float rad = mode == 2 ? gUi.radius : (mode == 3 || mode == 4) ? gUi.shape : 0.0f;
    auto v = [&](float ax, float ay) {
        return Porte::UiVert{ r.x + ax * r.w, r.y + ay * r.h, u0 + (u1 - u0) * ax, v0 + (v1 - v0) * ay, ax * r.w, ay * r.h,
                              sw, sh, c.r, c.g, c.b, c.a, (float)mode, rad };
    };
    const Porte::UiVert a = v(0, 0), b = v(0, 1), cc = v(1, 1), d = v(1, 0);
    gUi.out->insert(gUi.out->end(), { a, b, cc, a, cc, d });
}
static void FillRect(const Rect& r, Color c) { Quad(r, 0, c); }
static void RoundRect(const Rect& r, float radius, Color c)
{
    gUi.rw = r.w;
    gUi.rh = r.h;
    gUi.radius = std::min(radius, std::min(r.w, r.h) * 0.5f);
    Quad(r, 2, c);
}

static std::vector<u32> DecodeUtf8(const std::string& s)
{
    std::vector<u32> out;
    for (size_t i = 0; i < s.size();)
    {
        u8 c = s[i];
        u32 cp = '?';
        int n = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 6 && i + 1 < s.size()) { cp = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F); n = 2; }
        else if ((c >> 4) == 14 && i + 2 < s.size()) { cp = ((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F); n = 3; }
        else if ((c >> 3) == 30) n = 4;
        out.push_back(cp);
        i += n;
    }
    return out;
}
static const FontGlyph* GlyphIn(int f, u32 cp)
{
    const FontFaceData& fd = gFaces[f];
    if (cp < 256) return fd.low[cp] >= 0 ? &fd.g[fd.low[cp]] : nullptr;
    auto it = fd.high.find(cp);
    return it != fd.high.end() ? &fd.g[it->second] : nullptr;
}
// the letter in the current style, else in another one, else '?'
static const FontGlyph* Glyph(u32 cp)
{
    static const FontGlyph none {};
    if (const FontGlyph* g = GlyphIn(gFace, cp)) return g;
    for (int f = 0; f < F_Count; f++) if (const FontGlyph* g = GlyphIn(f, cp)) return g;
    if (const FontGlyph* g = FonteSistema::Acha(cp)) return g;   // (21/12) from the fonts of Windows
    if (const FontGlyph* g = GlyphIn(gFace, '?')) return g;
    return &none;
}
// Controller buttons drawn as icons inside any text: PadIcon(code) gives a private-use
// character (U+E000 + code) that Text / TextWidth turn into the icon (defined below).
static bool IsPadIcon(u32 cp) { return cp >= 0xE000 && cp < 0xE100; }
constexpr int kIconTrophy = 0xF0, kIconLocked = 0xF1;   // not controller buttons: the achievement cups
constexpr int kIconAch = 0xA0, kIconAchLocked = 0xC0;     // + achievement number: its emblem (or picture)
static void AchIconDraw(int i, bool locked, float x, float y, float s, float alpha);
static float PadIconWidth(int code, float size);
static void PadIconDraw(int code, float x, float y, float size, float alpha);
static float TextWidth(const std::string& s, float size)
{
    float k = size / gFontBase, w = 0;
    for (u32 cp : DecodeUtf8(s)) w += IsPadIcon(cp) ? PadIconWidth(cp - 0xE000, size) : Glyph(cp)->adv * k;
    return w;
}
static float TextWidth(const std::string& s, float size, int face) { FaceScope fs(face); return TextWidth(s, size); }
// top of the text at y; align 0 = left, 1 = centre, 2 = right of x
static void Text(const std::string& s, float x, float y, float size, Color c, int align = 0)
{
    float k = size / gFontBase;
    if (align == 1) x -= TextWidth(s, size) / 2;
    else if (align == 2) x -= TextWidth(s, size);
    for (u32 cp : DecodeUtf8(s))
    {
        if (IsPadIcon(cp))
        {
            PadIconDraw(cp - 0xE000, x, y, size, c.a);
            x += PadIconWidth(cp - 0xE000, size);
            continue;
        }
        const FontGlyph* g = Glyph(cp);
        if (g->w > 0)
            Quad({ x + g->ox * k, y + g->oy * k, g->w * k, g->h * k }, 1, c, g->x / (float)gFontAtlasW,
                 g->y / (float)gFontAtlasH, (g->x + g->w) / (float)gFontAtlasW, (g->y + g->h) / (float)gFontAtlasH);
        x += g->adv * k;
    }
}
static void Text(const std::string& s, float x, float y, float size, Color c, int align, int face) { FaceScope fs(face); Text(s, x, y, size, c, align); }
static float Fit(const std::string& s, float size, float maxW)
{
    float w = TextWidth(s, size);
    return w > maxW ? size * maxW / w : size;
}

// ---------------------------------------------------------------------------
// controller buttons: names and icons in the style of the controller
// ---------------------------------------------------------------------------
// type of the connected controller (SDL_GameControllerType), set by the main thread
static std::atomic<int> gPadType{ SDL_CONTROLLER_TYPE_UNKNOWN };
static std::atomic<bool> gPadSteam{ false };   // (26/12) the 2026 Steam Controller: L4 / R4 / L5 / R5 on the back

// 1 Xbox, 2 PlayStation, 3 Nintendo
static int PadStyle()
{
    if (gCfg.padNames > 0) return gCfg.padNames;
    switch (gPadType.load())
    {
    case SDL_CONTROLLER_TYPE_PS3: case SDL_CONTROLLER_TYPE_PS4: case SDL_CONTROLLER_TYPE_PS5: return 2;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return 3;
    default: return 1;
    }
}
static const char* PadStyleName(int st) { static const char* n[] = { "", "Xbox", "PlayStation", "Nintendo" }; return n[std::clamp(st, 1, 3)]; }

static bool PadIsFace(int c) { return c >= SDL_CONTROLLER_BUTTON_A && c <= SDL_CONTROLLER_BUTTON_Y; }
static bool PadIsDpad(int c) { return c >= SDL_CONTROLLER_BUTTON_DPAD_UP && c <= SDL_CONTROLLER_BUTTON_DPAD_RIGHT; }
static bool PadIsStick(int c) { return c == SDL_CONTROLLER_BUTTON_LEFTSTICK || c == SDL_CONTROLLER_BUTTON_RIGHTSTICK; }

// the short label printed on the button
static std::string PadShort(int c)
{
    const int st = PadStyle();
    auto by = [st](const char* xbox, const char* ps, const char* nin) { return std::string(st == 2 ? ps : st == 3 ? nin : xbox); };
    switch (c)
    {
    case SDL_CONTROLLER_BUTTON_A: return by("A", "X", "B");   // bottom
    case SDL_CONTROLLER_BUTTON_B: return by("B", "O", "A");   // right
    case SDL_CONTROLLER_BUTTON_X: return by("X", "[]", "Y");  // left
    case SDL_CONTROLLER_BUTTON_Y: return by("Y", "^", "X");   // top
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return by("LB", "L1", "L");
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return by("RB", "R1", "R");
    case kPadLT: return by("LT", "L2", "ZL");
    case kPadRT: return by("RT", "R2", "ZR");
    case SDL_CONTROLLER_BUTTON_BACK: return by("View", "Create", "-");
    case SDL_CONTROLLER_BUTTON_START: return by("Menu", "Options", "+");
    case SDL_CONTROLLER_BUTTON_GUIDE: return by("Guide", "PS", "Home");
    case SDL_CONTROLLER_BUTTON_LEFTSTICK: return by("LS", "L3", "LS");
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return by("RS", "R3", "RS");
    case SDL_CONTROLLER_BUTTON_MISC1: return gPadSteam ? "..." : by("Share", "Mic", "Capture");
    // (26/12, issue #53) the buttons on the back: they were numbers ("16")
    case SDL_CONTROLLER_BUTTON_PADDLE1: return gPadSteam ? "R4" : "P1";
    case SDL_CONTROLLER_BUTTON_PADDLE2: return gPadSteam ? "L4" : "P2";
    case SDL_CONTROLLER_BUTTON_PADDLE3: return gPadSteam ? "R5" : "P3";
    case SDL_CONTROLLER_BUTTON_PADDLE4: return gPadSteam ? "L5" : "P4";
    case SDL_CONTROLLER_BUTTON_TOUCHPAD: return "Touch";
    default: return std::to_string(c);
    }
}
// the name written in the menu
static std::string PadName(int c)
{
    const int st = PadStyle();
    switch (c)
    {
    case -1: return T("nenhum", "none");
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return T("Direcional cima", "D-pad up");
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return T("Direcional baixo", "D-pad down");
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return T("Direcional esquerda", "D-pad left");
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return T("Direcional direita", "D-pad right");
    case SDL_CONTROLLER_BUTTON_A: if (st == 2) return T("Cruz", "Cross"); break;
    case SDL_CONTROLLER_BUTTON_B: if (st == 2) return T("Círculo", "Circle"); break;
    case SDL_CONTROLLER_BUTTON_X: if (st == 2) return T("Quadrado", "Square"); break;
    case SDL_CONTROLLER_BUTTON_Y: if (st == 2) return T("Triângulo", "Triangle"); break;
    case SDL_CONTROLLER_BUTTON_LEFTSTICK: return T("Analógico esq. (", "Left stick (") + PadShort(c) + ")";
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return T("Analógico dir. (", "Right stick (") + PadShort(c) + ")";
    default: break;
    }
    return PadShort(c);
}
// a character that Text draws as the icon of the button
static std::string PadIcon(int c)
{
    if (c < 0) return "";
    const u32 cp = 0xE000 + (u32)c;
    return { char(0xE0 | (cp >> 12)), char(0x80 | ((cp >> 6) & 0x3F)), char(0x80 | (cp & 0x3F)) };
}
// icon followed by the name
static std::string PadLabel(int c)
{
    if (c < 0) return PadName(c);
    const std::string name = PadName(c);
    return name == PadShort(c) ? PadIcon(c) : PadIcon(c) + " " + name;   // no "L1 L1"
}

// (24/12) the buttons of a shortcut, the ones held first: "LT + A"
static std::string ComboLabel(u32 m)
{
    static const int ordem[] = { kPadLT, kPadRT, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_START };
    std::string r;
    auto poe = [&](int c) { if (m & PadBit(c)) { r += (r.empty() ? "" : " + ") + PadIcon(c); m &= ~PadBit(c); } };
    if (__builtin_popcount(m) == 1) for (int c = 0; c <= kPadRT; c++) if (m == PadBit(c)) return PadLabel(c);
    for (const int c : ordem) poe(c);
    for (int c = SDL_CONTROLLER_BUTTON_MAX - 1; c >= 0; c--) poe(c);
    return r.empty() ? T("nenhum", "none") : r;
}

// Nintendo - and +: round buttons
static bool PadRound(int c) { return PadStyle() == 3 && (c == SDL_CONTROLLER_BUTTON_BACK || c == SDL_CONTROLLER_BUTTON_START); }
static float PadIconWidth(int c, float size)
{
    const float s = size * 1.2f, gap = size * 0.12f;
    if (c == kIconTrophy || c == kIconLocked) return s + 2 * gap;
    if (c >= kIconAch && c < kIconAchLocked + 0x20) return s + 2 * gap;
    if (PadIsFace(c) || PadIsDpad(c) || PadIsStick(c) || PadRound(c)) return s + 2 * gap;
    return std::max(s * 1.5f, TextWidth(PadShort(c), size * 0.58f) + size * 0.8f) + 2 * gap;
}

static void PadIconDraw(int c, float x, float y, float size, float alpha)
{
    const int st = PadStyle();
    const float s = size * 1.2f, gap = size * 0.12f;
    const float cy = y + size * 0.54f;   // middle of the letters of the line
    if (c >= kIconAch && c < kIconAchLocked + 0x20)
    {
        const bool locked = c >= kIconAchLocked;
        AchIconDraw(c - (locked ? kIconAchLocked : kIconAch), locked, x + gap, cy - s / 2, s, alpha);
        return;
    }
    if (c == kIconTrophy || c == kIconLocked)
    {
        // a cup: bowl, handles, stem and base (gold when unlocked, grey when not)
        const Color gold = c == kIconTrophy ? Color { 0.98f, 0.77f, 0.20f, alpha } : Color { 0.50f, 0.52f, 0.58f, alpha };
        const Color dark = c == kIconTrophy ? Color { 0.78f, 0.55f, 0.08f, alpha } : Color { 0.36f, 0.38f, 0.43f, alpha };
        const float x0 = x + gap, y0 = cy - s / 2;
        RoundRect({ x0 + s * 0.06f, y0 + s * 0.10f, s * 0.24f, s * 0.30f }, s * 0.12f, dark);   // handles
        RoundRect({ x0 + s * 0.70f, y0 + s * 0.10f, s * 0.24f, s * 0.30f }, s * 0.12f, dark);
        RoundRect({ x0 + s * 0.20f, y0 + s * 0.02f, s * 0.60f, s * 0.52f }, s * 0.22f, gold);   // bowl
        FillRect({ x0 + s * 0.20f, y0 + s * 0.02f, s * 0.60f, s * 0.16f }, gold);
        FillRect({ x0 + s * 0.44f, y0 + s * 0.52f, s * 0.12f, s * 0.20f }, dark);               // stem
        RoundRect({ x0 + s * 0.26f, y0 + s * 0.72f, s * 0.48f, s * 0.20f }, s * 0.06f, gold);   // base
        return;
    }
    const Color rim { 0.58f, 0.60f, 0.66f, alpha }, body { 0.12f, 0.13f, 0.16f, alpha }, white { 0.96f, 0.96f, 0.97f, alpha };
    const float e = std::max(1.0f, s * 0.07f);   // rim width
    auto button = [&](const Rect& r, float radius) {
        RoundRect(r, radius, rim);
        RoundRect({ r.x + e, r.y + e, r.w - 2 * e, r.h - 2 * e }, radius - e, body);
    };
    const Rect r { x + gap, cy - s / 2, s, s };
    if (PadIsFace(c))
    {
        button(r, s / 2);
        const int i = c - SDL_CONTROLLER_BUTTON_A;   // A bottom, B right, X left, Y top
        if (st == 2)
        {
            static const Color ps[4] = { { 0.49f, 0.67f, 0.98f, 1 }, { 1.0f, 0.42f, 0.45f, 1 }, { 0.93f, 0.55f, 0.85f, 1 }, { 0.25f, 0.85f, 0.70f, 1 } };
            static const int shape[4] = { 0, 1, 2, 3 };   // cross, circle, square, triangle
            const float in = s * 0.19f;
            gUi.shape = (float)shape[i];
            Quad({ r.x + in, r.y + in, s - 2 * in, s - 2 * in }, 3, WithAlpha(ps[i], alpha));
        }
        else
        {
            static const Color xb[4] = { { 0.42f, 0.80f, 0.27f, 1 }, { 0.93f, 0.30f, 0.28f, 1 }, { 0.25f, 0.55f, 0.98f, 1 }, { 0.98f, 0.78f, 0.18f, 1 } };
            const float ls = size * 0.74f;
            Text(PadShort(c), r.x + s / 2, cy - ls * 0.54f, ls, st == 1 ? WithAlpha(xb[i], alpha) : white, 1);
        }
        return;
    }
    if (PadIsDpad(c))
    {
        const float a = s * 0.36f, cx = r.x + s / 2;
        RoundRect({ cx - a / 2, r.y, a, s }, a * 0.25f, rim);
        RoundRect({ r.x, cy - a / 2, s, a }, a * 0.25f, rim);
        const float in = e;
        const float half = s / 2 - a * 0.1f;
        Rect arm;
        switch (c)
        {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: arm = { cx - a / 2 + in, r.y + in, a - 2 * in, half - in }; break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: arm = { cx - a / 2 + in, r.y + s - half, a - 2 * in, half - in }; break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: arm = { r.x + in, cy - a / 2 + in, half - in, a - 2 * in }; break;
        default: arm = { r.x + s - half, cy - a / 2 + in, half - in, a - 2 * in }; break;
        }
        RoundRect({ cx - a / 2 + in, r.y + in, a - 2 * in, s - 2 * in }, a * 0.2f, body);
        RoundRect({ r.x + in, cy - a / 2 + in, s - 2 * in, a - 2 * in }, a * 0.2f, body);
        RoundRect(arm, a * 0.2f, white);
        return;
    }
    if (PadIsStick(c))
    {
        button(r, s / 2);
        const float ls = size * 0.62f;
        Text(c == SDL_CONTROLLER_BUTTON_LEFTSTICK ? "L" : "R", r.x + s / 2, cy - ls * 0.54f, ls, white, 1);
        return;
    }
    // shoulders, triggers, Start / Back / Guide: a pill with the label
    const bool round = PadRound(c);
    const float w = PadIconWidth(c, size) - 2 * gap, h = round ? w : s * 0.86f;
    const Rect p { x + gap, cy - h / 2, w, h };
    const bool trigger = c == kPadLT || c == kPadRT;
    button(p, trigger ? h * 0.32f : h / 2);
    const float ls = size * (round ? 0.8f : 0.58f);
    Text(PadShort(c), p.x + w / 2, cy - ls * 0.54f, ls, white, 1);
}

// ---------------------------------------------------------------------------
// the game's own save (Saves tab): Sun / Moon (file of 0x6BE00 bytes) and Ultra Sun / Ultra Moon (0x6CC00).
// Block offsets from the save's own block table (footer "FEEB" + (u32 length, u16 id, u16 checksum) entries, blocks
// aligned to 0x200), checked on saves of the four games:
//   MyStatus: +0 TID, +4 game (30 Sun, 31 Moon, 32 Ultra Sun, 33 Ultra Moon), +0x38 name (UTF-16, 13)
//   Zukan: +0x88 caught bits (802 / 807 species)   Misc: +4 money, +8 bits 4..18 = the 15 trainer passport stamps
//   PlayTime: u16 hours, u8 minutes, u8 seconds
// ---------------------------------------------------------------------------
struct SaveLayout { u32 my, zukan, misc, playtime; int species; };
static const SaveLayout kLayoutSM { 0x1200, 0x2A00, 0x4000, 0x40C00, 802 };
static const SaveLayout kLayoutUSUM { 0x1400, 0x2C00, 0x4400, 0x41000, 807 };
static const SaveLayout* LayoutOfFile(size_t size) { return size == 0x6BE00 ? &kLayoutSM : size == 0x6CC00 ? &kLayoutUSUM : nullptr; }
// passport stamps (Misc + 8, bits 4..18): 0 official trainer, 1-4 the trials of Melemele / Akala / Ula'ula / Poni,
// 5 island challenge (champion), 6-9 the island Pokédexes, 10 the Alola Pokédex, 11-13 Battle Tree 50 wins in a row
// (single / double / multi), 14 Poké Finder
static int PassportStamps(u32 raw) { return (int)((raw >> 4) & 0x7FFF); }
static int CountBits(const u8* p, int n) { int c = 0; for (int i = 0; i < n; i++) c += (p[i / 8] >> (i % 8)) & 1; return c; }
static std::string Utf16Name(const u8* p, int maxChars)
{
    std::string out;
    for (int i = 0; i < maxChars; i++)
    {
        const u16 c = p[i * 2] | (p[i * 2 + 1] << 8);
        if (c == 0) break;
        if (c < 0x80) out += char(c);
        else if (c < 0x800) { out += char(0xC0 | (c >> 6)); out += char(0x80 | (c & 0x3F)); }
        else { out += char(0xE0 | (c >> 12)); out += char(0x80 | ((c >> 6) & 0x3F)); out += char(0x80 | (c & 0x3F)); }
    }
    return out;
}

static double NowSec();
// (0.5) bumped when a state is saved / loaded or the mod changes: the caches below read again
// (0.8.1, Astra V02) atomic: bumped by the main thread while the presenter builds the menu
static std::atomic<int> gMenuDiscoGen{ 0 };
template <class V, class F> static const V& Cacheado(V& val, double& at, int& gen, F&& ler)
{
    const double now = NowSec();
    const int g = gMenuDiscoGen.load();
    if (at <= 0 || now - at > 1.5 || gen != g) { val = ler(); at = now; gen = g; }
    return val;
}
struct GameSaveInfo { bool ok = false; std::string name; int game = 0, hours = 0, minutes = 0, caught = 0, species = 0, stamps = 0; u32 money = 0; };
static u64 gProgramId = 0;
static Uint64 gSessionStart = 0;   // when the game started running (Jogo > Tempo nesta sessão)

static std::string GameSavePath()
{
    char p[256];
    snprintf(p, sizeof(p), "Nintendo 3DS/00000000000000000000000000000000/00000000000000000000000000000000/title/%08x/%08x/data/00000001/main",
             (unsigned)(gProgramId >> 32), (unsigned)(gProgramId & 0xFFFFFFFF));
    return FileUtil::GetUserPath(FileUtil::UserPath::SDMCDir) + p;
}

// (0.5) the summary of a save file's bytes (the game's save, or one of its backups); ok = it looks like a real save
static GameSaveInfo ResumoDoSave(const std::vector<u8>& d)
{
    GameSaveInfo r;
    const SaveLayout* L = LayoutOfFile(d.size());
    if (!L) return r;
    r.name = Utf16Name(&d[L->my + 0x38], 13);
    r.game = d[L->my + 4];
    r.hours = d[L->playtime] | (d[L->playtime + 1] << 8);
    r.minutes = d[L->playtime + 2];
    r.species = L->species;
    r.caught = CountBits(&d[L->zukan + 0x88], L->species);
    r.money = d[L->misc + 4] | (d[L->misc + 5] << 8) | (d[L->misc + 6] << 16) | ((u32)d[L->misc + 7] << 24);
    r.stamps = PassportStamps(d[L->misc + 8] | (d[L->misc + 9] << 8) | (d[L->misc + 10] << 16) | ((u32)d[L->misc + 11] << 24));
    r.ok = !r.name.empty() && r.minutes < 60 && r.money <= 9999999 && r.game >= 30 && r.game <= 33;
    return r;
}
static GameSaveInfo ReadGameSave()
{
    static GameSaveInfo cached;
    static long long cachedTime = -2;
    static std::string cachedPath;
    struct _stat64 st;
    const std::string path = GameSavePath();
    if (_wstat64(Widen(path).c_str(), &st) != 0) { cachedTime = -1; return {}; }
    if (st.st_mtime == cachedTime && path == cachedPath) return cached;
    cachedTime = st.st_mtime;
    cachedPath = path;
    std::ifstream f(P(path), std::ios::binary);
    std::vector<u8> d((std::istreambuf_iterator<char>(f)), {});
    cached = ResumoDoSave(d);
    return cached;
}
// Saves > backups: a copy of the game's save file in <data>\backups\<game>\main_<date>.bin (the 10 newest are kept;
// nothing is written when the save did not change since the newest copy)
static std::string SaveBackupDir() { return gDataDir + "backups\\" + (Jogos::gAtual ? std::string(Jogos::gAtual->nome) : std::string("jogo")) + "\\"; }
// (0.5) Saves > Backups guardados: the copies in the backups folder (newest first), each with what it holds
static void Toast(const std::string& s, Uint64 ms);
static void ToastT(const std::string& titulo, const std::string& s, Uint64 ms);
struct BackupInfo { std::string path, quando; GameSaveInfo g; };
// (0.8.1, Astra S08) a folder's entries with no exception anywhere: the increment and the type checks take an
// error_code too (a folder that stops being readable midway ends the list instead of the menu)
template <class F> static bool PastaItens(const std::filesystem::path& dir, F&& f)   // true: the whole folder was listed
{
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), fim; !ec && it != fim; it.increment(ec))
        f(*it);
    return !ec;
}
static bool EhArquivo(const std::filesystem::directory_entry& e) { std::error_code ec; return e.is_regular_file(ec); }
static bool EhPasta(const std::filesystem::directory_entry& e) { std::error_code ec; return e.is_directory(ec); }
static bool EhBackupDoSave(const std::filesystem::directory_entry& e)   // main_*.bin (not a .parcial)
{
    return EhArquivo(e) && e.path().filename().wstring().rfind(L"main_", 0) == 0 && e.path().extension() == L".bin";
}
// (0.8.1, Astra S07) a save-sized file read whole; a far bigger file (a wrong one put in the folder) is not read at all
// (a save of these games is under 1 MB)
static bool LerSaveLimitado(const std::filesystem::path& p, std::vector<u8>& d)
{
    d.clear();
    std::error_code ec;
    const std::uintmax_t n = std::filesystem::file_size(p, ec);
    if (ec || n > (4u << 20)) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    d.resize((size_t)n);
    in.read((char*)d.data(), (std::streamsize)n);
    if (in.gcount() != (std::streamsize)n) { d.clear(); return false; }
    return true;
}
static std::vector<BackupInfo> ListaBackupsDisco()
{
    namespace fs = std::filesystem;
    std::vector<BackupInfo> out;
    std::vector<fs::path> files;
    PastaItens(fs::path(Widen(SaveBackupDir())), [&](const fs::directory_entry& e) { if (EhBackupDoSave(e)) files.push_back(e.path()); });
    std::sort(files.rbegin(), files.rend());
    // (0.8.1, Astra P01) each backup's summary is kept with its size and time: the menu used to read EVERY copy again
    // every 1.5 s (10 saves = ~4.4 MB) on the thread that draws; now only a new or changed file is read
    struct Resumo { std::uintmax_t tam = 0; fs::file_time_type quando {}; GameSaveInfo g; };
    static std::map<std::wstring, Resumo> cache;
    std::map<std::wstring, Resumo> novo;
    static unsigned long long lidos = 0;
    for (const fs::path& f : files)
    {
        BackupInfo b;
        b.path = Narrow(f.wstring());
        const std::string n = Narrow(f.filename().wstring());   // main_YYYYMMDD_HHMMSS.bin
        if (n.size() >= 20)
            b.quando = (EN() ? n.substr(5, 4) + "-" + n.substr(9, 2) + "-" + n.substr(11, 2) : n.substr(11, 2) + "/" + n.substr(9, 2) + "/" + n.substr(5, 4)) + "  " + n.substr(14, 2) + ":" + n.substr(16, 2);
        std::error_code e1, e2;
        const std::uintmax_t tam = fs::file_size(f, e1);
        const fs::file_time_type t = fs::last_write_time(f, e2);
        const auto it = cache.find(f.wstring());
        if (!e1 && !e2 && it != cache.end() && it->second.tam == tam && it->second.quando == t)
            b.g = it->second.g;
        else
        {
            std::vector<u8> d;
            if (LerSaveLimitado(f, d)) b.g = ResumoDoSave(d);   // (too big / unreadable: listed as not a valid save)
            lidos++;
        }
        if (!e1 && !e2) novo[f.wstring()] = { tam, t, b.g };
        out.push_back(std::move(b));
    }
    cache.swap(novo);   // (copies that are gone leave the cache too)
    if (getenv("PORTE_BACKUPS_DIAG")) fprintf(stderr, "backups: %zu na lista, %llu lidos do disco até agora\n", out.size(), lidos);
    return out;
}
static std::vector<BackupInfo> ListaBackups()
{
    static std::vector<BackupInfo> v;
    static double at = 0;
    static int gen = -1;
    return Cacheado(v, at, gen, ListaBackupsDisco);
}
// (10/12, v0.6.1, Astra S01) the result of a backup of the save: made now, the last backup is already equal, there is
// no save to back up, or it failed (could not read the save whole, or could not write the copy)
enum class Bk { Feito, Igual, SemSave, Falhou };
static Bk BackupGameSaveR();
static bool BackupGameSave() { return BackupGameSaveR() == Bk::Feito; }
static void ReiniciaJogo();
// restore a backup: the save of now is backed up first, the copy goes in through a temporary, and the game restarts
// (it reads the save again when it starts). A backup that does not look like a save of this game is refused
static void RestauraBackup(const std::string& path)
{
    std::ifstream in(P(path), std::ios::binary);
    std::vector<u8> d((std::istreambuf_iterator<char>(in)), {});
    if (!ResumoDoSave(d).ok) { Toast(T("Esse backup não parece um save válido: nada foi trocado", "That backup does not look like a valid save: nothing was replaced"), 4000); return; }
    // (10/12, v0.6.1, Astra S01) the save of now must be safe first: copied now, already equal to the last backup, or
    // there is no save at all. A backup that FAILED stops the restore (before, it went on and the save of now was lost)
    if (BackupGameSaveR() == Bk::Falhou)
    {
        Toast(T("Não consegui fazer o backup do save de agora (disco cheio ou sem permissão?): nada foi trocado",
                "Could not back up the save of now (disk full or no permission?): nothing was replaced"), 6000);
        return;
    }
    const std::string fin = GameSavePath(), tmp = fin + ".restaurando";
    bool ok = false;
    {
        std::ofstream o(P(tmp), std::ios::binary);
        o.write((const char*)d.data(), (std::streamsize)d.size());
        o.close();
        ok = !o.fail();
    }
    if (!ok || !FileUtil::Rename(tmp, fin))
    {
        FileUtil::Delete(tmp);
        Toast(T("Não consegui trocar o save (disco cheio ou sem permissão?): o save de antes continua", "Could not replace the save (disk full or no permission?): the previous save is kept"), 5000);
        return;
    }
    gMenuDiscoGen++;
    {   // (10/12, v0.6.1, Astra S04) as the launcher does: the next start skips "Continue where you left off" once (the
        // automatic state is from before the restore; it stays for a choice by hand)
        char mark[48];
        snprintf(mark, sizeof(mark), "sem_retomar_%08x.txt", (unsigned)(gProgramId & 0xFFFFFFFF));
        std::ofstream m(P(gDataDir + mark));
        m << "restaurado pelo jogo\n";
    }
    fprintf(stderr, "save: backup restaurado (%s), reiniciando\n", path.c_str());
    ReiniciaJogo();
    ToastT(T("RESTAURADO", "RESTORED"), T("Save do backup: o jogo reiniciou", "Save from the backup: the game restarted"), 4000);
}
static Bk BackupGameSaveR()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    {   // no save file at all = nothing to protect; a save that is there but cannot be read whole = failure
        const DWORD a = GetFileAttributesW(Widen(GameSavePath()).c_str());
        if (a == INVALID_FILE_ATTRIBUTES)
        {
            const DWORD e = GetLastError();
            if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return Bk::SemSave;
            return Bk::Falhou;
        }
    }
    std::ifstream f(P(GameSavePath()), std::ios::binary);
    if (!f) return Bk::Falhou;
    std::vector<u8> d((std::istreambuf_iterator<char>(f)), {});
    if (d.size() < 0x1000) return Bk::Falhou;
    const fs::path dir(Widen(SaveBackupDir()));
    fs::create_directories(dir, ec);
    std::vector<fs::path> old;
    const bool listaInteira = PastaItens(dir, [&](const fs::directory_entry& e) { if (EhBackupDoSave(e)) old.push_back(e.path()); });   // (0.8.1, S08)
    std::sort(old.begin(), old.end());
    if (!old.empty())
    {
        std::vector<u8> last;   // (0.8.1, S07: a wrong huge file there is not read; it just is not "equal")
        if (LerSaveLimitado(old.back(), last) && last == d) return Bk::Igual;   // (unchanged)
    }
    char base[64];
    const time_t t = time(nullptr);
    strftime(base, sizeof(base), "main_%Y%m%d_%H%M%S", localtime(&t));
    // (v0.6.1) a name of its own, also with two backups in the same second
    std::string name = std::string(base) + ".bin";
    for (int i = 2; fs::exists(dir / name, ec) && i < 100; i++) name = std::string(base) + "_" + std::to_string(i) + ".bin";
    // (04/12, v0.3, Astra 6ª #19) written to a temporary, read back and compared, and only then given its name; the
    // oldest copies are removed only after the new one is in place (a failed write never costs a good backup)
    const fs::path fin = dir / name, tmp = dir / (name + ".parcial");
    if (fs::exists(fin, ec)) return Bk::Falhou;
    bool ok = false;
    {
        std::ofstream o(tmp, std::ios::binary);
        o.write((const char*)d.data(), (std::streamsize)d.size());
        o.close();
        ok = !o.fail();
    }
    if (ok)
    {
        std::ifstream g(tmp, std::ios::binary);
        std::vector<u8> back((std::istreambuf_iterator<char>(g)), {});
        ok = back == d;
    }
    if (ok) { fs::rename(tmp, fin, ec); ok = !ec; }
    gMenuDiscoGen++;   // (0.5) the backups list reads again
    if (!ok)
    {
        fs::remove(tmp, ec);
        fprintf(stderr, "save: o backup FALHOU (disco cheio ou sem permissão?); os backups antigos foram mantidos\n");
        return Bk::Falhou;
    }
    old.push_back(fin);
    // (0.8.1, Astra S08) the oldest copies go only when the folder was listed whole (a partial list decides nothing)
    while (listaInteira && old.size() > 10) { fs::remove(old.front(), ec); old.erase(old.begin()); }
    fprintf(stderr, "save: backup %s\n", name.c_str());
    return Bk::Feito;
}
// Jogo > Mods: the Azahar loads ONE mod per game, from <load>\mods\<title id>\ (LayeredFS: its romfs\ replaces the
// game's files). The library <data>\mods\<game>\<name>\ keeps the others; turning one on moves it into place (the one
// that was there goes back to the library). Code mods (exefs) do not work here: the game's code is recompiled.
namespace fs_m = std::filesystem;
#include "mods_multi.h"   // (0.9) several mods at once: the list + the built folder
static fs_m::path ModActiveDir()
{
    char b[32];
    snprintf(b, sizeof(b), "%016llX", (unsigned long long)gProgramId);
    return fs_m::path(Widen(FileUtil::GetUserPath(FileUtil::UserPath::LoadDir) + "mods/" + b));
}
static fs_m::path ModLibDir() { return fs_m::path(Widen(gDataDir + "mods\\" + (Jogos::gAtual ? std::string(Jogos::gAtual->nome) : std::string("jogo")))); }
static std::string ModActiveNameDisco();
static std::string ModActiveName()
{
    static std::string v;
    static double at = 0;
    static int gen = -1;
    return Cacheado(v, at, gen, ModActiveNameDisco);
}
static std::string ModActiveNameDisco()
{
    // (0.9) the mods on the list, joined ("" = none): compared with the list at start ("Ativo" / "Ativo ao reiniciar")
    std::string s;
    for (const auto& n : Mods::LeAtivos(ModLibDir())) s += (s.empty() ? "" : " + ") + n;
    return s;
}
static bool ModHasCode(const fs_m::path& dir)
{
    std::error_code ec;
    return fs_m::exists(dir / "exefs", ec) || fs_m::exists(dir / "code.ips", ec) || fs_m::exists(dir / "code.bin", ec);
}
// (16/12, v0.7.1, Astra issue #29) the LayeredFS only reads <mod>\romfs\ or <mod>\romfs_ext\: a mod folder without
// either one (e.g. the zip's romfs folder itself put in the library) was "turned on" and the game stayed untouched
static bool ModTemRomfs(const fs_m::path& dir)
{
    std::error_code ec;
    return fs_m::is_directory(dir / "romfs", ec) || fs_m::is_directory(dir / "romfs_ext", ec);
}
static std::string gModErro;    // why the last ModSet refused (shown in the toast)
static std::string gModNoBoot;  // the mod that was active when the game started (what the LayeredFS really mounted)
static std::vector<std::string> ModListDisco();
static std::vector<std::string> ModList()
{
    static std::vector<std::string> v;
    static double at = 0;
    static int gen = -1;
    return Cacheado(v, at, gen, ModListDisco);
}
static std::vector<std::string> ModListDisco()
{
    std::vector<std::string> out;
    PastaItens(ModLibDir(), [&](const fs_m::directory_entry& e) { if (EhPasta(e)) out.push_back(Narrow(e.path().filename().wstring())); });   // (0.8.1, S08)
    std::sort(out.begin(), out.end());
    return out;
}
// (10/12, v0.6.1, Astra F01) a mod's name is used as ONE folder inside the library and nothing else: no drive, no
// slash, no "..", no characters Windows does not allow in a name (porte_mod_nome.txt is a file anyone can edit)
static bool NomeDeModSeguro(const std::string& n)
{
    if (n.empty() || n.size() > 120 || n == "." || n == "..") return false;
    for (unsigned char c : n)
        if (c < 32 || strchr("<>:\"/\\|?*", c)) return false;
    if (n.back() == '.' || n.back() == ' ') return false;
    return true;
}

// (0.9) the list of mods turned on (ativos.txt): ModSet("name") = only that one (the test aid PORTE_MOD_TESTE), "" = none
static bool ModSet(const std::string& name)
{
    gMenuDiscoGen++;
    gModErro.clear();
    if (!name.empty() && (!NomeDeModSeguro(name) || !ModTemRomfs(ModLibDir() / fs_m::path(Widen(name)))))
    {
        gModErro = T("Falta a pasta romfs dentro do mod (mods\\<jogo>\\NomeDoMod\\romfs\\...)", "The mod has no romfs folder inside (mods\\<game>\\ModName\\romfs\\...)");
        return false;
    }
    const bool ok = Mods::GravaAtivos(ModLibDir(), name.empty() ? std::vector<std::string>() : std::vector<std::string> { name });
    fprintf(stderr, "mods: ligados agora = %s\n", name.empty() ? "(nenhum)" : name.c_str());
    PorteLog::Rel("%s mods ligados: %s", PorteLog::RelHora().c_str(), name.empty() ? "nenhum" : name.c_str());
    return ok;
}
// (0.9) turns one mod on (at the end of the list: the ones already on keep winning) or off; true when it changed
static bool ModAlterna(const std::string& name)
{
    gMenuDiscoGen++;
    gModErro.clear();
    const fs_m::path dir = ModLibDir() / fs_m::path(Widen(name));
    auto v = Mods::LeAtivos(ModLibDir());
    const auto it = std::find(v.begin(), v.end(), name);
    if (it != v.end()) v.erase(it);
    else
    {
        if (!NomeDeModSeguro(name)) return false;
        if (!ModTemRomfs(dir))
        {
            std::string dica;   // one level below? (zips from GitHub often come with one more folder around)
            PastaItens(dir, [&](const fs_m::directory_entry& e) { if (dica.empty() && EhPasta(e) && ModTemRomfs(e.path())) dica = Narrow(e.path().filename().wstring()); });
            if (_wcsicmp(dir.filename().c_str(), L"romfs") == 0)
                gModErro = T("Esta pasta é o próprio romfs: crie uma pasta com o nome do mod e ponha o romfs dentro dela",
                             "This folder is the romfs itself: make a folder with the mod's name and put the romfs inside it");
            else if (!dica.empty())
                gModErro = T("O romfs está um nível abaixo: mova a pasta \"", "The romfs is one level below: move the \"") + dica +
                           T("\" para a pasta de mods", "\" folder into the mods folder");
            else
                gModErro = T("Falta a pasta romfs dentro do mod (mods\\<jogo>\\NomeDoMod\\romfs\\...)",
                             "The mod has no romfs folder inside (mods\\<game>\\ModName\\romfs\\...)");
            return false;
        }
        v.push_back(name);
    }
    return Mods::GravaAtivos(ModLibDir(), v);
}
// (0.9) moves a mod that is on up (d < 0: wins over more) or down the list
static bool ModMove(const std::string& name, int d)
{
    auto v = Mods::LeAtivos(ModLibDir());
    const auto it = std::find(v.begin(), v.end(), name);
    if (it == v.end()) return false;
    const int i = (int)(it - v.begin()), j = std::clamp(i + (d < 0 ? -1 : 1), 0, (int)v.size() - 1);
    if (i == j) return false;
    std::swap(v[i], v[j]);
    gMenuDiscoGen++;
    return Mods::GravaAtivos(ModLibDir(), v);
}
static void ModReadme()
{
    std::error_code ec;
    fs_m::create_directories(ModLibDir(), ec);
    const fs_m::path r = ModLibDir() / "LEIA-ME.txt";
    std::ofstream f(r);
    f << "Mods / Mods\n\nCada mod fica numa pasta aqui dentro, com a pasta romfs\\ do mod (texturas, modelos, textos).\n"
         "Exemplo / Example: NomeDoMod\\romfs\\a\\0\\3\\2  (NÃO / NOT: romfs\\a\\0\\3\\2 direto aqui / directly here)\n"
         "Ligue quantos quiser no menu do jogo (Esc > Jogo > Mods) ou no launcher, e reinicie o jogo. Quando dois mods mudam o\n"
         "mesmo arquivo, ganha o que está mais acima na lista (ativos.txt). Nada é copiado: o jogo junta os mods com links.\n"
         "Mods de código (pasta exefs\\ ou code.ips) NÃO funcionam: o código do jogo é recompilado.\n\n"
         "Each mod is a folder in here, with the mod's romfs\\ folder (textures, models, text).\n"
         "Turn on as many as you like in the game menu (Esc > Game > Mods) or in the launcher, and restart the game. When two\n"
         "mods change the same file, the one higher on the list (ativos.txt) wins. Nothing is copied: the game links them.\n"
         "Code mods (exefs\\ folder or code.ips) do NOT work: the game's code is recompiled.\n";
}
// (0.9) builds the folder the emulator reads (before the ROM loads and before a restart)
// (23/12, the owner) said where a texture mod is turned on: the mods page and the custom textures option
static std::string AvisoModHD()
{
    return T("Mods de textura HD deixam o jogo um pouco mais pesado: usam mais memória RAM e mais da placa de vídeo.",
             "HD texture mods make the game a little heavier: they use more RAM and more of the graphics card.");
}
// a mod that is probably HD textures: its name says so, or it is over 100 MB
static bool ModPareceHD(const std::string& nome, const fs_m::path& dir)
{
    std::string n = nome;
    for (char& c : n) c = (char)tolower((unsigned char)c);
    for (const char* p : { "hd", "textur", "4k", "upscal" }) if (n.find(p) != std::string::npos) return true;
    unsigned long long tam = 0;
    std::error_code ec;
    for (fs_m::recursive_directory_iterator it(dir, fs_m::directory_options::skip_permission_denied, ec), fim; !ec && it != fim; it.increment(ec))
    {
        std::error_code e2;
        if (it->is_regular_file(e2)) tam += it->file_size(e2);
        if (tam > 100ull << 20) return true;
    }
    return false;
}
static bool gModsFalha = false;   // (24/12) the mods did not go in completely: said a little after the game opens / restarts
static Mods::Relato ModMonta(u64 tid, const char* nomeJogo)
{
    char b[32];
    snprintf(b, sizeof(b), "%016llX", (unsigned long long)tid);
    const fs_m::path act = fs_m::path(Widen(FileUtil::GetUserPath(FileUtil::UserPath::LoadDir) + "mods/" + b));
    const fs_m::path lib = fs_m::path(Widen(gDataDir + "mods\\" + std::string(nomeJogo)));
    const auto r = Mods::Monta(act, lib);
    gModsFalha = !r.ok;
    return r;
}
// Saves > Batalhas: battles counted since the counter started (the Battle module coming in), one file per game
static std::string StatsPath() { return gDataDir + "estatisticas" + (Jogos::gAtual ? Narrow(Jogos::gAtual->sufixo) : std::string()) + ".txt"; }
static long long gBattles = -1;   // (-1 = not read yet)
static void StatsLoad()
{
    gBattles = 0;
    std::ifstream f(P(StatsPath()));
    for (std::string l; std::getline(f, l);)
        if (l.rfind("batalhas=", 0) == 0) gBattles = atoll(l.c_str() + 9);
}
static void StatsSave()
{
    if (getenv("PORTE_HIDDEN") && !getenv("PORTE_ACHSAVE")) return;   // background tests keep the file as it is
    GravaInteiro(StatsPath(), "# contadores do porte\nbatalhas=" + std::to_string(gBattles) + "\n");
}
static std::string GameNameOf(int game)
{
    switch (game) { case 30: return "Sun"; case 31: return "Moon"; case 32: return "Ultra Sun"; case 33: return "Ultra Moon"; default: return "?"; }
}

// ---------------------------------------------------------------------------
// menu
// ---------------------------------------------------------------------------
struct MenuItem
{
    std::string label, value;
    std::function<void(int)> change;   // left / right
    std::function<void()> activate;    // Enter / click
    bool restart = false;              // takes effect when the game restarts
    std::string hint;
    bool header = false;               // a section title (selectable: Enter / click folds it)
    std::string sub;                   // short note under the name (accent colour): "Restart required"...
    std::string def;                   // the default value, shown in the description pane
    float bar = -1;                    // 0..1: a numeric setting (shown with < > and a bar); -1 = a list of choices
    bool collapsed = false;            // (section titles) folded
    std::vector<std::string> opts;     // the choices of a list setting (shown in a dropdown); empty = none
    int optIdx = -1;                   // which one is chosen now
    // (04/12, v0.3, Astra 7ª #01) set the choice 'idx' of the dropdown at once (instead of change() step by step:
    // the audio output reopened every device in between)
    std::function<void(int)> pick;
    // (0.5, menu A2) how it is shown: a setting row, a button, a card... (VisibleItems / DrawMenu)
    int kind = 0;            // K_Row...
    bool basic = false;      // on the tab's first view (Básico), even inside a section (the rest: behind its "Avançado" chip)
    std::string grupo;       // the "Avançado" chip it belongs to (empty: the Header before it, or Básico)
    std::string secao;       // a title over it on the first view ("VELOCIDADE"...), shown when it changes
    int estilo = 0;          // buttons: 1 = main (accent), 2 = danger (red); cards: 1 = the chosen one
    int slot = -1;           // state cards: the slot; layout cards: the layout; presets: the preset
    std::function<void()> limpa;   // (24/12) Delete / Y: nothing here any more
    int selo = 0;            // (16/12) a tag next to the name: S_Beta, S_Instavel... (0 = none)
};
// (16/12) the tags of features still being finished (drawn as a small pill next to the name, explained in the description)
enum { S_Nenhum = 0, S_Beta, S_Instavel, S_Experimental, S_Novo };
// (0.5) the kinds of things on a tab
enum { K_Row = 0, K_Action, K_Card, K_Info, K_Preset, K_Chip, K_Back, K_Title, K_Text, K_Layout, K_Hero, K_Progress, K_Slider,
       K_Novid,   // (21/12) Início: a new post on GitHub
       K_AchSum, K_Ach, K_Filtro };   // (20/12) the Conquistas tab: the summary, an achievement card, a filter pill
static double NowSec();   // (defined with the presentation code)
static void OptsArr(MenuItem& m, const char* const* names, int n, int idx)
{
    m.opts.clear();
    for (int i = 0; i < n; i++) m.opts.push_back(Tr(names[i]));
    m.optIdx = std::clamp(idx, 0, n - 1);
}
static MenuItem Header(const std::string& title)
{
    MenuItem m;
    m.label = title;
    m.header = true;
    return m;
}
// the next selectable item from 'from' going 'dir' (+1 / -1), wrapping around
static int NextSelectable(const std::vector<MenuItem>& items, int from, int dir)
{
    const int n = (int)items.size();
    if (n == 0) return 0;
    int i = from;
    for (int k = 0; k < n; k++)
    {
        i = ((i + dir) % n + n) % n;
        if (!items[i].header || items[i].activate) return i;
    }
    return from;
}
static int FirstSelectable(const std::vector<MenuItem>& items)
{
    for (int i = 0; i < (int)items.size(); i++) if (!items[i].header || items[i].activate) return i;
    return 0;
}

// (0.5) the tabs in the A2 order: Início, Gráficos, Tela, Som, Controles, Saves, Sistema, Aparência, Conquistas, Sobre
enum Page { P_Game, P_Graphics, P_Screen, P_Sound, P_Controls, P_Saves, P_System, P_Look, P_Trophies, P_About, P_Count };

struct Menu
{
    bool open = false;
    int page = P_Game, sel = 0, scroll = 0;
    int waitKey = -1;   // remapping: which button waits for a key
    int waitPad = -1;   // remapping: which button waits for a controller button
    int waitHot = -1;   // remapping: which shortcut waits for a key
    int waitCombo = -1;   // (24/12) which shortcut waits for controller buttons
    u32 combo = 0;        // the ones pressed so far
    int waitTecla = -1; // (20/12) remapping: which editor / photo mode key waits for a key
    std::vector<Rect> tabRects, itemRects, valueRects;
    std::vector<Rect> leftRects, rightRects;   // the < > buttons of numeric settings
    Rect btnRects[2] {};                       // Continue, Quit game
    float mx = -1, my = -1;                    // mouse (window pixels) for the hover look
    int hover = -1;
    int popup = -1, popSel = 0, popScroll = 0; // the open dropdown (index in the visible list), its highlighted choice
    std::vector<Rect> popRects;                // its choices on screen
    Rect popBox {};
    double openT = 0, tabT = 0, popT = 0, lastT = 0;   // animations: menu opened, tab changed, dropdown opened
    int tabDir = 0;
    float selX = 0, selY = 0, selW = 0, selH = 0;      // the selection highlight (it glides to the selected row)
    bool selInit = false;
    int sub = -1;                // (0.5) the "Avançado" group open on this tab (-1: the tab's first view)
    int selChip = -1;            // (0.5) coming back from a group: its chip gets selected
    float scrollY = 0;           // (0.5) the content scrolled, in pixels
    std::vector<Rect> navRects;  // (0.5) where each thing is (also off screen): the arrows move by place
    std::vector<Rect> barRects;  // (0.5) the bars that can be dragged with the mouse (their track, as drawn)
    int arrasto = -1;            // (0.5) the bar being dragged (index in the visible list), -1 = none
    std::string arrastoLabel;    // (its name: the list is built again at every frame)
};
static Menu gMenu;
static bool gPadHeld[B_Count] = {};   // the 3DS buttons the controller holds now (PadSet)
// (0.5, Astra F1 / F3) the menu opening or the window losing focus: every key, the touch on both windows and what the
// controller held are let go (the touch stayed pressed when the button was released over the open menu)
static void SoltaTudo();

// The menu, toasts and FPS text are changed by the main thread and drawn by the
// presentation thread: both hold this lock while they use them.
static std::recursive_mutex gUiMutex;
static std::string gToast;
static std::string gToastTitulo;   // (0.5) the word in the coloured part of the notice ("SALVO"...); empty: "AVISO"
static Uint64 gToastUntil = 0;
static void Toast(const std::string& s, Uint64 ms = 2500);
// (0.8.1, Astra V01) the title is set under the same lock as the text (the presenter read it half written)
static void ToastT(const std::string& titulo, const std::string& s, Uint64 ms = 2500)
{
    std::lock_guard<std::recursive_mutex> lk(gUiMutex);
    Toast(s, ms);
    gToastTitulo = titulo;
}
static void Toast(const std::string& s, Uint64 ms)
{
    std::lock_guard<std::recursive_mutex> lk(gUiMutex);
    if (s != gToast) PorteLog::Rel("%s aviso na tela: %s", PorteLog::RelHora().c_str(), s.c_str());
    if (s != gToast) fprintf(stderr, "aviso na tela: %s\n", s.c_str());   // (20/12: in the log too, for tests and bug reports)
    gToast = s;
    gToastTitulo.clear();
    gToastUntil = SDL_GetTicks64() + ms;
}

// (21/12) the graphics cards (placas_video.h). Relatório 222356 (notebook with Intel UHD, "slow down from time to time")
// had no word about the card in the logs: now every card is listed in the log, the one used too (in Azahar's log as
// well), the player picks it (Gráficos > Placa de vídeo; the launcher asks the first time on PCs with 2+ cards) and the
// game warns when the card is integrated / has little memory, and when the video memory in use gets near the budget.
// (test) PORTE_GPU=<index> forces a card; PORTE_TESTE_PLACA=integrada|pouca|cheia simulates the notices (nothing else).
static std::vector<PlacasVideo::Placa> gPlacas;
static int gPlacaUsada = -1;
static std::string PlacaChave(const PlacasVideo::Placa& p) { return p.temUuid ? p.Uuid() : p.nome; }
static std::string GBl(unsigned long long b)   // "7,8 GB" in Portuguese, "7.8 GB" in English (the log keeps the dot)
{
    std::string s = PlacasVideo::GB(b);
    if (Idiomas::Virgula(gCfg.lang)) for (char& c : s) if (c == '.') c = ',';
    return s;
}
static void EscolhePlacaVideo()
{
    static bool feito = false;
    if (feito) return;
    feito = true;
    gPlacas = PlacasVideo::Lista();
    fprintf(stderr, "placas de vídeo (Vulkan): %zu\n", gPlacas.size());
    for (const auto& p : gPlacas)
    {
        fprintf(stderr, "  [%d] %s | %s | driver %s | memória própria %s | %04X:%04X\n", p.indice, p.nome.c_str(), p.TipoPt(), p.Driver().c_str(),
                p.Integrada() ? "(usa a RAM)" : p.Vram() ? PlacasVideo::GB(p.Vram()).c_str() : "?", p.vendor, p.device);
        LOG_INFO(Frontend, "porte: placa [{}] {} | {} | driver {} | {}", p.indice, p.nome, p.TipoPt(), p.Driver(),
                 p.Integrada() ? std::string("usa a RAM") : PlacasVideo::GB(p.Vram()));
    }
    bool achou = false;
    int i = PlacasVideo::Escolhe(gPlacas, gCfg.placaUuid, gCfg.placaNome, &achou);
    std::string porque = achou ? "escolhida pelo jogador"
                       : gCfg.placaUuid.empty() && gCfg.placaNome.empty() ? "automática" : "a escolhida não está mais no PC: automática";
    if (const char* e = getenv("PORTE_GPU")) { i = atoi(e); porque = "PORTE_GPU"; }
    if (gPlacas.empty()) { fprintf(stderr, "placa de vídeo usada: ? (nenhuma placa Vulkan encontrada)\n"); PorteLog::Rel("Vídeo: NENHUMA placa com Vulkan encontrada"); return; }
    if (i < 0 || i >= (int)gPlacas.size()) i = 0;
    gPlacaUsada = i;
    Settings::values.physical_device.SetValue((u32)i);   // (read when the renderer is made, inside system.Load)
    const auto& p = gPlacas[i];
    fprintf(stderr, "placa de vídeo usada: %s (driver %s, %s) [%d de %zu, %s]\n", p.nome.c_str(), p.Driver().c_str(), p.TipoPt(), i,
            gPlacas.size(), porque.c_str());
    PorteLog::Rel("Vídeo: %s (driver %s, %s)", p.nome.c_str(), p.Driver().c_str(), p.TipoPt());
    LOG_INFO(Frontend, "porte: placa de vídeo usada: {} (driver {}, {}) [{} de {}, {}]", p.nome, p.Driver(), p.TipoPt(), i, gPlacas.size(), porque);
    // (test) PORTE_TESTE_PLACA=duas: a second, fake card AFTER the choice - only the menu shows it (never drawn with)
    if (const char* t = getenv("PORTE_TESTE_PLACA"); t && !strcmp(t, "duas") && PlacasVideo::Reais(gPlacas) < 2)
    {
        PlacasVideo::Placa f;
        f.indice = (int)gPlacas.size();
        f.nome = "Intel(R) UHD Graphics (teste)";
        f.vendor = 0x8086;
        f.tipo = 1;
        f.temUuid = true;
        memset(f.uuid, 0xAB, 16);
        gPlacas.push_back(f);
        fprintf(stderr, "placas de vídeo: (teste) placa falsa acrescentada só ao menu: %s\n", f.nome.c_str());
    }
}
// called from the main loop: the notice once per card (8 s after the game opens) and the memory in use every 3 s
static void AvisosPlacaVideo()
{
    // (22/12) called at every pass of the main loop: nothing here may cost anything until its time comes (reading the
    // environment and copying the card's record each pass took ~10% of the game's thread)
    static const char* const teste = getenv("PORTE_TESTE_PLACA");
    static const bool nunca = getenv("PORTE_HIDDEN") && !teste;
    if (gPlacaUsada < 0 || nunca) return;
    static double proxima = 0;
    if (CfgNow() < proxima) return;
    proxima = CfgNow() + 0.25;
    static const double inicio = CfgNow();
    static double proxUso = 0, ultimoAvisoCheia = -1e9, ultimoLogCheia = -1e9, ultimoLogUso = 0;
    const double agora = CfgNow();
    PlacasVideo::Placa p = gPlacas[gPlacaUsada];
    if (teste && !strcmp(teste, "integrada")) p.tipo = 1;
    if (teste && !strcmp(teste, "pouca")) { p.tipo = 2; p.vramDxgi = 2ull << 30; }
    static bool avisou = false;
    if (!avisou && agora - inicio > 8)
    {
        avisou = true;
        const bool pouca = p.Dedicada() && p.Vram() && p.Vram() < (3ull << 30);
        if ((p.Integrada() || pouca) && (gCfg.placaAvisada != PlacaChave(p) || teste))
        {
            const int rec = PlacasVideo::Recomendada(gPlacas);
            if (p.Integrada() && rec != gPlacaUsada && gPlacas[rec].Dedicada())
                ToastT(T("PLACA INTEGRADA", "INTEGRATED GPU"),
                       TF("O PC também tem a {1}: troque em Gráficos > Placa de vídeo",
                          "This PC also has the {1}: switch in Graphics > Graphics card", { gPlacas[rec].nome }), 12000);
            else if (p.Integrada())
                ToastT(T("PLACA INTEGRADA", "INTEGRATED GPU"),
                       TF("{1} é integrada: se ficar lento, use Resolução 1x ou 2x e 30 FPS",
                          "Looks like you are on integrated graphics ({1}). Slow? Try 1x-2x resolution and 30 FPS", { p.nome }), 12000);
            else
                ToastT(T("POUCA MEMÓRIA DE VÍDEO", "LOW VRAM"),
                       TF("A sua placa tem {1}: se travar, diminua a Resolução interna",
                          "Looks like your GPU's VRAM is low ({1}). Stutters? Lower the internal resolution", { GBl(p.Vram()) }), 12000);
            if (!teste) { gCfg.placaAvisada = PlacaChave(p); SaveConfig(); }
        }
    }
    if (agora < proxUso) return;
    proxUso = agora + 3;
    PlacasVideo::Uso u = PlacasVideo::UsoMemoria(gPlacas[gPlacaUsada]);
    if (teste && !strcmp(teste, "cheia")) { u.ok = true; u.orcamento = 2ull << 30; u.usado = u.orcamento * 95 / 100; }
    if (!u.ok) return;
    if (agora - ultimoLogUso >= 60)   // (the log: once a minute, for the reports)
    {
        ultimoLogUso = agora;
        fprintf(stderr, "memória de vídeo: %s de %s em uso (%d%%)\n", PlacasVideo::GB(u.usado).c_str(), PlacasVideo::GB(u.orcamento).c_str(), (int)(u.usado * 100 / u.orcamento));
    }
    if (u.usado * 100 >= u.orcamento * 90)
    {
        if (agora - ultimoLogCheia >= 30)
        {
            ultimoLogCheia = agora;
            fprintf(stderr, "AVISO: memória de vídeo quase cheia: %s de %s (%d%%)\n", PlacasVideo::GB(u.usado).c_str(), PlacasVideo::GB(u.orcamento).c_str(), (int)(u.usado * 100 / u.orcamento));
        }
        if (agora - ultimoAvisoCheia >= 600 && agora - inicio > 8)   // (at most every 10 minutes)
        {
            ultimoAvisoCheia = agora;
            ToastT(T("MEMÓRIA DE VÍDEO", "VRAM"),
                   TF("Quase cheia ({1} de {2}): se travar, diminua a Resolução interna",
                      "Looks like your GPU's VRAM is almost full ({1} of {2}). Lower the internal resolution", { GBl(u.usado), GBl(u.orcamento) }), 10000);
        }
    }
}

// (03/12) a newer version on GitHub: checked once, in the background, 15 s after the game starts. Found: a notice
// (9 s) and "Atualizar para ..." at the top of Sistema, which quits the game and opens the launcher (it updates)
static std::mutex gNovaMutex;
static std::string gNovaVersaoJogo;          // "v0.2-alpha" (empty: none, or not checked yet)
static std::atomic<bool> gNovaAvisar{ false };
static bool gAbrirLauncher = false;          // Sistema > Atualizar: open the launcher after quitting
static std::string NovaVersao() { std::lock_guard<std::mutex> l(gNovaMutex); return gNovaVersaoJogo; }
static bool HttpGetTexto(const std::wstring& url, std::string& out)
{
    URL_COMPONENTS u { sizeof(u) };
    wchar_t host[256] = L"", path[2048] = L"";
    u.lpszHostName = host; u.dwHostNameLength = 256;
    u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) return false;
    HINTERNET s = WinHttpOpen(L"AlolaHawaiCpp-jogo", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, 5000, 5000, 10000, 10000);
    bool ok = false;
    HINTERNET c = WinHttpConnect(s, host, u.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    if (r && WinHttpSendRequest(r, L"Accept: application/vnd.github+json\r\n", (DWORD)-1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr))
    {
        DWORD st = 0, n = sizeof(st);
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &st, &n, WINHTTP_NO_HEADER_INDEX);
        if (st == 200)
        {
            // (04/12, v0.3, Astra 6ª #34) a read error is a failure (before, a cut answer counted as a whole one)
            ok = true;
            char buf[16384];
            for (;;)
            {
                DWORD rd = 0;
                if (!WinHttpReadData(r, buf, sizeof(buf), &rd)) { ok = false; break; }
                if (rd == 0) break;
                out.append(buf, rd);
            }
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}
// (10/12, v0.6) the anonymous count moved here from the launcher (the launcher no longer sends anything): ONLY with the
// consent the launcher asks for (%APPDATA%\Pokemon Ultra Moon\telemetria.txt consentimento=1), at most once a day,
// answers to the project's Google Form - the version, which game and (0.8.1) whether it runs as 1.0 or 1.2. Nothing else
static void ContagemAnonima(const std::string& jogo, const std::string& versaoJogo)
{
    wchar_t ad[MAX_PATH * 2] = L"";
    if (!GetEnvironmentVariableW(L"APPDATA", ad, MAX_PATH * 2)) return;
    // (10/12, v0.6.1, Astra L02/L03) the consent file is written ONLY by the launcher (the player's choice); the day of
    // the last count is in a file of its own. Before, the game rewrote "consentimento=1" and could undo a "no" the
    // launcher had just saved
    const std::wstring arq = std::wstring(ad) + L"\\Pokemon Ultra Moon\\telemetria.txt";
    const std::wstring arqDia = std::wstring(ad) + L"\\Pokemon Ultra Moon\\telemetria_dia.txt";
    auto le = [&](std::string* dia) {
        bool s = false;
        std::ifstream f(arq.c_str());
        for (std::string l; std::getline(f, l);)
        {
            if (!l.empty() && l.back() == '\r') l.pop_back();
            if (l.rfind("consentimento=", 0) == 0) s = l.substr(14) == "1";
            else if (dia && l.rfind("dia=", 0) == 0) *dia = l.substr(4);   // (before 0.6.1 the day was kept here)
        }
        return s;
    };
    std::string dia;
    const bool sim = le(&dia);
    {
        std::ifstream f(arqDia.c_str());
        std::string l;
        if (std::getline(f, l)) { while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back(); dia = l; }
    }
    const char* teste = getenv("PORTE_TELE_URL");   // (test aid: another place to send to, every time)
    if (!sim) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char hoje[16];
    snprintf(hoje, sizeof(hoje), "%04u-%02u-%02u", t.wYear, t.wMonth, t.wDay);
    if (dia == hoje && !teste) return;
    { std::ofstream f(arqDia.c_str()); f << hoje << "\n"; }   // (the day of this try: at most one a day)
    if (!le(nullptr)) return;   // (read again right before sending: a "no" saved meanwhile wins)
    auto enc = [](const std::string& s) {
        std::string o;
        for (unsigned char ch : s)
        {
            if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') o += (char)ch;
            else { char b[4]; snprintf(b, sizeof(b), "%%%02X", ch); o += b; }
        }
        return o;
    };
    // (0.8.1) a third answer, "Versão do jogo": 1.0 or 1.2 (an optional question of the form: older versions that send
    // only the first two keep counting, their row just has it empty; tested 19/12)
    const std::string corpo = std::string("entry.1530753237=") + enc(PORTE_VERSAO) + "&entry.1605608381=" + enc(jogo) +
                              "&entry.1931603696=" + enc(versaoJogo);
    const std::string url8 = teste ? teste : "https://docs.google.com/forms/d/e/1FAIpQLScbcFpuaVoFVPO8xEZPCNEhJaxjqgdH2bAhaduGyH1B4rqAjQ/formResponse";
    std::thread([corpo, url = std::wstring(url8.begin(), url8.end())] {
        URL_COMPONENTS u { sizeof(u) };
        wchar_t host[256] = L"", path[2048] = L"";
        u.lpszHostName = host; u.dwHostNameLength = 256;
        u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
        DWORD status = 0;
        if (WinHttpCrackUrl(url.c_str(), 0, 0, &u))
            if (HINTERNET s = WinHttpOpen(L"AlolaHawaiCpp-jogo", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0))
            {
                WinHttpSetTimeouts(s, 3000, 3000, 3000, 3000);
                if (HINTERNET c = WinHttpConnect(s, host, u.nPort, 0))
                {
                    if (HINTERNET r = WinHttpOpenRequest(c, L"POST", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                         u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0))
                    {
                        if (WinHttpSendRequest(r, L"Content-Type: application/x-www-form-urlencoded\r\n", (DWORD)-1, (void*)corpo.data(),
                                               (DWORD)corpo.size(), (DWORD)corpo.size(), 0) && WinHttpReceiveResponse(r, nullptr))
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
        fprintf(stderr, "contagem anonima: status %lu (%s)\n", (unsigned long)status, corpo.c_str());
    }).detach();
}
static void ChecaAtualizacaoJogo()
{
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(getenv("PORTE_TESTE_ATUALIZA") ? 2 : 15));
        std::wstring api = Atualiza::kApi;
        const char* teste = getenv("PORTE_ATUALIZA_API");   // (test aid: a local server)
        if (teste) api.assign(teste, teste + strlen(teste));
        std::string js, tag, url;
        // (v0.5.0.1) the old account name first, the new one when it does not answer (atualiza.h)
        if (!HttpGetTexto(api, js) && (teste || (js.clear(), !HttpGetTexto(Atualiza::kApiNova, js)))) return;
        const std::string atual = getenv("PORTE_VERSAO_TESTE") ? getenv("PORTE_VERSAO_TESTE") : PORTE_VERSAO;   // (test aid)
        if (!Atualiza::AchaNova(js, atual, teste != nullptr, tag, url)) return;
        { std::lock_guard<std::mutex> l(gNovaMutex); gNovaVersaoJogo = tag; }
        fprintf(stderr, "atualização: %s disponível (esta é %s)\n", tag.c_str(), PORTE_VERSAO);
        gNovaAvisar = true;
    }).detach();
}

static SDL_GameController* gPad = nullptr;
// (test aid: with a virtual controller in PORTE_TESTE_ENTRADA, a real one plugged in here stays out of it)
static bool PadServe(int i)
{
    static const bool soVirtual = getenv("PORTE_TESTE_ENTRADA") && strstr(getenv("PORTE_TESTE_ENTRADA"), ":V1");
    return SDL_IsGameController(i) && (!soVirtual || SDL_JoystickIsVirtual(i));
}

// (03/12) the 3DS's motion sensor (the game parts that use it: the Poké Finder...) from the controller's own gyro /
// accelerometer (PS4 / PS5 / Switch) - Controles > Giroscópio. Right stick mode: the stick tilts the 3DS (for
// controllers without a sensor). HID reads it through the input device "engine:porte_motion" (ApplyKeys)
namespace PorteMotion
{
std::mutex m;
Common::Vec3<float> accel { 0.f, -1.f, 0.f }, gyro { 0.f, 0.f, 0.f };   // in g / degrees per second, 3DS axes
bool temSensor = false;   // the connected controller has a gyro and an accelerometer
class Device final : public Input::MotionDevice
{
public:
    std::tuple<Common::Vec3<float>, Common::Vec3<float>> GetStatus() const override
    {
        std::lock_guard<std::mutex> l(m);
        return { accel, gyro };
    }
};
class Factory final : public Input::Factory<Input::MotionDevice>
{
public:
    std::unique_ptr<Input::MotionDevice> Create(const Common::ParamPackage&) override { return std::make_unique<Device>(); }
};
}   // namespace PorteMotion

// (24/12, issue #50: "the character only moves in 8 directions") the stick pressed the four keys of the Circle Pad: any angle became one of
// 8 and any strength the full one. The Circle Pad is now this device: the stick as it is (PollPadSticks) or, with it at rest, the keys
namespace PorteAnalogico
{
std::atomic<float> x { 0.f }, y { 0.f };   // -1..1, y up, the dead zone already taken out
static void Solta() { x = 0.f; y = 0.f; }
// round dead zone: the angle never changes. The game only walks from ~65% of the way on, always at the same speed (measured 24/12): at
// the edge of our dead zone the strength is already past that - one dead zone, the menu's, not two - and it is full near the end of the way
static void Poe(float lx, float ly, float dz)
{
    const float m = std::sqrt(lx * lx + ly * ly);
    if (!(m > dz)) { Solta(); return; }
    const float k = std::min(1.f, 0.7f + 0.3f * (m - dz) / std::max(0.05f, 0.95f - dz)) / m;
    x = lx * k;
    y = -ly * k;
}
class Device final : public Input::AnalogDevice
{
public:
    explicit Device(std::unique_ptr<Input::AnalogDevice> t) : teclas(std::move(t)) {}
    std::tuple<float, float> GetStatus() const override
    {
        const float a = x, b = y;
        if (a != 0.f || b != 0.f) return { a, b };
        return teclas->GetStatus();
    }
private:
    std::unique_ptr<Input::AnalogDevice> teclas;
};
class Factory final : public Input::Factory<Input::AnalogDevice>
{
public:
    std::unique_ptr<Input::AnalogDevice> Create(const Common::ParamPackage& p) override
    {
        Common::ParamPackage t = p;
        t.Set("engine", "analog_from_button");
        return std::make_unique<Device>(Input::CreateDevice<Input::AnalogDevice>(t.Serialize()));
    }
};
}   // namespace PorteAnalogico

static std::string PageName(int p)
{
    static const char* pt[] = { "Início", "Gráficos", "Tela", "Som", "Controles", "Saves", "Sistema", "Aparência", "Conquistas", "Sobre" };
    static const char* en[] = { "Home", "Graphics", "Screen", "Sound", "Controls", "Saves", "System", "Look", "Achievements", "About" };
    return Tr(EN() ? en[p] : pt[p]);
}

static std::string HotName(int h) { return NomeTecla(gCfg.hot[h]); }
static std::string WithKey(const std::string& s, int h) { return s + " (" + HotName(h) + ")"; }
static std::string OnOff(bool b) { return b ? T("Ligado", "On") : T("Desligado", "Off"); }
static std::function<void(int)> Toggle(const std::function<bool()>& get, const std::function<void(bool)>& set)
{
    return [get, set](int) { set(!get()); };
}
template <class E>
static std::function<void(int)> Cycle(Settings::SwitchableSetting<E>& s, int count, int first = 0)
{
    return [&s, count, first](int d) {
        int v = ((int)s.GetValue() - first + d + count) % count + first;
        s.SetValue((E)v);
    };
}

// ---------------------------------------------------------------------------
// achievements, read live from the game's memory: while it runs, the Alola games keep the save blocks in RAM (the
// save file is a copy written when the player saves), so the passport stamps and the Pokédex can be read every half
// second.
// ---------------------------------------------------------------------------
// (0.9) the achievements follow the game's own story, each with a difficulty (like the PlayStation's bronze / silver /
// gold): Normal, Avançado, Lendário, and one Mestre de Alola for all the others. Read live from the game's memory:
// passport stamps (Misc), the Z-Crystals in the bag (MyItem: each trial captain / kahuna gives one), ride flags
// (EventWork), the party, the Pokédex and two records (Record). The 5 story ids of before (melemele ... campeao) stay,
// so what was unlocked is kept; the old count / Pokédex / Battle Tree ones are no longer listed.
enum AchKind
{
    AK_Selo,       // passport stamp <arg> (0 official trainer, 1-4 islands, 5 island challenge = champion)
    AK_Cristal,    // Z-Crystal item <arg> in the bag's Z-Crystal pouch
    AK_Montaria,   // ride <arg> unlocked (1 Tauros ... 5 Lapras ... 7 Charizard; 0 = the Ride Pager)
    AK_Montarias,  // all seven rides
    AK_Time,       // <arg> Pokémon in the party
    AK_Captura,    // "Pokémon caught" record >= <arg>
    AK_Parceiro,   // a starter's final form in the Pokédex (Decidueye, Incineroar, Primarina)
    AK_Lendario,   // the cover legendary in the Pokédex (Solgaleo or Lunala)
    AK_Fenda,      // "Ultra Wormhole travels" record >= <arg> (Ultra Sun / Ultra Moon)
    AK_Mestre,     // every other achievement of this game
    // (20/12) DESAFIOS (tier 4): extra, outside the 100% and the Mestre de Alola
    AK_DRelampago, // beat a trainer in less than <arg> seconds of the game's own time (battle scene start -> end)
    AK_DIntacto,   // beat a trainer with no fainted Pokémon of yours ("Own Fainted" record unchanged)
    AK_DStruggle,  // win a battle where Struggle was used ("Times Struggle used" went up)
    AK_DStatus,    // win a battle with a Pokémon of yours standing with a status (the live party, read after it)
    AK_DNiveis,    // "Levels Raised" record up <arg> since the challenge first appeared (the start kept in the file)
    AK_DRecorde,   // record <arg> >= meta (120 = the best of the three Battle Tree streaks)
    AK_DCamas,     // the 8 bed records from <arg> (Ilima, Guzma, Kiawe, Lana, Mallow, Olivia, Hapu, Lusamine) all > 0
};
struct Achievement
{
    const char* id;
    const char* pt; const char* en;
    const char* descPt; const char* descEn;
    int kind, arg, tier;   // tier: 0 Normal, 1 Avançado, 2 Lendário, 3 Mestre de Alola, 4 Desafio (extra)
    bool soUltra;          // only in Ultra Sun / Ultra Moon
    int meta = 0;          // (20/12) AK_DRecorde: the value to reach
};
static const Achievement kAch[] = {
    // Normal
    { "inicio", "Começo da jornada", "The journey begins", "Torne-se um treinador Pokémon oficial em Alola",
      "Become an official Pokémon Trainer in Alola", AK_Selo, 0, 0, false },
    { "captura1", "Primeira captura", "First catch", "Capture o seu primeiro Pokémon", "Catch your first Pokémon", AK_Captura, 1, 0, false },
    { "ilima", "Provação de Ilima", "Ilima's trial", "Vença a provação do capitão Ilima (Cristal Normalium Z)",
      "Clear Captain Ilima's trial (Normalium Z)", AK_Cristal, 807, 0, false },
    { "melemele", "Grande provação de Melemele", "Melemele grand trial", "Vença o kahuna Hala e complete as provações de Melemele",
      "Beat Kahuna Hala and complete the Melemele trials", AK_Selo, 1, 0, false },
    { "ridepager", "Ride Pager", "Ride Pager", "Ganhe o Ride Pager e chame o Tauros pela primeira vez",
      "Get the Ride Pager and call Tauros for the first time", AK_Montaria, 1, 0, false },
    { "lana", "Provação de Lana", "Lana's trial", "Vença a provação da capitã Lana (Cristal Waterium Z)",
      "Clear Captain Lana's trial (Waterium Z)", AK_Cristal, 809, 0, false },
    { "kiawe", "Provação de Kiawe", "Kiawe's trial", "Vença a provação do capitão Kiawe (Cristal Firium Z)",
      "Clear Captain Kiawe's trial (Firium Z)", AK_Cristal, 808, 0, false },
    { "mallow", "Provação de Mallow", "Mallow's trial", "Vença a provação da capitã Mallow (Cristal Grassium Z)",
      "Clear Captain Mallow's trial (Grassium Z)", AK_Cristal, 811, 0, false },
    { "time6", "Time completo", "Full team", "Tenha 6 Pokémon no seu time", "Have 6 Pokémon in your party", AK_Time, 6, 0, false },
    { "lapras", "Navegando", "Setting sail", "Libere o Lapras para navegar pelo mar", "Unlock Lapras to ride across the sea", AK_Montaria, 5, 0, false },
    // Avançado
    { "akala", "Grande provação de Akala", "Akala grand trial", "Vença a kahuna Olivia e complete as provações de Akala",
      "Beat Kahuna Olivia and complete the Akala trials", AK_Selo, 2, 1, false },
    { "sophocles", "Provação de Sophocles", "Sophocles's trial", "Vença a provação do capitão Sophocles (Cristal Electrium Z)",
      "Clear Captain Sophocles's trial (Electrium Z)", AK_Cristal, 810, 1, false },
    { "acerola", "Provação de Acerola", "Acerola's trial", "Vença a provação da capitã Acerola (Cristal Ghostium Z)",
      "Clear Captain Acerola's trial (Ghostium Z)", AK_Cristal, 820, 1, false },
    { "ulaula", "Grande provação de Ula'ula", "Ula'ula grand trial", "Vença o kahuna Nanu e complete as provações de Ula'ula",
      "Beat Kahuna Nanu and complete the Ula'ula trials", AK_Selo, 3, 1, false },
    { "parceiro", "Parceiro evoluído", "Partner evolved", "Leve o seu Pokémon inicial até a forma final",
      "Bring your starter Pokémon to its final form", AK_Parceiro, 0, 1, false },
    { "charizard", "Voando", "Taking flight", "Libere o Charizard para voar entre as ilhas", "Unlock Charizard to fly between the islands",
      AK_Montaria, 7, 1, false },
    { "montarias", "Todas as montarias", "Every ride", "Libere as sete montarias do Ride Pager", "Unlock all seven Ride Pager rides",
      AK_Montarias, 0, 1, false },
    { "mina", "Provação de Mina", "Mina's trial", "Vença a provação da capitã Mina (Cristal Fairium Z)",
      "Clear Captain Mina's trial (Fairium Z)", AK_Cristal, 824, 1, false },
    { "vastponi", "Provação do Cânion de Vast Poni", "Vast Poni Canyon trial", "Vença a provação do Cânion de Vast Poni (Cristal Dragonium Z)",
      "Clear the Vast Poni Canyon trial (Dragonium Z)", AK_Cristal, 821, 1, false },
    { "ultrafenda", "Além da ultrafenda", "Beyond the Ultra Wormhole", "Entre numa ultrafenda pela primeira vez",
      "Go through an Ultra Wormhole for the first time", AK_Fenda, 1, 1, true },
    // Lendário
    { "poni", "Grande provação de Poni", "Poni grand trial", "Vença a kahuna Hapu e complete as provações de Poni",
      "Beat Kahuna Hapu and complete the Poni trials", AK_Selo, 4, 2, false },
    { "lendario", "O lendário da capa", "The cover legend", "Capture o Pokémon lendário do seu jogo (Solgaleo ou Lunala)",
      "Catch your game's legendary Pokémon (Solgaleo or Lunala)", AK_Lendario, 0, 2, false },
    { "necrozma", "Luz de Ultra Megalópolis", "Light of Ultra Megalopolis", "Vença o Ultra Necrozma (Cristal Ultranecrozium Z)",
      "Defeat Ultra Necrozma (Ultranecrozium Z)", AK_Cristal, 929, 2, true },
    { "campeao", "Campeão de Alola", "Alola Champion", "Complete o desafio das ilhas e vença a Liga Pokémon",
      "Complete the island challenge and win the Pokémon League", AK_Selo, 5, 2, false },
    // Mestre de Alola
    { "mestre", "Mestre de Alola", "Alola Master", "Desbloqueie todas as outras conquistas deste jogo",
      "Unlock every other achievement of this game", AK_Mestre, 0, 3, false },
    // (20/12) Desafios: optional, outside the 100% (the ids start with "d_")
    { "d_relampago", "Relâmpago", "Lightning fast", "Vença uma batalha contra um treinador em menos de 50 segundos",
      "Beat a trainer in less than 50 seconds", AK_DRelampago, 50, 4, false },
    { "d_intacto", "Sem um arranhão", "Not a scratch", "Vença um treinador sem nenhum Pokémon seu desmaiar",
      "Beat a trainer without any of your Pokémon fainting", AK_DIntacto, 0, 4, false },
    { "d_struggle", "Na raça", "Against all odds", "Vença uma batalha usando Struggle", "Win a battle using Struggle", AK_DStruggle, 0, 4, false },
    { "d_status", "Vencendo no sufoco", "Winning while hurting",
      "Vença uma batalha com um Pokémon seu envenenado, queimado, paralisado, dormindo ou congelado",
      "Win a battle with one of your Pokémon poisoned, burned, paralyzed, asleep or frozen", AK_DStatus, 0, 4, false },
    { "d_niveis", "Treinador dedicado", "Dedicated trainer", "Suba 50 níveis nos seus Pokémon (contados desde que o desafio apareceu)",
      "Raise your Pokémon 50 levels (counted since the challenge appeared)", AK_DNiveis, 50, 4, false },
    { "d_brilho", "Brilhou!", "Shiny!", "Encontre um Pokémon brilhante (shiny)", "Encounter a shiny Pokémon", AK_DRecorde, 127, 4, false, 1 },
    { "d_camas", "Turnê das camas", "Bed tour", "Deite na cama de Ilima, Guzma, Kiawe, Lana, Mallow, Olivia, Hapu e Lusamine",
      "Lie down in the beds of Ilima, Guzma, Kiawe, Lana, Mallow, Olivia, Hapu and Lusamine", AK_DCamas, 145, 4, false },
    { "d_pirueta", "Rei da pirueta", "Pirouette king", "Dê 100 piruetas no Festival Plaza", "Twirl 100 times in Festival Plaza", AK_DRecorde, 51, 4, false, 100 },
    { "d_malasada", "Fã de malasada", "Malasada fan", "Coma 10 vezes na loja de malasadas", "Eat 10 times at the Malasada Shop", AK_DRecorde, 139, 4, false, 10 },
    { "d_torre", "Torre de Batalha", "Battle Tree", "Faça uma sequência de 20 vitórias na Torre de Batalha",
      "Win 20 battles in a row at the Battle Tree", AK_DRecorde, 120, 4, false, 20 },
    { "d_surf", "Rei do Mantine Surf", "Mantine Surf king", "Faça 3.000 BP numa rodada de Mantine Surf",
      "Score 3,000 BP in one Mantine Surf run", AK_DRecorde, 198, 4, true, 3000 },
    { "d_fenda", "Viajante das fendas", "Wormhole voyager", "Viaje 3.000 anos-luz ou mais num Ultra Wormhole",
      "Travel 3,000 light-years or more in an Ultra Wormhole", AK_DRecorde, 197, 4, true, 3000 },
};
constexpr int kAchCount = (int)std::size(kAch);
static bool AchDesafio(int i) { return kAch[i].tier == 4; }   // (20/12) outside the 100% and the Mestre de Alola
static int AchTier(int i) { return kAch[std::clamp(i, 0, kAchCount - 1)].tier; }
static Color AchTierColor(int i, bool dark = false)
{
    static const Color c[5][2] = { { { 0.85f, 0.55f, 0.30f, 1 }, { 0.56f, 0.33f, 0.15f, 1 } },     // Normal: bronze
                                   { { 0.86f, 0.88f, 0.92f, 1 }, { 0.55f, 0.58f, 0.65f, 1 } },     // Avançado: silver
                                   { { 0.98f, 0.77f, 0.20f, 1 }, { 0.76f, 0.53f, 0.08f, 1 } },     // Lendário: gold
                                   { { 0.72f, 0.86f, 0.98f, 1 }, { 0.42f, 0.50f, 0.78f, 1 } },     // Mestre: platinum
                                   { { 0.94f, 0.36f, 0.47f, 1 }, { 0.68f, 0.11f, 0.26f, 1 } } };   // Desafio: ruby
    return c[std::clamp(AchTier(i), 0, 4)][dark ? 1 : 0];
}
static std::string AchTierNameOf(int tier)
{
    switch (tier)
    {
    case 0: return T("Normal", "Normal");
    case 1: return T("Avançado", "Advanced");
    case 2: return T("Lendário", "Legendary");
    case 4: return T("Desafio", "Challenge");
    default: return T("Mestre de Alola", "Alola Master");
    }
}
static std::string AchTierName(int i) { return AchTierNameOf(AchTier(i)); }
#include "conquista_som.h"   // (0.9) the sound of each difficulty (built-in, or a .wav of your own)

// where the blocks are in the game's memory: the trainer block (MyStatus) is looked for in FCRAM (physical memory)
// and the others sit at fixed distances from it (measured with PORTE_DUMPRAMAT on Ultra Moon and Sun: in memory the
// blocks follow each other with small headers, not at the file's offsets). The two families differ only by the
// UnionPokemon block (0x104 / 0x30C bytes) between the Pokédex and Misc.
// (0.9) measured the same way on 19/12 (every block of the save file looked for in a FCRAM copy and found at 100%, on
// Ultra Moon and Sun; script achar_blocos.py in estudo/conquistas_09): the bag (MyItem) sits BEFORE the trainer,
// the party right after it, EventWork after the party, the records far ahead. Z-Crystal pouch and ride flags from
// PKHeX (PlayerBag7*, flags_sm / flags_usum: Ride Pager + 7 rides), records list from PKHeX's Records.cs
struct AlolaMem
{
    u32 zukanRel, miscRel; int species;
    u32 itemBack;            // the bag: this far BEFORE the trainer block
    u32 zOff; int zSlots;    // the Z-Crystal pouch inside the bag (u32 per slot: item = low 10 bits)
    u32 partyRel, eventRel;  // the party (count byte at +0x618), EventWork (flags from +0x7D0)
    int rideFlag;            // the Ride Pager flag (the 7 rides follow it)
    u32 recordRel;           // the records: 100 x s32, then 100 x u16
    bool ultra;
};
static const AlolaMem kMemSM { 0x14F0, 0x27EC, 802, 0xE9C, 0xD68, 30, 0xCC, 0x6EC, 3113, 0x66E68, false };
static const AlolaMem kMemUSUM { 0x14F0, 0x29F4, 807, 0xEE4, 0xD70, 35, 0xCC, 0x6EC, 4073, 0x67230, true };
static const AlolaMem* MemOfTitle(u32 title)
{
    if (title == 0x00164800 || title == 0x00175E00) return &kMemSM;     // Sun, Moon
    if (title == 0x001B5000 || title == 0x001B5100) return &kMemUSUM;   // Ultra Sun, Ultra Moon
    return nullptr;
}
static const u32 kAchKnownMy[] = { 0x3012818, 0x30D67D0 };   // where it was: Ultra Moon, Sun (tried before a scan)

struct AchState
{
    std::map<std::string, long long> got;   // id -> when it was unlocked (time_t)
    bool loaded = false;
    bool live = false;                      // reading the game's memory right now
    u32 my = ~0u;                           // trainer block: offset in FCRAM (~0 = not found yet)
    int stamps = -1, caught = -1;
    // (0.9) what the achievements read, live
    std::bitset<1024> cristais;             // Z-Crystal items in the bag
    int rides = 0;                          // bit 0 = Ride Pager, 1..7 = the rides
    int party = 0, capturas = 0, fendas = 0;
    bool parceiro = false, lendario = false, ultra = false;
    std::vector<int> queue;                 // unlocked, waiting to be shown
    int showing = -1;                       // the one on screen (kAchCount = "several at once")
    int several = 0;
    Uint64 showSince = 0;
    Uint64 nextRead = 0, nextScan = 0;
    size_t scanPos = 0;   // (12/12) a varredura da FCRAM em pedaços: onde a passada atual parou
    long long recs[200] = {};   // (20/12) the records (Record block), -1 = not readable
    bool recsOk = false;
};
static AchState gAch;   // the lists are read by the presenter thread: gUiMutex

static std::string AchPath() { return gDataDir + "conquistas" + (Jogos::gAtual ? Narrow(Jogos::gAtual->sufixo) : std::string()) + ".txt"; }
static std::string AchPicDir() { return gDataDir + "conquistas/"; }

// pictures chosen by the player: conquistas/<id>.png, fitted into 128 x 128 cells
static std::vector<u8> gAchPics;   // the picture atlas: achievements (top) + (0.5) the save states' miniatures
static bool gAchHasPic[kAchCount] = {};
static void AchLoadPics()
{
    CreateDirectoryW(Widen(AchPicDir()).c_str(), nullptr);
    {
        const std::string readme = AchPicDir() + "LEIA-ME.txt";
        if (!FileUtil::Exists(readme))
        {
            std::ofstream f(P(readme));
            f << "Imagens das conquistas / Achievement pictures\n\n"
                 "Coloque aqui uma imagem PNG com o nome da conquista para usar no lugar do emblema.\n"
                 "Put a PNG named after the achievement here to use it instead of the emblem.\n"
                 "(vale ao abrir o jogo de novo / takes effect the next time the game opens)\n\n";
            for (int i = 0; i < kAchCount; i++) f << kAch[i].id << ".png   " << kAch[i].pt << " / " << kAch[i].en << "\n";
        }
    }
    const int W = Porte::kPicsW, C = Porte::kPicCell, per = W / C;
    gAchPics.assign((size_t)W * W * 4, 0);
    Frontend::ImageInterface img;
    for (int i = 0; i < kAchCount && i < per * (Porte::kMiniY / C); i++)   // (the bottom half: the states' miniatures)
    {
        std::ifstream f(P(AchPicDir() + kAch[i].id + ".png"), std::ios::binary);
        if (!f) continue;
        std::vector<u8> png((std::istreambuf_iterator<char>(f)), {}), px;
        u32 w = 0, h = 0;
        if (png.empty() || !img.DecodePNG(px, w, h, png) || !w || !h) { fprintf(stderr, "conquistas: imagem invalida: %s.png\n", kAch[i].id); continue; }
        // fit (keep the shape), centred; box filter when shrinking
        const float sc = std::min((float)C / w, (float)C / h);
        const int dw = std::max(1, (int)(w * sc)), dh = std::max(1, (int)(h * sc)), ox = (C - dw) / 2, oy = (C - dh) / 2;
        const int cx = (i % per) * C, cy = (i / per) * C;
        for (int y = 0; y < dh; y++)
            for (int x = 0; x < dw; x++)
            {
                const u32 x0 = (u32)(x / sc), x1 = std::max(x0 + 1, std::min(w, (u32)((x + 1) / sc)));
                const u32 y0 = (u32)(y / sc), y1 = std::max(y0 + 1, std::min(h, (u32)((y + 1) / sc)));
                u32 acc[4] = {}, n = 0;
                for (u32 yy = y0; yy < y1 && yy < h; yy++)
                    for (u32 xx = x0; xx < x1 && xx < w; xx++, n++)
                        for (int k = 0; k < 4; k++) acc[k] += px[((size_t)yy * w + xx) * 4 + k];
                u8* d = &gAchPics[((size_t)(cy + oy + y) * W + cx + ox + x) * 4];
                for (int k = 0; k < 4; k++) d[k] = n ? (u8)(acc[k] / n) : 0;
            }
        gAchHasPic[i] = true;
        fprintf(stderr, "conquistas: imagem de %s (%ux%u)\n", kAch[i].id, w, h);
    }
    Porte::gPics = gAchPics.data();
}

// gym badge colours (the type of each gym, in order)
static const Color kAchGym[8] = {
    { 0.60f, 0.76f, 0.20f, 1 },   // bug
    { 0.72f, 0.58f, 0.36f, 1 },   // rock
    { 0.86f, 0.36f, 0.24f, 1 },   // fighting
    { 0.30f, 0.74f, 0.36f, 1 },   // grass
    { 0.98f, 0.84f, 0.18f, 1 },   // electric
    { 0.96f, 0.56f, 0.82f, 1 },   // fairy
    { 0.90f, 0.36f, 0.62f, 1 },   // psychic
    { 0.56f, 0.86f, 0.96f, 1 },   // ice
};

// the emblem of an achievement in a square (x, y, s); grey when locked
static void AchIconDraw(int i, bool locked, float x, float y, float s, float alpha)
{
    if (i < 0 || i >= kAchCount) return;
    if (gAchHasPic[i])
    {
        const int per = Porte::kPicsW / Porte::kPicCell;
        const float c = (float)Porte::kPicCell / Porte::kPicsW;
        const float u0 = (i % per) * c, v0 = (i / per) * c;
        gUi.shape = locked ? 1.f : 0.f;
        Quad({ x, y, s, s }, 4, { 1, 1, 1, alpha }, u0, v0, u0 + c, v0 + c);
        return;
    }
    const Achievement& a = kAch[i];
    auto grey = [&](Color c) {
        if (!locked) return Color { c.r, c.g, c.b, alpha };
        const float l = (c.r * 0.3f + c.g * 0.59f + c.b * 0.11f) * 0.55f;
        return Color { l, l, l + 0.02f, alpha };
    };
    const Color main = grey(AchTierColor(i)), dark = grey(AchTierColor(i, true));
    const Color mark = grey({ AchTierColor(i, true).r * 0.55f, AchTierColor(i, true).g * 0.55f, AchTierColor(i, true).b * 0.55f, 1 });
    // the cup: handles, bowl, stem, base
    RoundRect({ x + s * 0.04f, y + s * 0.08f, s * 0.26f, s * 0.32f }, s * 0.13f, dark);
    RoundRect({ x + s * 0.70f, y + s * 0.08f, s * 0.26f, s * 0.32f }, s * 0.13f, dark);
    RoundRect({ x + s * 0.17f, y, s * 0.66f, s * 0.58f }, s * 0.25f, main);
    FillRect({ x + s * 0.17f, y, s * 0.66f, s * 0.18f }, main);
    FillRect({ x + s * 0.24f, y + s * 0.05f, s * 0.08f, s * 0.36f }, Color { 1, 1, 1, (locked ? 0.10f : 0.35f) * alpha });   // shine
    FillRect({ x + s * 0.43f, y + s * 0.56f, s * 0.14f, s * 0.18f }, dark);
    RoundRect({ x + s * 0.22f, y + s * 0.74f, s * 0.56f, s * 0.22f }, s * 0.06f, main);
    FillRect({ x + s * 0.22f, y + s * 0.86f, s * 0.56f, s * 0.04f }, dark);
    // (0.9) what it is, on the bowl: the island number (grand trials), "Z" (a trial's Z-Crystal), a star (rides, the
    // partner, the first steps), a number (party, first catch), a crown (champion, the legend, the master)
    const float bx = x + s * 0.30f, by = y + s * 0.07f, bw = s * 0.40f;
    auto shape = [&](int id, const Rect& r, Color c) { gUi.shape = (float)id; Quad(r, 3, c); };
    auto letra = [&](const std::string& n) {
        const float ls = Fit(n, s * 0.40f, bw);
        Text(n, x + s / 2, y + s * 0.27f - ls * 0.54f, ls, mark, 1);
    };
    auto estrela = [&] { shape(4, { bx, by, bw, bw }, mark); };
    auto coroa = [&] {
        const float cw = bw, cx = bx, cy = by + bw * 0.62f;
        for (int k = 0; k < 3; k++)
        {
            const float tw = cw * 0.46f, tx = cx + k * (cw - tw) / 2, th = k == 1 ? bw * 0.5f : bw * 0.4f;
            shape(5, { tx, cy - th + bw * 0.06f, tw, th }, mark);
        }
        FillRect({ cx, cy, cw, bw * 0.16f }, mark);
    };
    switch (a.kind)
    {
    case AK_Selo: if (a.arg >= 1 && a.arg <= 4) letra(std::to_string(a.arg)); else if (a.arg == 5) coroa(); else estrela(); break;
    case AK_Cristal: if (a.tier >= 2) coroa(); else letra("Z"); break;
    case AK_Time: letra(std::to_string(a.arg)); break;
    case AK_Captura: letra("1"); break;
    case AK_Fenda: letra("U"); break;
    case AK_Lendario: case AK_Mestre: coroa(); break;
    case AK_DRelampago: letra("50"); break;                 // (20/12) the challenges
    case AK_DIntacto: letra("0"); break;
    case AK_DStruggle: letra("!"); break;
    case AK_DStatus: letra("+"); break;
    case AK_DNiveis: letra("50"); break;
    case AK_DCamas: letra("8"); break;
    case AK_DRecorde: if (a.arg == 127) estrela(); else if (a.arg == 197) letra("U"); else letra(std::to_string(a.meta >= 1000 ? a.meta / 1000 : a.meta) + (a.meta >= 1000 ? "k" : "")); break;
    default: estrela(); break;   // rides, the partner
    }
}

// (0.9) Ultra-only achievements count only in Ultra Sun / Ultra Moon
static bool AchUltra() { const AlolaMem* M = MemOfTitle((u32)(gProgramId & 0xFFFFFFFF)); return M && M->ultra; }
static bool AchAplica(int i) { return !kAch[i].soUltra || AchUltra(); }
static std::string AchName(int i) { return Tr(EN() ? kAch[i].en : kAch[i].pt); }
static std::string AchDesc(int i) { return Tr(EN() ? kAch[i].descEn : kAch[i].descPt); }

static void AchLoad()
{
    std::lock_guard<std::recursive_mutex> lk(gUiMutex);
    gAch.loaded = true;
    if (!getenv("PORTE_HIDDEN") || getenv("PORTE_ACH_SOM")) AchSom::PreparaTodos(gDataDir);   // (0.9) the sounds, in the background
    std::ifstream f(P(AchPath()));
    for (std::string line; std::getline(f, line);)
        if (auto eq = line.find('='); eq != std::string::npos && line[0] != '#')
            gAch.got[line.substr(0, eq)] = atoll(line.c_str() + eq + 1);
}
static void AchSave()
{
    if (getenv("PORTE_HIDDEN") && !getenv("PORTE_ACHSAVE")) return;   // background tests keep the file as it is
    std::ostringstream f;
    f << "# conquistas desbloqueadas: id=data (segundos desde 1970)\n";
    for (auto& [id, t] : gAch.got) f << id << "=" << t << "\n";
    GravaInteiro(AchPath(), f.str());
}

// is there a trainer block at FCRAM offset 'off'? (game 30..33, a name, money that makes sense; same trainer ID and
// name as the save file when there is one)
static bool AchCheckTrainer(const u8* fc, size_t fcSize, u32 off, const AlolaMem& M, const std::vector<u8>& file)
{
    if ((size_t)off + M.miscRel + 0x10 > fcSize || (size_t)off + M.zukanRel + 0x88 + 0x80 > fcSize) return false;
    const u8* b = fc + off;
    if (b[4] < 30 || b[4] > 33) return false;
    const u16 c0 = b[0x38] | (b[0x39] << 8);
    if (c0 == 0 || c0 == 0xFFFF) return false;
    const u8* m = b + M.miscRel;
    const u32 money = m[4] | (m[5] << 8) | (m[6] << 16) | ((u32)m[7] << 24);
    if (money > 9999999) return false;
    if (const SaveLayout* L = LayoutOfFile(file.size()))
        return memcmp(b, &file[L->my], 4) == 0 && memcmp(b + 0x38, &file[L->my + 0x38], 26) == 0;
    return true;
}

static void AchUnlock(const std::vector<int>& now, bool quiet)
{
    std::lock_guard<std::recursive_mutex> lk(gUiMutex);
    const long long t = (long long)std::time(nullptr);
    for (int i : now) gAch.got[kAch[i].id] = t;
    AchSave();
    if (quiet)   // one card: "N achievements" (and the Mestre de Alola's celebration, when it came in the batch)
    {
        gAch.several = (int)now.size();
        gAch.queue.push_back(kAchCount);
        for (int i : now) if (kAch[i].kind == AK_Mestre) gAch.queue.push_back(i);
    }
    else gAch.queue.insert(gAch.queue.end(), now.begin(), now.end());
    for (int i : now) fprintf(stderr, "conquista: %s (t=%.1f)\n", kAch[i].id, SDL_GetTicks64() / 1000.0);
}

static bool gInBattle = false;   // (the battle scene: set by the scene detector in the main loop)
// (20/12) a battle that ended, waiting for the live party to be read (AchVarre)
struct DesafioBatalha
{
    bool pendente = false;
    Uint64 lerEm = 0, duracao = 0;
    bool treinador = false;
    long long derrotados = 0, struggle = 0, desmaiados = 0;
    u32 ec[6] = {};
    int n = 0;
};
static DesafioBatalha gDesafio;
// (20/12) the LIVE party after a battle: every Pokémon is an object in memory whose main part (0xE8 bytes, encrypted like
// in the save) starts with its encryption constant and whose battle part (status, level, HP: 0x1C bytes, the same
// LCG restarted) sits 0x158 bytes later. The game keeps several copies (the party, the battle's, a snapshot of before
// the battle): for each Pokémon the most common reading wins. FCRAM is gone through 8 MB per pass of the main loop
// (no thread: a state load replaces the memory), then the battle challenges are decided
static void AchVarre(Core::System& system)
{
    struct Leitura { u32 st; u16 hp, hpMax; int nv; };
    static bool ativa = false;
    static size_t pos = 0, tam = 0;
    static const u8* base = nullptr;
    static Uint64 t0 = 0;
    static std::vector<Leitura> lidas[6];
    if (!gDesafio.pendente) return;
    if (!ativa)
    {
        if (SDL_GetTicks64() < gDesafio.lerEm) return;
        if (!system.IsPoweredOn() || !gDesafio.n) { gDesafio.pendente = false; return; }
        base = system.Memory().GetFCRAMPointer(0);
        tam = Core::g_porte_modo_3ds ? Memory::FCRAM_N3DS_SIZE : Memory::FCRAM_SIZE;
        pos = 0;
        for (auto& v : lidas) v.clear();
        t0 = SDL_GetTicks64();
        ativa = true;
    }
    if (!base || !system.IsPoweredOn() || system.Memory().GetFCRAMPointer(0) != base)   // (a state was loaded meanwhile)
    {
        ativa = false;
        gDesafio.pendente = false;
        fprintf(stderr, "conquistas: leitura do time cancelada (a memória mudou)\n");
        return;
    }
    const size_t limite = tam - 0x174, fim = std::min(limite, pos + ((size_t)8 << 20));
    for (size_t o = pos; o < fim; o += 4)
    {
        u32 v;
        memcpy(&v, base + o, 4);
        int k = -1;
        for (int q = 0; q < gDesafio.n; q++) if (v == gDesafio.ec[q]) { k = q; break; }
        if (k < 0) continue;
        u16 chk, soma = 0;
        memcpy(&chk, base + o + 6, 2);
        u32 sd = v;
        for (int i = 8; i < 0xE8; i += 2) { sd = sd * 0x41C64E6Du + 0x6073u; u16 w; memcpy(&w, base + o + i, 2); soma = (u16)(soma + (w ^ (u16)(sd >> 16))); }
        if (soma != chk) continue;
        u16 c[6];
        sd = v;
        for (int i = 0; i < 6; i++) { sd = sd * 0x41C64E6Du + 0x6073u; u16 w; memcpy(&w, base + o + 0x158 + i * 2, 2); c[i] = w ^ (u16)(sd >> 16); }
        const int nv = c[2] & 0xFF;
        // (22/12) + the HP a Pokémon can have and a real status: a copy whose battle part was already reused read "30972/34182"
        if (nv < 1 || nv > 100 || !c[5] || c[5] > 999 || c[4] > c[5] || c[1] || c[0] > 0xFF) continue;
        lidas[k].push_back({ (u32)c[0] | ((u32)c[1] << 16), c[4], c[5], nv });
    }
    pos = fim;
    if (pos < limite) return;
    ativa = false;
    gDesafio.pendente = false;
    int lidos = 0, ajustados = 0, caidos = 0;
    bool vivo = false, comStatus = false;
    std::string t;
    for (int k = 0; k < gDesafio.n; k++)
    {
        if (lidas[k].empty()) { t += " [?]"; continue; }
        const Leitura* melhor = nullptr;
        int votos = 0;
        for (const Leitura& a : lidas[k])
        {
            int c = 0;
            for (const Leitura& b : lidas[k]) c += a.st == b.st && a.hp == b.hp;
            if (c > votos) { votos = c; melhor = &a; }
        }
        lidos++;
        vivo = vivo || melhor->hp > 0;
        caidos += melhor->hp == 0;
        for (const Leitura& a : lidas[k])
            if (a.nv != melhor->nv && (a.nv == 30 || a.nv == 50)) { ajustados++; break; }
        comStatus = comStatus || (melhor->st != 0 && melhor->hp > 0);
        char b[64];
        snprintf(b, sizeof(b), " [hp %u/%u st %X, %d de %d cópias]", melhor->hp, melhor->hpMax, melhor->st, votos, (int)lidas[k].size());
        t += b;
        if (getenv("PORTE_ACH_COPIAS")) for (const Leitura& a : lidas[k]) t += " {nv " + std::to_string(a.nv) + " hp " + std::to_string(a.hp) + "/" + std::to_string(a.hpMax) + "}";
    }
    // (22/12) a LOST Battle Royal counted as a win: the Battle Royal, the Battle Tree and the like give the team back healed, so
    // "someone is alive" says nothing there. They leave copies of the Pokémon taken along at the level of the rules (30 / 50):
    // with those, the battle does not count for the challenges (a Battle Royal even ends with the others' Pokémon defeated,
    // whoever won). Without them (a team already at level 50; a blackout): 3 or more fainted, or the whole team, and nobody
    // down now = healed after a defeat
    const bool curado = gDesafio.desmaiados >= std::min(3, gDesafio.n) && caidos == 0 && lidos > 0;
    const bool venceu = gDesafio.derrotados > 0 && (lidos == 0 || vivo) && ajustados < 2 && !curado;
    std::vector<int> ganhou;
    auto marca = [&](int kind) {
        for (int i = 0; i < kAchCount; i++)
            if (kAch[i].kind == kind && AchAplica(i) && !gAch.got.count(kAch[i].id)) ganhou.push_back(i);
    };
    if (venceu && gDesafio.treinador && gDesafio.duracao < 50000) marca(AK_DRelampago);
    if (venceu && gDesafio.treinador && gDesafio.desmaiados == 0) marca(AK_DIntacto);
    if (venceu && gDesafio.struggle > 0) marca(AK_DStruggle);
    if (venceu && comStatus) marca(AK_DStatus);
    fprintf(stderr, "conquistas: desafios da batalha (%.2f s de leitura): %s, time vivo lido %d/%d:%s\n", (SDL_GetTicks64() - t0) / 1000.0,
            venceu ? "VENCEU" : ajustados >= 2 ? "nível ajustado (não vale)" : curado ? "não venceu (time curado depois)" : "não venceu", lidos, gDesafio.n, t.c_str());
    if (!ganhou.empty()) AchUnlock(ganhou, false);
}
// main thread, every pass of the loop
static void AchTick(Core::System& system)
{
    const Uint64 now = SDL_GetTicks64();
    AchVarre(system);   // (20/12) a battle that ended: the live party, a piece per pass
    if (now < gAch.nextRead) return;
    gAch.nextRead = now + 500;
    // (20/12) in the log when the live reading starts / stops (the tab shows no progress while it is off): at every return
    static int antes = -1;
    struct Avisa { ~Avisa() { if ((int)gAch.live != antes) { antes = gAch.live; fprintf(stderr, "conquistas: leitura ao vivo %s (time %d)\n", gAch.live ? "ligada" : "desligada", gAch.party); } } } avisa;
    const AlolaMem* M = MemOfTitle((u32)(gProgramId & 0xFFFFFFFF));
    if (!system.IsPoweredOn() || !M) { gAch.live = false; return; }
    if (!gAch.loaded) AchLoad();
    auto& mem = system.Memory();
    const u8* fc = mem.GetFCRAMPointer(0);
    const size_t fcSize = Core::g_porte_modo_3ds ? Memory::FCRAM_N3DS_SIZE : Memory::FCRAM_SIZE;
    if (!fc) return;

    // (12/12) o arquivo do save era relido inteiro do disco a cada 0,5 s: agora só quando a data ou o tamanho mudam
    static std::vector<u8> file;
    {
        static std::filesystem::file_time_type lastT{};
        static uintmax_t lastSize = ~(uintmax_t)0;
        std::error_code ec;
        const auto p = P(GameSavePath());
        const auto t = std::filesystem::last_write_time(p, ec);
        const uintmax_t sz = ec ? 0 : std::filesystem::file_size(p, ec);
        if (ec) file.clear();
        else if (t != lastT || sz != lastSize)
        {
            lastT = t;
            lastSize = sz;
            std::ifstream f(p, std::ios::binary);
            file.assign(std::istreambuf_iterator<char>(f), {});
        }
    }
    if (gAch.my == ~0u || !AchCheckTrainer(fc, fcSize, gAch.my, *M, file))
    {
        gAch.live = false;
        gAch.my = ~0u;
        for (u32 k : kAchKnownMy)
            if (AchCheckTrainer(fc, fcSize, k, *M, file)) { gAch.my = k; break; }
        const SaveLayout* L = LayoutOfFile(file.size());
        if (gAch.my == ~0u && L && now >= gAch.nextScan && file.size() >= L->my + 4)
        {
            // not where it was: look for the save file's trainer (ID + name) in FCRAM.
            // (12/12) era a FCRAM INTEIRA (256 MB) de uma vez a cada 10 s, na thread do jogo: ~170 ms parado, de 10 em 10 s,
            // na abertura da história / save novo (o treinador ainda não existe na memória e a busca nunca acha). Agora em
            // pedaços de 4 MB por leitura (a cada 0,5 s, ~1-3 ms cada); uma passada inteira sem achar = espera 10 s
            u32 key;
            memcpy(&key, &file[L->my], 4);
            constexpr size_t kChunk = 4u << 20;
            const size_t end = std::min(fcSize > 0x100 ? fcSize - 0x100 : 0, gAch.scanPos + kChunk);
            for (size_t o = gAch.scanPos; o < end && gAch.my == ~0u; o += 4)
            {
                u32 v;
                memcpy(&v, fc + o, 4);
                if (v == key && AchCheckTrainer(fc, fcSize, (u32)o, *M, file)) gAch.my = (u32)o;
            }
            gAch.scanPos = end;
            if (gAch.my != ~0u) { fprintf(stderr, "conquistas: treinador achado na FCRAM +%07X\n", (unsigned)gAch.my); gAch.scanPos = 0; }
            else if (end + 0x100 >= fcSize) { gAch.scanPos = 0; gAch.nextScan = now + 10000; }   // (passada inteira: espera)
        }
        if (gAch.my == ~0u) return;
    }

    u8* misc = mem.GetFCRAMPointer(gAch.my + M->miscRel);
    // testing aid: PORTE_ACHTEST=A,B takes the champion stamp out of the game's memory at A seconds and gives it back
    // at B (the card must show up only then: the reading is live)
    if (const char* at = getenv("PORTE_ACHTEST"))
    {
        static int step = 0;
        const double t = now / 1000.0, a = atof(at), b = strchr(at, ',') ? atof(strchr(at, ',') + 1) : a + 4;
        if (step == 0 && t >= a) { misc[9] &= ~0x02; step = 1; fprintf(stderr, "teste: selo de campeão tirado da memoria (t=%.1f)\n", t); }
        if (step == 1 && t >= b) { misc[9] |= 0x02; step = 2; fprintf(stderr, "teste: selo de campeão devolvido (t=%.1f)\n", t); }
    }
    const int stamps = PassportStamps(misc[8] | (misc[9] << 8) | (misc[10] << 16) | ((u32)misc[11] << 24));
    const int caught = CountBits(fc + gAch.my + M->zukanRel + 0x88, M->species);

    // (0.9) the rest of what the achievements read. Every read is checked for sense first: a block in an unexpected
    // place (another version) unlocks nothing instead of something wrong
    auto dentro = [&](u64 off, u64 n) { return off + n <= fcSize; };
    std::bitset<1024> cris;
    if (gAch.my >= M->itemBack && dentro((u64)gAch.my - M->itemBack + M->zOff, (u64)M->zSlots * 4))
    {
        const u8* z = fc + gAch.my - M->itemBack + M->zOff;
        bool ok = true;
        for (int k = 0; k < M->zSlots && ok; k++)
        {
            u32 v;
            memcpy(&v, z + k * 4, 4);
            const u32 item = v & 0x3FF;
            if (!item) continue;
            ok = (item >= 776 && item <= 836) || (item >= 921 && item <= 932);   // (only Z-Crystals live in this pouch)
            if (ok) cris.set(item);
        }
        if (!ok) cris.reset();
    }
    int party = 0;
    if (dentro((u64)gAch.my + M->partyRel + 0x618, 1)) party = fc[gAch.my + M->partyRel + 0x618];
    if (party > 6) party = 0;
    int rides = 0;
    const u64 flags = (u64)gAch.my + M->eventRel + 0x7D0;
    if (dentro(flags + ((M->rideFlag + 7) >> 3), 1))
        for (int k = 0; k < 8; k++)
        {
            const int f = M->rideFlag + k;
            if ((fc[flags + (f >> 3)] >> (f & 7)) & 1) rides |= 1 << k;
        }
    auto record = [&](int i) -> long long {
        const u64 base = (u64)gAch.my + M->recordRel;
        if (i < 100) { if (!dentro(base + i * 4, 4)) return -1; s32 v; memcpy(&v, fc + base + i * 4, 4); return v; }
        const u64 o = base + 400 + (u64)(i - 100) * 2;
        if (!dentro(o, 2)) return -1;
        u16 v;
        memcpy(&v, fc + o, 2);
        return v;
    };
    // (the records make sense: steps, saves and catches are never negative or absurd)
    const bool recOk = record(0) >= 0 && record(0) <= 999999999 && record(1) >= 0 && record(1) < 1000000 && record(6) >= 0 && record(6) <= 999999;
    // (20/12) DESAFIOS de batalha: the records of before the battle (a snapshot from ~2.5 s before the battle scene: the
    // battle counters go up while it starts) against the ones at its end; then the LIVE party, read ~1.5 s after it ends
    // (AchVarre). The save block's party above is only refreshed when the game saves, so it gives only who is in it
    long long recs[200];
    for (int i = 0; i < 200; i++) recs[i] = recOk ? record(i) : -1;
    {
        struct Foto { Uint64 t; long long r[6]; };   // 4 wild battles, 5 trainer battles, 21 defeated, 103 Struggle, 105 own fainted, 6 caught
        static std::vector<Foto> hist;
        static bool em = false;
        static Foto base {};
        // (22/12, the owner: 50 s) the time is the GAME's: with 30 s of real time the shortest battle there is (one Pokémon, one
        // move, A pressed all the time: 36.6 s, its entrance and end alone over 25 s) only passed with the battles sped up
        static Uint64 tIni = 0;
        const Uint64 tJogo = (Uint64)(system.CoreTiming().GetGlobalTimeUs().count() / 1000);
        static long long recsAntes[200];
        const Foto agora { now, { recs[4], recs[5], recs[21], recs[103], recs[105], recs[6] } };
        if (!recOk) hist.clear();
        else if (gInBattle && !em)
        {
            em = true;
            tIni = tJogo;
            std::copy(std::begin(recs), std::end(recs), std::begin(recsAntes));
            base = hist.empty() ? agora : hist.front();
            for (const Foto& f : hist) if (f.t + 2500 <= now) base = f;   // (the last one at least 2.5 s old)
            hist.clear();
            fprintf(stderr, "conquistas: batalha COMEÇOU t=%.1f (antes: selvagens %lld, treinadores %lld, derrotados %lld)\n", now / 1000.0,
                    base.r[0], base.r[1], base.r[2]);
        }
        else if (!gInBattle && em)
        {
            em = false;
            gDesafio.pendente = true;
            gDesafio.lerEm = now + 1500;
            gDesafio.treinador = agora.r[1] > base.r[1];
            gDesafio.derrotados = agora.r[2] - base.r[2];
            gDesafio.struggle = agora.r[3] - base.r[3];
            gDesafio.desmaiados = agora.r[4] - base.r[4];
            gDesafio.duracao = tJogo >= tIni ? tJogo - tIni : 3600000;   // (an older state was loaded meanwhile: does not count)
            gDesafio.n = 0;
            for (int k = 0; k < party && k < 6; k++)
            {
                u32 ec;
                memcpy(&ec, fc + gAch.my + M->partyRel + (u64)k * 0x104, 4);
                if (ec) gDesafio.ec[gDesafio.n++] = ec;
            }
            fprintf(stderr, "conquistas: batalha ACABOU t=%.1f: %.1f s, %s, derrotados %+lld, capturados %+lld, Struggle %+lld, desmaiados %+lld\n",
                    now / 1000.0, gDesafio.duracao / 1000.0, gDesafio.treinador ? "contra treinador" : "selvagem", gDesafio.derrotados,
                    agora.r[5] - base.r[5], gDesafio.struggle, gDesafio.desmaiados);
            std::string mud;
            for (int i = 0; i < 200; i++) if (recs[i] != recsAntes[i]) mud += " " + std::to_string(i) + ":" + std::to_string(recs[i] - recsAntes[i]);
            fprintf(stderr, "conquistas: contadores do jogo que mudaram na batalha:%s\n", mud.c_str());
        }
        else if (!gInBattle)
        {
            hist.push_back(agora);
            if (hist.size() > 12) hist.erase(hist.begin());
        }
    }
    // (20/12, issue #34, testing aid) PORTE_POKE_IDIOMA=<n>: the trainer's language byte (MyStatus +0x35; 5 = German) set in
    // memory once; saving in the game then writes a properly signed save in that language
    {
        static bool feito = false;
        static const char* const pi = getenv("PORTE_POKE_IDIOMA");
        if (pi && !feito && dentro((u64)gAch.my + 0x35, 1))
        {
            feito = true;
            const_cast<u8*>(fc)[gAch.my + 0x35] = (u8)atoi(pi);
            fprintf(stderr, "idioma do treinador na memória (teste): %d\n", atoi(pi));
        }
    }
    // (20/12) "Treinador dedicado": the levels count from the first reading of this game (kept in the file)
    if (recOk && recs[45] >= 0 && !gAch.got.count("_base_niveis"))
    {
        std::lock_guard<std::recursive_mutex> lk(gUiMutex);
        gAch.got["_base_niveis"] = recs[45];
        AchSave();
    }
    const int capturas = recOk ? (int)record(6) : 0;
    const int fendas = recOk && M->ultra ? (int)record(188) : 0;
    auto dono = [&](int sp) { const u8* zk = fc + gAch.my + M->zukanRel + 0x88; return ((zk[(sp - 1) >> 3] >> ((sp - 1) & 7)) & 1) != 0; };
    const bool parceiro = dono(724) || dono(727) || dono(730);   // Decidueye, Incineroar, Primarina
    const bool lendario = dono(791) || dono(792);                // Solgaleo, Lunala
    {
        std::lock_guard<std::recursive_mutex> lk(gUiMutex);
        gAch.live = true;
        gAch.stamps = stamps;
        gAch.caught = caught;
        gAch.cristais = cris;
        gAch.rides = rides;
        gAch.party = party;
        gAch.capturas = capturas;
        gAch.fendas = fendas;
        gAch.parceiro = parceiro;
        gAch.lendario = lendario;
        gAch.ultra = M->ultra;
        memcpy(gAch.recs, recs, sizeof(recs));   // (20/12) the challenges' progress
        gAch.recsOk = recOk;
    }

    auto feito = [&](const Achievement& a) -> bool {
        switch (a.kind)
        {
        case AK_Selo: return ((stamps >> a.arg) & 1) != 0;
        case AK_Cristal: return a.arg > 0 && a.arg < 1024 && cris.test((size_t)a.arg);
        case AK_Montaria: return ((rides >> a.arg) & 1) != 0;
        case AK_Montarias: return (rides & 0xFE) == 0xFE;
        case AK_Time: return party >= a.arg;
        case AK_Captura: return capturas >= a.arg || caught >= a.arg;
        case AK_Parceiro: return parceiro;
        case AK_Lendario: return lendario;
        case AK_Fenda: return fendas >= a.arg;
        case AK_DRecorde:   // (20/12) the challenges told by a record
        {
            const long long v = a.arg == 120 ? std::max({ recs[120], recs[121], recs[122] }) : recs[a.arg];
            return recOk && v >= a.meta;
        }
        case AK_DCamas:
        {
            if (!recOk) return false;
            for (int k = 0; k < 8; k++) if (recs[a.arg + k] <= 0) return false;
            return true;
        }
        case AK_DNiveis:
        {
            auto b = gAch.got.find("_base_niveis");
            return recOk && b != gAch.got.end() && recs[45] - b->second >= a.arg;
        }
        default: return false;   // (the battle challenges: AchVarre)
        }
    };
    std::vector<int> earned;
    int mestre = -1;
    bool todas = true;
    for (int i = 0; i < kAchCount; i++)
    {
        const Achievement& a = kAch[i];
        if (!AchAplica(i)) continue;
        if (a.kind == AK_Mestre) { mestre = i; continue; }
        const bool ja = gAch.got.count(a.id) != 0;
        const bool agora = !ja && feito(a);
        if (agora) earned.push_back(i);
        if (!ja && !agora && !AchDesafio(i)) todas = false;   // (20/12: the challenges are extra)
    }
    if (mestre >= 0 && todas && !gAch.got.count(kAch[mestre].id)) earned.push_back(mestre);   // (last: after the others)
    if (earned.empty()) return;
    // the first reading of a game already in progress: one card, not a dozen (the Mestre de Alola still celebrates)
    const bool quiet = earned.size() > 3;
    AchUnlock(earned, quiet);
}

// the progress shown for a locked achievement
static std::string AchProgress(int i)
{
    const Achievement& a = kAch[i];
    if (!gAch.live) return "";
    switch (a.kind)
    {
    case AK_Montarias: return std::to_string(__builtin_popcount(gAch.rides & 0xFE)) + T("/7 montarias", "/7 rides");
    case AK_DRecorde:   // (20/12) the challenges
    {
        if (!gAch.recsOk || a.meta <= 1) return "";
        const long long v = a.arg == 120 ? std::max({ gAch.recs[120], gAch.recs[121], gAch.recs[122] }) : gAch.recs[a.arg];
        return std::to_string(std::clamp(v, 0LL, (long long)a.meta)) + "/" + std::to_string(a.meta);
    }
    case AK_DCamas:
    {
        if (!gAch.recsOk) return "";
        int n = 0;
        for (int k = 0; k < 8; k++) n += gAch.recs[a.arg + k] > 0;
        return std::to_string(n) + T("/8 camas", "/8 beds");
    }
    case AK_DNiveis:
    {
        auto b = gAch.got.find("_base_niveis");
        if (!gAch.recsOk || b == gAch.got.end()) return "";
        return std::to_string(std::clamp(gAch.recs[45] - b->second, 0LL, (long long)a.arg)) + "/" + std::to_string(a.arg) + T(" níveis", " levels");
    }
    case AK_Time: return std::to_string(gAch.party) + "/" + std::to_string(a.arg) + T(" no time", " in the party");
    case AK_Selo: return a.arg == 5 ? std::to_string(__builtin_popcount((gAch.stamps >> 1) & 0xF)) + T("/4 ilhas", "/4 islands") : "";
    case AK_Mestre:
    {
        int n = 0, t = 0;
        for (int j = 0; j < kAchCount; j++)
            if (AchAplica(j) && kAch[j].kind != AK_Mestre && !AchDesafio(j)) { t++; n += gAch.got.count(kAch[j].id) ? 1 : 0; }
        return std::to_string(n) + "/" + std::to_string(t);
    }
    default: return "";
    }
}

// (20/12) the Conquistas tab: which ones are shown (0 all, 1 unlocked, 2 still to go), the colour of a difficulty, the
// date of an unlocked one ("20/12/2026", with the time when longo) and how far a locked one is (0..1, -1 = no count)
static int gAchFiltro = 0;
static Color AchCorNivel(int tier, bool dark)
{
    for (int i = 0; i < kAchCount; i++) if (kAch[i].tier == tier) return AchTierColor(i, dark);
    return AchTierColor(0, dark);
}
static std::string AchData(int i, bool longo)
{
    auto g = gAch.got.find(kAch[i].id);
    if (g == gAch.got.end()) return "";
    const time_t t0 = (time_t)g->second;
    tm lt {};
    localtime_s(&lt, &t0);
    char d[48];
    strftime(d, sizeof(d), longo ? (gCfg.lang > Idiomas::EN ? "%Y-%m-%d %H:%M" : EN() ? "%Y-%m-%d at %H:%M" : "%d/%m/%Y às %H:%M") : (EN() ? "%Y-%m-%d" : "%d/%m/%Y"), &lt);
    return d;
}
static float AchFracao(int i)
{
    int a = 0, b = 0;
    const std::string p = AchProgress(i);
    return !p.empty() && sscanf(p.c_str(), "%d/%d", &a, &b) == 2 && b > 0 ? std::clamp(a / (float)b, 0.f, 1.f) : -1.f;
}

struct App;   // forward
static void ApplyLive();
static void SaveState(int slot);
static void LoadState(int slot);
static std::vector<MenuItem> BuildItems(int page);

static int MonitorHz();   // the monitor refresh rate (defined with the presentation code)

// ---------------------------------------------------------------------------
// the running game
// ---------------------------------------------------------------------------
static SdlWindow gWindow;
static SdlWindow gWindow2{ true };   // two monitors: always created (hidden), the core gets it at start
static bool gHiddenRun = false;      // background tests: the second window is never shown
static bool gRunning = true;
static std::atomic<bool> gTurbo{false};
static std::string gFpsText;
static int gFpsTela = 0, gFpsJogo = 0, gFpsVel = 0;   // (0.5) the numbers of gFpsText, for the A2 counter

static void SetFullscreen(bool on)
{
    gCfg.fullscreen = on;
    // exclusive: the monitor keeps its own resolution (SDL would pick the window's size otherwise)
    if (on && gCfg.fsMode == 1)
    {
        SDL_DisplayMode dm;
        if (SDL_GetDesktopDisplayMode(std::max(0, SDL_GetWindowDisplayIndex(gWindow.win)), &dm) == 0) SDL_SetWindowDisplayMode(gWindow.win, &dm);
    }
    const int rc = SDL_SetWindowFullscreen(gWindow.win, on ? (gCfg.fsMode == 1 ? SDL_WINDOW_FULLSCREEN : SDL_WINDOW_FULLSCREEN_DESKTOP) : 0);
    if (getenv("PORTE_FS_LOG"))   // testing aid: what the window and the monitor really are now
    {
        SDL_PumpEvents();
        const Uint32 fl = SDL_GetWindowFlags(gWindow.win);
        int w = 0, h = 0;
        SDL_GetWindowSize(gWindow.win, &w, &h);
        SDL_DisplayMode cur {};
        SDL_GetCurrentDisplayMode(std::max(0, SDL_GetWindowDisplayIndex(gWindow.win)), &cur);
        fprintf(stderr, "telacheia: pedido=%s modo=%s rc=%d -> %s, janela %dx%d, monitor %dx%d@%dHz\n", on ? "ligar" : "desligar",
                gCfg.fsMode == 1 ? "exclusiva" : "sem_bordas", rc,
                (fl & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP ? "SEM_BORDAS" : (fl & SDL_WINDOW_FULLSCREEN) ? "EXCLUSIVA" : "JANELA",
                w, h, cur.w, cur.h, cur.refresh_rate);
    }
}

// ---- two monitors: the other 3DS screen in a window of its own --------------------------
static bool IsFull(SDL_Window* w) { return w && (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN) != 0; }   // borderless or exclusive

// another program has the focus: pause and / or silence the game (Sistema / Som options); fast-forward can mute too
static bool gUnfocusedPause = false;
static bool TurboEfetivo();
static bool gTurboTeste = false;   // (v0.7, test aid) the control mode's "turbo <ms>" holds the fast-forward
static void UpdateFocusEffects()
{
    bool focused = gHiddenRun || SDL_GetKeyboardFocus() != nullptr;   // (either of our windows)
    static const double semFoco = getenv("PORTE_SEMFOCO_AT") ? atof(getenv("PORTE_SEMFOCO_AT")) : -1;   // testing aid
    if (semFoco >= 0 && SDL_GetTicks64() >= (Uint64)(semFoco * 1000)) focused = false;
    gUnfocusedPause = gCfg.pauseUnfocused && !focused;
    static bool lastPause = false, lastFocus = true;
    if (gHiddenRun && (lastPause != gUnfocusedPause || lastFocus != focused))
        fprintf(stderr, "foco: %s, pausado=%d\n", focused ? "sim" : "nao", (int)gUnfocusedPause);
    lastPause = gUnfocusedPause; lastFocus = focused;
    const bool mute = gUnfocusedPause || (gCfg.muteUnfocused && !focused) || (gCfg.muteTurbo && TurboEfetivo());   // (v0.7, Astra áudio #2: the real fast-forward)
    auto& vol = Settings::values.volume;
    if (mute && gMuteSaved < 0) { gMuteSaved = vol.GetValue(); vol.SetValue(0.f); }
    else if (!mute && gMuteSaved >= 0) { vol.SetValue(gMuteSaved); gMuteSaved = -1; }
}
// Sistema > Prioridade do processo
static void ApplyPriority()
{
    static int last = -1;
    if (gCfg.priority == last) return;
    last = gCfg.priority;
    SetPriorityClass(GetCurrentProcess(), last == 2 ? HIGH_PRIORITY_CLASS : last == 1 ? ABOVE_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
}
static bool Window2Shown() { return gWindow2.win && (SDL_GetWindowFlags(gWindow2.win) & SDL_WINDOW_SHOWN); }

static void RememberWindow2()
{
    if (!Window2Shown() || IsFull(gWindow2.win)) return;
    SDL_GetWindowPosition(gWindow2.win, &gCfg.win2x, &gCfg.win2y);
    SDL_GetWindowSize(gWindow2.win, &gCfg.win2w, &gCfg.win2h);
}

// Creates the second window (hidden): where it was last time, else in the middle of the
// second monitor (or of the only one), 4:3 like the bottom screen.
static bool CreateWindow2()
{
    int w = gCfg.win2w, h = gCfg.win2h, x = gCfg.win2x, y = gCfg.win2y;
    if (w < 320 || h < 240)
    {
        h = std::clamp(gCfg.winH / 2, 480, 900);
        w = h * 4 / 3;
    }
    SDL_Rect d;
    const int display = SDL_GetNumVideoDisplays() > 1 ? 1 : 0;
    bool onScreen = false;   // the saved place still on a monitor (one may have been unplugged)
    for (int i = 0; i < SDL_GetNumVideoDisplays(); i++)
        if (SDL_GetDisplayBounds(i, &d) == 0 && x + w / 2 >= d.x && x + w / 2 < d.x + d.w && y + 20 >= d.y && y + 20 < d.y + d.h) onScreen = true;
    if (x == -100000 || !onScreen)
    {
        if (SDL_GetDisplayUsableBounds(display, &d) == 0) { x = d.x + (d.w - w) / 2; y = d.y + (d.h - h) / 2; }
        else { x = SDL_WINDOWPOS_CENTERED; y = SDL_WINDOWPOS_CENTERED; }
    }
    const std::string title = std::string(kGameName) + T(" - segunda tela", " - second screen");
    if (!gWindow2.Create(w, h, true, title.c_str(), x, y)) return false;
    SDL_SetWindowMinimumSize(gWindow2.win, 320, 240);
    return true;
}

// Shows / hides the second window and switches the core to "separate windows" (and back).
static void SyncDual()
{
    auto& lo = Settings::values.layout_option;
    if (gCfg.dualWindow)
    {
        if (lo.GetValue() != Settings::LayoutOption::SeparateWindows)
        {
            gCfg.layoutBeforeDual = (int)lo.GetValue();
            lo.SetValue(Settings::LayoutOption::SeparateWindows);
        }
        if (gWindow2.win && !gHiddenRun && !Window2Shown()) SDL_ShowWindow(gWindow2.win);
    }
    else
    {
        if (lo.GetValue() == Settings::LayoutOption::SeparateWindows) lo.SetValue((Settings::LayoutOption)gCfg.layoutBeforeDual);
        if (Window2Shown())
        {
            RememberWindow2();
            if (IsFull(gWindow2.win)) SDL_SetWindowFullscreen(gWindow2.win, 0);
            SDL_HideWindow(gWindow2.win);
        }
    }
    if (gWindow2.win) gWindow2.Resized();
}

// F11: the window the keyboard is on (with two windows, each goes full screen on its own monitor)
static void ToggleFullscreenFocused()
{
    if (Window2Shown() && SDL_GetKeyboardFocus() == gWindow2.win)
    {
        const bool on = IsFull(gWindow2.win);
        if (!on) RememberWindow2();
        SDL_SetWindowFullscreen(gWindow2.win, on ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
        return;
    }
    SetFullscreen(!gCfg.fullscreen);
}

// (gInBattle: declared with the achievements, 20/12)
static TelaUnica::Detector gTelaDet;                                     // (v0.8) the game's UI views (tela_unica.h)
static TelaUnica::Momento gMomento = TelaUnica::Momento::Desconhecido;   // (v0.8) what the player is looking at now   // the Battle module is loaded (scene detector, every pass)
// (v0.7, Astra áudio #2) ONE answer to "is it fast-forwarding now": the speed, the mute and the log all use it (the
// mute used gTurbo alone: on with the key pressed outside a battle when only battles may speed up, off during the
// automatic battle fast-forward)
static bool TurboEfetivo() { return (gTurbo && (!gCfg.turboOnlyBattle || gInBattle)) || (gCfg.turboBattle && gInBattle); }
static void ApplyTurbo()
{
    const bool on = TurboEfetivo();
    PorteLog::turboUntil = on ? 1e300 : PorteLog::Now() + 1.5;   // (02/12) no hitch warnings while fast-forwarding
    Settings::is_temporary_frame_limit = on;
    Settings::temporary_frame_limit = Settings::values.turbo_limit.GetValue();
    // Drawing at a high resolution is what limits fast-forward (measured: about 150 %
    // at 3x, 260 % at 2x, 350 % at 1x), so it draws at gCfg.turboRes while it is on.
    auto& res = Settings::values.resolution_factor;
    if (on && gCfg.turboRes > 0 && gResBeforeTurbo < 0)
    {
        const int now = (int)res.GetValue();
        const int effective = now > 0 ? now : (int)std::max(1u, gWindow.GetFramebufferLayout().GetScalingRatio());
        if (effective > gCfg.turboRes)
        {
            gResBeforeTurbo = now;
            res.SetValue(gCfg.turboRes);
        }
    }
    else if (!on && gResBeforeTurbo >= 0)
    {
        res.SetValue(gResBeforeTurbo);
        gResBeforeTurbo = -1;
    }
}

// Settings that take effect at once. Azahar's System::ApplySettings() is NOT used
// here: it recreates the audio device every time (the sound cuts out and the game
// stalls for a moment) and reloads camera, microphone and plugins. Only the part
// each setting needs is applied, and only when it changed.
// real 16:9 on / off: the projection factor for the renderer and the top screen's width for the layouts
namespace VideoCore { extern float g_porte_wide_proj; extern float g_porte_brightness, g_porte_inv_gamma, g_porte_saturation, g_porte_sharp; }
static void ApplyWide()
{
    VideoCore::g_porte_wide_proj = gCfg.widescreen && !getenv("PORTE_16X9_SEMPROJ") ? 400.0f / (240.0f * 16.0f / 9.0f) : 1.0f;   // (testing aid: wide layout only)
    Layout::g_porte_top_wide = gCfg.widescreen ? (240.0f * 16.0f / 9.0f) / 400.0f : 1.0f;
}
static void ApplyLive()
{
    ApplyWide();
    VideoCore::g_porte_brightness = gCfg.brightness / 100.f;   // Gráficos > Brilho / Gama (the present shader)
    VideoCore::g_porte_inv_gamma = 100.f / gCfg.gamma;
    VideoCore::g_porte_saturation = gCfg.saturation / 100.f;   // Gráficos > Saturação / Nitidez / FXAA (the present shader)
    VideoCore::g_porte_sharp = gCfg.sharpness / 100.f * 0.6f + (gCfg.fxaa ? 10.f : 0.f);
#ifdef PORTE_SEM_GERADOR
    InterpRec::SetAutoBudget(gCfg.autoBudget);
#endif
    ApplyPriority();
    SyncDual();
    ApplyBgColor();
    ApplyKeys();
    auto& system = Core::System::GetInstance();
    if (system.IsPoweredOn())
    {
        auto& rs = system.GPU().Renderer().Settings();
        static float lastBg[3] = { -1, -1, -1 };
        const float bg[3] = { Settings::values.bg_red.GetValue(), Settings::values.bg_green.GetValue(), Settings::values.bg_blue.GetValue() };
        if (!std::equal(bg, bg + 3, lastBg)) { std::copy(bg, bg + 3, lastBg); rs.bg_color_update_requested = true; }
        system.GPU().Renderer().UpdateCurrentFramebufferLayout();
        static int lastClock = -1;
        if (Settings::values.cpu_clock_percentage.GetValue() != lastClock)
        {
            lastClock = Settings::values.cpu_clock_percentage.GetValue();
            system.CoreTiming().UpdateClockSpeed(lastClock);
        }
        system.DSP().EnableStretching(Settings::values.enable_audio_stretching.GetValue());
        // controls: reload only when a key changed
        static std::string lastKeys;
        std::string keys;
        for (const auto& k : Settings::values.current_input_profile.buttons) keys += k + "|";
        for (const auto& k : Settings::values.current_input_profile.analogs) keys += k + "|";
        keys += Settings::values.current_input_profile.touch_device;
        if (keys != lastKeys)
        {
            lastKeys = keys;
            if (auto hid = Service::HID::GetModule(system)) hid->ReloadInputDevices();
            if (auto apt = Service::APT::GetModule(system)) apt->GetAppletManager()->ReloadInputDevices();
        }
    }
    gWindow.Resized();
    ApplyTurbo();
    SaveConfig();
}

// (05/12) a save state keeps the game's whole memory, its code included: one saved with one version of the game's code
// loaded with another (a game update installed later) would run the wrong native functions. Each state gets a small file with the
// fingerprint of the code version it was saved in (the first MB of the code, our svc words skipped: a reinstall of the same
// version keeps it valid); a state of another version is refused. Old states (no file) are refused only when an update is
// installed (before one, there was only 1.0)
static uint64_t gAssinatura = 0;   // computed once, right after the game is loaded (see the load)
static uint64_t AssinaturaCodigo()
{
    auto& mem = Core::System::GetInstance().Memory();
    uint64_t h = 0xCBF29CE484222325ull;
    for (uint32_t a = 0x00100000u; a < 0x00200000u; a += 4)
    {
        const u8* p = mem.GetPointer(a);
        if (!p) return 0;
        uint32_t w;
        memcpy(&w, p, 4);
        if ((w >> 24) == 0xEF && (w & 0xFFFFFF) >= 0x100000u) w = 0;   // (one of our svc: not part of the version)
        for (int k = 0; k < 4; k++) h = (h ^ ((w >> (8 * k)) & 0xFF)) * 0x100000001B3ull;
    }
    return h;
}
static std::string EstadoVersaoPath(int slot)
{
    char b[64];
    snprintf(b, sizeof(b), "%016llX.%02d.versao", (unsigned long long)gProgramId, slot);
    return FileUtil::GetUserPath(FileUtil::UserPath::StatesDir) + b;
}
static bool AtualizacaoInstalada()
{
    if (Common::g_porte_sem_atualizacao) return false;   // (11/12, v0.7) this install runs the base game: its 1.0 states load
    char sub[64];
    snprintf(sub, sizeof(sub), "title/0004000e/%08x", (unsigned)(gProgramId & 0xFFFFFFFF));
    return FileUtil::Exists(FileUtil::GetUserPath(FileUtil::UserPath::SDMCDir) +
                            "Nintendo 3DS/00000000000000000000000000000000/00000000000000000000000000000000/" + sub);
}
static void MarcaVersaoEstado(int slot)
{
    char b[32];
    snprintf(b, sizeof(b), "%016llX\n", (unsigned long long)gAssinatura);
    // (22/12, Astra S09) not written: the mark of the state that was there before must not speak for the new one
    if (!GravaInteiro(EstadoVersaoPath(slot), b)) DeleteFileW(Widen(EstadoVersaoPath(slot)).c_str());
}
// true: this slot may be loaded with the code running now
static bool EstadoDaVersao(int slot)
{
    if (getenv("PORTE_ESTADO_SEM_VERSAO")) return true;   // (test aid)
    unsigned long long v = 0;
    bool tem = false;
    if (FILE* f = _wfopen(Widen(EstadoVersaoPath(slot)).c_str(), L"r")) { tem = fscanf(f, "%llx", &v) == 1; fclose(f); }
    const bool ok = tem ? (gAssinatura && v == gAssinatura) : !AtualizacaoInstalada();
    if (!ok) fprintf(stderr, "estado %d: salvo em outra versão do jogo (%s): não carregado\n", slot, tem ? "assinatura diferente" : "antigo, de antes da atualização");
    return ok;
}

// (07/12, revisão S1) the slot gets its version mark and the "saved" message only after the core really wrote it
// (before: marked when asked, so a refused / failed save left the old bytes with the new mark)
static int gSalvandoSlot = -1;        // a slot save asked and not finished yet
static u32 gSalvandoAntes = 0;        // porte_saves_done when it was asked
static bool gSalvandoAviso = false;   // say "saved" when it finishes
static void RequestMini(int slot);   // (0.5) the save state's miniature (defined with the screenshots)
static void MiniDecidida(int slot, bool salvo);   // (22/12) that save finished / failed
static bool PedeSalvar(int slot, bool aviso)
{
    auto& sys = Core::System::GetInstance();
    if (gSalvandoSlot >= 0) return false;
    const u32 antes = sys.porte_saves_done;
    if (!sys.SendSignal(Core::System::Signal::Save, (u32)slot)) return false;
    RequestMini(slot);   // (0.5) a picture of this moment for its card
    gSalvandoSlot = slot;
    gSalvandoAntes = antes;
    gSalvandoAviso = aviso;
    return true;
}
// after each pass of the core loop: did the asked save finish? (a failure is said by the loop: ErrorSavestate)
static int gCarregandoSlot = -1;                    // (23/12, Astra S1) the load that was asked: said only when the core did it
static unsigned long long gCarregandoAntes = 0;
static void ConfereSalvar()
{
    if (gCarregandoSlot >= 0 && Core::g_porte_load_gen != gCarregandoAntes)
    {
        ToastT(T("CARREGADO", "LOADED"), gCarregandoSlot == 11 ? T("Estado automático", "Automatic state") : T("Estado ", "State ") + std::to_string(gCarregandoSlot));
        fprintf(stderr, "estado %d carregado\n", gCarregandoSlot);
        // (27/12) the state was saved with one of these set differently: the core put it back (it used to crash)
        if (const int v = std::exchange(Core::g_porte_modo_voltou, 0))
        {
            ToastT(T("CARREGADO", "LOADED"), v & 1 ? T("O Modo New 3DS voltou a ser o de quando este estado foi salvo.", "The New 3DS mode went back to what it was when this state was saved.")
                                                   : T("O modo de emulação de som voltou a ser o de quando este estado foi salvo.", "The audio emulation mode went back to what it was when this state was saved."), 6000);
            SaveConfig();
            gMenuDiscoGen++;
        }
        gCarregandoSlot = -1;
    }
    if (gSalvandoSlot < 0) return;
    auto& sys = Core::System::GetInstance();
    if (sys.porte_saves_done != gSalvandoAntes)
    {
        MarcaVersaoEstado(gSalvandoSlot);
        gMenuDiscoGen++;
        if (gSalvandoAviso) ToastT(T("SALVO", "SAVED"), T("Estado ", "State ") + std::to_string(gSalvandoSlot) + "  ·  " + HotName(H_Load) + T(" para carregar", " to load"));
        fprintf(stderr, "estado %d salvo\n", gSalvandoSlot);
        MiniDecidida(gSalvandoSlot, true);
        gSalvandoSlot = -1;
    }
    else if (!sys.PorteSavePending())
    {
        fprintf(stderr, "estado %d: não foi salvo (o anterior continua)\n", gSalvandoSlot);
        MiniDecidida(gSalvandoSlot, false);
        gSalvandoSlot = -1;
    }
}
// (0.8.1, Astra F09) the photo mode pauses the core: a save / load asked there would only happen after leaving it
static bool FotoLigada();
static bool RecusaNaFoto()
{
    if (!FotoLigada()) return false;
    Toast(T("Saia do modo foto para salvar ou carregar um estado", "Leave photo mode to save or load a state"));
    fprintf(stderr, "estado: recusado no modo foto\n");
    return true;
}
// (0.8.1, Astra S14) a state made by another build (an Azahar emulator .cst put in the folder): the core refuses it
// without touching the game; asked anyway, its answer used to end the session as "A emulação parou"
static bool EstadoDeOutraCompilacao(int slot)
{
    return Core::GetSaveStateInfo(gProgramId, 0, (u32)slot).status == Core::SaveStateInfo::ValidationStatus::BuildMismatch;
}
static void SaveState(int slot)
{
    if (RecusaNaFoto()) return;
    if (Core::g_porte_modo_som != 0)   // (27/12) the core refuses it, and the player read "could not USE the save state"
    {
        Toast(T("Com o som em LLE não dá para salvar estados. Volte o Modo de emulação de som para HLE (Som) e reinicie o jogo.",
                "States cannot be saved with LLE audio. Set the Audio emulation mode back to HLE (Sound) and restart the game."), 6000);
        return;
    }
    if (!PedeSalvar(slot, true))
        Toast(T("Não foi possível salvar o estado agora", "Could not save the state now"));
}
static void LoadState(int slot)
{
    if (RecusaNaFoto()) return;
    auto info = Core::GetSaveStateInfo(gProgramId, 0, (u32)slot);
    if (info.time == 0) { Toast(T("O slot ", "Slot ") + std::to_string(slot) + T(" está vazio", " is empty")); return; }
    if (EstadoDeOutraCompilacao(slot))
    {
        Toast(T("Esse estado foi feito por outro programa (outro emulador ou versão) e não pode ser carregado aqui",
                "That state was made by another program (another emulator or build) and cannot be loaded here"), 5000);
        fprintf(stderr, "estado %d: de outra compilação (%s), recusado\n", slot, info.build_name.c_str());
        return;
    }
    if (!EstadoDaVersao(slot))
    {
        Toast(T("Esse estado foi salvo em outra versão do jogo (antes ou depois da atualização) e não pode ser carregado",
                "That state was saved in another version of the game (before or after the update) and cannot be loaded"), 5000);
        return;
    }
    // (0.8.1, Astra S11) "loaded" only when the core took the request (another one pending refuses it)
    if (!Core::System::GetInstance().SendSignal(Core::System::Signal::Load, (u32)slot))
    {
        Toast(T("Não foi possível carregar o estado agora", "Could not load the state now"));
        return;
    }
    gCarregandoSlot = slot;   // (23/12, Astra S1: "loaded" is said when it was, see ConfereSalvar)
    gCarregandoAntes = Core::g_porte_load_gen;
}
static std::string SlotTextDisco(int slot);
static std::string SlotText(int slot)
{
    static std::string v[16];
    static double at[16] = {};
    static int gen[16] = {};
    if (slot < 0 || slot >= 16) return SlotTextDisco(slot);
    return Cacheado(v[slot], at[slot], gen[slot], [slot] { return SlotTextDisco(slot); });
}
static std::string SlotTextDisco(int slot)
{
    auto info = Core::GetSaveStateInfo(gProgramId, 0, (u32)slot);
    if (info.time == 0) return T("vazio", "empty");
    time_t t = (time_t)info.time;
    char b[32];
    strftime(b, sizeof(b), EN() ? "%Y-%m-%d %H:%M" : "%d/%m %H:%M", localtime(&t));   // (22/12: 05/12 reads as May 12 in English)
    return b;
}

// screenshot: the core fills a BGRA buffer (bottom-up), which is a 32-bit BMP as is
static std::vector<u8> gShot;
static u32 gShotW = 0, gShotH = 0;
static std::atomic<bool> gShotReady{false};
static bool gShotPending = false;
static unsigned long long gShotGen = 0;   // (22/12, Astra V05) the core it was asked to (a restart / state load drops it)
static std::string gShotFile;
static void RequestShot(const std::string& file)
{
    if (gShotPending) return;
    PorteLog::Mark("captura " + file);
    auto layout = gWindow.GetFramebufferLayout();
    if (gCfg.shotHiRes)
    {
        // Jogo > Capturas em alta resolução: only the top screen, at the internal resolution (16:9 when it is on)
        const u32 r = Settings::values.resolution_factor.GetValue() ? Settings::values.resolution_factor.GetValue() : std::max(1u, layout.GetScalingRatio());
        const u32 w = (u32)std::lround(400.0 * Layout::g_porte_top_wide * r), h = 240 * r;
        layout = Layout::SingleFrameLayout(w, h, false, false);
    }
    gShotW = layout.width;
    gShotH = layout.height;
    gShot.assign((size_t)gShotW * gShotH * 4, 0);
    gShotPending = true;
    gShotGen = Core::g_porte_load_gen;
    gShotReady = false;
    gShotFile = file;
    Core::System::GetInstance().GPU().Renderer().RequestScreenshot(gShot.data(), [](bool) { gShotReady = true; }, layout);
}
// (0.5) save state miniatures: a small picture of the top screen taken when the state is saved, kept next to it
// (<title>.<slot>.miniatura.bmp, 240 x 144) and shown on its card (Início). In the picture atlas from Porte::kMiniY
static int gShotMiniSlot = -1;      // the shot being taken is the miniature of this slot
static bool gTemMini[16] = {};      // the slots that have one (in the atlas)
static std::string MiniPath(int slot)
{
    char b[64];
    snprintf(b, sizeof(b), "%016llX.%02d.miniatura.bmp", (unsigned long long)gProgramId, slot);
    return FileUtil::GetUserPath(FileUtil::UserPath::StatesDir) + b;
}
// a picture (BGRA, top row first) into the slot's cell of the atlas, scaled to cover it (centred), box filtered
static void MiniNoAtlas(int slot, const u8* bgra, u32 w, u32 h)
{
    if (slot < 1 || slot > 12 || !w || !h || gAchPics.empty()) return;
    const int W = Porte::kPicsW, MW = Porte::kMiniW, MH = Porte::kMiniH;
    const int cx = ((slot - 1) % Porte::kMiniPorLinha) * MW, cy = Porte::kMiniY + ((slot - 1) / Porte::kMiniPorLinha) * MH;
    const float sc = std::max((float)MW / w, (float)MH / h);   // cover
    const float ox = (w * sc - MW) / 2, oy = (h * sc - MH) / 2;
    {
        std::lock_guard lk(Porte::gPicsMutex);
        for (int y = 0; y < MH; y++)
            for (int x = 0; x < MW; x++)
            {
                const u32 x0 = (u32)std::clamp((x + ox) / sc, 0.f, (float)w - 1), x1 = std::max(x0 + 1, std::min(w, (u32)((x + 1 + ox) / sc)));
                const u32 y0 = (u32)std::clamp((y + oy) / sc, 0.f, (float)h - 1), y1 = std::max(y0 + 1, std::min(h, (u32)((y + 1 + oy) / sc)));
                u32 acc[3] = {}, n = 0;
                for (u32 yy = y0; yy < y1; yy++)
                    for (u32 xx = x0; xx < x1; xx++, n++)
                        for (int k = 0; k < 3; k++) acc[k] += bgra[((size_t)yy * w + xx) * 4 + k];
                u8* d = &gAchPics[((size_t)(cy + y) * W + cx + x) * 4];
                d[0] = (u8)(acc[2] / n); d[1] = (u8)(acc[1] / n); d[2] = (u8)(acc[0] / n); d[3] = 255;   // BGRA -> RGBA
            }
    }
    gTemMini[slot] = true;
    Porte::gPicsVer++;
}
static void RequestMini(int slot)
{
    if (gShotPending || slot < 1 || slot > 12) return;   // (a screenshot on its way: this state goes without one)
    const Layout::FramebufferLayout layout = Layout::SingleFrameLayout((u32)std::lround(400.0 * Layout::g_porte_top_wide), 240, false, false);
    gShotW = layout.width;
    gShotH = layout.height;
    gShot.assign((size_t)gShotW * gShotH * 4, 0);
    gShotPending = true;
    gShotGen = Core::g_porte_load_gen;
    gShotReady = false;
    gShotFile.clear();
    gShotMiniSlot = slot;
    Core::System::GetInstance().GPU().Renderer().RequestScreenshot(gShot.data(), [](bool) { gShotReady = true; }, layout);
}
// the miniatures of this game's states, when the game starts (a 32-bit BMP, as MiniSalva writes it)
static void CarregaMinis()
{
    for (int slot = 1; slot <= 11; slot++)
    {
        gTemMini[slot] = false;
        FILE* f = _wfopen(Widen(MiniPath(slot)).c_str(), L"rb");
        if (!f) continue;
        u8 h[54] = {};
        bool ok = fread(h, 1, 54, f) == 54 && h[0] == 'B' && h[1] == 'M' && h[28] == 32;
        u32 w = 0, hh = 0;
        if (ok) { memcpy(&w, h + 18, 4); memcpy(&hh, h + 22, 4); ok = w > 0 && hh > 0 && w <= 2048 && hh <= 2048; }
        std::vector<u8> px;
        if (ok)
        {
            px.resize((size_t)w * hh * 4);
            const size_t row = (size_t)w * 4;
            for (u32 y = hh; y-- > 0 && ok;) ok = fread(px.data() + y * row, 1, row, f) == row;   // (bottom-up)
        }
        fclose(f);
        if (ok) MiniNoAtlas(slot, px.data(), w, hh);
    }
}
// (22/12, Astra S10) the state was written: without a picture of this moment on its way, the old one (another moment)
// goes away; it was not written: the picture on its way is dropped and the old one stays with the old state
static bool gMiniLarga = false;
static void MiniDecidida(int slot, bool salvo)
{
    const bool vem = gShotPending && gShotMiniSlot == slot;
    if (!salvo) { if (vem) gMiniLarga = true; return; }
    if (vem || slot < 1 || slot > 12) return;
    gTemMini[slot] = false;
    DeleteFileW(Widen(MiniPath(slot)).c_str());
    fprintf(stderr, "estado %d: sem miniatura (outra captura estava em andamento)\n", slot);
}
static void FinishShot()
{
    if (gShotPending && !gShotReady && gShotGen != Core::g_porte_load_gen)   // (its renderer is gone: it never comes)
    {
        fprintf(stderr, "captura: perdida (o jogo reiniciou ou carregou um estado)\n");
        gShotPending = false;
        const int slot = gShotMiniSlot;
        gShotMiniSlot = -1;
        gMiniLarga = false;
        if (slot >= 0) MiniDecidida(slot, true);
        return;
    }
    if (!gShotPending || !gShotReady) return;
    if (gShotMiniSlot >= 0 && gSalvandoSlot == gShotMiniSlot) return;   // (not written yet: the picture waits)
    gShotPending = false;
    if (gShotMiniSlot >= 0 && gMiniLarga) { gMiniLarga = false; gShotMiniSlot = -1; return; }
    if (gShotMiniSlot >= 0)   // (0.5) a save state's miniature: into the atlas, and kept next to the state
    {
        const int slot = gShotMiniSlot;
        gShotMiniSlot = -1;
        MiniNoAtlas(slot, gShot.data(), gShotW, gShotH);
        const int MW = Porte::kMiniW, MH = Porte::kMiniH;
        std::vector<u8> small((size_t)MW * MH * 4);
        {
            std::lock_guard lk(Porte::gPicsMutex);
            const int cx = ((slot - 1) % Porte::kMiniPorLinha) * MW, cy = Porte::kMiniY + ((slot - 1) / Porte::kMiniPorLinha) * MH;
            for (int y = 0; y < MH; y++)
                for (int x = 0; x < MW; x++)
                {
                    const u8* s = &gAchPics[((size_t)(cy + y) * Porte::kPicsW + cx + x) * 4];
                    u8* d = &small[((size_t)y * MW + x) * 4];
                    d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; d[3] = 255;   // RGBA -> BGRA
                }
        }
        const std::string path = MiniPath(slot), tmp = path + ".gravando";
        if (FILE* f = _wfopen(Widen(tmp).c_str(), L"wb"))
        {
            const u32 size = (u32)small.size();
            u8 h[54] = { 'B', 'M' };
            auto put32 = [&](int at, u32 v) { memcpy(h + at, &v, 4); };
            put32(2, 54 + size); put32(10, 54); put32(14, 40); put32(18, MW); put32(22, MH);
            h[26] = 1; h[28] = 32; put32(34, size);
            bool ok = fwrite(h, 1, 54, f) == 54;
            for (int y = MH; y-- > 0 && ok;) ok = fwrite(small.data() + (size_t)y * MW * 4, 1, (size_t)MW * 4, f) == (size_t)MW * 4;
            ok = fclose(f) == 0 && ok;
            if (ok) FileUtil::Rename(tmp, path);
            else FileUtil::Delete(tmp);
        }
        return;
    }
    // (0.8.1, Astra V04) like the miniature: written to a temporary, every write and the close checked, and only then
    // given its name; "saved" only when it really is (a full disk said "saved" with a broken picture before)
    const std::string tmp = gShotFile + ".gravando";
    bool ok = false;
    if (FILE* f = _wfopen(Widen(tmp).c_str(), L"wb"))
    {
        const u32 size = (u32)gShot.size();
        u8 h[54] = { 'B', 'M' };
        auto put32 = [&](int at, u32 v) { memcpy(h + at, &v, 4); };
        put32(2, 54 + size); put32(10, 54); put32(14, 40); put32(18, gShotW); put32(22, gShotH);
        h[26] = 1; h[28] = 32; put32(34, size);
        ok = fwrite(h, 1, 54, f) == 54;
        // (the Vulkan renderer hands the rows top-down; a BMP is bottom-up: written from the last row - the pictures
        // came out upside down before)
        const size_t row = (size_t)gShotW * 4;
        for (u32 y = gShotH; y-- > 0 && ok;) ok = fwrite(gShot.data() + y * row, 1, row, f) == row;
        ok = fclose(f) == 0 && ok;
        ok = ok && FileUtil::Rename(tmp, gShotFile);
        if (!ok) FileUtil::Delete(tmp);
    }
    if (!ok)
    {
        fprintf(stderr, "captura: NÃO foi salva (%s)\n", gShotFile.c_str());
        if (!getenv("PORTE_HIDDEN")) Toast(T("A captura não foi salva (disco cheio ou sem permissão?)", "The screenshot was not saved (disk full or no permission?)"), 4000);
        return;
    }
    if (!getenv("PORTE_HIDDEN")) Toast(T("Captura salva em ", "Screenshot saved to ") + gShotFile.substr(gShotFile.find_last_of('\\') + 1));
}
// ---------------------------------------------------------------------------
// Modo foto (Jogo > Modo foto, F9): the game pauses and its last picture is redrawn by the interpolation's re-execution
// with a free camera (interp_rec: SetPhoto / PhotoFrame). WASD move, Space / Ctrl up / down (Shift: faster), arrows or the
// right mouse button turn, the wheel zooms, H shows / hides the interface, Backspace back to the game's camera, F12 takes
// the picture, F9 or Esc leave. Only the top screen is shown meanwhile. Needs the interpolation (it records the picture).
// ---------------------------------------------------------------------------
struct PhotoState
{
    bool on = false;
    float yaw = 0, pitch = 0, zoom = 1;
    float pos[3] = { 0, 0, 0 };   // where the camera moved, in the game camera's own axes
    bool hideHud = true;
    int layoutBefore = -1;
    bool ownsKeep = false;   // (07/12, revisão F9) gLayoutKeep was set by the photo mode (else: by the dynamic screen)
    double hintUntil = 0, lastT = 0;
    bool dragging = false;
};
static PhotoState gPhoto;
static bool FotoLigada() { return gPhoto.on; }
static double NowSec();
static void PhotoApply()
{
    // view' = R^T (view - pos): the camera turned by yaw (around its up axis) and pitch (around its side axis), moved by pos
    const float cy = std::cos(gPhoto.yaw), sy = std::sin(gPhoto.yaw), cp = std::cos(gPhoto.pitch), sp = std::sin(gPhoto.pitch);
    // R = Ry(yaw) * Rx(pitch); its transpose undoes it
    const float R[3][3] = { { cy, sy * sp, sy * cp }, { 0, cp, -sp }, { -sy, cy * sp, cy * cp } };
    InterpRec::Photo ph;
    ph.on = gPhoto.on;
    ph.hideHud = gPhoto.hideHud;
    ph.zoom = gPhoto.zoom;
    for (int i = 0; i < 3; i++)
    {
        float t = 0;
        for (int k = 0; k < 3; k++)
        {
            ph.view[i][k] = R[k][i];
            t += R[k][i] * gPhoto.pos[k];
        }
        ph.view[i][3] = -t;
    }
    InterpRec::SetPhoto(ph);
}
static void PhotoReset() { gPhoto.yaw = gPhoto.pitch = 0; gPhoto.zoom = 1; gPhoto.pos[0] = gPhoto.pos[1] = gPhoto.pos[2] = 0; }
static void ApplyLive();
static void PhotoPad(float dt, float speed, float turn, float mv[3]);   // (the controller: defined after gPad)
static void StartPhoto()
{
    if (gPhoto.on) return;
    if (!InterpRec::PhotoAvailable())
    {
        Toast(T("Modo foto: ligue a interpolação (Gráficos > Fluidez) e reinicie o jogo", "Photo mode: turn on the interpolation (Graphics > Smoothness) and restart the game"));
        return;
    }
    gPhoto.on = true;
    PhotoReset();
    gPhoto.hintUntil = NowSec() + 6.0;
    gPhoto.lastT = NowSec();
    auto& lo = Settings::values.layout_option;
    gPhoto.layoutBefore = (int)lo.GetValue();
    gPhoto.ownsKeep = gLayoutKeep < 0;
    if (gPhoto.ownsKeep) gLayoutKeep = gPhoto.layoutBefore;   // (config.ini keeps the player's layout)
    if (!gCfg.dualWindow) { lo.SetValue(Settings::LayoutOption::SingleScreen); ApplyLive(); }
    InputCommon::GetKeyboard()->ReleaseAllKeys();
    PhotoApply();
    fprintf(stderr, "modo foto: ligado\n");
}
static void StopPhoto()
{
    if (!gPhoto.on) return;
    gPhoto.on = false;
    PhotoApply();          // (photo off)
    InterpRec::PhotoFrame();   // the game's own picture back on the screen
    if (gPhoto.layoutBefore >= 0 && !gCfg.dualWindow) { Settings::values.layout_option.SetValue((Settings::LayoutOption)gPhoto.layoutBefore); ApplyLive(); }
    if (gPhoto.ownsKeep) gLayoutKeep = -1;   // (07/12, F9) a battle's dynamic screen still needs the player's layout
    gPhoto.ownsKeep = false;
    gPhoto.layoutBefore = -1;
    InputCommon::GetKeyboard()->ReleaseAllKeys();
    fprintf(stderr, "modo foto: desligado\n");
}
// every pass of the main loop while it is on: the held keys move the camera, then the picture is redrawn
static void PhotoTick()
{
    const double now = NowSec();
    const float dt = (float)std::clamp(now - gPhoto.lastT, 0.0, 0.1);
    gPhoto.lastT = now;
    const Uint8* k = SDL_GetKeyboardState(nullptr);
    (void)k;
    const bool fast = TeclaSegura(TF_Rapido);   // (20/12: the keys of Controles > Teclas do modo foto)
    const float speed = (fast ? 600.f : 150.f) * dt / gPhoto.zoom;   // (game units per second)
    const float turn = 1.2f * dt / gPhoto.zoom;
    if (TeclaSegura(TF_GiraEsq)) gPhoto.yaw += turn;
    if (TeclaSegura(TF_GiraDir)) gPhoto.yaw -= turn;
    if (TeclaSegura(TF_GiraCima)) gPhoto.pitch += turn;
    if (TeclaSegura(TF_GiraBaixo)) gPhoto.pitch -= turn;
    gPhoto.pitch = std::clamp(gPhoto.pitch, -1.5f, 1.5f);
    float mv[3] = { 0, 0, 0 };   // in the turned camera's axes: x right, y up, z back
    if (TeclaSegura(TF_Frente)) mv[2] -= speed;
    if (TeclaSegura(TF_Tras)) mv[2] += speed;
    if (TeclaSegura(TF_Esq)) mv[0] -= speed;
    if (TeclaSegura(TF_Dir)) mv[0] += speed;
    if (TeclaSegura(TF_Subir)) mv[1] += speed;
    if (TeclaSegura(TF_Descer)) mv[1] -= speed;
    PhotoPad(dt, speed, turn, mv);
    if (!gPhoto.on) return;   // (B on the controller left the photo mode)
    if (mv[0] || mv[1] || mv[2])
    {
        const float cy = std::cos(gPhoto.yaw), sy = std::sin(gPhoto.yaw), cp = std::cos(gPhoto.pitch), sp = std::sin(gPhoto.pitch);
        const float R[3][3] = { { cy, sy * sp, sy * cp }, { 0, cp, -sp }, { -sy, cy * sp, cy * cp } };
        for (int i = 0; i < 3; i++) gPhoto.pos[i] += R[i][0] * mv[0] + R[i][1] * mv[1] + R[i][2] * mv[2];
    }
    PhotoApply();
    InterpRec::PhotoFrame();
}
// the photo mode's own keys and mouse (true: used here, not by the game / menu)
static bool PhotoEvent(const SDL_Event& e)
{
    if (!gPhoto.on) return false;
    switch (e.type)
    {
    case SDL_KEYDOWN:
    {
        const int sc = e.key.keysym.scancode;
        if (sc == SDL_SCANCODE_ESCAPE) { StopPhoto(); return true; }   // (always Esc)
        if (EhTecla(TF_Interface, sc)) { if (!e.key.repeat) gPhoto.hideHud = !gPhoto.hideHud; return true; }
        if (EhTecla(TF_Camera, sc)) { PhotoReset(); return true; }
        for (int t = TF_Frente; t <= TF_GiraBaixo; t++) if (EhTecla(t, sc)) return true;   // (read every pass in PhotoTick)
        return false;   // shortcuts (F12 picture, F9 leave...) go on
    }
    case SDL_KEYUP:
        // (0.8.1, Astra F04) letting go of a held shortcut (turbo, peek) goes on to the normal handling: eaten here,
        // a Tab held before the photo left the turbo on (and the sound muted) after it
        return e.key.keysym.scancode != gCfg.hot[H_Turbo] && e.key.keysym.scancode != gCfg.hot[H_Espiar];
    case SDL_MOUSEWHEEL: gPhoto.zoom = std::clamp(gPhoto.zoom * (e.wheel.y > 0 ? 1.1f : 1 / 1.1f), 0.5f, 6.0f); return true;
    case SDL_MOUSEBUTTONDOWN: if (e.button.button == SDL_BUTTON_RIGHT) gPhoto.dragging = true; return true;
    case SDL_MOUSEBUTTONUP: if (e.button.button == SDL_BUTTON_RIGHT) gPhoto.dragging = false; return true;
    case SDL_MOUSEMOTION:
        if (gPhoto.dragging)
        {
            gPhoto.yaw -= e.motion.xrel * 0.004f / gPhoto.zoom;
            gPhoto.pitch = std::clamp(gPhoto.pitch - e.motion.yrel * 0.004f / gPhoto.zoom, -1.5f, 1.5f);
        }
        return true;
    default: return false;
    }
}

// ---------------------------------------------------------------------------
// Tela > Personalizar posição das telas: the custom layout edited with the mouse (drag = move, wheel = size, the
// shape stays 5:3 / 4:3), Enter saves, Esc puts back what it was. It starts from the layout on the screen.
// ---------------------------------------------------------------------------
struct LayoutEdit
{
    bool on = false;
    int drag = -1;              // 0 = top screen, 1 = bottom, -1 = none
    float grabX = 0, grabY = 0; // where it was grabbed, inside the screen
    u16 saved[8] = {};          // the custom rectangles before (Esc)
    u16 opacSalva = 100;        // (17/12, revisão) the opacity before (Esc; the [ ] keys change it)
    int layoutBefore = 0;
    std::string cena;           // (v0.8) editing the layout of this Tela única scene (empty = the normal custom layout)
    int camada = 0, ocultar = 0; // (v0.8) that scene's layer (C) and hidden screen (O)
    // (16/12) more controls for the scenes: the screen the arrows move (Tab / the last one clicked), the bottom screen's
    // crop (R + drag; Backspace = whole), the crop being drawn, the list of all the keys (F1)
    int sel = 1;
    float crop[4] = { 0, 0, 1, 1 };
    bool cropDrag = false;
    float cropA[2] = {}, cropB[2] = {};   // (window pixels)
    bool ajuda = false;
};
static LayoutEdit gEdit;
static void EditGet(u16 r[8])
{
    auto& v = Settings::values;
    r[0] = v.custom_top_x.GetValue(); r[1] = v.custom_top_y.GetValue(); r[2] = v.custom_top_width.GetValue(); r[3] = v.custom_top_height.GetValue();
    r[4] = v.custom_bottom_x.GetValue(); r[5] = v.custom_bottom_y.GetValue(); r[6] = v.custom_bottom_width.GetValue(); r[7] = v.custom_bottom_height.GetValue();
}
static void EditSet(const u16 r[8])
{
    auto& v = Settings::values;
    v.custom_top_x.SetValue(r[0]); v.custom_top_y.SetValue(r[1]); v.custom_top_width.SetValue(r[2]); v.custom_top_height.SetValue(r[3]);
    v.custom_bottom_x.SetValue(r[4]); v.custom_bottom_y.SetValue(r[5]); v.custom_bottom_width.SetValue(r[6]); v.custom_bottom_height.SetValue(r[7]);
}
// (27/12) the scene's name for the player: the key itself (kept in config.ini) is in Portuguese, or a class of the game
static std::string NomeDaCena(const std::string& c)
{
    if (c == "campo") return T("andando", "walking");
    if (c == "menu X") return T("menu do jogo", "game menu");
    if (c == "batalha: escolha") return T("batalha: escolha", "battle: choosing");
    if (c == "batalha: golpes") return T("batalha: golpes", "battle: moves");
    if (c == "batalha: turno") return T("batalha: turno", "battle: turn");
    if (c == "mochila") return T("mochila", "bag");
    if (c == "equipe") return T("equipe", "party");
    if (c == "pokédex") return "Pokédex";
    if (c == "pelago") return "Poké Pelago";
    if (c == "plaza") return "Festival Plaza";
    if (c == "surf") return "Mantine Surf";
    if (c == "campo: evento") return T("conversa ou evento", "talk or event");
    if (c == "rotom falando") return T("Rotom falando", "Rotom speaking");
    if (c == "título") return T("tela de título", "title screen");
    return T("outra tela", "another screen");
}
static void StartLayoutEdit()
{
    if (gCfg.dualWindow) { Toast(T("Com duas janelas cada tela fica na sua", "With two windows each screen has its own")); return; }
    auto& lo = Settings::values.layout_option;
    gEdit.layoutBefore = (int)lo.GetValue();
    EditGet(gEdit.saved);
    gEdit.opacSalva = Settings::values.custom_second_layer_opacity.GetValue();
    gPrevia.layout = gEdit.layoutBefore;
    std::copy(gEdit.saved, gEdit.saved + 8, gPrevia.c);
    gPrevia.opac = gEdit.opacSalva;
    gPrevia.on = true;
    if (lo.GetValue() != Settings::LayoutOption::CustomLayout)
    {
        // start from what is on the screen now
        const auto& L = gWindow.GetFramebufferLayout();
        const auto& t = L.top_screen;
        const auto& b = L.bottom_screen;
        u16 r[8] = { (u16)t.left, (u16)t.top, (u16)std::max(40u, t.right - t.left), (u16)std::max(24u, t.bottom - t.top),
                     (u16)b.left, (u16)b.top, (u16)std::max(32u, b.right - b.left), (u16)std::max(24u, b.bottom - b.top) };
        // (0.8.1, Astra F07) which screens are SHOWN comes from the layout's flags: a single-screen layout computes a
        // full-size rectangle for the hidden screen too (before, that one became a second big screen right on top of
        // the visible one). The hidden one starts small in a corner: the bottom one bottom right, the top one top left
        const bool cimaVisivel = L.top_screen_enabled && t.right > t.left;
        const bool baixoVisivel = L.bottom_screen_enabled && b.right > b.left;
        if (!baixoVisivel)
        {
            r[6] = (u16)(L.width / 4); r[7] = (u16)(r[6] * 3 / 4); r[4] = (u16)(L.width - r[6] - 10); r[5] = (u16)(L.height - r[7] - 10);
        }
        else if (!cimaVisivel)
        {
            r[2] = (u16)(L.width / 4); r[3] = (u16)(r[2] * 3 / 5); r[0] = 10; r[1] = 10;
        }
        EditSet(r);
        lo.SetValue(Settings::LayoutOption::CustomLayout);
        ApplyLive();
    }
    gEdit.on = true;
    gEdit.drag = -1;
    {
        u16 r[8];
        EditGet(r);
        fprintf(stderr, "editor: aberto (disposição antes %d): cima %d,%d %dx%d  baixo %d,%d %dx%d\n", gEdit.layoutBefore,
                r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
    }
}
static void TelaUnicaAplica(bool forcar);
static void StopLayoutEdit(bool keep)
{
    if (!gEdit.on) return;
    gEdit.on = false;
    gEdit.drag = -1;
    gPrevia.on = false;
    if (!gEdit.cena.empty())   // (v0.8) a scene's own layout: saved for that scene, the player's layout untouched
    {
        const std::string cena = gEdit.cena;
        gEdit.cena.clear();
        if (keep)
        {
            u16 r[8];
            EditGet(r);
            const auto& L = gWindow.GetFramebufferLayout();
            const float W = (float)std::max(1u, L.width), H = (float)std::max(1u, L.height);
            std::array<int, 15> a {};
            for (int i = 0; i < 8; i++) a[i] = (int)std::lround(r[i] * 1000.f / ((i % 2) ? H : W));
            a[8] = Settings::values.custom_second_layer_opacity.GetValue();
            a[9] = gEdit.camada;
            a[10] = gEdit.ocultar;
            for (int i = 0; i < 4; i++) a[11 + i] = (int)std::lround(gEdit.crop[i] * 1000.f);   // (16/12) the crop
            gCenas[cena] = a;
            SaveConfig();
        }
        TelaUnicaAplica(true);
        Toast(keep ? T("Disposição salva para a cena: ", "Layout saved for the scene: ") + NomeDaCena(cena) : T("Disposição da cena cancelada", "Scene layout cancelled"));
        return;
    }
    if (!keep)
    {
        EditSet(gEdit.saved);
        Settings::values.custom_second_layer_opacity.SetValue(gEdit.opacSalva);
        Settings::values.layout_option.SetValue((Settings::LayoutOption)gEdit.layoutBefore);
    }
    ApplyLive();   // (saves config.ini)
    Toast(keep ? T("Posição das telas salva (Tela > Disposição: Personalizada)", "Screens' places saved (Screen > Layout: Custom)") : T("Posição das telas cancelada", "Screens' places cancelled"));
}
// (v0.8) Tela única > Personalizar esta cena: the editor on the scene of now (16/12: a function, also for the test aid
// PORTE_EDITAR_CENA=<s>)
static void IniciaEditorCena()
{
    if (gCenaAtual.empty()) { Toast(T("Ainda não sei qual é a cena: volte ao jogo um instante", "The scene is not known yet: go back to the game for a moment")); return; }
    gMenu.open = false;
    StartLayoutEdit();
    gEdit.cena = gCenaAtual;
    const std::array<int, 15>* const ja = CenaDe(gCenaAtual);   // (17/12, revisão) the player's or the default one
    gEdit.camada = ja ? (*ja)[9] : 0;
    gEdit.ocultar = ja ? (*ja)[10] : 0;
    // (16/12) the scene's crop, shown live while editing (whole screen when it has none; the walking scene with the
    // minimap: the minimap's part, as the game shows it)
    gEdit.crop[0] = 0; gEdit.crop[1] = 0; gEdit.crop[2] = 1; gEdit.crop[3] = 1;
    if (ja && (*ja)[13] > (*ja)[11] + 20 && (*ja)[14] > (*ja)[12] + 20 && !((*ja)[11] <= 0 && (*ja)[12] <= 0 && (*ja)[13] >= 1000 && (*ja)[14] >= 1000))
        for (int i = 0; i < 4; i++) gEdit.crop[i] = std::clamp((*ja)[11 + i] / 1000.f, 0.f, 1.f);
    else if (gMomento == TelaUnica::Momento::Campo && gCfg.rotomMinimapa) gEdit.crop[1] = 0.30f;
    std::copy(gEdit.crop, gEdit.crop + 4, Layout::g_porte_recorte);
    Layout::g_porte_recorte_baixo = true;
    Layout::g_porte_ocultar = 0;
    Layout::g_porte_forma_baixo = 0;
    gEdit.sel = 1;
    gEdit.ajuda = false;
    Core::System::GetInstance().GPU().Renderer().UpdateCurrentFramebufferLayout();
    Toast(T("Arraste e redimensione as telas. ", "Drag and resize the screens. ") + TeclaNome(TE_Salvar) + T(" salva para esta cena, Esc cancela. ", " saves for this scene, Esc cancels. ") +
          TeclaNome(TE_Ajuda) + T(" mostra todos os controles", " shows all the controls"), 6000);
}
// its mouse and keys (true: used here)
static bool LayoutEditEvent(const SDL_Event& e)
{
    if (!gEdit.on) return false;
    if (e.type == SDL_KEYDOWN)
    {
        if (e.key.keysym.scancode == SDL_SCANCODE_ESCAPE) { StopLayoutEdit(false); return true; }   // (always Esc)
        if (EhTecla(TE_Salvar, e.key.keysym.scancode)) { StopLayoutEdit(true); return true; }
        if (EhTecla(TE_Encher, e.key.keysym.scancode))   // (v0.8) the screen under the mouse fills the whole window
        {
            int mx, my;
            SDL_GetMouseState(&mx, &my);
            float x = 0, y = 0;
            gWindow.ToDrawable(mx, my, x, y);
            u16 r[8];
            EditGet(r);
            auto dentro = [&](int k) { return x >= r[k * 4] && x < r[k * 4] + r[k * 4 + 2] && y >= r[k * 4 + 1] && y < r[k * 4 + 1] + r[k * 4 + 3]; };
            const int k = dentro(1) ? 1 : 0;   // (outside both: the top screen)
            const auto& L = gWindow.GetFramebufferLayout();
            const float W = (float)std::max(1u, L.width), H = (float)std::max(1u, L.height);
            const float asp = k == 0 ? 400.f * Layout::g_porte_top_wide / 240.f : 320.f / 240.f;
            float w = W, h = W / asp;
            if (h > H) { h = H; w = H * asp; }
            r[k * 4] = (u16)((W - w) / 2); r[k * 4 + 1] = (u16)((H - h) / 2); r[k * 4 + 2] = (u16)w; r[k * 4 + 3] = (u16)h;
            EditSet(r);
            ApplyLive();
            Toast(k == 0 ? T("Tela de cima na janela inteira", "Top screen fills the window") : T("Tela de baixo na janela inteira", "Bottom screen fills the window"));
            return true;
        }
        if (!gEdit.cena.empty() && EhTecla(TE_Camada, e.key.keysym.scancode))   // (v0.8) which screen goes over the other
        {
            gEdit.camada ^= 1;
            Toast(gEdit.camada ? T("Camada: a tela de cima fica por cima", "Layer: the top screen goes over") : T("Camada: a tela de baixo fica por cima", "Layer: the bottom screen goes over"));
            return true;
        }
        if (!gEdit.cena.empty() && EhTecla(TE_Ocultar, e.key.keysym.scancode))   // (v0.8) hide a screen in this scene
        {
            gEdit.ocultar = (gEdit.ocultar + 1) % 3;
            Toast(gEdit.ocultar == 1 ? T("Nesta cena: tela de baixo escondida", "In this scene: bottom screen hidden")
                  : gEdit.ocultar == 2 ? T("Nesta cena: tela de cima escondida", "In this scene: top screen hidden")
                                       : T("Nesta cena: as duas telas", "In this scene: both screens"));
            return true;
        }
        // (16/12) more controls (F1 lists them all on the screen)
        const SDL_Scancode sc = e.key.keysym.scancode;
        const bool shift = TeclaSegura(TE_Rapido);
        const auto& L0 = gWindow.GetFramebufferLayout();
        auto aplica = [] { ApplyLive(); Core::System::GetInstance().GPU().Renderer().UpdateCurrentFramebufferLayout(); };
        if (EhTecla(TE_Ajuda, sc)) { gEdit.ajuda = !gEdit.ajuda; return true; }
        if (EhTecla(TE_Tela, sc))
        {
            gEdit.sel ^= 1;
            Toast(gEdit.sel ? T("Agora você mexe na tela de baixo", "Now you move the bottom screen") : T("Agora você mexe na tela de cima", "Now you move the top screen"));
            return true;
        }
        if (EhTecla(TE_Esq, sc) || EhTecla(TE_Dir, sc) || EhTecla(TE_Cima, sc) || EhTecla(TE_Baixo, sc))
        {
            u16 r[8];
            EditGet(r);
            const int k = gEdit.sel, step = shift ? 10 : 1;
            int x = r[k * 4], y = r[k * 4 + 1];
            if (EhTecla(TE_Esq, sc)) x -= step; else if (EhTecla(TE_Dir, sc)) x += step;
            else if (EhTecla(TE_Cima, sc)) y -= step; else y += step;
            r[k * 4] = (u16)std::clamp(x, 0, std::max(0, (int)L0.width - 20));
            r[k * 4 + 1] = (u16)std::clamp(y, 0, std::max(0, (int)L0.height - 20));
            EditSet(r);
            aplica();
            return true;
        }
        if (EhTecla(TE_CentroH, sc) || EhTecla(TE_CentroV, sc))   // centred across / up and down
        {
            u16 r[8];
            EditGet(r);
            const int k = gEdit.sel;
            if (EhTecla(TE_CentroH, sc)) r[k * 4] = (u16)std::max(0, ((int)L0.width - r[k * 4 + 2]) / 2);
            else r[k * 4 + 1] = (u16)std::max(0, ((int)L0.height - r[k * 4 + 3]) / 2);
            EditSet(r);
            aplica();
            return true;
        }
        if (EhTecla(TE_OpacMenos, sc) || EhTecla(TE_OpacMais, sc))   // the bottom screen's opacity
        {
            auto& op = Settings::values.custom_second_layer_opacity;
            const int v = std::clamp((int)op.GetValue() + (EhTecla(TE_OpacMais, sc) ? 5 : -5), 10, 100);
            op.SetValue((u16)v);
            aplica();
            Toast(T("Opacidade da tela de baixo: ", "Bottom screen opacity: ") + std::to_string(v) + "%");
            return true;
        }
        if (!gEdit.cena.empty() && EhTecla(TE_SemRecorte, sc))   // the whole bottom screen again (no crop)
        {
            gEdit.crop[0] = gEdit.crop[1] = 0; gEdit.crop[2] = gEdit.crop[3] = 1;
            std::copy(gEdit.crop, gEdit.crop + 4, Layout::g_porte_recorte);
            u16 r[8];
            EditGet(r);
            r[7] = (u16)std::max(24, r[6] * 3 / 4);   // (the bottom screen's own shape, 4:3)
            EditSet(r);
            aplica();
            Toast(T("Recorte tirado: a tela de baixo inteira", "Crop removed: the whole bottom screen"));
            return true;
        }
        if (!gEdit.cena.empty() && EhTecla(TE_Recorte, sc)) return true;   // (held for the crop: not for the game)
        return false;
    }
    if (e.type != SDL_MOUSEBUTTONDOWN && e.type != SDL_MOUSEBUTTONUP && e.type != SDL_MOUSEMOTION && e.type != SDL_MOUSEWHEEL) return false;
    int mx, my;
    SDL_GetMouseState(&mx, &my);
    float x = 0, y = 0;
    gWindow.ToDrawable(mx, my, x, y);
    u16 r[8];
    EditGet(r);
    auto inside = [&](int k) { return x >= r[k * 4] && x < r[k * 4] + r[k * 4 + 2] && y >= r[k * 4 + 1] && y < r[k * 4 + 1] + r[k * 4 + 3]; };
    const int under = inside(1) ? 1 : inside(0) ? 0 : -1;   // (the bottom screen is drawn over the top one)
    const auto& L = gWindow.GetFramebufferLayout();
    // (16/12) R + drag over the bottom screen = show only that part of it (crop, like the minimap); the screen takes the
    // part's shape. A part of a part works (it narrows what is shown now)
    const bool rHeld = !gEdit.cena.empty() && TeclaSegura(TE_Recorte);
    if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT && rHeld && under == 1)
    {
        gEdit.cropDrag = true;
        gEdit.cropA[0] = gEdit.cropB[0] = x; gEdit.cropA[1] = gEdit.cropB[1] = y;
        return true;
    }
    if (gEdit.cropDrag && e.type == SDL_MOUSEMOTION) { gEdit.cropB[0] = x; gEdit.cropB[1] = y; return true; }
    if (gEdit.cropDrag && e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT)
    {
        gEdit.cropDrag = false;
        const float bx = r[4], by = r[5], bw = std::max<float>(1, r[6]), bh = std::max<float>(1, r[7]);
        float u0 = std::clamp((gEdit.cropA[0] - bx) / bw, 0.f, 1.f), u1 = std::clamp((x - bx) / bw, 0.f, 1.f);
        float v0 = std::clamp((gEdit.cropA[1] - by) / bh, 0.f, 1.f), v1 = std::clamp((y - by) / bh, 0.f, 1.f);
        if (u0 > u1) std::swap(u0, u1);
        if (v0 > v1) std::swap(v0, v1);
        if (u1 - u0 < 0.05f || v1 - v0 < 0.05f) { Toast(T("Recorte pequeno demais", "Crop too small")); return true; }
        float* c = gEdit.crop;
        const float nc[4] = { c[0] + u0 * (c[2] - c[0]), c[1] + v0 * (c[3] - c[1]), c[0] + u1 * (c[2] - c[0]), c[1] + v1 * (c[3] - c[1]) };
        std::copy(nc, nc + 4, c);
        std::copy(c, c + 4, Layout::g_porte_recorte);
        // the screen takes the part's shape (same width; the height follows, kept inside the window)
        const float asp = ((c[2] - c[0]) * 320.f) / std::max(1e-3f, (c[3] - c[1]) * 240.f);
        float w = (float)r[6], h = w / asp;
        if (h > L.height) { h = (float)L.height; w = h * asp; }
        r[6] = (u16)std::max(32.f, w);
        r[7] = (u16)std::max(24.f, h);
        r[5] = (u16)std::clamp((int)r[5], 0, std::max(0, (int)L.height - r[7]));
        EditSet(r);
        ApplyLive();
        Core::System::GetInstance().GPU().Renderer().UpdateCurrentFramebufferLayout();
        Toast(T("Recorte aplicado (", "Crop applied (") + TeclaNome(TE_SemRecorte) + T(" volta a tela inteira)", " shows the whole screen again)"));
        return true;
    }
    if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT && under >= 0)
    {
        gEdit.drag = under;
        gEdit.sel = under;   // (16/12: the arrows, H and V act on the screen clicked last)
        gEdit.grabX = x - r[under * 4];
        gEdit.grabY = y - r[under * 4 + 1];
    }
    else if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) gEdit.drag = -1;
    else if (e.type == SDL_MOUSEMOTION && gEdit.drag >= 0)
    {
        const int k = gEdit.drag;
        r[k * 4] = (u16)std::clamp((int)(x - gEdit.grabX), 0, std::max(0, (int)L.width - 20));
        r[k * 4 + 1] = (u16)std::clamp((int)(y - gEdit.grabY), 0, std::max(0, (int)L.height - 20));
        EditSet(r);
        ApplyLive();
    }
    else if (e.type == SDL_MOUSEWHEEL && under >= 0)
    {
        // the size around the screen's centre; the shape stays (top 400:240 or 16:9, bottom 320:240)
        const int k = under;
        gEdit.sel = under;
        const float passo = (SDL_GetModState() & KMOD_CTRL) ? 1.01f : 1.08f;   // (16/12: Ctrl = fine, 1%)
        const float f = e.wheel.y > 0 ? passo : 1 / passo;
        const float cx = r[k * 4] + r[k * 4 + 2] / 2.f, cy = r[k * 4 + 1] + r[k * 4 + 3] / 2.f;
        const float ratio = (float)r[k * 4 + 3] / r[k * 4 + 2];
        const float w = std::clamp(r[k * 4 + 2] * f, k == 0 ? 120.f : 96.f, (float)L.width * 2);
        const float h = w * ratio;
        r[k * 4 + 2] = (u16)w;
        r[k * 4 + 3] = (u16)h;
        r[k * 4] = (u16)std::max(0.f, cx - w / 2);
        r[k * 4 + 1] = (u16)std::max(0.f, cy - h / 2);
        EditSet(r);
        ApplyLive();
    }
    return true;
}

// ---------------------------------------------------------------------------
// Rewind (Sistema > Voltar no tempo, Backspace): every rewindEvery seconds the core makes a state at its safe point
// (System::porte_rewind_save) and hands it raw; a worker thread compresses it (zstd 1) into a ring of rewindKeep
// seconds. The key loads the newest point (pressed again / held: older ones); the newer points are dropped.
// ---------------------------------------------------------------------------
// (22/11) the rewind stays in the code but OFF (the user's choice: each point pauses the game ~0.2 s - FPS dips every few
// seconds). 1 = back in the menu / shortcuts / config. The core's safe-point hooks cost nothing while nobody asks.
struct RewindPoint { std::vector<u8> data; double t; };
struct Rewind
{
    std::mutex m;
    std::condition_variable cv;
    std::deque<RewindPoint> ring;   // oldest first
    std::vector<u8> raw;            // waiting for the worker
    std::vector<u8> spare;          // a raw buffer the worker is done with: the core writes the next point into it
    double rawT = 0;
    bool hasRaw = false, quit = false;
    std::thread worker;
    double nextAt = 0, lastPress = 0;
    int back = 0;                   // how many points back the last presses went
    double rawMsSum = 0; int rawCount = 0;   // (how long the game stood still for each point: the log)
};
static Rewind gRw;
static void RewindWorker()
{
    for (;;)
    {
        std::vector<u8> raw;
        double t;
        {
            std::unique_lock lk(gRw.m);
            gRw.cv.wait(lk, [] { return gRw.quit || gRw.hasRaw; });
            if (gRw.quit) return;
            raw.swap(gRw.raw);
            t = gRw.rawT;
            gRw.hasRaw = false;
        }
        std::vector<u8> full;
        try { full = Core::System::GetInstance().PorteFinishState(raw, 1); }
        catch (const std::exception& e) { fprintf(stderr, "rewind: falha ao comprimir (%s)\n", e.what()); continue; }
        catch (...) { fprintf(stderr, "rewind: falha ao comprimir\n"); continue; }
        raw.clear();   // (keeps its memory: handed back to the core for the next point)
        std::lock_guard lk(gRw.m);
        gRw.spare = std::move(raw);
        gRw.ring.push_back({ std::move(full), t });
        const size_t keep = (size_t)std::max(2, gCfg.rewindKeep / std::max(1, gCfg.rewindEvery));
        while (gRw.ring.size() > keep) gRw.ring.pop_front();
    }
}
static void RewindStart(Core::System& system)
{
    if (!PORTE_REWIND_HABILITADO) return;
    system.porte_rewind_sink = [](std::vector<u8>&& raw) {
        std::lock_guard lk(gRw.m);
        gRw.raw = std::move(raw);   // (a point the worker had not taken yet is replaced: the newer one wins)
        gRw.rawT = NowSec();
        gRw.hasRaw = true;
        gRw.cv.notify_one();
    };
    if (!gRw.worker.joinable()) gRw.worker = std::thread(RewindWorker);
}
static void RewindStop(Core::System& system)
{
    system.porte_rewind_sink = nullptr;
    { std::lock_guard lk(gRw.m); gRw.quit = true; }
    gRw.cv.notify_all();
    if (gRw.worker.joinable()) gRw.worker.join();
}
// main loop, while the game runs: time for a new point?
static void RewindTick(Core::System& system, bool running)
{
    if (!gCfg.rewindOn || !running) return;
    const double now = NowSec();
    if (gRw.nextAt <= 0) gRw.nextAt = now + gCfg.rewindEvery;
    if (now < gRw.nextAt || system.porte_rewind_save || system.porte_rewind_load) return;
    gRw.nextAt = now + gCfg.rewindEvery;
    {
        std::lock_guard lk(gRw.m);
        if (!gRw.spare.empty() || gRw.spare.capacity()) system.porte_rewind_spare = std::move(gRw.spare);
        gRw.spare = {};
    }
    system.porte_rewind_save = true;
}
// the key: back to the newest point; pressed again within 2 s (or held), one point further back each time
static void RewindPress(bool repeat)
{
    auto& system = Core::System::GetInstance();
    const double now = NowSec();
    if (repeat && now - gRw.lastPress < 0.4) return;
    if (!gCfg.rewindOn) { Toast(T("Rewind desligado (Sistema > Voltar no tempo)", "Rewind is off (System > Rewind)")); return; }
    std::lock_guard lk(gRw.m);
    if (gRw.ring.empty()) { Toast(T("Ainda não há para onde voltar", "Nothing to go back to yet")); return; }
    gRw.back = now - gRw.lastPress < 2.0 ? gRw.back + 1 : 0;
    gRw.lastPress = now;
    // pressed again: the newest point was loaded a moment ago - one before it
    RewindPoint pt = std::move(gRw.ring.back());
    gRw.ring.pop_back();
    if (gRw.back > 0 && !gRw.ring.empty()) { pt = std::move(gRw.ring.back()); gRw.ring.pop_back(); }
    const int secs = (int)std::lround(now - pt.t);
    system.porte_rewind_buf = pt.data;   // (a copy stays as the newest point: pressing again goes before it)
    system.porte_rewind_load = true;
    gRw.ring.push_back(std::move(pt));
    gRw.nextAt = now + gCfg.rewindEvery;
    Toast(T("Voltou ", "Went back ") + std::to_string(secs) + T(" s", " s"));
    fprintf(stderr, "rewind: voltou %d s (%zu pontos guardados)\n", secs, gRw.ring.size());
}

static std::string ShotPath()
{
    std::string dir = gDataDir + "capturas\\";
    CreateDirectoryW(Widen(dir).c_str(), nullptr);
    char b[64];
    time_t t = time(nullptr);
    strftime(b, sizeof(b), "_%Y%m%d_%H%M%S.bmp", localtime(&t));
    // (named after the running game: pokemon_ultramoon_..., pokemon_sun_...)
    std::string game = Jogos::gAtual ? std::string(Jogos::gAtual->nome) : std::string("alola");
    std::string slug;
    for (char c : game) if (c != ' ') slug += (char)tolower((unsigned char)c);
    // (23/12, Astra F1) two in the same second had the same name and the second one took the place of the first: _2, _3...
    const std::string base = dir + "pokemon_" + slug + b;
    std::string nome = base;
    for (int n = 2; n < 1000 && GetFileAttributesW(Widen(nome).c_str()) != INVALID_FILE_ATTRIBUTES; n++) nome = base.substr(0, base.size() - 4) + "_" + std::to_string(n) + ".bmp";
    return nome;
}

// ---------------------------------------------------------------------------
// menu pages
// ---------------------------------------------------------------------------
// Gráficos > Fluidez: the menu's interpolation choice to interp_rec (it takes it at the next renderer:
// game start, restart, state load). Background tests stay at the original 30 unless PORTE_INTERP says so
static void ApplyInterp()
{
#ifdef PORTE_SEM_GERADOR
    if (getenv("PORTE_HIDDEN") && !getenv("PORTE_INTERP_MENU")) return;
    InterpRec::Configure(gCfg.interpFps < 0 ? std::max(60, MonitorHz()) : gCfg.interpFps);
#endif
}

static bool gReiniciar = false;
static void TentaReiniciar();
static void ReiniciaJogo()
{
    if (Jogos::gAtual) ModMonta(gProgramId, Jogos::gAtual->nome);   // (0.9) the mods on the list, built before the reload
    gModNoBoot = ModActiveNameDisco();
    gReiniciar = true;
    TentaReiniciar();
}
// (22/12, Astra S05) the core refuses the restart while another request (a state being saved) waits: asked again in the
// main loop until it is taken (before: "restarted" on screen and nothing happened)
static void TentaReiniciar()
{
    if (gReiniciar && Core::System::GetInstance().SendSignal(Core::System::Signal::Reset)) gReiniciar = false;
}

// (v0.8) Tela única: the layout follows the moment the game's UI reports (gMomento, tela_unica.h):
//   only the top screen     - walking, the battle turn, surfing (the bottom screen is a map / an empty background)
//   panel                   - the battle choice / moves, any other bottom-screen view waiting: the top screen fills the
//                             window and the bottom one sits over its lower-right corner, slightly see-through, clickable
//   side by side            - the X menu, the bag, the Pokédex (both screens matter)
//   bottom screen large     - the party, Poké Pelago, Festival Plaza (the game is on the bottom screen)
// Holding the peek shortcut shows the panel anywhere. The player's own layout is kept and put back when it is off.
static bool gEspiar = false;
static bool gEspiarTecla = false, gPeekLt = false;   // (23/12, Astra F4) who holds it: the key, the controller's LT. It ends when both let go
static void EspiarAtualiza();
// (16/12 noite 6) the battle panel shows only the buttons (Layout::g_porte_forma_baixo): 1 = the choice, 2 = the move
// list (3 = with the Z move chosen); set by the detector from the views on screen (the last one stays through the game's slides), 0 out of battle
static int gFormaBatalha = 0;
// (16/12 noite 6, usuário: "quando usa o golpe a UI fica na batalha") one of the battle's menus (the choice or the move
// list) is on screen; none = the move is happening: the panel hides. Between the choice and the moves the choice's view
// stays visible all along (measured both ways), so the panel does not blink there
static bool gSelecaoBatalha = false;
// (17/12, usuário: "o resto da UI de outras coisas ficaram cortadas") another screen over the battle's choice: the bag
// (app::bag::), the party list, a yes/no, a battle view taking input that is not the choice / the moves. The choice's
// view stays "visible" behind them, so the panel kept the buttons' shapes and cut that screen: now it is whole
static bool gOutraTelaBatalha = false;
static bool gToqueBloqueado = false;   // (v0.8) the minimap is on screen: a click there is not a touch (it would land elsewhere)
// (16/12, v0.8) the controller's cursor over the bottom screen (CursorPadTick / DrawOverlay)
struct CursorPad { bool on = false, down = false; float x = 0, y = 0; Uint64 lastMove = 0; };
static CursorPad gCursorPad;
static void TelaUnicaRestaura()
{
    if (!gTelaUnicaAtiva) return;
    auto& v = Settings::values;
    // (17/12, revisão) with two windows the layout must stay "separate windows": the player's goes where two windows
    // keep the one to go back to
    if (gCfg.dualWindow) gCfg.layoutBeforeDual = gTelaAntes.layout;
    else v.layout_option.SetValue((Settings::LayoutOption)gTelaAntes.layout);
    v.swap_screen.SetValue(gTelaAntes.swap);
    v.custom_top_x.SetValue(gTelaAntes.c[0]); v.custom_top_y.SetValue(gTelaAntes.c[1]); v.custom_top_width.SetValue(gTelaAntes.c[2]);
    v.custom_top_height.SetValue(gTelaAntes.c[3]); v.custom_bottom_x.SetValue(gTelaAntes.c[4]); v.custom_bottom_y.SetValue(gTelaAntes.c[5]);
    v.custom_bottom_width.SetValue(gTelaAntes.c[6]); v.custom_bottom_height.SetValue(gTelaAntes.c[7]);
    v.custom_second_layer_opacity.SetValue(gTelaAntes.opac);
    gTelaUnicaAtiva = false;
    Layout::g_porte_forma_baixo = 0;
    Layout::g_porte_recorte_baixo = false;
    Layout::g_porte_circulo_baixo = false;
    Layout::g_porte_ocultar = 0;
    gToqueBloqueado = false;
    auto& sys = Core::System::GetInstance();
    if (sys.IsPoweredOn()) sys.GPU().Renderer().UpdateCurrentFramebufferLayout();
}
// (16/12, noite 6) "Inverter telas" while the Tela única is on: it used to swap the screens behind its back (the top screen went
// stretched into the bottom one's corner box, the bottom one stretched over the window); now it changes only the
// player's own layout (used when the Tela única is off) and says so
static void InverterTelas(bool b)
{
    if (!gTelaUnicaAtiva) { Settings::values.swap_screen.SetValue(b); return; }
    gTelaAntes.swap = b;
    Toast(T("Inverter telas vale com a Tela única desligada (aqui: Personalizar esta cena)",
            "Swap screens applies with Single screen off (here: Customize this scene)"));
}
// choosing a layout (menu or shortcut) turns the Tela única off first, so the choice really shows
static void DesligaTelaUnicaParaDisposicao()
{
    if (!gCfg.telaUnica) return;
    gCfg.telaUnica = false;
    TelaUnicaRestaura();
    Toast(T("Tela única desligada", "Single screen off"));
}
// (v0.8) every Tela única layout as one state, in the custom layout: the two rectangles (window pixels), the part of
// the bottom screen shown (0..1), its opacity, which screen is hidden and the layer. Moments that keep the top screen
// full share the very same top rectangle (no jump between walking, the minimap, the Rotom's talk and the battle
// panel); a real change slides there in kAnimMs (ease out), the bottom screen fading in / out and the crop growing
struct EstadoTela { float t[4], b[4], c[4]; float opac; int ocultar; bool swap; int forma; };
static bool gTelaAnimando = false;
static void TelaUnicaAplica(bool forcar = false)
{
    using TelaUnica::Momento;
    auto& sys = Core::System::GetInstance();
    // (16/12, noite 6) upright screens: the custom layout turns the window sideways and the Tela única's rectangles came out
    // stretched in a corner - it pauses (the player's layout comes back) while they are on
    const bool emPe = Settings::values.upright_screen.GetValue();
    if (!gCfg.telaUnica || emPe || gCfg.dualWindow || gPhoto.on || gEdit.on || !sys.IsPoweredOn()) { if (!gCfg.telaUnica || emPe) TelaUnicaRestaura(); gTelaAnimando = false; return; }
    enum Disp { Manter, SoCima, Painel, Lado, BaixoGrande, Minimapa, Cena };
    Disp d = Manter;
    switch (gMomento)
    {
    case Momento::Campo: case Momento::BatalhaTurno: case Momento::Surf: case Momento::CampoEvento: case Momento::Titulo: d = SoCima; break;
    case Momento::RotomFala: d = Painel; break;   // (the whole bottom screen: the Rotom's talk and answers, clickable)
    case Momento::BatalhaEscolha: case Momento::BatalhaGolpes: case Momento::BaixoAtivo: d = Painel; break;
    case Momento::MenuX: case Momento::Mochila: case Momento::Pokedex: d = Lado; break;
    case Momento::Equipe: case Momento::Pelago: case Momento::Plaza: d = BaixoGrande; break;
    default: break;
    }
    static bool batalhaComPainel = false;
    // (16/12, usuário: "em batalha a tela fica saindo e voltando") once the battle's panel opened (the first choice), the
    // turns keep what is on the screen until the battle ends - before, every turn hid the bottom screen and the next
    // choice brought it back. The battle's opening (before the first choice) still shows the top screen only
    {
        if (gMomento == Momento::BatalhaEscolha || gMomento == Momento::BatalhaGolpes) batalhaComPainel = true;
        else if (gMomento != Momento::BatalhaTurno && gMomento != Momento::Desconhecido && gMomento != Momento::BaixoAtivo) batalhaComPainel = false;
        if (gMomento == Momento::BatalhaTurno && batalhaComPainel && gSelecaoBatalha) d = Manter;
    }
    // (v0.8) Rotom minimap: walking keeps the Rotom's screen in the top-right corner
    if (d == SoCima && gMomento == Momento::Campo && gCfg.rotomMinimapa) d = Minimapa;
    if (gEspiar && (d == SoCima || d == Manter || d == Minimapa)) d = Painel;
    const std::array<int, 15>* const cenaPropria = CenaDe(gCenaAtual);
    // (Personalizar esta cena) - the walking scene's own layout is where the minimap goes: with the minimap off, walking
    // shows the top screen only (the layout stays saved for when it is turned on again)
    if (!gEspiar && cenaPropria && !(gMomento == Momento::Campo && !gCfg.rotomMinimapa)) d = Cena;
    static Disp ultima = Manter;
    // (16/12 noite 6, queda no Sun: C0000005 lendo a[10] de um ponteiro nulo) "keep what is on the screen" after a scene's
    // own layout, on a scene without one (a yes/no window with its default scene, then an unknown screen): the last
    // scene's numbers are kept here and used again; with none kept, the top screen only
    static std::array<int, 15> cenaUltima {};
    static bool temCenaUltima = false;
    if (cenaPropria) { cenaUltima = *cenaPropria; temCenaUltima = true; }
    if (d == Manter) d = ultima == Manter ? SoCima : ultima;
    if (d == Cena && !cenaPropria && !temCenaUltima) d = SoCima;

    // ---- the target state
    const auto& L = gWindow.GetFramebufferLayout();
    const float W = (float)std::max(1u, L.width), H = (float)std::max(1u, L.height);
    const float asp = 400.f * Layout::g_porte_top_wide / 240.f;
    float tw = W, th = W / asp;
    if (th > H) { th = H; tw = H * asp; }
    const float tx = (W - tw) / 2, ty = (H - th) / 2;
    static const float kTudo[4] = { 0.f, 0.f, 1.f, 1.f }, kMapa[4] = { 0.0f, 0.30f, 1.0f, 1.0f };   // (the Rotom's screen without its eyes)
    auto ret = [](float* r, float x, float y, float w, float h) { r[0] = x; r[1] = y; r[2] = w; r[3] = h; };
    EstadoTela alvo {};
    std::copy(kTudo, kTudo + 4, alvo.c);
    // (16/12 noite 6) the battle panel cut to the buttons' shapes, fully opaque (the panel's own moments only: the bag,
    // the party list and a yes/no in battle are whole screens)
    const bool painelBatalha = gMomento == Momento::BatalhaEscolha || gMomento == Momento::BatalhaGolpes ||
                               (batalhaComPainel && (gMomento == Momento::BatalhaTurno || gMomento == Momento::Desconhecido));
    alvo.forma = (d == Painel && painelBatalha && !gEspiar && !gOutraTelaBatalha) ? gFormaBatalha : 0;
    alvo.opac = 0.92f;
    ret(alvo.t, tx, ty, tw, th);
    const float mmw = tw * 0.30f, mmh = mmw / ((320.f * (kMapa[2] - kMapa[0])) / (240.f * (kMapa[3] - kMapa[1]))), mm = th * 0.025f;
    const float pnh = th * 0.42f, pnw = pnh * 4.f / 3.f, pm = th * 0.02f;
    switch (d)
    {
    case SoCima:   // (the bottom screen fades out where the minimap would be)
        ret(alvo.b, tx + tw - mmw - mm, ty + mm, mmw, mmh); std::copy(kMapa, kMapa + 4, alvo.c); alvo.opac = 0.f; alvo.ocultar = 1;
        // (16/12 noite 6) a move being used: the battle's buttons fade out where they are, still cut to their shapes (they
        // slid to the minimap's corner as a whole rectangle)
        if (gMomento == Momento::BatalhaTurno && gFormaBatalha && !gOutraTelaBatalha)
        {
            ret(alvo.b, tx + tw - pnw - pm, ty + th - pnh - pm, pnw, pnh);
            std::copy(kTudo, kTudo + 4, alvo.c);
            alvo.forma = gFormaBatalha;
        }
        break;
    case Minimapa:
        ret(alvo.b, tx + tw - mmw - mm, ty + mm, mmw, mmh); std::copy(kMapa, kMapa + 4, alvo.c); alvo.opac = 0.88f; break;
    case Painel:
    {
        // in the field (the Rotom talking, the Poké Ride list, the field menu's other screens) the dialogue box is at the
        // bottom of the top screen: the panel goes to the top-right corner (where the minimap is, so it grows from it);
        // in battles the lower-right corner (the battle's own boxes are on the left)
        const bool campo = gMomento == Momento::RotomFala || gEspiar || gCenaAtual.rfind("App::FieldMenu::", 0) == 0;
        ret(alvo.b, tx + tw - pnw - pm, campo ? ty + pm : ty + th - pnh - pm, pnw, pnh);
        break;
    }
    case Lado:
    {
        // side by side at the same height, centred
        const float h = std::min(H, W / (asp + 4.f / 3.f)), w1 = h * asp, w2 = h * 4.f / 3.f, x0 = (W - w1 - w2) / 2, y0 = (H - h) / 2;
        ret(alvo.t, x0, y0, w1, h); ret(alvo.b, x0 + w1, y0, w2, h); alvo.opac = 1.f;
        break;
    }
    case BaixoGrande:
    {
        // the bottom screen as large as possible on the left, the top screen small at the right
        const float bh = std::min(H, W / (4.f / 3.f + 0.45f)), bw = bh * 4.f / 3.f, x0 = std::max(0.f, (W - bw - bh * 0.45f) / 2);
        const float sw = std::min(W - x0 - bw, bh * 0.45f * asp / asp), sh = sw / asp;
        ret(alvo.b, x0, (H - bh) / 2, bw, bh); ret(alvo.t, x0 + bw, (H - bh) / 2, std::max(40.f, sw), std::max(24.f, sh)); alvo.opac = 1.f;
        break;
    }
    case Cena:
    {
        const auto& a = cenaPropria ? *cenaPropria : cenaUltima;
        // one rectangle mostly outside the window counts as hidden (the old way to hide a screen); one larger than the
        // window shrinks (same shape) and both are kept inside it
        float r[2][4];
        int ocultar = a[10];
        for (int s = 0; s < 2; s++)
        {
            float x = a[4 * s] / 1000.f * W, y = a[4 * s + 1] / 1000.f * H, w = std::max(32.f, a[4 * s + 2] / 1000.f * W), h = std::max(24.f, a[4 * s + 3] / 1000.f * H);
            const float vis = std::max(0.f, std::min(x + w, W) - std::max(x, 0.f)) * std::max(0.f, std::min(y + h, H) - std::max(y, 0.f));
            if (ocultar == 0 && vis < 0.25f * w * h) ocultar = s == 0 ? 2 : 1;
            if (w > W || h > H)
            {
                const float k = std::min(W / w, H / h), cx = x + w / 2, cy = y + h / 2;
                w *= k; h *= k; x = cx - w / 2; y = cy - h / 2;
            }
            x = std::clamp(x, 0.f, W - w); y = std::clamp(y, 0.f, H - h);
            r[s][0] = x; r[s][1] = y; r[s][2] = w; r[s][3] = h;
        }
        std::copy(r[0], r[0] + 4, alvo.t); std::copy(r[1], r[1] + 4, alvo.b);
        alvo.opac = std::clamp(a[8], 10, 100) / 100.f;
        alvo.swap = a[9] != 0;
        alvo.ocultar = ocultar;
        if (ocultar == 1) alvo.opac = 0.f;
        // (16/12) the scene's own crop (R + drag in the editor) wins; without one, walking shows the minimap's part
        const bool cortePropio = !(a[11] <= 0 && a[12] <= 0 && a[13] >= 1000 && a[14] >= 1000) && a[13] > a[11] + 20 && a[14] > a[12] + 20;
        if (cortePropio) { alvo.c[0] = a[11] / 1000.f; alvo.c[1] = a[12] / 1000.f; alvo.c[2] = a[13] / 1000.f; alvo.c[3] = a[14] / 1000.f; }
        else if (gMomento == Momento::Campo && gCfg.rotomMinimapa) std::copy(kMapa, kMapa + 4, alvo.c);   // (the walking scene: the minimap's part)
        // (16/12, noite 6, usuário: "telas baixas e esticadas") a scene is saved as parts of the window's width and
        // height, so on another window shape (maximized 1920x1009, 16:10, 21:9) each screen stretched. Now each one
        // keeps its real shape: a screen filling the window is the usual top screen (whole, centered); any other keeps
        // its height and the side it touches (left / right / center), and stays inside the window. Layers swapped by
        // the scene (a[9]) are left as they are
        if (!alvo.swap)
        {
            const float formaC = asp, formaB = (320.f * std::max(0.01f, alvo.c[2] - alvo.c[0])) / (240.f * std::max(0.01f, alvo.c[3] - alvo.c[1]));
            bool cimaCheia = false;
            for (int s = 0; s < 2; s++)
            {
                float* q = s == 0 ? alvo.t : alvo.b;
                const float forma = s == 0 ? formaC : formaB;
                if (q[2] >= W * 0.95f && q[3] >= H * 0.95f) { if (s == 0) { ret(q, tx, ty, tw, th); cimaCheia = true; continue; } }
                // with the top screen filling the window, the other one was placed over the game's picture: it goes to
                // the same spot of the picture (not over the black bars of a 16:10 window)
                else if (s == 1 && cimaCheia) ret(q, tx + q[0] / W * tw, ty + q[1] / H * th, q[2] / W * tw, q[3] / H * th);
                if (std::fabs(q[2] / q[3] - forma) / forma < 0.02f) continue;   // (already right: as saved)
                const bool esq = q[0] <= W * 0.02f, dir = q[0] + q[2] >= W * 0.98f;
                float h = q[3], w = h * forma;
                if (w > W) { w = W; h = w / forma; }
                const float cx = q[0] + q[2] / 2, cy = q[1] + q[3] / 2;
                float x = esq ? q[0] : dir ? q[0] + q[2] - w : cx - w / 2;
                float y = cy - h / 2;
                x = std::clamp(x, 0.f, W - w); y = std::clamp(y, 0.f, H - h);
                ret(q, x, y, w, h);
            }
        }
        break;
    }
    default: break;
    }
    ultima = d;
    if (alvo.forma && alvo.ocultar != 1) alvo.opac = 1.f;   // (the buttons alone, not see-through)

    // ---- from the state on the screen to the target (animated)
    constexpr double kAnimMs = 180.0;
    static EstadoTela atual {}, inicio {};
    static bool temAtual = false;
    static double t0 = 0;
    const double agora = (double)SDL_GetTicks64();
    auto igual = [](const EstadoTela& x, const EstadoTela& y) {
        for (int i = 0; i < 4; i++)
            if (std::fabs(x.t[i] - y.t[i]) > 0.5f || std::fabs(x.b[i] - y.b[i]) > 0.5f || std::fabs(x.c[i] - y.c[i]) > 0.001f) return false;
        return std::fabs(x.opac - y.opac) < 0.005f && x.ocultar == y.ocultar && x.swap == y.swap && x.forma == y.forma;
    };
    static EstadoTela ultimoAlvo {};
    const bool novoAlvo = !temAtual || !igual(alvo, ultimoAlvo);
    if (!novoAlvo && !gTelaAnimando && !forcar && gTelaUnicaAtiva) return;
    auto& v = Settings::values;
    if (!gTelaUnicaAtiva)
    {
        gTelaAntes.layout = (int)v.layout_option.GetValue();
        gTelaAntes.swap = v.swap_screen.GetValue();
        gTelaAntes.c[0] = v.custom_top_x.GetValue(); gTelaAntes.c[1] = v.custom_top_y.GetValue(); gTelaAntes.c[2] = v.custom_top_width.GetValue();
        gTelaAntes.c[3] = v.custom_top_height.GetValue(); gTelaAntes.c[4] = v.custom_bottom_x.GetValue(); gTelaAntes.c[5] = v.custom_bottom_y.GetValue();
        gTelaAntes.c[6] = v.custom_bottom_width.GetValue(); gTelaAntes.c[7] = v.custom_bottom_height.GetValue();
        gTelaAntes.opac = v.custom_second_layer_opacity.GetValue();
        gTelaUnicaAtiva = true;
        temAtual = false;
    }
    if (novoAlvo)
    {
        ultimoAlvo = alvo;
        if (!temAtual || forcar) { atual = alvo; gTelaAnimando = false; temAtual = true; }   // (first time / after the editor: no slide)
        else
        {
            inicio = atual;
            // a hidden screen comes back from where it goes now, transparent
            if (inicio.ocultar == 1 && alvo.ocultar != 1) { std::copy(alvo.b, alvo.b + 4, inicio.b); std::copy(alvo.c, alvo.c + 4, inicio.c); inicio.opac = 0.f; }
            t0 = agora;
            gTelaAnimando = true;
        }
    }
    if (gTelaAnimando)
    {
        const float k0 = (float)std::clamp((agora - t0) / kAnimMs, 0.0, 1.0);
        const float k = 1.f - (1.f - k0) * (1.f - k0) * (1.f - k0);   // (ease out)
        for (int i = 0; i < 4; i++)
        {
            atual.t[i] = inicio.t[i] + (alvo.t[i] - inicio.t[i]) * k;
            atual.b[i] = inicio.b[i] + (alvo.b[i] - inicio.b[i]) * k;
            atual.c[i] = inicio.c[i] + (alvo.c[i] - inicio.c[i]) * k;
        }
        atual.opac = inicio.opac + (alvo.opac - inicio.opac) * k;
        atual.swap = alvo.swap;
        atual.forma = alvo.forma;
        atual.ocultar = alvo.ocultar == 2 ? 2 : 0;   // (the bottom screen hides only once it has faded)
        if (k0 >= 1.f) { atual = alvo; gTelaAnimando = false; }
    }

    // ---- to the core
    const EstadoTela& e = atual;
    // layer: the screen drawn last is on top; "swapped" draws the top screen last and swaps the two rectangles too, so
    // they go in swapped and come out right (and the opacity then applies to the top screen)
    const float* rt = e.swap ? e.b : e.t;
    const float* rb = e.swap ? e.t : e.b;
    v.custom_top_x.SetValue((u16)std::max(0.f, rt[0])); v.custom_top_y.SetValue((u16)std::max(0.f, rt[1]));
    v.custom_top_width.SetValue((u16)std::max(40.f, rt[2])); v.custom_top_height.SetValue((u16)std::max(24.f, rt[3]));
    v.custom_bottom_x.SetValue((u16)std::max(0.f, rb[0])); v.custom_bottom_y.SetValue((u16)std::max(0.f, rb[1]));
    v.custom_bottom_width.SetValue((u16)std::max(32.f, rb[2])); v.custom_bottom_height.SetValue((u16)std::max(24.f, rb[3]));
    v.custom_second_layer_opacity.SetValue((u16)std::lround(std::clamp(e.opac, 0.f, 1.f) * 100.f));
    v.swap_screen.SetValue(e.swap);
    v.layout_option.SetValue(Settings::LayoutOption::CustomLayout);
    std::copy(e.c, e.c + 4, Layout::g_porte_recorte);
    Layout::g_porte_recorte_baixo = true;    // (the whole screen when c = 0,0,1,1; clicks follow it: ToqueNoRecorte)
    Layout::g_porte_circulo_baixo = false;   // (round was tried: the Rotom also asks questions, its answers need the whole width)
    Layout::g_porte_ocultar = e.ocultar;
    Layout::g_porte_forma_baixo = e.forma;
    gToqueBloqueado = e.ocultar == 1 || e.opac < 0.05f;   // (no clicks on a bottom screen that is not shown)
    sys.GPU().Renderer().UpdateCurrentFramebufferLayout();
}

// (0.5) where a setting goes on its tab: on the first view (basic, under a title) or behind an "Avançado" chip (grupo).
// Matched by the start of its name (names with a shortcut end in " (key)")
static void Lugar(std::vector<MenuItem>& it, const std::string& nome, bool basic, const std::string& secao, const std::string& grupo = "")
{
    for (MenuItem& m : it)
        if (m.label.rfind(nome, 0) == 0) { m.basic = basic; m.secao = secao; m.grupo = grupo; }
}
static MenuItem Titulo(const std::string& s) { MenuItem m; m.label = s; m.kind = K_Title; return m; }
static MenuItem Paragrafo(const std::string& s) { MenuItem m; m.label = s; m.kind = K_Text; return m; }
// Gráficos: the presets (resolution, smoothness and the options that go with them); 5 = Personalizado (custom)
struct Predef { const char* pt; const char* en; int res; int fps; bool fxaa; };
static const Predef kPredefs[] = { { "Ultra Qualidade", "Ultra Quality", 6, 240, false }, { "Qualidade", "Quality", 5, 200, false },
                                   { "Equilibrado", "Balanced", 3, 120, false }, { "Desempenho", "Performance", 2, 60, true },
                                   { "Extremamente Leve", "Ultra Light", 1, 0, true } };
static int PredefAtual()
{
    for (int k = 0; k < (int)std::size(kPredefs); k++)
        if ((int)Settings::values.resolution_factor.GetValue() == kPredefs[k].res && gCfg.interpFps == kPredefs[k].fps && gCfg.fxaa == kPredefs[k].fxaa &&
            (kPredefs[k].fps == 0 || gCfg.autoBudget) && gCfg.semBorrao)
            return k;
    return (int)std::size(kPredefs);   // Personalizado
}
static void ApplyInterp();
static void AplicaPredef(int k)
{
    const Predef& p = kPredefs[k];
    Settings::values.resolution_factor.SetValue((u32)p.res);
    const bool fpsMudou = gCfg.interpFps != p.fps;
    gCfg.interpFps = p.fps;
    if (p.fps) gCfg.autoBudget = true;
    gCfg.fxaa = p.fxaa;
    gCfg.semBorrao = true;
    Recomp::SemBorrao(true);
    ApplyInterp();
    if (fpsMudou) Toast(T("A fluidez nova vale ao reiniciar o jogo ou carregar um estado", "The new smoothness takes effect on restart or state load"));
}

static std::vector<MenuItem> VisibleItems(int page);
static void SetPage(int p);
static std::string DataPost(const std::string& iso)   // "2026-12-21T..." -> 21/12/2026 (English: as it is)
{
    return EN() ? iso.substr(0, 10) : iso.substr(8, 2) + "/" + iso.substr(5, 2) + "/" + iso.substr(0, 4);
}
#include "camera_qr.h"   // (23/12) a picture for the game's QR Scanner

static std::vector<MenuItem> BuildItems(int page)
{
    using namespace Settings;
    auto& v = values;
    std::vector<MenuItem> it;
    auto& system = Core::System::GetInstance();
    switch (page)
    {
    case P_Game:
    {
        // the actions (left column), the saved states as cards (the actions use the chosen one), the mods
        auto acao = [&](const std::string& label, int hot, std::function<void()> f, const std::string& hint) {
            it.push_back({ label, hot >= 0 ? HotName(hot) : "", nullptr, std::move(f), false, hint });
            it.back().kind = K_Action;
        };
        acao(T("Continuar", "Resume"), -1, [] { gMenu.open = false; }, T("Volta para o jogo.", "Back to the game."));
        it.back().estilo = 1;
        it.back().value = PadIcon(SDL_CONTROLLER_BUTTON_START);
        acao(T("Salvar estado", "Save state"), H_Save, [] { SaveState(gCfg.stateSlot); gMenu.open = false; },
             T("Salva o jogo agora no estado escolhido nos cartões (", "Saves the game now in the state chosen on the cards (") + std::to_string(gCfg.stateSlot) + ").");
        acao(T("Carregar estado", "Load state"), H_Load, [] { LoadState(gCfg.stateSlot); gMenu.open = false; },
             T("Volta para o estado escolhido nos cartões (", "Goes back to the state chosen on the cards (") + std::to_string(gCfg.stateSlot) + ").");
        acao(T("Modo foto", "Photo mode"), H_Photo, [] { gMenu.open = false; StartPhoto(); },
             T("Pausa o jogo e solta a câmera: WASD anda, setas ou botão direito do mouse giram, roda dá zoom, H mostra a interface, F12 fotografa. Precisa da interpolação ligada",
               "Pauses the game and frees the camera: WASD moves, arrows or the right mouse button turn, the wheel zooms, H shows the interface, F12 takes the picture. Needs the interpolation on"));
        acao(T("Captura de tela", "Screenshot"), H_Shot, [] { gMenu.open = false; RequestShot(ShotPath()); },
             T("Uma imagem da tela vai para a pasta capturas (Sobre > Abrir a pasta de dados).", "A picture of the screen goes to the capturas folder (About > Open the data folder)."));
        if (CameraQr::Ativa())   // (only while the QR Scanner is open)
            acao(T("Imagem para a câmera…", "Picture for the camera…"), -1, [] { gMenu.open = false; CameraQr::Escolhe(); },
                 T("Escolhe a imagem de um QR code para o QR Scanner do jogo. Também dá para arrastar a imagem para a janela, ou copiar e apertar Ctrl+V",
                   "Chooses the picture of a QR code for the game's QR Scanner. You can also drop the picture on the window, or copy it and press Ctrl+V"));
        acao(T("Reiniciar o jogo", "Restart the game"), -1, [] { gMenu.open = false; ReiniciaJogo(); Toast(T("Reiniciando…", "Restarting…")); },
             T("Volta para a tela de título. O que não foi salvo se perde.", "Back to the title screen. Anything not saved is lost."));
        acao(T("Sair", "Quit"), -1, [] { gRunning = false; },
             T("Fecha o jogo. Com \"Salvar estado ao sair\" ligado (Sistema), o estado automático é salvo antes.",
               "Closes the game. With \"Save state on exit\" on (System), the automatic state is saved first."));
        it.back().estilo = 2;

        // (21/12, 0.9) a post on GitHub (Announcements) not read yet: its text is in the description; choosing it goes to
        // the list of posts in Sobre, and it is not new any more
        if (NovidadesJogo::Post nova; NovidadesJogo::Nova(nova))
        {
            it.push_back({ nova.titulo, DataPost(nova.iso), nullptr, [] {
                NovidadesJogo::MarcaLida();
                SetPage(P_About);
                const auto v = VisibleItems(P_About);
                for (int i = 0; i < (int)v.size(); i++) if (v[i].kind == K_Row) { gMenu.sel = i; break; }
            }, false, nova.corpo });
            it.back().kind = K_Novid;
        }

        it.push_back(Titulo(T("ESTADOS SALVOS", "SAVE STATES")));
        for (int s = 1; s <= 11; s++)
        {
            const bool autom = s == 11;
            it.push_back({ autom ? T("Automático", "Automatic") : T("Estado ", "State ") + std::to_string(s), SlotText(s), nullptr,
                           autom ? std::function<void()>([] { LoadState(11); gMenu.open = false; })
                                 : std::function<void()>([s] { gCfg.stateSlot = s; SaveConfig(); }),
                           false,
                           autom ? T("Salvo sozinho quando o jogo fecha (Sistema > Salvar estado ao sair). Escolher este cartão volta para ele.",
                                     "Saved by itself when the game closes (System > Save state on exit). Choosing this card goes back to it.")
                                 : T("O estado que Salvar e Carregar usam.", "The state Save and Load use.") });
            it.back().kind = K_Card;
            it.back().slot = s;
            it.back().estilo = s == gCfg.stateSlot ? 1 : 0;
        }
        {
            it.push_back(Titulo(T("MODS", "MODS")));
            it.back().selo = S_Instavel;   // (16/12) the mods manager: unstable (user, 16/12)
            // (0.9) several at once: Enter turns a mod on / off, left / right moves it up / down the list (the first wins
            // when two change the same file). It takes effect when the game restarts (Início > Reiniciar)
            const std::vector<std::string> mods = ModList();   // (one list: begin / end of two different temporaries crashed)
            const std::vector<std::string> ativos = Mods::LeAtivos(ModLibDir());
            const bool mudou = ModActiveName() != gModNoBoot;
            it.push_back({ T("Mods ligados", "Mods on"), ativos.empty() ? T("nenhum (jogo original)", "none (original game)") : std::to_string(ativos.size()) +
                           (mudou ? T(" · vale ao reiniciar", " · after restart") : ""), nullptr, nullptr, false,
                           T("Ligue quantos quiser. Quando dois mudam o mesmo arquivo, ganha o que está mais acima (1º). Mudanças valem ao reiniciar o jogo (Início > Reiniciar).",
                             "Turn on as many as you like. When two change the same file, the one higher up (1st) wins. Changes take effect when the game restarts (Home > Restart).") });
            if (!ativos.empty())
                it.push_back({ T("Desligar todos", "Turn all off"), "", nullptr, [] { if (ModSet("")) Toast(T("Sem mods: reinicie o jogo (Início > Reiniciar)", "No mods: restart the game (Home > Restart)")); }, false,
                               T("Volta ao jogo original no próximo reinício.", "Back to the original game at the next restart.") });
            it.push_back(Paragrafo(AvisoModHD()));   // (23/12, the owner)
            // the ones on first (in their order), then the rest of the library
            std::vector<std::string> ordem = ativos;
            for (const std::string& m : mods) if (std::find(ordem.begin(), ordem.end(), m) == ordem.end()) ordem.push_back(m);
            for (const std::string& m : ordem)
            {
                const fs_m::path dir = ModLibDir() / fs_m::path(Widen(m));
                const auto pos = std::find(ativos.begin(), ativos.end(), m);
                const bool ligado = pos != ativos.end();
                const bool code = ModHasCode(dir), semRomfs = !code && !ModTemRomfs(dir);
                std::string val = ligado ? T("Ligado · ", "On · ") + std::to_string(pos - ativos.begin() + 1) + "º"
                                         : code ? T("tem código: não funciona", "has code: will not work") : semRomfs ? T("falta a pasta romfs", "romfs folder missing") : T("Desligado", "Off");
                it.push_back({ m, val,
                               ligado ? std::function<void(int)>([m](int d) { ModMove(m, d); }) : std::function<void(int)>(),
                               [m, ligado, dir] { if (ModAlterna(m)) Toast(T("Mods mudaram: reinicie o jogo (Início > Reiniciar)", "Mods changed: restart the game (Home > Restart)") +
                                                                        (!ligado && ModPareceHD(m, dir) ? "\n" + AvisoModHD() : std::string()), !ligado ? 6000 : 2500);
                                     else if (!gModErro.empty()) Toast(gModErro, 6000); }, false,
                               semRomfs ? T("O jogo só lê o mod pela pasta romfs: NomeDoMod\\romfs\\...", "The game only reads the mod through its romfs folder: ModName\\romfs\\...")
                                        : ligado ? T("Enter desliga. Setas: sobe ou desce na lista (o de cima ganha nos conflitos).", "Enter turns it off. Arrows: up or down the list (the one above wins conflicts).")
                                                 : T("Enter liga (entra no fim da lista).", "Enter turns it on (it goes to the end of the list).") });
            }
            it.push_back({ T("Abrir a pasta de mods", "Open the mods folder"), "", nullptr, [] { ModReadme(); OpenPath(Narrow(ModLibDir().wstring())); }, false,
                           T("Uma pasta por mod, com a pasta romfs do mod dentro. Mods de código (exefs) não funcionam aqui", "One folder per mod, with the mod's romfs folder inside. Code mods (exefs) do not work here") });
        }
        break;
    }

    case P_Saves:
    {
        // the game's own save (what the game wrote the last time the player saved)
        const GameSaveInfo g = ReadGameSave();
        it.push_back(Titulo(T("SEU SAVE", "YOUR SAVE")));
        auto info = [&](const std::string& label, const std::string& value, const std::string& hint) {
            it.push_back({ label, value, nullptr, nullptr, false, hint });
            it.back().kind = K_Info;
        };
        if (!g.ok)
            it.push_back(Paragrafo(T("Nenhum save do jogo ainda. Ele aparece aqui depois que você salvar dentro do jogo (menu X > Salvar).",
                                     "No game save yet. It shows up here once you save in the game (X menu > Save).")));
        else
        {
            const std::string note = T("Do arquivo de save: muda quando você salva dentro do jogo", "From the save file: changes when you save in the game");
            // (a save made in another of the four games, e.g. Ultra Sun's in Ultra Moon, says where it came from)
            const bool other = Jogos::gAtual && GameNameOf(g.game) != Jogos::gAtual->nome;
            info(T("Treinador", "Trainer"), g.name, other ? T("Save vindo do ", "Save from ") + GameNameOf(g.game) + ". " + note : note);
            char tm[32];
            snprintf(tm, sizeof(tm), "%dh %02dmin", g.hours, g.minutes);
            info(T("Tempo de jogo", "Play time"), tm, note);
            info(T("Pokédex", "Pokédex"), std::to_string(g.caught) + " / " + std::to_string(g.species), T("Pokémon capturados. ", "Pokémon caught. ") + note);
            const int islands = __builtin_popcount((g.stamps >> 1) & 0xF);
            info(T("Desafio das ilhas", "Island challenge"), (g.stamps >> 5 & 1) ? T("Campeão!", "Champion!") : std::to_string(islands) + T(" de 4", " of 4"),
                 T("Pelos selos do Passaporte de Treinador", "From the Trainer Passport stamps"));
            std::string money = std::to_string(g.money);
            for (int k = (int)money.size() - 3; k > 0; k -= 3) money.insert(k, Idiomas::Virgula(gCfg.lang) ? "." : ",");
            info(T("Dinheiro", "Money"), "$ " + money, note);
            info(T("Selos", "Stamps"), std::to_string(__builtin_popcount(g.stamps)) + " / 15", T("Selos do Passaporte de Treinador. ", "Trainer Passport stamps. ") + note);
        }
        if (gBattles < 0 && Jogos::gAtual) StatsLoad();
        info(T("Batalhas", "Battles"), std::to_string(std::max(0LL, gBattles)),
             T("Toda batalha (selvagem ou com treinador) desde que o contador começou neste PC", "Every battle (wild or trainer) since the counter started on this PC"));
        it.push_back({ T("Abrir a pasta do save do jogo", "Open the game's save folder"), "", nullptr, [] {
            std::string p = GameSavePath();
            OpenPath(p.substr(0, p.find_last_of('/'))); } });
        it.back().kind = K_Action;
        it.push_back(Titulo(T("BACKUP", "BACKUP")));
        it.push_back({ T("Backup automático ao abrir", "Automatic backup when opening"), OnOff(gCfg.saveBackup), [](int) { gCfg.saveBackup = !gCfg.saveBackup; }, nullptr, false,
                       T("Cada vez que o jogo abre, uma cópia do save vai para a pasta backups (as 10 mais novas; só quando o save mudou)",
                         "Each time the game opens, a copy of the save goes to the backups folder (the 10 newest; only when the save changed)") });
        it.back().def = T("Ligado", "On");
        it.push_back({ T("Fazer backup do save agora", "Back up the save now"), "", nullptr, [] {
            const Bk r = BackupGameSaveR();
            Toast(r == Bk::Feito ? T("Backup feito", "Backup done")
                  : r == Bk::Igual ? T("Nada novo: o último backup já é igual ao save", "Nothing new: the last backup equals the save")
                  : r == Bk::SemSave ? T("Ainda não há save para guardar", "There is no save to keep yet")
                                     : T("O backup falhou (disco cheio ou sem permissão?)", "The backup failed (disk full or no permission?)")); } });
        it.back().kind = K_Action;
        it.push_back({ T("Abrir a pasta de backups", "Open the backups folder"), "", nullptr, [] {
            CreateDirectoryW(Widen(gDataDir + "backups").c_str(), nullptr); CreateDirectoryW(Widen(SaveBackupDir()).c_str(), nullptr); OpenPath(SaveBackupDir()); } });
        it.back().kind = K_Action;
        {   // (0.5) the kept backups: choosing one twice (within 5 s) restores it
            const std::vector<BackupInfo> bs = ListaBackups();
            if (!bs.empty()) it.push_back(Titulo(T("BACKUPS GUARDADOS", "KEPT BACKUPS")));
            // (10/12, v0.6.1, Astra S13) the first choice is valid only in THIS opening of the menu and on the same item:
            // closing the menu or moving to another line cancels it
            static std::string pendente;
            static double pendenteAte = 0, pendenteMenu = -1;
            static int pendenteSel = -1;
            for (const BackupInfo& b : bs)
            {
                char tm[32];
                snprintf(tm, sizeof(tm), "%dh %02dmin", b.g.hours, b.g.minutes);
                const std::string val = b.g.ok ? b.g.name + "  ·  " + tm + "  ·  " + std::to_string(b.g.caught) + T(" na Pokédex", " in the Pokédex")
                                               : T("não parece um save", "does not look like a save");
                const std::string path = b.path;
                it.push_back({ b.quando, val, nullptr, [path] {
                                   if (pendente == path && NowSec() < pendenteAte && pendenteMenu == gMenu.openT && pendenteSel == gMenu.sel)
                                   {
                                       pendente.clear();
                                       gMenu.open = false;
                                       RestauraBackup(path);
                                       return;
                                   }
                                   pendente = path;
                                   pendenteAte = NowSec() + 5;
                                   pendenteMenu = gMenu.openT;
                                   pendenteSel = gMenu.sel;
                                   Toast(T("Escolha de novo para restaurar este backup (o jogo reinicia)", "Choose it again to restore this backup (the game restarts)"), 5000);
                               }, false,
                               T("Volta o save para este backup. O save de agora vira um backup antes, e o jogo reinicia. Escolha duas vezes para confirmar.",
                                 "Takes the save back to this backup. The save of now becomes a backup first, and the game restarts. Choose it twice to confirm.") });
            }
        }
        it.push_back(Paragrafo(T("Os estados salvos ficam no Início.", "The save states are on the Home tab.")));
        break;
    }

    case P_Graphics:
    {
        // (0.5) the presets on top
        {
            const int cur = PredefAtual();
            static const char* desc[] = { "6× · 240 FPS", "5× · 200 FPS", "3× · 120 FPS", "2× · 60 FPS", "1× · 30 FPS" };
            for (int k = 0; k <= (int)std::size(kPredefs); k++)
            {
                const bool pers = k == (int)std::size(kPredefs);
                it.push_back({ pers ? T("Personalizado", "Custom") : T(kPredefs[k].pt, kPredefs[k].en), pers ? T("seu ajuste", "your own") : desc[k], nullptr,
                               pers ? std::function<void()>([] { Toast(T("Mude qualquer opção abaixo: a predefinição vira Personalizado", "Change any option below: the preset becomes Custom")); })
                                    : std::function<void()>([k] { AplicaPredef(k); }),
                               false,
                               pers ? T("O seu ajuste: aparece sozinho quando você muda uma das opções de uma predefinição.",
                                        "Your own setup: it shows by itself when you change one of a preset's options.")
                                    : T("Resolução ", "Resolution ") + std::to_string(kPredefs[k].res) + "×, " +
                                          (kPredefs[k].fps ? T("fluidez ", "smoothness ") + std::to_string(kPredefs[k].fps) + " FPS"
                                                           : T("sem interpolação (30, o original)", "no interpolation (30, the original)")) +
                                          (kPredefs[k].fxaa ? T(", FXAA ligado", ", FXAA on") : "") + T(" e remover borrão.", " and remove blur.") });
                it.back().kind = K_Preset;
                it.back().slot = k;
                it.back().estilo = k == cur ? 1 : 0;
            }
        }
        // --- smoothness ---
        it.push_back(Header(T("Fluidez", "Smoothness")));
#ifdef PORTE_SEM_GERADOR
        {
            // our interpolation: the game stays at 30, the in-between pictures are drawn by mixing its matrices
            // (a value not in the list - set with the fine adjustment below - shows as an extra last entry)
            static const int rates[] = { 0, 60, 90, 120, 144, 165, 200, 240, 300, -1 };
            static constexpr int NR = (int)std::size(rates);
            static auto curIdx = [] { for (int k = 0; k < NR; k++) if (gCfg.interpFps == rates[k]) return k; return NR; };
            static auto rateName = [](int r) {
                return r == 0 ? T("Desligada (30 original)", "Off (original 30)")
                     : r < 0 ? T("Monitor (", "Monitor (") + std::to_string(MonitorHz()) + " Hz)"
                             : std::to_string(r) + " FPS"; };
            const int cur = curIdx();
            std::string val = cur == NR ? T("Personalizado (", "Custom (") + std::to_string(gCfg.interpFps) + " FPS)" : rateName(gCfg.interpFps);
            // (12/12, Astra) o que sai de fato (grade do monitor / ajuste automático), quando difere do escolhido
            {
                const double ef = InterpRec::EffectiveFps();
                const int pedido = gCfg.interpFps > 0 ? gCfg.interpFps : gCfg.interpFps < 0 ? std::max(60, MonitorHz()) : 0;
                if (pedido > 0 && ef > 1 && std::fabs(ef - pedido) > pedido * 0.03)
                    val += T(" - agora ", " - now ") + std::to_string((int)std::lround(ef)) + " FPS";
            }
            it.push_back({ T("Fluidez (FPS)", "Smoothness (FPS)"), val,
                           [](int d) {   // (reads the current value each step: a dropdown calls this several times)
                               const int i = curIdx(), n = i == NR ? NR + 1 : NR;
                               gCfg.interpFps = rates[(i + d + n) % n];
                               ApplyInterp(); Toast(T("Vale ao reiniciar o jogo ou carregar um estado", "Takes effect on restart or state load")); },
                           nullptr, true,
                           T("Quadros extras entre as imagens do jogo (ele continua a 30). 200 = o nosso padrão. Vale ao reiniciar ou ao carregar um estado",
                             "Extra frames between the game's pictures (it stays at 30). 200 = our default. Takes effect on restart or state load") });
            { std::vector<std::string> o; for (int rr : rates) o.push_back(rateName(rr)); if (cur == NR) o.push_back(val); it.back().opts = o; it.back().optIdx = cur; }
            it.back().def = "200 FPS";
            it.back().selo = S_Beta;   // (16/12) the interpolation: beta (user)
            const int fine = gCfg.interpFps > 0 ? gCfg.interpFps : gCfg.interpFps < 0 ? std::max(60, MonitorHz()) : 0;
            it.push_back({ T("FPS personalizado", "Custom FPS"), fine ? std::to_string(fine) + " FPS" : T("(interpolação desligada)", "(interpolation off)"),
                           [](int d) {
                               int v = gCfg.interpFps > 0 ? gCfg.interpFps : gCfg.interpFps < 0 ? std::max(60, MonitorHz()) : 55;
                               gCfg.interpFps = std::clamp((v + d * 5) / 5 * 5, 60, 400);
                               ApplyInterp(); Toast(T("Vale ao reiniciar o jogo ou carregar um estado", "Takes effect on restart or state load")); },
                           nullptr, true,
                           T("Ajuste fino de 5 em 5 FPS (60 a 400), para casar com o seu monitor (ex.: 75, 100, 180). Vale ao reiniciar ou ao carregar um estado",
                             "Fine adjustment in steps of 5 FPS (60 to 400), to match your monitor (e.g. 75, 100, 180). Takes effect on restart or state load") });
            it.back().bar = fine ? (fine - 60) / 340.f : 0.f;
            it.back().selo = S_Beta;
            it.push_back({ T("Ajuste automático do FPS", "Automatic FPS adjustment"), OnOff(gCfg.autoBudget), [](int) { gCfg.autoBudget = !gCfg.autoBudget; }, nullptr, false,
                           T("Ligado: quando o PC não dá conta, a interpolação gera menos quadros para o jogo não ficar lento. Desligado: sempre o FPS escolhido",
                             "On: when the PC cannot keep up, the interpolation makes fewer frames so the game does not slow down. Off: always the chosen FPS") });
            it.back().def = T("Ligado", "On");
        }
#else
        it.push_back({ T("Gerar quadros", "Frame generation"), OnOff(gCfg.frameGen),
                       [](int) { gCfg.frameGen = !gCfg.frameGen; }, nullptr, false,
                       T("Cria quadros entre as imagens (cada ponto anda como os triângulos do jogo); +33 ms de atraso",
                         "Builds frames between the images (each point moves as the game's triangles did); +33 ms delay") });
        {
            static const int rates[] = { 0, 60, 90, 120, 144, 165, 200, 240 };
            int cur = 0;
            for (int i = 0; i < 8; i++) if (gCfg.fgRate == rates[i]) cur = i;
            std::string val = gCfg.fgRate == 0 ? T("Monitor (", "Monitor (") + std::to_string(MonitorHz()) + " Hz)"
                                               : std::to_string(gCfg.fgRate) + " FPS";
            it.push_back({ T("FPS máximo do gerador", "Generator max FPS"), val,
                           [cur](int d) { gCfg.fgRate = rates[(cur + d + 8) % 8]; }, nullptr, false,
                           T("Quantos quadros por segundo mostrar no total (reais + gerados)",
                             "How many frames a second to show in total (real + generated)") });
        }
#endif
        it.push_back({ T("VSync (sem linha cortando a imagem)", "VSync (no tearing line)"), OnOff(gCfg.vsync),
                       [](int) { gCfg.vsync = !gCfg.vsync; }, nullptr, false,
                       T("Espera o monitor antes de trocar a imagem: tira a linha horizontal; acima do Hz do monitor não passa",
                         "Waits for the monitor before showing a frame: no horizontal line; never above the monitor's Hz") });
        it.push_back({ T("Pular quadros repetidos", "Skip duplicate frames"), OnOff(v.use_skip_duplicate_frames.GetValue()),
                       Toggle([&] { return v.use_skip_duplicate_frames.GetValue(); }, [&](bool b) { v.use_skip_duplicate_frames.SetValue(b); }) });

        // --- image ---
        it.push_back(Header(T("Imagem", "Image")));
        // (21/12) the graphics card, only on PCs with two or more; applies the next time the game opens (the renderer is
        // made once - a load state remakes it, and a card change in the middle of that is not wanted)
        if (PlacasVideo::Reais(gPlacas) >= 2)
        {
            static std::vector<std::string> po, uu, nn;   // the choices, and each one's UUID / name ("" = automatic)
            po.clear(); uu.clear(); nn.clear();
            const int rec = PlacasVideo::Recomendada(gPlacas);
            po.push_back(T("Automática (", "Automatic (") + gPlacas[rec].nome + ")");
            uu.push_back(""); nn.push_back("");
            int cur = 0;
            for (const auto& p : gPlacas)
            {
                if (p.tipo == 4) continue;
                std::string n = p.nome + " (" + Tr(EN() ? p.TipoEn() : p.TipoPt());
                if (p.Dedicada() && p.Vram()) n += ", " + GBl(p.Vram());
                po.push_back(n + ")");
                uu.push_back(p.Uuid()); nn.push_back(p.nome);
                if ((!gCfg.placaUuid.empty() && p.Uuid() == gCfg.placaUuid) || (gCfg.placaUuid.empty() && !gCfg.placaNome.empty() && p.nome == gCfg.placaNome))
                    cur = (int)po.size() - 1;
            }
            auto escolhe = [](int k) {
                k = std::clamp(k, 0, (int)po.size() - 1);
                gCfg.placaUuid = uu[k]; gCfg.placaNome = nn[k]; gCfg.placaPerguntada = true;
                SaveConfig();
                Toast(T("Placa de vídeo: vale quando o jogo abrir de novo", "Graphics card: applies when the game opens again"), 4000);
            };
            const int usada = PlacasVideo::Escolhe(gPlacas, gCfg.placaUuid, gCfg.placaNome);
            it.push_back({ T("Placa de vídeo", "Graphics card"), po[cur],
                           [cur, escolhe](int d) { escolhe((cur + d + (int)po.size()) % (int)po.size()); }, nullptr, false,
                           T("Qual placa desenha o jogo. Automática = a dedicada (a mais forte). A integrada usa a memória do PC e é mais lenta. Vale quando o jogo abrir de novo",
                             "Which card draws the game. Automatic = the dedicated one (the strongest). Integrated graphics share the PC's memory and are slower. Applies when the game opens again") });
            it.back().opts = po; it.back().optIdx = cur; it.back().pick = escolhe; it.back().def = po[0];   // (Delete: back to Automática)
            if (usada != gPlacaUsada) it.back().sub = T("Vale ao abrir o jogo de novo", "Applies when the game opens again");
        }
        {
            const u32 f = v.resolution_factor.GetValue();
            const u32 autoF = std::max(1u, gWindow.GetFramebufferLayout().GetScalingRatio());
            static const char* resName[] = { "", "1x (240p)", "2x (480p)", "3x (720p)", "4x (960p)", "5x (1200p, ~1080p)", "6x (1440p)",
                                             "7x (1680p)", "8x (1920p)", "9x (2160p, 4K)", "10x (2400p)" };
            std::vector<std::string> ro { T("Automática (", "Automatic (") + std::to_string(autoF) + "x)" };
            for (int k = 1; k <= 10; k++) ro.push_back(resName[k]);
            it.push_back({ T("Resolução interna", "Internal resolution"), ro[std::min(10u, f)],
                           [&](int d) { v.resolution_factor.SetValue(std::clamp((int)v.resolution_factor.GetValue() + d, 0, 10)); }, nullptr,
                           false, T("Automática = a nitidez que a janela mostra. Acima disso só pesa (6x numa janela de 1080p fica lento)",
                                    "Automatic = the sharpness the window shows. More only costs speed (6x in a 1080p window is slow)") });
            it.back().opts = ro; it.back().optIdx = (int)std::min(10u, f); it.back().def = T("Automática", "Automatic");
        }
        it.push_back({ T("Brilho", "Brightness"), std::to_string(gCfg.brightness) + "%",
                       [](int d) { gCfg.brightness = std::clamp(gCfg.brightness + d * 5, 50, 150); }, nullptr, false,
                       T("Clareia ou escurece a imagem do jogo (o menu não muda)", "Makes the game's picture lighter or darker (the menu stays the same)") });
        it.back().bar = (gCfg.brightness - 50) / 100.f; it.back().def = "100%";
        {
            char g[16];
            snprintf(g, sizeof(g), "%.2f", gCfg.gamma / 100.0);
            it.push_back({ T("Gama", "Gamma"), g,
                           [](int d) { gCfg.gamma = std::clamp(gCfg.gamma + d * 5, 50, 250); }, nullptr, false,
                           T("Acima de 1,00 clareia os tons escuros sem estourar os claros (bom para cavernas e noite); abaixo, mais contraste",
                             "Above 1.00 lifts the dark tones without blowing out the bright ones (good for caves and night); below, more contrast") });
            it.back().bar = (gCfg.gamma - 50) / 200.f; it.back().def = "1.00";
        }
        it.push_back({ T("Saturação", "Saturation"), std::to_string(gCfg.saturation) + "%", [](int d) { gCfg.saturation = std::clamp(gCfg.saturation + d * 10, 0, 200); }, nullptr, false,
                       T("Cores mais vivas (acima de 100%) ou mais apagadas; 0% = preto e branco", "More vivid colours (above 100%) or duller; 0% = black and white") });
        it.back().bar = gCfg.saturation / 200.f; it.back().def = "100%";
        it.push_back({ T("Nitidez", "Sharpness"), std::to_string(gCfg.sharpness) + "%", [](int d) { gCfg.sharpness = std::clamp(gCfg.sharpness + d * 10, 0, 100); }, nullptr, false,
                       T("Realça os contornos da imagem do jogo (bom com resolução baixa ou filtro suave)", "Sharpens the edges of the game picture (good with a low resolution or a smooth filter)") });
        it.back().bar = gCfg.sharpness / 100.f; it.back().def = "0%";
        it.push_back({ T("FXAA (suavizar serrilhado)", "FXAA (smooth jaggies)"), OnOff(gCfg.fxaa), [](int) { gCfg.fxaa = !gCfg.fxaa; }, nullptr, false,
                       T("Suaviza os degraus nas bordas dos objetos. Mais útil em resolução baixa (1x-2x); quase não pesa", "Smooths the steps along the edges of objects. Most useful at a low resolution (1x-2x); almost free") });
        it.back().def = T("Desligado", "Off");
        // (04/12) the blur some areas get at higher resolutions (Ultra Sun / Ultra Moon only; Recomp::SemBorrao)
        if (!Jogos::gAtual || Jogos::gAtual->tidLow == 0x001B5100 || Jogos::gAtual->tidLow == 0x001B5000)
        it.push_back({ T("Remover borrão (Ultra Sun / Ultra Moon)", "Remove blur (Ultra Sun / Ultra Moon)"), OnOff(gCfg.semBorrao),
                       [](int) { gCfg.semBorrao = !gCfg.semBorrao; Recomp::SemBorrao(gCfg.semBorrao); }, nullptr, false,
                       T("Tira o borrão que algumas áreas ganham em resolução alta (um defeito de escala). Só nos Ultra; no Sun e no Moon não muda nada",
                         "Removes the blur some areas get at a high resolution (a scaling bug). Ultra games only; no change in Sun and Moon") });
        it.back().def = T("Ligado", "On");
        it.push_back({ T("Remover contornos", "Remove outlines"), OnOff(gCfg.semContorno),
                       [](int) { gCfg.semContorno = !gCfg.semContorno; Recomp::SemContorno(gCfg.semContorno); }, nullptr, false,
                       T("Tira as linhas escuras que o jogo desenha em volta dos personagens e dos Pokémon",
                         "Removes the dark lines the game draws around characters and Pokémon") });
        it.back().def = T("Desligado", "Off");
        it.push_back({ T("Suavizar imagem ao esticar", "Smooth when stretching"), OnOff(v.filter_mode.GetValue()),
                       Toggle([&] { return v.filter_mode.GetValue(); }, [&](bool b) { v.filter_mode.SetValue(b); }) });
        it.push_back({ T("Escala inteira", "Integer scaling"), OnOff(v.use_integer_scaling.GetValue()),
                       Toggle([&] { return v.use_integer_scaling.GetValue(); }, [&](bool b) { v.use_integer_scaling.SetValue(b); }) });
        it.push_back({ T("Capturas em alta resolução", "High resolution screenshots"), OnOff(gCfg.shotHiRes), [](int) { gCfg.shotHiRes = !gCfg.shotHiRes; }, nullptr, false,
                       T("Só a tela de cima, na resolução interna (ex.: 3x = 1200x720; com 16:9, 1280x720). Desligado = a janela como está",
                         "Only the top screen, at the internal resolution (e.g. 3x = 1200x720; with 16:9, 1280x720). Off = the window as it is") });

        // --- textures ---
        it.push_back(Header(T("Texturas", "Textures")));
        static const char* tf[] = { "Nenhum", "Anime4K", "Bicúbico", "ScaleForce", "xBRZ", "MMPX" };
        static const char* tfEn[] = { "None", "Anime4K", "Bicubic", "ScaleForce", "xBRZ", "MMPX" };
        it.push_back({ T("Filtro de texturas", "Texture filter"), Tr((EN() ? tfEn : tf)[(int)v.texture_filter.GetValue()]), Cycle(v.texture_filter, 6) }); OptsArr(it.back(), EN() ? tfEn : tf, 6, (int)v.texture_filter.GetValue());
        // (21/12, 0.9, issue #34) a variation of xBRZ for the letters: only listed with that filter chosen
        if (v.texture_filter.GetValue() == Settings::TextureFilter::xBRZ)
        {
        it.push_back({ T("Textos nítidos", "Sharp text"), OnOff(gCfg.textosNitidos),
                       [](int) { gCfg.textosNitidos = !gCfg.textosNitidos; Common::g_porte_textos_nitidos = gCfg.textosNitidos; }, nullptr, false,
                       T("Deixa os textos nítidos usando o filtro xBRZ. É uma variação dele: desligado, as letras usam o xBRZ puro",
                         "Keeps the text sharp using the xBRZ filter. It is a variation of it: when off, the letters use plain xBRZ") });
        it.back().def = T("Ligado", "On");
        }
        static const char* ts[] = { "Do jogo", "Pixelado", "Suave" };
        static const char* tsEn[] = { "Game controlled", "Nearest", "Linear" };
        it.push_back({ T("Amostragem de texturas", "Texture sampling"), Tr((EN() ? tsEn : ts)[(int)v.texture_sampling.GetValue()]), Cycle(v.texture_sampling, 3) }); OptsArr(it.back(), EN() ? tsEn : ts, 3, (int)v.texture_sampling.GetValue());
        it.push_back({ T("Texturas personalizadas", "Custom textures"), OnOff(v.custom_textures.GetValue()),
                       Toggle([&] { return v.custom_textures.GetValue(); }, [&](bool b) { v.custom_textures.SetValue(b); if (b) Toast(AvisoModHD(), 6000); }), nullptr, true,
                       T("Pacotes de texturas na pasta load\\textures", "Texture packs in the load\\textures folder") + ". " + AvisoModHD() });
        // (23/12, Astra T1) "Pré-carregar texturas" left the menu: only the Azahar's own window ever did it, here it did nothing

        // --- stereoscopic 3D ---
        it.push_back(Header(T("3D e shaders", "3D and shaders")));
        static const char* s3[] = { "Desligado", "Lado a lado", "Lado a lado inteiro", "Anaglifo", "Entrelaçado", "Entrelaçado invertido" };
        static const char* s3En[] = { "Off", "Side by side", "Side by side (full)", "Anaglyph", "Interlaced", "Reverse interlaced" };
        it.push_back({ T("3D estereoscópico", "Stereoscopic 3D"), Tr((EN() ? s3En : s3)[std::min(5, (int)v.render_3d.GetValue())]), Cycle(v.render_3d, 6), nullptr, false,
                       T("Com o 3D ligado o gerador de quadros pausa (mostra só os quadros do jogo)",
                         "With 3D on the frame generator pauses (only the game's own frames)") }); OptsArr(it.back(), EN() ? s3En : s3, 6, std::min(5, (int)v.render_3d.GetValue()));
        if (v.render_3d.GetValue() != Settings::StereoRenderOption::Off)   // (0.5) only with the 3D on
        {
            it.push_back({ T("Intensidade do 3D", "3D depth"), std::to_string(v.factor_3d.GetValue()) + "%",
                           [&](int d) { v.factor_3d.SetValue((u32)std::clamp((int)v.factor_3d.GetValue() + d * 10, 0, 100)); } }); it.back().bar = v.factor_3d.GetValue() / 100.f;
        }
        it.push_back({ T("Multiplicação precisa", "Accurate multiplication"), OnOff(v.shaders_accurate_mul.GetValue()),
                       Toggle([&] { return v.shaders_accurate_mul.GetValue(); }, [&](bool b) { v.shaders_accurate_mul.SetValue(b); }), nullptr, true });
        it.push_back({ T("Cache de shaders no disco", "Disk shader cache"), OnOff(v.use_disk_shader_cache.GetValue()),
                       Toggle([&] { return v.use_disk_shader_cache.GetValue(); }, [&](bool b) { v.use_disk_shader_cache.SetValue(b); }), nullptr, true });
        it.push_back({ T("Compilar shaders em paralelo", "Async shader compilation"), OnOff(v.async_shader_compilation.GetValue()),
                       Toggle([&] { return v.async_shader_compilation.GetValue(); }, [&](bool b) { v.async_shader_compilation.SetValue(b); }), nullptr, true,
                       T("Ligado (padrão): na 1ª vez de um efeito o jogo não trava; o efeito pode aparecer um instante depois. "
                         "Desligado: o jogo espera o shader (travadinha curta, imagem certa desde o 1º quadro)",
                         "On (default): the first time an effect shows up the game does not stutter; the effect may appear a moment "
                         "later. Off: the game waits for its shader (a short stutter, right picture from the first frame)") });
        Lugar(it, T("Resolução interna", "Internal resolution"), true, "");
        Lugar(it, T("Fluidez (FPS)", "Smoothness (FPS)"), true, "");
        Lugar(it, T("VSync", "VSync"), true, "");
        Lugar(it, T("Remover borrão", "Remove blur"), true, "");
        Lugar(it, T("Remover contornos", "Remove outlines"), true, "");
        break;
    }

    case P_Screen:
    {
        static const LayoutOption lo[] = { LayoutOption::Default, LayoutOption::SingleScreen, LayoutOption::LargeScreen,
                                           LayoutOption::SideScreen, LayoutOption::HybridScreen, LayoutOption::CustomLayout };
        static const char* loPt[] = { "Uma em cima da outra", "Só uma tela", "Tela grande + pequena", "Lado a lado", "Híbrido", "Personalizada" };
        static const char* loEn[] = { "Stacked", "Single screen", "Large + small", "Side by side", "Hybrid", "Custom" };
        it.push_back({ T("Duas janelas (dois monitores)", "Two windows (two monitors)"), OnOff(gCfg.dualWindow),
                       [](int) { gCfg.dualWindow = !gCfg.dualWindow; }, nullptr, false,
                       T("A outra tela numa janela própria: arraste para o outro monitor. Ela mostra 60 FPS para não pesar na principal. F11 deixa em tela cheia a janela selecionada",
                         "The other screen in a window of its own: drag it to the other monitor. It shows 60 FPS so the main one stays fast. F11 makes the focused window full screen") });
        if (gCfg.dualWindow)
            it.push_back({ WithKey(T("Disposição das telas", "Screen layout"), H_Layout), T("Uma tela por janela", "One screen per window"), nullptr });
        else
        {
            int cur = 0;
            for (int i = 0; i < 6; i++) if (v.layout_option.GetValue() == lo[i]) cur = i;
            it.push_back(Titulo(T("DISPOSIÇÃO DAS TELAS  ·  ", "SCREEN LAYOUT  ·  ") + HotName(H_Layout)));
            for (int i = 0; i < 6; i++)
            {
                const bool custom = i == 5;
                it.push_back({ Tr((EN() ? loEn : loPt)[i]), "", nullptr,
                               custom ? std::function<void()>([] { DesligaTelaUnicaParaDisposicao(); Settings::values.layout_option.SetValue(LayoutOption::CustomLayout); ApplyLive(); gMenu.open = false; StartLayoutEdit(); })
                                      : std::function<void()>([i] { DesligaTelaUnicaParaDisposicao(); Settings::values.layout_option.SetValue(lo[i]); ApplyLive(); }),
                               false,
                               custom ? T("Abre o editor: arraste as telas com o mouse e use a roda para mudar o tamanho; Enter salva, Esc cancela. A tela de baixo pode ficar por cima da de cima (flutuante)",
                                          "Opens the editor: drag the screens with the mouse and use the wheel to resize; Enter saves, Esc cancels. The bottom screen can sit over the top one (floating)")
                                      : T("Usa esta disposição das telas.", "Uses this screen layout.") });
                it.back().kind = K_Layout;
                it.back().slot = i;
                it.back().estilo = i == cur ? 1 : 0;
            }
            // (17/12, revisão) with the Tela única on, the player's own value (the Tela única sets its own per scene)
            static auto opacAtual = [] { return gTelaUnicaAtiva ? (int)gTelaAntes.opac : (int)Settings::values.custom_second_layer_opacity.GetValue(); };
            it.push_back({ T("Opacidade da tela de baixo", "Bottom screen opacity"), std::to_string(opacAtual()) + "%",
                           [](int d) {
                               const u16 o = (u16)std::clamp(opacAtual() + d * 10, 10, 100);
                               if (gTelaUnicaAtiva) gTelaAntes.opac = o; else Settings::values.custom_second_layer_opacity.SetValue(o);
                           }, nullptr, false,
                           T("Na disposição personalizada, quando a tela de baixo fica por cima da de cima", "In the custom layout, when the bottom screen sits over the top one") });
            it.back().bar = opacAtual() / 100.f; it.back().def = "100%";
        }
        it.push_back({ T("Tela única (Alola PC)", "Single screen (Alola PC)"), OnOff(gCfg.telaUnica),
                       [](int) {
                           gCfg.telaUnica = !gCfg.telaUnica;
                           if (gCfg.telaUnica)
                           {
                               TelaUnicaAplica(true);
                               // (16/12 noite 6, usuário) turning it on warns that it is still being tested
                               ToastT(T("TELA ÚNICA: AINDA EXPERIMENTAL", "SINGLE SCREEN: STILL EXPERIMENTAL"),
                                      T("Este tipo de tela ainda está em teste e pode causar erros, pequenos ou grandes. Se algo der errado, é só desligar aqui.",
                                        "This kind of screen is still being tested and may cause bugs, small or big. If something goes wrong, just turn it off here."), 8000);
                           }
                           else TelaUnicaRestaura();
                       }, nullptr, false,
                       T("A tela de baixo aparece quando o jogo precisa dela (batalha, menus) e some quando é só o mapa. Segure E (ou LT no controle) para espiar; "
                         "no controle, o analógico direito move um cursor sobre a tela de baixo e RT toca",
                         "The bottom screen shows when the game needs it (battles, menus) and hides when it is just the map. Hold E (or LT on a controller) to peek; "
                         "on a controller, the right stick moves a cursor over the bottom screen and RT taps") });
        it.back().selo = S_Experimental;   // (16/12, v0.8) Tela única: experimental (user)
        it.push_back({ T("Rotom minimap", "Rotom minimap"), OnOff(gCfg.rotomMinimapa),
                       [](int) { gCfg.rotomMinimapa = !gCfg.rotomMinimapa; TelaUnicaAplica(true); }, nullptr, false,
                       T("Com a Tela única: andando, a tela do Rotom (mapa, falas e perguntas) fica pequena no canto de cima; dá para clicar nela",
                         "With Single screen: while walking, the Rotom's screen (map, talk and questions) stays small in the top corner; it can be clicked") });
        it.back().selo = S_Instavel;   // Rotom minimap: unstable (user)
        if (gCfg.telaUnica)
        {
            const std::string cena = gCenaAtual.empty() ? T("nenhuma", "none") : NomeDaCena(gCenaAtual);
            it.push_back({ T("Personalizar esta cena", "Customize this scene"), cena, nullptr,
                           [] { IniciaEditorCena(); }, false,
                           T("Arrume as duas telas do seu jeito para a cena de agora; a Tela única passa a usar isso sempre que ela aparecer",
                             "Arrange both screens your way for the scene now; Single screen uses it whenever that scene shows") });
            it.back().selo = S_Experimental;   // part of the Tela única
            // (v0.8) the layer and the hidden screen straight from the menu; a scene not customized yet starts from
            // what is on the screen now
            static auto cenaAtualOuNova = []() -> std::array<int, 15>& {
                auto it2 = gCenas.find(gCenaAtual);
                if (it2 != gCenas.end()) return it2->second;
                // (17/12, revisão) a scene that comes with the game starts from its own numbers (opacity, crop)
                if (const auto pad = kCenasPadrao.find(gCenaAtual); pad != kCenasPadrao.end()) return gCenas[gCenaAtual] = pad->second;
                const auto& L = gWindow.GetFramebufferLayout();
                const float W = (float)std::max(1u, L.width), H = (float)std::max(1u, L.height);
                std::array<int, 15> a {};
                const Common::Rectangle<u32> rr[2] = { L.top_screen, L.bottom_screen };
                for (int k = 0; k < 2; k++)
                {
                    a[4 * k] = (int)(rr[k].left * 1000.f / W); a[4 * k + 1] = (int)(rr[k].top * 1000.f / H);
                    a[4 * k + 2] = (int)((rr[k].right - rr[k].left) * 1000.f / W); a[4 * k + 3] = (int)((rr[k].bottom - rr[k].top) * 1000.f / H);
                }
                if (a[6] < 40 || a[7] < 30) { a[6] = 250; a[7] = 333; a[4] = 735; a[5] = 650; }   // (no bottom screen shown: a corner)
                a[8] = 92;
                a[13] = a[14] = 1000;   // (16/12) the whole bottom screen (no crop)
                return gCenas[gCenaAtual] = a;
            };
            if (!gCenaAtual.empty())
            {
                const auto ex = gCenas.find(gCenaAtual);
                const int cam = ex != gCenas.end() ? ex->second[9] : 0, oc = ex != gCenas.end() ? ex->second[10] : 0;
                it.push_back({ T("Camada desta cena", "This scene's layer"), cam ? T("tela de cima por cima", "top screen over") : T("tela de baixo por cima", "bottom screen over"),
                               [](int) { auto& a = cenaAtualOuNova(); a[9] ^= 1; SaveConfig(); TelaUnicaAplica(true); }, nullptr, false,
                               T("Qual das duas telas fica na frente quando uma passa por cima da outra", "Which screen is in front when one covers the other") });
                static const char* opp[] = { "nenhuma", "tela de baixo", "tela de cima" };
                static const char* ope[] = { "none", "bottom screen", "top screen" };
                it.push_back({ T("Esconder nesta cena", "Hide in this scene"), Tr((EN() ? ope : opp)[std::clamp(oc, 0, 2)]),
                               [](int d) { auto& a = cenaAtualOuNova(); a[10] = (a[10] + (d < 0 ? 2 : 1)) % 3; SaveConfig(); TelaUnicaAplica(true); }, nullptr, false,
                               T("Some com uma das telas só nesta cena", "Hides one of the screens in this scene only") });
            }
            if (gCenas.count(gCenaAtual))
                it.push_back({ T("Restaurar esta cena", "Restore this scene"), cena, nullptr,
                               [] { gCenas.erase(gCenaAtual); SaveConfig(); TelaUnicaAplica(true); Toast(T("Cena de volta ao padrão", "Scene back to the default")); }, false,
                               T("Volta a disposição padrão da Tela única nesta cena", "Back to Single screen's default layout for this scene") });
        }
        it.push_back({ T("16:9 de verdade (mais cenário)", "Real 16:9 (more of the scene)"), OnOff(gCfg.widescreen),
                       [](int) { gCfg.widescreen = !gCfg.widescreen; }, nullptr, false,
                       T("A tela de cima vira 16:9 mostrando MAIS do cenário nos lados (o jogo desenha uma visão mais larga), sem esticar. A interface (textos, menus do jogo) pode ficar um pouco mais larga.",
                         "The top screen becomes 16:9 showing MORE of the scene on the sides (the game draws a wider view), not stretched. The game's interface (text, menus) may look slightly wider.") });
        it.back().def = T("Desligado", "Off");
        it.push_back({ WithKey(T("Inverter telas", "Swap screens"), H_Swap), OnOff(v.swap_screen.GetValue()),
                       Toggle([&] { return gTelaUnicaAtiva ? gTelaAntes.swap : v.swap_screen.GetValue(); }, [&](bool b) { InverterTelas(b); }) });
        it.push_back({ T("Telas em pé (giradas)", "Upright screens"), OnOff(v.upright_screen.GetValue()),
                       Toggle([&] { return v.upright_screen.GetValue(); }, [&](bool b) { v.upright_screen.SetValue(b); }), nullptr, false,
                       T("Com as telas em pé o gerador de quadros pausa", "With upright screens the frame generator pauses") });
        static const char* ar[] = { "Original", "16:9", "4:3", "21:9", "16:10", "Esticar" };
        static const char* arEn[] = { "Original", "16:9", "4:3", "21:9", "16:10", "Stretch" };
        it.push_back({ T("Proporção (uma tela)", "Aspect ratio (single)"), Tr((EN() ? arEn : ar)[(int)v.aspect_ratio.GetValue()]), Cycle(v.aspect_ratio, 6) }); OptsArr(it.back(), EN() ? arEn : ar, 6, (int)v.aspect_ratio.GetValue());
        char prop[16];
        snprintf(prop, sizeof(prop), "%.1fx", v.large_screen_proportion.GetValue());
        it.push_back({ T("Tamanho da tela grande", "Large screen size"), prop,
                       [&](int d) { v.large_screen_proportion.SetValue(std::clamp(v.large_screen_proportion.GetValue() + d * 0.5f, 1.f, 16.f)); } }); it.back().bar = (v.large_screen_proportion.GetValue() - 1.f) / 15.f;
        static const char* sp[] = { "Direita, em cima", "Direita, no meio", "Direita, embaixo", "Esquerda, em cima", "Esquerda, no meio",
                                    "Esquerda, embaixo", "Acima da grande", "Abaixo da grande" };
        static const char* spEn[] = { "Top right", "Middle right", "Bottom right", "Top left", "Middle left", "Bottom left", "Above large", "Below large" };
        it.push_back({ T("Posição da tela pequena", "Small screen position"), Tr((EN() ? spEn : sp)[(int)v.small_screen_position.GetValue()]),
                       Cycle(v.small_screen_position, 8) }); OptsArr(it.back(), EN() ? spEn : sp, 8, (int)v.small_screen_position.GetValue());
        it.push_back({ T("Espaço entre as telas", "Gap between screens"), std::to_string(v.screen_gap.GetValue()) + " px",
                       [&](int d) { v.screen_gap.SetValue(std::clamp(v.screen_gap.GetValue() + d * 10, 0, 200)); } }); it.back().bar = v.screen_gap.GetValue() / 200.f; it.back().def = "0 px";
        static const char* bg[] = { "Preto", "Cinza escuro", "Azul noite", "Vinho" };
        static const char* bgEn[] = { "Black", "Dark gray", "Night blue", "Wine" };
        it.push_back({ T("Cor do fundo", "Background color"), Tr((EN() ? bgEn : bg)[std::clamp(gCfg.bgColor, 0, 3)]),
                       [](int d) { gCfg.bgColor = (gCfg.bgColor + d + 4) % 4; } }); OptsArr(it.back(), EN() ? bgEn : bg, 4, std::clamp(gCfg.bgColor, 0, 3));
        it.push_back({ WithKey(T("Mostrar FPS", "Show FPS"), H_Fps), OnOff(gCfg.showFps), [](int) { gCfg.showFps = !gCfg.showFps; } });
        it.push_back({ WithKey(T("Tela cheia", "Fullscreen"), H_Full), OnOff(gCfg.fullscreen), [](int) { SetFullscreen(!gCfg.fullscreen); } });
        {
            const std::vector<std::string> fm { T("Sem bordas (recomendado)", "Borderless (recommended)"), T("Exclusiva", "Exclusive") };
            it.push_back({ T("Modo da tela cheia", "Fullscreen mode"), fm[gCfg.fsMode],
                           [](int) { gCfg.fsMode ^= 1; if (gCfg.fullscreen) SetFullscreen(true); }, nullptr, false,
                           T("Sem bordas: Alt+Tab instantâneo. Exclusiva: o jogo fica com o monitor só para ele (pode diminuir o atraso em alguns PCs); a tela pisca ao entrar e sair",
                             "Borderless: instant Alt+Tab. Exclusive: the game has the monitor to itself (may lower the delay on some PCs); the screen blinks when entering and leaving") });
            it.back().opts = fm; it.back().optIdx = gCfg.fsMode; it.back().def = fm[0];
        }
        // (0.5) the first view: the layouts and four switches; the rest behind its chip
        {
            const std::string pos = T("Posição e tamanho", "Position and size");
            Lugar(it, T("16:9 de verdade", "Real 16:9"), true, T("BÁSICO", "BASIC"));
            Lugar(it, T("Inverter telas", "Swap screens"), true, T("BÁSICO", "BASIC"));
            Lugar(it, T("Mostrar FPS", "Show FPS"), true, T("BÁSICO", "BASIC"));
            Lugar(it, T("Tela cheia", "Fullscreen"), true, T("BÁSICO", "BASIC"));
            Lugar(it, T("Modo da tela cheia", "Fullscreen mode"), false, "", T("Tela cheia", "Fullscreen"));
            Lugar(it, T("Duas janelas", "Two windows"), false, "", T("Duas janelas", "Two windows"));
            Lugar(it, T("Disposição das telas", "Screen layout"), false, "", T("Duas janelas", "Two windows"));
            Lugar(it, T("Opacidade da tela de baixo", "Bottom screen opacity"), false, "", pos);
            Lugar(it, T("Telas em pé", "Upright screens"), false, "", pos);
            Lugar(it, T("Proporção", "Aspect ratio"), false, "", pos);
            Lugar(it, T("Tamanho da tela grande", "Large screen size"), false, "", pos);
            Lugar(it, T("Posição da tela pequena", "Small screen position"), false, "", pos);
            Lugar(it, T("Espaço entre as telas", "Gap between screens"), false, "", pos);
            Lugar(it, T("Cor do fundo", "Background color"), false, "", pos);
            // (16/12 noite 6, usuário) the Tela única has its own section, after the basic switches
            {
                const std::string tu = T("TELA ÚNICA (EXPERIMENTAL)", "SINGLE SCREEN (EXPERIMENTAL)");
                for (const auto& [pt, en] : { std::pair { "Tela única", "Single screen" }, { "Rotom minimap", "Rotom minimap" },
                                              { "Personalizar esta cena", "Customize this scene" }, { "Camada desta cena", "This scene's layer" },
                                              { "Esconder nesta cena", "Hide in this scene" }, { "Restaurar esta cena", "Restore this scene" } })
                    Lugar(it, T(pt, en), true, tu);
                std::vector<MenuItem> sec;
                for (auto i = it.begin(); i != it.end();)
                    if (i->secao == tu) { sec.push_back(std::move(*i)); i = it.erase(i); } else ++i;
                auto depois = it.end();
                for (auto i = it.begin(); i != it.end(); ++i) if (i->secao == T("BÁSICO", "BASIC")) depois = i + 1;
                it.insert(depois, std::make_move_iterator(sec.begin()), std::make_move_iterator(sec.end()));
            }
            // the layout title and cards first, then the basic switches
            std::stable_partition(it.begin(), it.end(), [](const MenuItem& m) { return m.kind == K_Layout || m.kind == K_Title; });
        }
        break;
    }

    case P_Sound:
    {
        // (04/12, Astra 7ª #08) the volume the player chose: while a "mute" option silences the game the setting itself is 0,
        // and the menu used to show 0% and, on a change, break the silence (and lose the change when the mute ended)
        const float volEscolhido = gMuteSaved >= 0 ? gMuteSaved : v.volume.GetValue();
        it.push_back({ T("Volume (+ / -)", "Volume (+ / -)"), std::to_string((int)std::lround(volEscolhido * 100)) + "%",
                       [&](int d) {
                           if (gMuteSaved >= 0) gMuteSaved = std::clamp(gMuteSaved + d * 0.05f, 0.f, 1.f);
                           else v.volume.SetValue(std::clamp(v.volume.GetValue() + d * 0.05f, 0.f, 1.f));
                       } }); it.back().bar = std::clamp(volEscolhido, 0.f, 1.f); it.back().def = "100%";
        it.back().kind = K_Slider;   // (0.5) the big bar on top of the tab
        it.push_back({ T("Silenciar sem foco", "Mute when in the background"), OnOff(gCfg.muteUnfocused),
                       [](int) { gCfg.muteUnfocused = !gCfg.muteUnfocused; }, nullptr, false,
                       T("Sem som enquanto você usa outro programa (o jogo continua rodando)",
                         "No sound while you use another program (the game keeps running)") }); it.back().def = T("Desligado", "Off");
        it.push_back({ WithKey(T("Silenciar ao acelerar", "Mute while fast-forwarding"), H_Turbo), OnOff(gCfg.muteTurbo),
                       [](int) { gCfg.muteTurbo = !gCfg.muteTurbo; }, nullptr, false,
                       T("Sem som acelerado enquanto o Tab está valendo", "No sped-up sound while Tab is on") }); it.back().def = T("Desligado", "Off");
        {
            // the sink's devices (Settings::values.output_device: "Auto" = the system's default)
            // (04/12, v0.3, Astra 7ª #12/#13) every device (the dropdown scrolls; before, only the first 12), and the
            // list is asked again only every 5 s even when it came back empty
            static std::vector<std::string> devs;
            static Uint64 listedAt = 0;
            static bool listed = false;
            if (!listed || SDL_GetTicks64() - listedAt > 5000)
            {
                listed = true;
                listedAt = SDL_GetTicks64();
                const auto& sd = AudioCore::GetSinkDetails(v.output_type.GetValue());
                devs = sd.list_devices ? sd.list_devices() : std::vector<std::string>{};
            }
            std::vector<std::string> o { T("Padrão do sistema", "System default") };
            int cur = 0;
            for (size_t k = 0; k < devs.size(); k++) { o.push_back(devs[k]); if (!cur && devs[k] == v.output_device.GetValue()) cur = (int)k + 1; }
            const bool missing = !cur && v.output_device.GetValue() != "Auto" && !v.output_device.GetValue().empty();
            if (missing) { o.push_back(v.output_device.GetValue() + T(" (desconectado)", " (disconnected)")); cur = (int)o.size() - 1; }
            // (Astra 7ª #01) ONE device change per choice: the sink is reopened only when the device really changed
            static auto setDev = [](const std::string& dev) {
                auto& vv = Settings::values;
                if (dev == vv.output_device.GetValue()) return;
                vv.output_device.SetValue(dev);
                auto& sys = Core::System::GetInstance();
                if (sys.IsPoweredOn()) sys.DSP().SetSink(vv.output_type.GetValue(), vv.output_device.GetValue());
                fprintf(stderr, "som: saída trocada para \"%s\"\n", dev.c_str());
            };
            it.push_back({ T("Saída de som", "Audio output"), o[cur],
                           [](int d) {
                               auto& vv = Settings::values;
                               int c = 0;
                               for (size_t k = 0; k < devs.size(); k++) if (devs[k] == vv.output_device.GetValue()) { c = (int)k + 1; break; }
                               const int n = (int)devs.size() + 1;
                               c = (c + d + n) % n;
                               setDev(c == 0 ? std::string("Auto") : devs[c - 1]);
                           }, nullptr, false, T("Onde o som do jogo toca (fones, caixas, TV...). Troca na hora", "Where the game sound plays (headphones, speakers, TV...). Changes at once") });
            it.back().opts = o; it.back().optIdx = cur; it.back().def = o[0];
            it.back().pick = [](int idx) {
                if (idx == 0) setDev("Auto");
                else if (idx - 1 < (int)devs.size()) setDev(devs[idx - 1]);   // (the "disconnected" entry: nothing to do)
            };
        }
        it.push_back(Header(T("Microfone", "Microphone")));
        {
            // microphone (the game asks for it in a few places): off, static noise or a real microphone (+ which one)
            static const char* mp[] = { "Automático", "Desligado", "Ruído (simulado)", "Microfone real" };
            static const char* me[] = { "Automatic", "Off", "Noise (simulated)", "Real microphone" };
            const int cur = std::min(3, (int)v.input_type.GetValue());
            it.push_back({ T("Microfone", "Microphone"), Tr((EN() ? me : mp)[cur]), [](int d) {
                int c = std::min(3, (int)Settings::values.input_type.GetValue());
                c = (c + d + 4) % 4;
                Settings::values.input_type.SetValue((AudioCore::InputType)c); }, nullptr, true,
                T("Os jogos de Alola quase não usam. Real = o microfone do PC (escolha abaixo)", "The Alola games hardly use it. Real = the PC's microphone (choose below)") });
            OptsArr(it.back(), EN() ? me : mp, 4, cur); it.back().def = Tr(EN() ? me[0] : mp[0]);
            if (cur == 3)
            {
                static std::vector<std::string> mics;
                static Uint64 listedAt = 0;
                static bool listed = false;
                if (!listed || SDL_GetTicks64() - listedAt > 5000)
                {
                    listed = true;
                    listedAt = SDL_GetTicks64();
                    const auto& idt = AudioCore::GetInputDetails(AudioCore::InputType::Cubeb);
                    mics = idt.list_devices ? idt.list_devices() : std::vector<std::string>{};
                }
                std::vector<std::string> o { T("Padrão do sistema", "System default") };
                int c = 0;
                for (size_t k = 0; k < mics.size(); k++) { o.push_back(mics[k]); if (mics[k] == v.input_device.GetValue()) c = (int)k + 1; }
                it.push_back({ T("Aparelho do microfone", "Microphone device"), o[c], [](int d) {
                    int c2 = 0;
                    for (size_t k = 0; k < mics.size(); k++) if (mics[k] == Settings::values.input_device.GetValue()) c2 = (int)k + 1;
                    const int n = (int)mics.size() + 1;
                    c2 = (c2 + d + n) % n;
                    Settings::values.input_device.SetValue(c2 == 0 ? std::string("Auto") : mics[c2 - 1]); }, nullptr, true });
                it.back().opts = o; it.back().optIdx = c;
            }
        }
        it.push_back(Header(T("Emulação do som", "Audio emulation")));
        it.push_back({ T("Esticar o som (sem estalos)", "Audio stretching"), OnOff(v.enable_audio_stretching.GetValue()),
                       Toggle([&] { return v.enable_audio_stretching.GetValue(); }, [&](bool b) { v.enable_audio_stretching.SetValue(b); }) });
        // (04/12, Astra 7ª #17) only the HLE sound follows this setting: with LLE it is shown as such, not as a switch that
        // seems to work
        if (v.audio_emulation.GetValue() == Settings::AudioEmulation::HLE)
            it.push_back({ T("Som em tempo real", "Realtime audio"), OnOff(v.enable_realtime_audio.GetValue()),
                           Toggle([&] { return v.enable_realtime_audio.GetValue(); }, [&](bool b) { v.enable_realtime_audio.SetValue(b); }), nullptr, false,
                           T("Acompanha a velocidade quando o jogo fica lento", "Follows the speed when the game slows down") });
        else
            it.push_back({ T("Som em tempo real", "Realtime audio"), T("só no HLE", "HLE only"), nullptr, nullptr, false,
                           T("Esta opção só vale com o modo da emulação do som em HLE (abaixo)", "This option only works with the audio emulation mode set to HLE (below)") });
        static const char* ae[] = { "HLE (rápido)", "LLE (preciso)", "LLE em várias threads" };   // (0.5) under its own chip
        static const char* aeEn[] = { "HLE (fast)", "LLE (accurate)", "LLE multithreaded" };
        it.push_back({ T("Modo da emulação do som", "Audio emulation mode"), Tr((EN() ? aeEn : ae)[(int)v.audio_emulation.GetValue()]), Cycle(v.audio_emulation, 3), nullptr, true }); OptsArr(it.back(), EN() ? aeEn : ae, 3, (int)v.audio_emulation.GetValue());
        break;
    }

    case P_System:
    {
        if (!NovaVersao().empty())   // (03/12) a newer version on GitHub: quit and update with the launcher
            it.push_back({ T("Atualizar para ", "Update to ") + NovaVersao(), "", nullptr, [] { gAbrirLauncher = true; gRunning = false; }, false,
                           T("Fecha o jogo (como o Sair: salva o estado automático se essa opção estiver ligada) e abre o launcher, que atualiza com um clique e faz backup dos saves antes",
                             "Closes the game (like Quit: saves the automatic state if that option is on) and opens the launcher, which updates with one click and backs up the saves first") });
        auto pct = [](double x) { return x <= 0 ? T("Sem limite", "Unlimited") : std::to_string((int)std::lround(x)) + "%"; };
        it.push_back({ T("Limite de velocidade", "Speed limit"), pct(v.frame_limit.GetValue()),
                       [&](int d) { double x = v.frame_limit.GetValue() + d * 25; v.frame_limit.SetValue(x > 500 ? 0 : x < 0 ? 500 : x); } }); it.back().bar = v.frame_limit.GetValue() <= 0 ? 1.f : (float)std::min(1.0, v.frame_limit.GetValue() / 500.0); it.back().def = "100%";
        it.push_back({ WithKey(T("Velocidade do acelerar", "Fast-forward speed"), H_Turbo), pct(v.turbo_limit.GetValue()),
                       [&](int d) { double x = v.turbo_limit.GetValue() + d * 50; v.turbo_limit.SetValue(x > 1000 ? 0 : x < 0 ? 1000 : x); } }); it.back().bar = v.turbo_limit.GetValue() <= 0 ? 1.f : (float)std::min(1.0, v.turbo_limit.GetValue() / 1000.0);
        {
            static const char* rp[] = { "Mesma", "1x", "2x", "3x", "4x" };
            static const char* re[] = { "Same", "1x", "2x", "3x", "4x" };
            it.push_back({ T("Resolução ao acelerar", "Resolution while fast-forwarding"), Tr((EN() ? re : rp)[gCfg.turboRes]),
                           [](int d) { gCfg.turboRes = (gCfg.turboRes + d + 5) % 5; }, nullptr, false,
                           T("A resolução alta é o que limita o acelerar: 2x chega a ~260%, 1x a ~350%",
                             "High resolution is what limits fast-forward: 2x reaches ~260%, 1x ~350%") }); OptsArr(it.back(), EN() ? re : rp, 5, gCfg.turboRes);
        }
        it.push_back({ WithKey(T("Acelerar", "Fast-forward"), H_Turbo), gCfg.turboToggle ? T("Liga / desliga", "Toggles") : T("Enquanto segura", "While held"),
                       [](int) { gCfg.turboToggle = !gCfg.turboToggle; } }); it.back().opts = { T("Enquanto segura", "While held"), T("Liga / desliga", "Toggles") }; it.back().optIdx = gCfg.turboToggle ? 1 : 0;
        it.push_back({ T("Acelerar batalhas sozinho", "Fast-forward battles by themselves"), OnOff(gCfg.turboBattle), [](int) { gCfg.turboBattle = !gCfg.turboBattle; }, nullptr, false,
                       T("Durante as batalhas o jogo corre na velocidade do acelerar, sem apertar nada", "During battles the game runs at the fast-forward speed, without pressing anything") });
        it.back().def = T("Desligado", "Off");
        it.push_back({ WithKey(T("Acelerar só em batalha", "Fast-forward only in battles"), H_Turbo), OnOff(gCfg.turboOnlyBattle), [](int) { gCfg.turboOnlyBattle = !gCfg.turboOnlyBattle; }, nullptr, false,
                       T("A tecla de acelerar só funciona durante as batalhas", "The fast-forward key works only during battles") });
        it.back().def = T("Desligado", "Off");
        it.push_back({ T("Clock da CPU emulada", "Emulated CPU clock"), std::to_string(v.cpu_clock_percentage.GetValue()) + "%",
                       [&](int d) { v.cpu_clock_percentage.SetValue(std::clamp(v.cpu_clock_percentage.GetValue() + d * 25, 25, 400)); }, nullptr, false,
                       T("Acima de 100% tira lentidão do jogo; pode causar erros", "Above 100% removes in-game slowdown; may cause glitches") }); it.back().bar = (v.cpu_clock_percentage.GetValue() - 25) / 375.f; it.back().def = "100%";
        it.push_back({ T("Pausar com o menu aberto", "Pause while the menu is open"), OnOff(gCfg.pauseInMenu),
                       [](int) { gCfg.pauseInMenu = !gCfg.pauseInMenu; }, nullptr, false,
                       T("Desligado: o jogo continua atrás do menu e cada mudança (som, imagem) aparece na hora",
                         "Off: the game keeps running behind the menu and every change (sound, image) shows at once") });
        if (PORTE_REWIND_HABILITADO) {
        it.push_back({ WithKey(T("Voltar no tempo (rewind)", "Rewind"), H_Rewind), OnOff(gCfg.rewindOn), [](int) { gCfg.rewindOn = !gCfg.rewindOn; }, nullptr, false,
                       T("Guarda pontos na memória enquanto você joga; a tecla volta para o último (aperte de novo para voltar mais). Cada ponto pausa o jogo por ~0,2 s e usa ~25 MB",
                         "Keeps points in memory while you play; the key goes back to the last one (press again to go further). Each point pauses the game for ~0.2 s and uses ~25 MB") });
        it.back().def = T("Desligado", "Off");
        {
            static const int ev[] = { 2, 5, 10 };
            int c = 1;
            for (int k = 0; k < 3; k++) if (gCfg.rewindEvery == ev[k]) c = k;
            std::vector<std::string> o { T("a cada 2 s", "every 2 s"), T("a cada 5 s", "every 5 s"), T("a cada 10 s", "every 10 s") };
            it.push_back({ T("Pontos do rewind", "Rewind points"), o[c], [](int d) { int c2 = 1; for (int k = 0; k < 3; k++) if (gCfg.rewindEvery == ev[k]) c2 = k; gCfg.rewindEvery = ev[std::clamp(c2 + d, 0, 2)]; }, nullptr, false,
                           T("Mais perto = volta com mais precisão, mas cada ponto faz o jogo parar por um instante", "Closer = goes back more precisely, but each point stops the game for an instant") });
            it.back().opts = o; it.back().optIdx = c; it.back().def = o[1];
            static const int kp[] = { 30, 60, 120 };
            int c3 = 1;
            for (int k = 0; k < 3; k++) if (gCfg.rewindKeep == kp[k]) c3 = k;
            std::vector<std::string> o2 { T("30 s para trás", "30 s back"), T("1 min para trás", "1 min back"), T("2 min para trás", "2 min back") };
            it.push_back({ T("Quanto guardar", "How much to keep"), o2[c3], [](int d) { int c4 = 1; for (int k = 0; k < 3; k++) if (gCfg.rewindKeep == kp[k]) c4 = k; gCfg.rewindKeep = kp[std::clamp(c4 + d, 0, 2)]; }, nullptr, false,
                           T("Memória: (segundos / intervalo) x ~25 MB (1 min a cada 5 s = ~300 MB)", "Memory: (seconds / interval) x ~25 MB (1 min every 5 s = ~300 MB)") });
            it.back().opts = o2; it.back().optIdx = c3; it.back().def = o2[1];
        }
        }   // (PORTE_REWIND_HABILITADO)
        it.push_back({ T("Salvar estado ao sair", "Save state on exit"), OnOff(gCfg.autoSaveExit), [](int) { gCfg.autoSaveExit = !gCfg.autoSaveExit; }, nullptr, false,
                       T("Ao fechar o jogo, um estado vai para o slot \"automático\" (aba Saves). Não substitui salvar dentro do jogo",
                         "When the game closes, a state goes to the \"automatic\" slot (Saves tab). It does not replace saving in the game") }); it.back().def = T("Desligado", "Off");
        it.push_back({ T("Continuar de onde parou ao abrir", "Continue where you left off"), OnOff(gCfg.autoLoadStart), [](int) { gCfg.autoLoadStart = !gCfg.autoLoadStart; }, nullptr, false,
                       T("Ao abrir, carrega o estado automático alguns segundos depois do jogo começar", "When opening, loads the automatic state a few seconds after the game starts") }); it.back().def = T("Desligado", "Off");
        it.push_back({ T("Pausar sem foco", "Pause when in the background"), OnOff(gCfg.pauseUnfocused),
                       [](int) { gCfg.pauseUnfocused = !gCfg.pauseUnfocused; }, nullptr, false,
                       T("O jogo para (e fica mudo) enquanto você usa outro programa e volta quando você clica na janela dele",
                         "The game stops (and goes silent) while you use another program and resumes when you click its window") }); it.back().def = T("Desligado", "Off");
        {
            const std::vector<std::string> pr { T("Normal", "Normal"), T("Acima do normal", "Above normal"), T("Alta", "High") };
            it.push_back({ T("Prioridade do processo", "Process priority"), pr[gCfg.priority],
                           [](int d) { gCfg.priority = (gCfg.priority + d + 3) % 3; }, nullptr, false,
                           T("Mais alta ajuda quando o PC está ocupado com outras coisas (navegador, Discord); outros programas podem ficar um pouco mais lentos",
                             "Higher helps when the PC is busy with other things (browser, Discord); other programs may get a little slower") });
            it.back().opts = pr; it.back().optIdx = gCfg.priority; it.back().def = pr[0];
        }
        {
            using DS = DiscordRpc::Status;
            const DS st = DiscordRpc::status;
            const std::string why = !gCfg.discord ? T("Desligado", "Off")
                                  : st == DS::Connected ? T("Conectado: o seu perfil mostra o jogo e a cena (explorando / em batalha)", "Connected: your profile shows the game and the scene (exploring / in a battle)")
                                  : st == DS::NoId ? T("Falta o ID do aplicativo do Discord (discord_id no config.ini)", "Missing the Discord application ID (discord_id in config.ini)")
                                  : st == DS::BadId ? T("O Discord recusou o ID do aplicativo (discord_id no config.ini)", "Discord refused the application ID (discord_id in config.ini)")
                                  : st == DS::NoDiscord ? T("O Discord não está aberto (tenta de novo a cada 15 s)", "Discord is not open (tries again every 15 s)")
                                  : T("Conectando...", "Connecting...");
            it.push_back({ T("Discord (mostrar o que você está jogando)", "Discord (show what you are playing)"), OnOff(gCfg.discord),
                           [](int) {
                               gCfg.discord = !gCfg.discord;
                               if (gCfg.discord && !gHiddenRun) DiscordRpc::Start(gCfg.discordId.empty() ? DiscordRpc::kDiscordIdPadrao : gCfg.discordId, kGameName);
                               else DiscordRpc::Stop();
                           }, nullptr, false, why });
            it.back().def = T("Ligado", "On");
        }
        it.push_back({ T("Log avançado (para relatar problemas)", "Advanced log (to report problems)"), OnOff(gCfg.logAdv),
                       [](int) { gCfg.logAdv = !gCfg.logAdv; Toast(T("Vale ao abrir o jogo de novo", "Takes effect the next time the game opens")); }, nullptr, false,
                       T("Grava tudo num arquivo da pasta log: FPS e engasgos segundo a segundo, quedas (com minidump), programas que entram no jogo, teclas e opções trocadas. F12 marca o momento. Vale ao reabrir",
                         "Writes everything to a file in the log folder: FPS and hitches every second, crashes (with a minidump), programs that hook into the game, keys and changed options. F12 marks the moment. Takes effect on reopening") });
        it.back().def = T("Ligado", "On");
        it.push_back({ T("Abrir a pasta de logs", "Open the logs folder"), "", nullptr, [] {
            CreateDirectoryW(Widen(gDataDir + "log").c_str(), nullptr); OpenPath(gDataDir + "log"); } });
        it.push_back({ T("Modo New 3DS", "New 3DS mode"), OnOff(v.is_new_3ds.GetValue()),
                       Toggle([&] { return v.is_new_3ds.GetValue(); }, [&](bool b) { v.is_new_3ds.SetValue(b); }), nullptr, true });
        {   // (0.5) Básico: speed, and opening / closing; the rest behind its chip
            const std::string vel = T("VELOCIDADE", "SPEED"), abre = T("AO ABRIR E FECHAR", "OPENING AND CLOSING");
            if (!NovaVersao().empty()) { it[0].kind = K_Action; it[0].estilo = 1; it[0].basic = true; }
            Lugar(it, T("Limite de velocidade", "Speed limit"), true, vel);
            Lugar(it, T("Velocidade do acelerar", "Fast-forward speed"), true, vel);
            Lugar(it, T("Resolução ao acelerar", "Resolution while fast-forwarding"), true, vel);
            Lugar(it, WithKey(T("Acelerar", "Fast-forward"), H_Turbo), true, vel);
            Lugar(it, T("Continuar de onde parou", "Continue where you left off"), true, abre);
            Lugar(it, T("Salvar estado ao sair", "Save state on exit"), true, abre);
            Lugar(it, T("Pausar com o menu aberto", "Pause while the menu is open"), true, abre);
            Lugar(it, T("Pausar sem foco", "Pause when in the background"), true, abre);
            Lugar(it, T("Acelerar batalhas sozinho", "Fast-forward battles by themselves"), false, "", T("Acelerar", "Fast-forward"));
            Lugar(it, T("Acelerar só em batalha", "Fast-forward only in battles"), false, "", T("Acelerar", "Fast-forward"));
            Lugar(it, T("Voltar no tempo", "Rewind"), false, "", T("Voltar no tempo", "Rewind"));
            Lugar(it, T("Pontos do rewind", "Rewind points"), false, "", T("Voltar no tempo", "Rewind"));
            Lugar(it, T("Quanto guardar", "How much to keep"), false, "", T("Voltar no tempo", "Rewind"));
            Lugar(it, T("Clock da CPU", "Emulated CPU clock"), false, "", T("Desempenho", "Performance"));
            Lugar(it, T("Prioridade do processo", "Process priority"), false, "", T("Desempenho", "Performance"));
            Lugar(it, T("Modo New 3DS", "New 3DS mode"), false, "", T("Desempenho", "Performance"));
            Lugar(it, "Discord", false, "", "Discord");
            Lugar(it, T("Log avançado", "Advanced log"), false, "", T("Relatar problemas", "Report problems"));
            Lugar(it, T("Abrir a pasta de logs", "Open the logs folder"), false, "", T("Relatar problemas", "Report problems"));
            // the basic ones in their two titled blocks
            std::stable_partition(it.begin(), it.end(), [&](const MenuItem& m) { return m.kind == K_Action || m.secao == vel; });
        }
        break;
    }

    case P_Trophies:
    {
        // (20/12) the summary (ring, the four difficulties, the last one), the filters, then the cards of each difficulty in
        // the story's order (2 columns) and the options at the end. Ultra-only ones appear only in Ultra Sun / Ultra Moon
        int n = 0, tot = 0, nd = 0, td = 0;
        for (int i = 0; i < kAchCount; i++)
        {
            if (!AchAplica(i)) continue;
            const bool has = gAch.got.count(kAch[i].id) != 0;
            if (AchDesafio(i)) { td++; nd += has; continue; }   // (20/12) the challenges: extra, apart
            tot++;
            n += has;
        }
        const std::string how = gAch.live ? T("Lidas ao vivo da memória do jogo: aparecem na hora em que acontecem na história.",
                                              "Read live from the game's memory: they show up the moment they happen in the story.")
                                          : T("Esperando o jogo carregar o save para ler o progresso.",
                                              "Waiting for the game to load the save to read the progress.");
        {
            MenuItem m;
            m.label = T("Sua jornada em Alola", "Your journey in Alola");
            m.value = std::to_string(n) + " / " + std::to_string(tot);
            m.bar = tot ? n / (float)tot : 0.f;
            m.kind = K_AchSum;
            m.hint = how + T(" Normal: o começo da jornada. Avançado: o meio e o fim da história. Lendário: os grandes momentos. "
                             "Mestre de Alola: todas as outras.",
                             " Normal: the start of the journey. Advanced: the middle and the end of the story. Legendary: the big moments. "
                             "Alola Master: all the others.");
            it.push_back(std::move(m));
        }
        {   // the filters
            const int cont[4] = { tot + td, n + nd, tot + td - n - nd, td };
            const char* const nomes[4][2] = { { "Todas", "All" }, { "Desbloqueadas", "Unlocked" }, { "Faltam", "To go" }, { "Desafios", "Challenges" } };
            for (int f = 0; f < (td ? 4 : 3); f++)
            {
                MenuItem m;
                m.label = Tr(EN() ? nomes[f][1] : nomes[f][0]);
                m.value = std::to_string(cont[f]);
                m.kind = K_Filtro;
                m.estilo = gAchFiltro == f ? 1 : 0;
                m.slot = f;
                m.activate = [f] { gAchFiltro = f; };
                m.hint = f == 0 ? T("Mostra todas as conquistas deste jogo.", "Shows every achievement of this game.")
                       : f == 1 ? T("Só as que você já desbloqueou, com a data.", "Only the ones you already unlocked, with the date.")
                       : f == 2 ? T("Só as que ainda faltam, com quanto já andou.", "Only the ones still to go, with how far along you are.")
                                : T("Os desafios: extras, fora dos 100% e do Mestre de Alola.", "The challenges: extras, outside the 100% and the Alola Master.");
                it.push_back(std::move(m));
            }
        }
        if (gAchFiltro == 3 && !td) gAchFiltro = 0;
        int mostradas = 0;
        for (int t = 0; t < 5; t++)   // (20/12) 4 = the challenges, last
        {
            if (gAchFiltro == 3 && t != 4) continue;
            std::vector<int> lista;
            int nt = 0, tt = 0;
            for (int i = 0; i < kAchCount; i++)
            {
                if (!AchAplica(i) || AchTier(i) != t) continue;
                const bool has = gAch.got.count(kAch[i].id) != 0;
                tt++; nt += has;
                if (gAchFiltro == 0 || gAchFiltro == 3 || (gAchFiltro == 1) == has) lista.push_back(i);
            }
            if (lista.empty()) continue;
            it.push_back(Titulo((t == 4 ? std::string(T("Desafios (extra)", "Challenges (extra)")) : AchTierNameOf(t)) + "  ·  " + std::to_string(nt) + "/" + std::to_string(tt)));
            for (int i : lista)
            {
                const bool has = gAch.got.count(kAch[i].id) != 0;
                MenuItem m;
                m.label = AchName(i);
                m.kind = K_Ach;
                m.slot = i;
                m.estilo = has ? 1 : 0;
                m.value = has ? AchData(i, false) : AchProgress(i);
                m.bar = has ? -1.f : AchFracao(i);
                m.hint = AchDesc(i);
                m.def = has ? AchData(i, true) : std::string();
                it.push_back(std::move(m));
                mostradas++;
            }
        }
        if (!mostradas)
            it.push_back(Paragrafo(gAchFiltro == 1 ? T("Nenhuma ainda: a primeira vem logo no começo da jornada.", "None yet: the first one comes right at the start of the journey.")
                                                   : T("Nenhuma faltando: você desbloqueou todas!", "None to go: you unlocked them all!")));
        it.push_back(Titulo(T("OPÇÕES", "OPTIONS")));
        static const char* kAvisoPt[3] = { "Completo", "Discreto", "Desligado" };
        static const char* kAvisoEn[3] = { "Full", "Quiet", "Off" };
        it.push_back({ T("Avisos de conquista", "Achievement notices"), Tr(EN() ? kAvisoEn[gCfg.achAviso] : kAvisoPt[gCfg.achAviso]),
                       [](int d) { gCfg.achAviso = (gCfg.achAviso + (d < 0 ? 2 : 1)) % 3; SaveConfig(); }, nullptr, false,
                       T("Completo: o aviso e o som de cada nível. Discreto: só o aviso, sem som. Desligado: nada aparece (as conquistas continuam sendo desbloqueadas).",
                         "Full: the notice and the sound of each difficulty. Quiet: only the notice, no sound. Off: nothing shows (achievements are still unlocked).") });
        it.back().opts = { T("Completo", "Full"), T("Discreto", "Quiet"), T("Desligado", "Off") };
        it.back().optIdx = gCfg.achAviso;
        it.back().pick = [](int i) { gCfg.achAviso = std::clamp(i, 0, 2); SaveConfig(); };
        it.push_back({ T("Ouvir o som de cada nível", "Hear each difficulty's sound"), "", nullptr, [] {
                           static int t = 0;
                           AchSom::Toca(t, std::max(0.35f, Settings::Volume()), gDataDir);
                           Toast(T("Som: ", "Sound: ") + AchTierNameOf(t));
                           t = (t + 1) % 4; }, false,
                       T("Toca um nível a cada clique (Normal, Avançado, Lendário, Mestre). Para usar os seus sons, ponha conquista_normal.wav, "
                         "conquista_avancado.wav, conquista_lendario.wav e conquista_mestre.wav na pasta sons\\ dos dados do jogo e reabra o jogo.",
                         "Plays one difficulty per click (Normal, Advanced, Legendary, Master). To use your own sounds, put conquista_normal.wav, "
                         "conquista_avancado.wav, conquista_lendario.wav and conquista_mestre.wav in the sons\\ folder of the game's data and reopen the game.") });
        it.back().kind = K_Action;
        break;
    }

    case P_Controls:
    {
        const std::string menuHint = PadIcon(SDL_CONTROLLER_BUTTON_GUIDE) + T(" ou ", " or ") + PadIcon(SDL_CONTROLLER_BUTTON_RIGHTSTICK) +
                                     T(" abrem o menu  ·  ", " open the menu  ·  ") + PadIcon(SDL_CONTROLLER_BUTTON_LEFTSTICK) + T(" = Circle Pad", " = Circle Pad");
        it.push_back({ T("Controle conectado", "Connected controller"), [] {
            for (int i = 0; i < SDL_NumJoysticks(); i++)
                if (SDL_IsGameController(i)) return std::string(SDL_GameControllerNameForIndex(i));
            return T("nenhum", "none"); }(), nullptr, nullptr, false, menuHint });
        it.back().kind = K_Info;
        it.back().basic = true;
        {
            std::string val = gCfg.padNames == 0 ? T("Automático (", "Automatic (") + PadStyleName(PadStyle()) + ")" : PadStyleName(gCfg.padNames);
            it.push_back({ T("Ícones dos botões", "Button icons"), val, [](int d) { gCfg.padNames = (gCfg.padNames + d + 4) % 4; }, nullptr, false,
                           T("Como os botões aparecem: do controle conectado (Automático), Xbox, PlayStation ou Nintendo. Só muda o desenho, não o que cada botão faz.",
                             "How the buttons are shown: like the connected controller (Automatic), Xbox, PlayStation or Nintendo. Only the drawing changes, not what each button does.") }); it.back().opts = { T("Automático", "Automatic"), "Xbox", "PlayStation", "Nintendo" }; it.back().optIdx = gCfg.padNames;
        }
        if (PadStyle() == 2)   // (0.5) only with a PlayStation controller
        it.push_back({ T("Touchpad como toque (PS4 / PS5)", "Touchpad as touch (PS4 / PS5)"), OnOff(gCfg.padTouch), [](int) { gCfg.padTouch = !gCfg.padTouch; }, nullptr, false,
                       T("O touchpad do DualShock 4 / DualSense toca a tela de baixo: a posição do dedo no touchpad = o ponto na tela",
                         "The DualShock 4 / DualSense touchpad touches the bottom screen: the finger's place on the pad = the point on the screen") });
        if (PadStyle() == 2) it.back().def = T("Ligado", "On");
        {   // (03/12) Controles > Giroscópio: the game parts that use the 3DS's motion sensor (the Poké Finder...)
            static const char* gp[] = { "Sensor do controle", "Analógico direito", "Desligado" };
            static const char* ge[] = { "Controller sensor", "Right stick", "Off" };
            std::string val = Tr((EN() ? ge : gp)[gCfg.gyro]);
            if (gCfg.gyro == 0 && gPad) val += PorteMotion::temSensor ? T("  (encontrado)", "  (found)") : T("  (este controle não tem)", "  (this controller has none)");
            if (gCfg.gyro == 1 && gCfg.telaUnica) val += T("  (sem cursor)", "  (no cursor)");   // (26/12) the same stick
            it.push_back({ T("Giroscópio", "Gyroscope"), val, [](int d) { gCfg.gyro = (gCfg.gyro + d + 3) % 3; }, nullptr, false,
                           T("Para as partes do jogo que usam o giroscópio do 3DS (como o Poké Finder). Sensor do controle: mexer o controle = mexer o 3DS "
                             "(PS4, PS5, Switch). Analógico direito: o analógico inclina o 3DS (para controles sem sensor, como o de Xbox)",
                             "For the game parts that use the 3DS gyroscope (like the Poké Finder). Controller sensor: moving the controller = moving the 3DS "
                             "(PS4, PS5, Switch). Right stick: the stick tilts the 3DS (for controllers without a sensor, like Xbox ones)") });
            OptsArr(it.back(), EN() ? ge : gp, 3, gCfg.gyro);
            it.back().def = T("Sensor do controle", "Controller sensor");
        }
        it.push_back({ T("Zona morta do analógico", "Stick dead zone"), std::to_string(gCfg.deadzone) + "%",
                       [](int d) { gCfg.deadzone = std::clamp(gCfg.deadzone + d * 5, 10, 90); }, nullptr, false,
                       T("Quanto o analógico precisa inclinar para o personagem andar. Menor = responde mais cedo; maior = ignora controle gasto (drift)",
                         "How far the stick must tilt before the character walks. Lower = reacts sooner; higher = ignores a worn stick (drift)") });
        it.back().bar = (gCfg.deadzone - 10) / 80.f; it.back().def = "45%";
        it.push_back(Header(T("Botões do 3DS", "3DS buttons")));
        for (int b = 0; b < kPadBtns; b++)
        {
            std::string val = gMenu.waitPad == b ? T("aperte um botão…", "press a button…") : PadLabel(gCfg.pad[b]);
            static const char* dirPt[] = { "Direcional cima", "Direcional baixo", "Direcional esquerda", "Direcional direita" };
            static const char* dirEn[] = { "D-pad up", "D-pad down", "D-pad left", "D-pad right" };
            const std::string name = b >= B_Up && b <= B_Right ? Tr((EN() ? dirEn : dirPt)[b - B_Up]) : BtnName(b);
            it.push_back({ "3DS " + name, val, nullptr, [b] { gMenu.waitPad = b; }, false,
                           T("Enter e depois o botão do controle  ·  ", "Enter, then the controller button  ·  ") + PadIcon(SDL_CONTROLLER_BUTTON_GUIDE) +
                               T(" ou Esc cancela", " or Esc cancels") });
        }
        it.push_back({ "3DS Circle Pad", PadLabel(SDL_CONTROLLER_BUTTON_LEFTSTICK), nullptr, nullptr, false, menuHint });
        it.push_back({ T("Restaurar botões do controle", "Restore default controller buttons"), "", nullptr, [] {
            std::copy(std::begin(kDefaultPad), std::end(kDefaultPad), gCfg.pad); Toast(T("Botões do controle restaurados", "Controller buttons restored")); } });

        it.push_back(Header(T("Atalhos", "Shortcuts")));
        {
            for (int h = 0; h < H_Count; h++)
                if (h != H_Rewind || PORTE_REWIND_HABILITADO)
                it.push_back({ HotNome(h), gMenu.waitHot == h ? T("aperte uma tecla…", "press a key…") : HotName(h), nullptr, [h] { gMenu.waitHot = h; }, false,
                               T("Enter e depois a tecla (Esc cancela). Esc e F1 sempre abrem o menu", "Enter, then the key (Esc cancels). Esc and F1 always open the menu") });
            it.push_back({ T("Restaurar atalhos padrão", "Restore default shortcuts"), "", nullptr, [] {
                std::copy(std::begin(kDefaultHot), std::end(kDefaultHot), gCfg.hot);
                // (22/12) a 3DS button moved onto one of these keys: the buttons go back to theirs too
                for (int b = 0; b < B_Count; b++)
                    if (HotNaTecla(gCfg.keys[b]) >= 0) { std::copy(std::begin(kDefaultKeys), std::end(kDefaultKeys), gCfg.keys); break; }
                ApplyLive(); Toast(T("Atalhos restaurados", "Shortcuts restored")); } });
        }
        it.push_back(Header(T("Atalhos no controle", "Controller shortcuts")));   // (24/12, discussion #39)
        for (int h = 0; h < H_Count; h++)
            if (h != H_Rewind || PORTE_REWIND_HABILITADO)
            {
                it.push_back({ HotNome(h), gMenu.waitCombo != h ? ComboLabel(gCfg.hotPad[h]) : gMenu.combo ? ComboLabel(gMenu.combo) : T("aperte os botões…", "press the buttons…"),
                               nullptr, [h] { gMenu.waitCombo = h; gMenu.combo = 0; }, false,
                               T("Escolha e aperte um botão, ou até 4 juntos, e solte. Usado num atalho, o botão não age no jogo. Num atalho, estes deixam de mostrar e tocar a tela de baixo: ",
                                 "Choose it, press one button, or up to 4 together, and let go. A button used for a shortcut does not act in the game. In a shortcut, these no longer show or touch the bottom screen: ") +
                                   PadIcon(kPadLT) + " " + PadIcon(kPadRT) + T(". Para deixar sem atalho: Delete ou ", ". To leave it with none: Delete or ") + PadIcon(SDL_CONTROLLER_BUTTON_Y) });
                it.back().limpa = [h] { gCfg.hotPad[h] = 0; SaveConfig(); };
            }
        it.push_back({ T("Limpar atalhos do controle", "Clear the controller shortcuts"), "", nullptr, [] {
            std::fill(std::begin(gCfg.hotPad), std::end(gCfg.hotPad), 0u); SaveConfig(); Toast(T("Atalhos do controle limpos", "Controller shortcuts cleared")); } });
        // (20/12, issue #34) every key of the screen editor and of the photo mode (Esc is fixed: cancels / leaves)
        for (int grupo = 0; grupo < 2; grupo++)
        {
            it.push_back(Header(grupo == 0 ? T("Teclas do editor de telas", "Screen editor keys") : T("Teclas do modo foto", "Photo mode keys")));
            const int ini = grupo == 0 ? 0 : TF_Frente, fim = grupo == 0 ? TF_Frente : T_Count;
            for (int t = ini; t < fim; t++)
                it.push_back({ Tr(EN() ? kTeclaEn[t] : kTeclaPt[t]), gMenu.waitTecla == t ? T("aperte uma tecla…", "press a key…") : TeclaNome(t), nullptr,
                               [t] { gMenu.waitTecla = t; }, false,
                               T("Enter e depois a tecla (Esc cancela). Uma tecla já usada neste modo troca de lugar com esta. Esc sempre cancela / sai",
                                 "Enter, then the key (Esc cancels). A key already used in this mode swaps places with this one. Esc always cancels / leaves") });
            it.push_back({ grupo == 0 ? T("Restaurar teclas do editor", "Restore the editor keys") : T("Restaurar teclas do modo foto", "Restore the photo mode keys"),
                           "", nullptr, [ini, fim] {
                std::copy(kDefaultTecla + ini, kDefaultTecla + fim, gCfg.tecla + ini); SaveConfig(); Toast(T("Teclas restauradas", "Keys restored")); } });
        }
        it.push_back(Header(T("Teclado", "Keyboard")));
        for (int b = 0; b < B_Count; b++)
        {
            std::string val = gMenu.waitKey == b ? T("aperte uma tecla…", "press a key…") : NomeTecla(gCfg.keys[b]);
            if (const int h = HotNaTecla(gCfg.keys[b]); h >= 0 && gMenu.waitKey != b) val += " (" + HotNome(h) + ")";   // (an old config.ini: the shortcut takes this key)
            it.push_back({ BtnName(b), val, nullptr, [b] { gMenu.waitKey = b; } });
        }
        it.push_back({ T("Restaurar teclas padrão", "Restore default keys"), "", nullptr, [] {
            std::copy(std::begin(kDefaultKeys), std::end(kDefaultKeys), gCfg.keys);
            for (int b = 0; b < B_Count; b++)   // (22/12) a shortcut moved onto one of these keys: the shortcuts go back too
                if (HotNaTecla(gCfg.keys[b]) >= 0) { std::copy(std::begin(kDefaultHot), std::end(kDefaultHot), gCfg.hot); break; }
            ApplyLive(); } });
        break;
    }

    case P_Look:
    {
        // (0.5) two themes, the accent colour as dots, and the rest as before
        it.push_back({ T("Tema", "Theme"), gCfg.temaMenu ? T("Escuro (lua)", "Dark (moon)") : T("Claro (sol)", "Light (sun)"),
                       [](int d) { gCfg.temaMenu = (gCfg.temaMenu + d + 2) % 2; }, nullptr, false,
                       T("Claro: creme com o sol. Escuro: azul-noite com a lua.", "Light: cream with the sun. Dark: night blue with the moon.") });
        it.back().opts = { T("Claro (sol)", "Light (sun)"), T("Escuro (lua)", "Dark (moon)") }; it.back().optIdx = gCfg.temaMenu; it.back().def = T("Claro (sol)", "Light (sun)");
        it.push_back({ T("Cor de destaque", "Accent colour"), Tr((EN() ? kDestaquesEn : kDestaquesPt)[gCfg.destaque]),
                       [](int d) { gCfg.destaque = (gCfg.destaque + d + (int)std::size(kDestaques)) % (int)std::size(kDestaques); }, nullptr, false,
                       T("A cor do cabeçalho, da aba escolhida e do contorno da opção selecionada.", "The colour of the header, the chosen tab and the outline of the selected option.") });
        OptsArr(it.back(), EN() ? kDestaquesEn : kDestaquesPt, (int)std::size(kDestaques), gCfg.destaque); it.back().def = Tr(EN() ? kDestaquesEn[0] : kDestaquesPt[0]);
        {
            static const char* gl[] = { "Nada", "Pouco", "Médio", "Bastante" };
            static const char* glEn[] = { "None", "A little", "Medium", "A lot" };
            it.push_back({ T("Jogo atrás do menu", "Game behind the menu"), Tr((EN() ? glEn : gl)[gCfg.glass]),
                           [](int d) { gCfg.glass = std::clamp(gCfg.glass + d, 0, 3); }, nullptr, false,
                           T("Quanto do jogo aparece em volta do menu.", "How much of the game shows around the menu.") }); OptsArr(it.back(), EN() ? glEn : gl, 4, gCfg.glass);
        }
        {
            static const int sc[] = { 80, 90, 100, 115, 130 };
            int cur = 2;
            for (int k = 0; k < 5; k++) if (gCfg.uiScale == sc[k]) cur = k;
            std::vector<std::string> o;
            for (int k : sc) o.push_back(std::to_string(k) + "%");
            it.push_back({ T("Tamanho do menu", "Menu size"), o[cur], [](int d) {
                int c = 2; for (int k = 0; k < 5; k++) if (gCfg.uiScale == sc[k]) c = k;
                gCfg.uiScale = sc[std::clamp(c + d, 0, 4)]; }, nullptr, false, T("Textos e botões do menu maiores ou menores", "Bigger or smaller menu text and buttons") });
            it.back().opts = o; it.back().optIdx = cur; it.back().def = "100%";
        }
        it.push_back({ T("Animações do menu", "Menu animations"), OnOff(gCfg.menuAnim), [](int) { gCfg.menuAnim = !gCfg.menuAnim; }, nullptr, false,
                       T("O menu aparece e troca de aba deslizando.", "The menu fades in and slides between tabs.") });
        it.back().def = T("Ligado", "On");
        it.push_back({ T("Idioma / Language", "Idioma / Language"), Idiomas::kNomeU8[Idiomas::Valido(gCfg.lang)],
                       [](int d) { gCfg.lang = (Idiomas::Valido(gCfg.lang) + d + Idiomas::N) % Idiomas::N; } });
        it.back().opts.assign(std::begin(Idiomas::kNomeU8), std::end(Idiomas::kNomeU8)); it.back().optIdx = Idiomas::Valido(gCfg.lang);
        break;
    }

    case P_About:
    {
        it.push_back({ "Alola PC " PORTE_VERSAO, std::string("MotoResenhaZ  ·  ") + kGameName, nullptr, nullptr, false,
                       T("Pokémon Sun, Moon, Ultra Sun e Ultra Moon no PC: o código do jogo traduzido para C no seu PC, a partir da sua cópia.",
                         "Pokémon Sun, Moon, Ultra Sun and Ultra Moon on PC: the game's code translated to C on your PC, from your own copy.") });
        it.back().kind = K_Hero;
        if (const auto posts = NovidadesJogo::Posts(); !posts.empty())   // (21/12, 0.9) the project's latest posts
        {
            it.push_back(Titulo(T("NOVIDADES DO PROJETO", "PROJECT NEWS")));
            for (const auto& p : posts)
                it.push_back({ p.titulo, DataPost(p.iso), nullptr, [u = p.url] { NovidadesJogo::MarcaLida(); OpenPath(u); }, false,
                               T("Escolher abre a postagem no GitHub.", "Choosing it opens the post on GitHub.") + (p.corpo.empty() ? "" : "\n\n") + p.corpo });
            it.push_back({ T("Todas as postagens", "All posts"), "", nullptr, [] { OpenPath("https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp/discussions"); }, false,
                           T("Abre as discussões do projeto no GitHub: ideias, perguntas e avisos.", "Opens the project's discussions on GitHub: ideas, questions and news.") });
            it.back().kind = K_Action;
        }
        it.push_back(Titulo(T("CRÉDITOS", "CREDITS")));
        it.push_back({ T("Núcleo", "Core"), "Azahar 2126.2 (GPLv2+)", nullptr, [] { OpenPath("https://azahar-emu.org"); }, false,
                       T("O emulador que cuida do sistema do 3DS (som, gráficos, arquivos). Abre o site dele.", "The emulator that handles the 3DS system (sound, graphics, files). Opens its site.") });
        it.push_back({ T("Fontes do menu", "Menu fonts"), "Nunito  ·  Anton (SIL OFL 1.1)", nullptr, nullptr, false,
                       T("Nunito para o texto e Anton para os títulos, do Google Fonts.", "Nunito for the text and Anton for the titles, from Google Fonts.") });
        it.push_back({ T("Código", "Code"), "github.com/1iokjamfdjoiasd/AlolaHawaiCpp", nullptr, [] { OpenPath("https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp"); }, false,
                       T("O projeto é aberto (GPLv2+). Abre a página dele.", "The project is open source (GPLv2+). Opens its page.") });
        it.push_back(Titulo(T("PASTAS E ARQUIVOS", "FOLDERS AND FILES")));
        it.push_back({ T("Abrir a pasta de dados", "Open the data folder"), "", nullptr, [] { OpenPath(gDataDir); }, false,
                       T("Configurações, saves, estados, capturas e logs.", "Settings, saves, states, screenshots and logs.") });
        it.back().kind = K_Action;
        it.push_back({ T("Trapaças (Gateway)", "Cheats (Gateway)"), "", nullptr, [] {
            char n[32];
            snprintf(n, sizeof(n), "%016llX.txt", (unsigned long long)gProgramId);
            std::string p = FileUtil::GetUserPath(FileUtil::UserPath::CheatsDir) + n;
            // (21/12) the reader only knows [name], *citra_enabled, codes and * for a comment: the old template used # (read as
            // a broken code) and did not say how to turn a cheat on. An untouched old template is replaced
            bool novo = !FileUtil::Exists(p);
            if (!novo)
            {
                std::ifstream f(P(p));
                const std::string t((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                novo = t == "# [Nome da trapaça]\n# código\n";
            }
            if (novo)
            {
                std::ofstream f(P(p));
                f << T("* TRAPAÇAS (códigos no formato Gateway)\n"
                       "*\n"
                       "* Cole cada trapaça no fim deste arquivo, assim, sem o asterisco do começo:\n"
                       "*\n"
                       "*     [Nome da trapaça]\n"
                       "*     *citra_enabled\n"
                       "*     12345678 90ABCDEF\n"
                       "*\n"
                       "* A linha *citra_enabled liga a trapaça. Sem ela, a trapaça fica desligada.\n"
                       "* Cada código tem 8 caracteres, um espaço e mais 8 caracteres.\n"
                       "* Linhas que começam com asterisco são anotações.\n"
                       "* Depois de salvar, feche o jogo e abra de novo. Guarde uma cópia do seu save antes.\n"
                       "\n",
                       "* CHEATS (codes in the Gateway format)\n"
                       "*\n"
                       "* Paste each cheat at the end of this file, like this, without the asterisk at the start:\n"
                       "*\n"
                       "*     [Cheat name]\n"
                       "*     *citra_enabled\n"
                       "*     12345678 90ABCDEF\n"
                       "*\n"
                       "* The line *citra_enabled turns the cheat on. Without it, the cheat stays off.\n"
                       "* Each code has 8 characters, a space and 8 more characters.\n"
                       "* Lines that start with an asterisk are notes.\n"
                       "* After saving, close the game and open it again. Keep a copy of your save first.\n"
                       "\n");
            }
            OpenPath(p); }, false, T("Abre o arquivo de trapaças deste jogo, com a explicação de como usar. Valem ao fechar o jogo e abrir de novo.", "Opens this game's cheats file, with instructions inside. They take effect after you close the game and open it again.") });
        it.back().kind = K_Action;
        it.push_back(Paragrafo(T("Pokémon é marca da Nintendo, Game Freak e The Pokémon Company. Projeto não oficial, sem ligação com elas. Não inclui o jogo: use a sua própria cópia.",
                                 "Pokémon is a trademark of Nintendo, Game Freak and The Pokémon Company. Unofficial project, not affiliated with them. The game is not included: use your own copy.")));
        break;
    }
    }
    return it;
}

static void MenuChange(MenuItem& m, int d)
{
    if (m.change) { m.change(d); ApplyLive(); }
}
static void MenuActivate(MenuItem& m)
{
    if (m.activate) m.activate();
    else if (m.change) { m.change(1); ApplyLive(); }
}

// (0.5) what the menu shows of a tab: its first view (the basic settings, cards, buttons and one chip per "Avançado"
// group) or, after a chip, that group's settings (gMenu.sub). Section titles and paragraphs are not selectable
static bool IsToggle(const MenuItem& m) { return m.opts.size() == 2 && m.opts[0] == OnOff(false) && m.opts[1] == OnOff(true); }
static std::string SemTecla(const std::string& s)   // "Salvar estado (F5)" -> "Salvar estado" (only a shortcut's key goes)
{
    if (s.size() > 3 && s.back() == ')')
        if (size_t p = s.rfind(" ("); p != std::string::npos)
        {
            const std::string k = s.substr(p + 2, s.size() - p - 3);
            for (int h = 0; h < H_Count; h++) if (k == HotName(h)) return s.substr(0, p);
        }
    return s;
}
static void SubVolta()
{
    gMenu.selChip = gMenu.sub;
    gMenu.sub = -1;
    gMenu.scrollY = 0;
    gMenu.popup = -1;
    gMenu.tabT = NowSec();
    gMenu.tabDir = -1;
    gMenu.selInit = false;
}
static std::vector<MenuItem> VisibleItems(int page)
{
    auto all = BuildItems(page);
    struct E { MenuItem m; std::string g; };
    std::vector<E> es;
    std::vector<std::string> groups;
    std::vector<std::vector<std::string>> names;
    std::string cur;
    for (MenuItem& m : all)
    {
        if (m.header) { cur = m.label; continue; }
        if (m.restart && m.sub.empty()) m.sub = T("Vale ao reiniciar o jogo", "Restart required");
        if (m.opts.empty() && m.change && m.bar < 0 && (m.value == OnOff(true) || m.value == OnOff(false)))
        {
            m.opts = { OnOff(false), OnOff(true) };
            m.optIdx = m.value == OnOff(true) ? 1 : 0;
        }
        const std::string g = !m.grupo.empty() ? m.grupo : (m.basic || (m.kind != K_Row && m.kind != K_Slider)) ? std::string() : cur;
        if (!g.empty())
        {
            auto it = std::find(groups.begin(), groups.end(), g);
            if (it == groups.end()) { groups.push_back(g); names.emplace_back(); it = groups.end() - 1; }
            names[it - groups.begin()].push_back(SemTecla(m.label));
        }
        es.push_back({ std::move(m), g });
    }
    std::vector<MenuItem> out;
    if (gMenu.sub >= (int)groups.size()) gMenu.sub = -1;
    if (gMenu.sub < 0)
    {
        std::string lastSec;
        bool basicTitle = false;
        for (E& e : es)
        {
            if (!e.g.empty()) continue;
            if (!e.m.secao.empty() && e.m.secao != lastSec) { out.push_back(Titulo(e.m.secao)); lastSec = e.m.secao; }
            else if (e.m.secao.empty() && e.m.kind == K_Row && !groups.empty() && !basicTitle && lastSec.empty())
            {
                out.push_back(Titulo(T("BÁSICO", "BASIC")));
                basicTitle = true;
            }
            out.push_back(std::move(e.m));
        }
        if (!groups.empty())
        {
            out.push_back(Titulo(T("AVANÇADO", "ADVANCED")));
            for (int k = 0; k < (int)groups.size(); k++)
            {
                MenuItem c;
                c.label = groups[k];
                c.value = std::to_string(names[k].size());
                c.kind = K_Chip;
                c.slot = k;
                c.activate = [k] {
                    gMenu.sub = k; gMenu.sel = 0; gMenu.scrollY = 0; gMenu.popup = -1;
                    gMenu.tabT = NowSec(); gMenu.tabDir = 1; gMenu.selInit = false;
                };
                std::string list;
                for (size_t n = 0; n < names[k].size(); n++) list += (n ? ", " : "") + names[k][n];
                c.hint = list + ".";
                out.push_back(std::move(c));
            }
        }
        if (gMenu.selChip >= 0)   // back from a group: its chip selected
        {
            for (int i = 0; i < (int)out.size(); i++) if (out[i].kind == K_Chip && out[i].slot == gMenu.selChip) gMenu.sel = i;
            gMenu.selChip = -1;
        }
    }
    else
    {
        MenuItem b;
        b.label = T("Voltar", "Back");
        b.value = groups[gMenu.sub];
        b.kind = K_Back;
        b.activate = [] { SubVolta(); };
        b.hint = T("Volta para a primeira tela da aba.", "Back to the tab's first view.");
        out.push_back(std::move(b));
        for (E& e : es) if (e.g == groups[gMenu.sub]) out.push_back(std::move(e.m));
    }
    for (MenuItem& m : out) if (m.kind == K_Title || m.kind == K_Text) m.header = true;   // (not selectable)
    return out;
}

// choosing in a dropdown: as many steps as needed, through the setting's own change() (cyclic or clamped alike)
static void ApplyOpt(MenuItem& m, int target)
{
    if (m.opts.empty() || target == m.optIdx) return;
    if (m.pick) { m.pick(target); ApplyLive(); return; }
    if (!m.change) return;
    const int d = target > m.optIdx ? 1 : -1;
    for (int k = m.optIdx; k != target; k += d) m.change(d);
    ApplyLive();
}
static void OpenPopup(int i, const MenuItem& m)
{
    gMenu.popup = i;
    gMenu.popSel = std::max(0, m.optIdx);
    gMenu.popScroll = 0;
    gMenu.popT = NowSec();
}
static void SetPage(int p)
{
    if (p == gMenu.page) return;
    gMenu.tabDir = p > gMenu.page ? 1 : -1;
    gMenu.page = p;
    gMenu.sel = gMenu.scroll = 0;
    gMenu.sub = -1;
    gMenu.selChip = -1;
    gMenu.scrollY = 0;
    gMenu.popup = -1;
    gMenu.tabT = NowSec();
    gMenu.selInit = false;
}
static float EaseOut(float t) { t = std::clamp(t, 0.f, 1.f); return 1 - (1 - t) * (1 - t) * (1 - t); }
static Color Mix(Color a, Color b, float t) { return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t }; }
// a small solid triangle (the font has no arrows): dir 0 down, 1 left, 2 right, 3 up; s = its size in pixels
static void Tri(float cx, float cy, float s, int dir, Color c)
{
    const int n = std::max(3, (int)(s * 0.6f));
    for (int k = 0; k < n; k++)
    {
        const float f = (k + 0.5f) / n, len = s * (1.0f - f);   // the base first, the tip last
        if (dir == 0) FillRect({ cx - len / 2, cy - s * 0.3f + k, len, 1.01f }, c);
        else if (dir == 3) FillRect({ cx - len / 2, cy + s * 0.3f - k, len, 1.01f }, c);
        else if (dir == 2) FillRect({ cx - s * 0.3f + k, cy - len / 2, 1.01f, len }, c);
        else FillRect({ cx + s * 0.3f - k, cy - len / 2, 1.01f, len }, c);
    }
}
// greedy word wrap. (21/12) Japanese and Chinese have no spaces: a line may break after any of their characters, but none
// starts with a closing mark ( 、。） ) or ends with an opening one
static bool Ideograma(u32 c) { return (c >= 0x2E80 && c < 0xAC00) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFF00 && c < 0xFFF0); }
static bool NaoComeca(u32 c)
{
    static const std::u32string s = U"、。，．！？：；）」』】》〉ー・…‥”’ぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ々％～)!?,.:;]}";
    return s.find((char32_t)c) != std::u32string::npos;
}
static bool NaoTermina(u32 c) { static const std::u32string s = U"（「『【《〈“‘([{"; return s.find((char32_t)c) != std::u32string::npos; }
static std::vector<std::string> Wrap(const std::string& s, float size, float maxW)
{
    std::vector<std::string> lines;
    std::string line, word;
    bool espaco = false, antes = false;   // (a space before the word in progress / to be put before the next one)
    auto flush = [&] {
        if (word.empty()) return;
        const std::string tryLine = line.empty() ? word : line + (espaco ? " " : "") + word;
        if (!line.empty() && TextWidth(tryLine, size) > maxW) { lines.push_back(line); line = word; }
        else line = tryLine;
        word.clear();
    };
    u32 ant = 0;
    for (size_t i = 0; i < s.size();)
    {
        const u8 b = (u8)s[i];
        const size_t n = std::min<size_t>(s.size() - i, b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 1);
        if (b == ' ') { flush(); antes = true; ant = 0; }
        else if (b == '\n') { flush(); lines.push_back(line); line.clear(); antes = false; ant = 0; }
        else
        {
            const u32 c = n == 3 ? ((b & 0x0Fu) << 12) | (((u8)s[i + 1] & 0x3Fu) << 6) | ((u8)s[i + 2] & 0x3Fu) : n == 1 ? b : 0;
            if (ant && !word.empty() && (Ideograma(ant) || Ideograma(c)) && !NaoComeca(c) && !NaoTermina(ant)) { flush(); antes = false; }
            if (word.empty()) { espaco = antes; antes = false; }
            word.append(s, i, n);
            ant = c ? c : 1;
        }
        i += n;
    }
    flush();
    if (!line.empty()) lines.push_back(line);
    return lines;
}
// an outlined box: border colour, then the fill inset by the border width
static void Box(const Rect& r, float radius, Color fill, Color border, float bw)
{
    RoundRect(r, radius, border);
    RoundRect({ r.x + bw, r.y + bw, r.w - 2 * bw, r.h - 2 * bw }, std::max(0.f, radius - bw), fill);
}

// (0.5) any four-cornered shape, flat colour (the slanted header, the tabs, the sun's rays); corners clockwise
static void Poly4(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, Color c)
{
    if (!gUi.out) return;
    c.a *= gUi.alpha;
    auto V = [&](float x, float y) { return Porte::UiVert{ x + gUi.ox, y + gUi.oy, 0, 0, 0, 0, 1, 1, c.r, c.g, c.b, c.a, 0.f, 0.f }; };
    const Porte::UiVert a = V(x0, y0), b = V(x1, y1), cc = V(x2, y2), d = V(x3, y3);
    gUi.out->insert(gUi.out->end(), { a, b, cc, a, cc, d });
}
// a rectangle slanted like the A2 header (the top moved right by 'lean' pixels)
static void Slant(const Rect& r, float lean, Color c) { Poly4(r.x + lean, r.y, r.x + r.w + lean, r.y, r.x + r.w, r.y + r.h, r.x, r.y + r.h, c); }
static void Disc(float cx, float cy, float rad, Color c) { RoundRect({ cx - rad, cy - rad, rad * 2, rad * 2 }, rad, c); }

// the sun (light theme) or the moon (dark theme), as in the drawings
static void A2Emblema(float x, float y, float s, bool lua, Color fundo)
{
    const float cx = x + s / 2, cy = y + s / 2;
    if (!lua)
    {
        const Color raio = Hex(0xffd166);
        for (int k = 0; k < 8; k++)
        {
            const float a = k * 3.14159265f / 4, ca = std::cos(a), sa = std::sin(a);
            const float r0 = s * 0.31f, r1 = s * 0.48f, hw = s * 0.045f;   // a ray: from r0 to r1, half width hw
            auto P = [&](float r, float t) { return std::pair<float, float>{ cx + ca * r - sa * t, cy + sa * r + ca * t }; };
            auto [ax, ay] = P(r0, -hw); auto [bx, by] = P(r1, -hw); auto [ex, ey] = P(r1, hw); auto [dx, dy] = P(r0, hw);
            Poly4(ax, ay, bx, by, ex, ey, dx, dy, raio);
        }
        Disc(cx, cy, s * 0.24f, Hex(0xff9f43));
    }
    else
    {
        Disc(cx, cy, s * 0.36f, Hex(0xffd166));
        Disc(cx + s * 0.16f, cy - s * 0.12f, s * 0.31f, fundo);
    }
}

// the miniature of a screen layout (the layout cards on the Tela tab)
static void A2MiniLayout(int i, const Rect& r, Color top, Color bot)
{
    const float W = r.w, H = r.h;
    auto T2 = [&](float x, float y, float w, float h, Color c) { RoundRect({ r.x + x * W, r.y + y * H, w * W, h * H }, std::min(W, H) * 0.05f, c); };
    switch (i)
    {
    case 0: T2(0.24f, 0.04f, 0.52f, 0.44f, top); T2(0.30f, 0.52f, 0.40f, 0.44f, bot); break;   // stacked
    case 1: T2(0.08f, 0.10f, 0.84f, 0.80f, top); break;                                       // single
    case 2: T2(0.04f, 0.14f, 0.66f, 0.72f, top); T2(0.74f, 0.52f, 0.22f, 0.34f, bot); break;   // large + small
    case 3: T2(0.03f, 0.28f, 0.50f, 0.44f, top); T2(0.56f, 0.30f, 0.41f, 0.40f, bot); break;   // side by side
    case 4: T2(0.04f, 0.12f, 0.62f, 0.76f, top); T2(0.70f, 0.12f, 0.26f, 0.36f, top); T2(0.70f, 0.52f, 0.26f, 0.36f, bot); break;   // hybrid
    default: T2(0.08f, 0.10f, 0.84f, 0.80f, top); T2(0.56f, 0.50f, 0.32f, 0.34f, WithAlpha(bot, 0.85f)); break;   // custom
    }
}

// draws the menu over the game: the A2 design (estudo/ui_05): a cream card, a slanted header with the tabs, the tab's
// content on the left and the description of the selected thing on the right
static void DrawMenu(int w, int h)
{
    const A2Pal& pal = Pal();
    static const float glassAlpha[] = { 0.92f, 0.80f, 0.66f, 0.50f };
    const double nowT = NowSec();
    const float dtA = gMenu.lastT > 0 ? (float)std::min(0.1, nowT - gMenu.lastT) : 1.f;
    gMenu.lastT = nowT;
    static const double testSlow = getenv("PORTE_MENU_LENTO") ? std::max(1.0, atof(getenv("PORTE_MENU_LENTO"))) : 1.0;
    const double slow = gCfg.menuAnim ? testSlow : 1e-4;   // Aparência > Animações do menu (off: everything at once)
    const float eOpen = gMenu.openT > 0 ? EaseOut((float)((nowT - gMenu.openT) / (0.22 * slow))) : 1.f;
    gUi.alpha = eOpen;
    gUi.ox = 0;
    // the game behind, darkened (Aparência > Jogo atrás do menu)
    FillRect({ 0, 0, (float)w, (float)h }, WithAlpha(pal.dark ? Hex(0x06121a) : Hex(0x10262d), glassAlpha[std::clamp(gCfg.glass, 0, 3)]));
    gUi.oy = (1 - eOpen) * std::min(w, h) * 0.03f;

    const float s = std::clamp(std::min(w / 1280.f, h / 720.f) * gCfg.uiScale / 100.f, 0.45f, 3.f);   // 1 = the 1280x720 drawing
    auto items = VisibleItems(gMenu.page);
    const int n = (int)items.size();
    if (gMenu.sel >= n) gMenu.sel = std::max(0, n - 1);
    if (n && items[gMenu.sel].header) gMenu.sel = NextSelectable(items, gMenu.sel, 1);
    auto hov = [&](const Rect& r) { return r.Contains(gMenu.mx, gMenu.my); };

    // ---- the card
    const float mx = std::max(16.f, 56 * s), myTop = std::max(12.f, 40 * s), myBot = std::max(16.f, 44 * s);
    const Rect C { mx, myTop, w - 2 * mx, h - myTop - myBot };
    const float R = 36 * s, HH = 128 * s;
    RoundRect(C, R, pal.card);

    // ---- the header: the accent band (rounded on the left, slanted on the right) and the yellow stripe
    {
        const float lean = HH * 0.2493f;   // tan 14°
        const float bandR = C.x + C.w - 260 * s;   // its bottom-right corner
        RoundRect({ C.x, C.y, R * 2.2f, HH + R }, R, pal.accent);
        FillRect({ C.x, C.y + HH, R * 2.2f, R + 1 }, pal.card);   // (the band's rounded bottom covered: only the top is rounded)
        Poly4(C.x + R, C.y, bandR + lean, C.y, bandR, C.y + HH, C.x + R, C.y + HH, pal.accent);
        const float yx = C.x + C.w - 247 * s;   // the yellow stripe: 54 wide, slanted about its middle
        Poly4(yx + lean / 2, C.y, yx + 54 * s + lean / 2, C.y, yx + 54 * s - lean / 2, C.y + HH, yx - lean / 2, C.y + HH, pal.yellow);
    }
    // emblem, game name, version and the time of this session
    {
        const float ix = C.x + 34 * s, iy = C.y + 18 * s, is = 46 * s;
        A2Emblema(ix, iy, is, pal.dark, pal.accent);
        std::string nome = Jogos::gAtual ? Jogos::gAtual->nome : "Ultra Moon";
        for (char& ch : nome) ch = (char)toupper((unsigned char)ch);
        const float ts = 30 * s, tx = ix + is + 16 * s, tcy = iy + is / 2;
        Text(nome, tx, tcy - ts * 0.62f, ts, pal.onHeader, 0, F_Title);
        const Uint64 secs = gSessionStart ? (SDL_GetTicks64() - gSessionStart) / 1000 : 0;
        char tb[48];
        if (secs >= 3600) snprintf(tb, sizeof(tb), "%llu h %02llu min", (unsigned long long)(secs / 3600), (unsigned long long)(secs / 60 % 60));
        else snprintf(tb, sizeof(tb), "%llu min", (unsigned long long)(secs / 60));
        const std::string sub = std::string("Alola PC " PORTE_VERSAO "  ·  ") + tb;
        Text(sub, tx + TextWidth(nome, ts, F_Title) + 16 * s, tcy - 14 * s * 0.55f, 14 * s, WithAlpha(pal.onHeader, 0.85f), 0, F_Bold);
    }
    // the tabs, slanted, between the shoulder buttons (Q / E on the keyboard)
    {
        const int ps = PadStyle();
        const bool pad = gPad != nullptr;
        const std::string lb = !pad ? "Q" : ps == 2 ? "L1" : ps == 3 ? "L" : "LB", rb = !pad ? "E" : ps == 2 ? "R1" : ps == 3 ? "R" : "RB";
        float fs = 15 * s, padX = 14 * s, gap = 4 * s;
        const float pillS = 12 * s;
        const float avail = C.w - 260 * s - 34 * s * 2 + 40 * s;
        float total = TextWidth(lb, pillS, F_Bold) + TextWidth(rb, pillS, F_Bold) + 40 * s;
        for (int p = 0; p < P_Count; p++) total += TextWidth(PageName(p), fs, F_Bold) + padX * 2 + gap;
        if (total > avail) { const float k = avail / total; fs *= k; padX *= k; gap *= k; }
        const float ty = C.y + 82 * s, th = fs + 16 * s, lean = th * 0.2493f;
        float x = C.x + 34 * s;
        auto pill = [&](const std::string& t) {
            const float pw = TextWidth(t, pillS, F_Bold) + 12 * s;
            Rect r { x, ty + (th - pillS - 6 * s) / 2, pw, pillS + 6 * s };
            RoundRect(r, 6 * s, pal.card);
            Text(t, r.x + r.w / 2, r.y + 3 * s, pillS, pal.accent, 1, F_Bold);
            x += pw + 6 * s;
        };
        pill(lb);
        gMenu.tabRects.assign(P_Count, Rect { 0, 0, 0, 0 });
        for (int p = 0; p < P_Count; p++)
        {
            const std::string name = PageName(p);
            const float tw = TextWidth(name, fs, F_Bold) + padX * 2;
            Rect r { x, ty, tw, th };
            gMenu.tabRects[p] = r;
            const bool cur = p == gMenu.page;
            if (cur) Slant(r, lean, pal.card);
            else if (hov(r)) Slant(r, lean, WithAlpha(pal.card, 0.22f));
            Text(name, r.x + r.w / 2 + lean / 2, r.y + 8 * s, fs, cur ? pal.accent : pal.onHeader, 1, F_Bold);
            if (NovidadesJogo::Post nv; p == P_Game && !cur && NovidadesJogo::Nova(nv))   // (21/12) a post to read there
                Disc(r.x + r.w - 6 * s, r.y + 7 * s, 5 * s, pal.danger);
            x += tw + gap;
        }
        x += 6 * s;
        pill(rb);
    }

    // ---- the content (left) and the description (right)
    const Rect M { C.x + 34 * s, C.y + HH + 24 * s, C.w - 68 * s, C.h - HH - 46 * s };
    const float asideW = M.w > 900 * s ? 260 * s : std::max(180 * s, M.w * 0.28f);
    const Rect A { M.x + M.w - asideW, M.y, asideW, M.h };
    const Rect V { M.x, M.y, M.w - asideW - 22 * s, M.h };   // the content's view

    const float eTab = gMenu.tabT > 0 ? EaseOut((float)((nowT - gMenu.tabT) / (0.2 * slow))) : 1.f;
    const float baseAlpha = gUi.alpha, baseOx = gUi.ox;
    gUi.ox = baseOx + (1 - eTab) * 40 * s * gMenu.tabDir;
    gUi.alpha = baseAlpha * (0.25f + 0.75f * eTab);

    // layout: where each thing goes (content coordinates: y from the top of the view, before scrolling)
    std::vector<Rect> L(n, Rect { 0, 0, 0, 0 });
    const bool inicio = gMenu.page == P_Game && gMenu.sub < 0;
    const bool umaColuna = gMenu.sub >= 0 || gMenu.page == P_Trophies || gMenu.page == P_About || gMenu.page == P_Saves || V.w < 560 * s;
    auto rowH = [&](const MenuItem& m) { return (m.sub.empty() ? 52 : 66) * s; };
    auto flow = [&](const std::vector<int>& idx, float x0, float wv, float y) {
        int k = 0;
        bool first = true;
        while (k < (int)idx.size())
        {
            const MenuItem& m = items[idx[k]];
            const int kind = m.kind;
            int cols = 1;
            float ih = rowH(m), gap = 10 * s;
            switch (kind)
            {
            case K_Title: ih = 22 * s; if (!first) y += 10 * s; break;
            case K_Text: ih = 18 * s * (float)Wrap(m.label, 14 * s, wv).size() + 4 * s; break;
            case K_Preset: cols = wv >= 700 * s ? 6 : 3; ih = 68 * s; break;
            case K_Row: cols = umaColuna ? 1 : 2; break;
            case K_Card: cols = wv >= 620 * s ? 4 : 3; ih = 134 * s; gap = 12 * s; break;
            case K_Info: cols = wv >= 620 * s ? 4 : 3; ih = 76 * s; break;
            case K_Layout: cols = wv >= 640 * s ? 6 : 3; ih = 100 * s; break;
            case K_Hero: ih = 128 * s; break;
            case K_Novid: ih = 74 * s; break;
            case K_Progress: case K_Slider: ih = 86 * s; break;
            case K_Action: case K_Chip: case K_Back: cols = 0; ih = (kind == K_Action ? 46 : 42) * s; break;   // in a row, as wide as the text
            case K_AchSum: ih = (wv >= 700 * s ? 150 : 250) * s; break;          // (20/12) Conquistas: the summary
            case K_Ach: cols = wv >= 560 * s ? 2 : 1; ih = 104 * s; gap = 12 * s; break;
            case K_Filtro: cols = 0; ih = 40 * s; gap = 8 * s; break;
            default: break;
            }
            // the run of things of the same kind
            int e = k;
            while (e < (int)idx.size() && items[idx[e]].kind == kind && (kind != K_Title && kind != K_Text && kind != K_Hero && kind != K_Progress && kind != K_Slider && kind != K_AchSum || e == k)) e++;
            if (cols == 0)   // pills / buttons: wrapped like words
            {
                float x = x0;
                for (int q = k; q < e; q++)
                {
                    const MenuItem& mm = items[idx[q]];
                    const float fs = (kind == K_Action ? 16 : 15) * s;
                    float pw = TextWidth(SemTecla(mm.label), fs, F_Bold) + 36 * s;
                    if (kind == K_Chip || kind == K_Filtro) pw += TextWidth(mm.value, fs, F_Text) + 8 * s;
                    if (kind == K_Back) pw = TextWidth("‹  " + mm.label, fs, F_Bold) + 36 * s;
                    if (kind == K_Action && !mm.value.empty()) pw += TextWidth(mm.value, 13 * s, F_Bold) + 14 * s;
                    pw = std::min(pw, wv);
                    if (x > x0 && x + pw > x0 + wv) { x = x0; y += ih + gap; }
                    L[idx[q]] = { x, y, pw, ih };
                    x += pw + gap;
                }
                y += ih + gap;
            }
            else
            {
                // rows in two columns keep the order going across (left, right, next line)
                const float cw = (wv - gap * (cols - 1)) / cols;
                float lineH = 0;
                for (int q = k; q < e; q++)
                {
                    const int c = (q - k) % cols;
                    if (c == 0 && q > k) { y += lineH + gap; lineH = 0; }
                    const float hh = kind == K_Row ? rowH(items[idx[q]]) : ih;
                    L[idx[q]] = { x0 + c * (cw + gap), y, cw, hh };
                    lineH = std::max(lineH, hh);
                }
                y += lineH + (kind == K_Title ? 6 * s : gap);
            }
            k = e;
            first = false;
        }
        return y;
    };
    float contentH;
    if (inicio)   // the actions as a column on the left, the rest on the right
    {
        std::vector<int> acoes, resto;
        for (int i = 0; i < n; i++) (items[i].kind == K_Action ? acoes : resto).push_back(i);
        const float colW = std::min(360 * s, V.w * 0.36f);
        float y = 0;
        const float passo = std::clamp((V.h + 10 * s) / std::max<size_t>(1, acoes.size()), 50 * s, 60 * s);   // (23/12: eight of them also fit, Quit in sight)
        for (int i : acoes) { L[i] = { 0, y, colW, passo - 10 * s }; y += passo; }
        contentH = std::max(y, flow(resto, colW + 22 * s, V.w - colW - 22 * s, 0));
    }
    else
    {
        std::vector<int> all(n);
        for (int i = 0; i < n; i++) all[i] = i;
        contentH = flow(all, 0, V.w, 0);
    }
    // scrolling: the selected thing (and the title just above it) in view
    if (gMenu.sel < n && L[gMenu.sel].w > 0)
    {
        const Rect& r = L[gMenu.sel];
        float top = r.y;
        if (gMenu.sel > 0 && items[gMenu.sel - 1].kind == K_Title && L[gMenu.sel - 1].y < r.y) top = L[gMenu.sel - 1].y;
        if (top - gMenu.scrollY < 0) gMenu.scrollY = top;
        if (r.y + r.h - gMenu.scrollY > V.h) gMenu.scrollY = r.y + r.h - V.h;
        // (20/12) Conquistas: tall cards; only whole things are drawn, so the view starts at the top of a card or title
        // (no empty band where half a card would be). The wheel moves the selection, never the scroll: safe
        if (gMenu.page == P_Trophies && gMenu.scrollY > 0)
        {
            float topo = 1e9f;
            for (int i = 0; i < n; i++) if (L[i].w > 0 && L[i].y >= gMenu.scrollY - 0.5f) topo = std::min(topo, L[i].y);
            if (topo < 1e9f && topo <= r.y) gMenu.scrollY = topo;
        }
    }
    gMenu.scrollY = std::clamp(gMenu.scrollY, 0.f, std::max(0.f, contentH - V.h));
    gMenu.itemRects.assign(n, Rect { 0, 0, 0, 0 });
    gMenu.valueRects.assign(n, Rect { 0, 0, 0, 0 });
    gMenu.leftRects.assign(n, Rect { 0, 0, 0, 0 });
    gMenu.rightRects.assign(n, Rect { 0, 0, 0, 0 });
    gMenu.navRects.assign(n, Rect { 0, 0, 0, 0 });
    gMenu.barRects.assign(n, Rect { 0, 0, 0, 0 });
    for (int i = 0; i < n; i++) if (L[i].w > 0) gMenu.navRects[i] = { V.x + L[i].x, V.y + L[i].y, L[i].w, L[i].h };

    // (16/12) the tag pill: its name, its colour; SeloW = how wide it is (0 = no tag), SeloDraw = draws it at (x, centre y)
    auto seloNome = [](int t) -> std::string {
        switch (t) { case S_Beta: return "BETA"; case S_Instavel: return T("INSTÁVEL", "UNSTABLE");
                     case S_Experimental: return T("EXPERIMENTAL", "EXPERIMENTAL"); case S_Novo: return T("NOVO", "NEW"); default: return ""; }
    };
    auto seloCor = [&](int t) -> Color {
        switch (t) { case S_Beta: return Hex(0xd08a1e); case S_Instavel: return pal.danger; case S_Experimental: return Hex(0x7a5cc8); default: return pal.accent; }
    };
    const float seloFs = 11 * s;
    auto seloW = [&](int t) -> float { return t ? TextWidth(seloNome(t), seloFs, F_Bold) + 14 * s : 0.f; };
    auto seloDraw = [&](int t, float x, float cy) {
        if (!t) return;
        const float w = seloW(t), h = seloFs + 8 * s;
        RoundRect({ x, cy - h / 2, w, h }, h / 2, seloCor(t));
        Text(seloNome(t), x + 7 * s, cy - seloFs * 0.62f, seloFs, Hex(0xffffff), 0, F_Bold);
    };
    // ---- drawing each thing
    const Color ring = pal.accent;
    for (int i = 0; i < n; i++)
    {
        if (L[i].w <= 0) continue;
        const Rect r { V.x + L[i].x, V.y + L[i].y - gMenu.scrollY, L[i].w, L[i].h };
        if (r.y < V.y - 1 || r.y + r.h > V.y + V.h + 1) continue;   // only what fits whole
        const MenuItem& it = items[i];
        gMenu.itemRects[i] = r;
        const bool sel = i == gMenu.sel, hv = hov(r);
        switch (it.kind)
        {
        case K_Title:
            Text(it.label, r.x, r.y + 2 * s, 15 * s, pal.h2, 0, F_Bold);
            seloDraw(it.selo, r.x + TextWidth(it.label, 15 * s, F_Bold) + 10 * s, r.y + 2 * s + 15 * s * 0.55f);
            break;
        case K_Text:
        {
            float yy = r.y;
            for (const std::string& l : Wrap(it.label, 14 * s, r.w)) { Text(l, r.x, yy, 14 * s, pal.dim); yy += 18 * s; }
            break;
        }
        case K_Action:
        {
            const bool main = it.estilo == 1, danger = it.estilo == 2;
            const float fs = (inicio ? 18 : 16) * s;
            Color bg = main ? pal.accent : danger ? WithAlpha(pal.chip, 0.0f) : pal.chip;
            if (hv && !main) bg = danger ? WithAlpha(pal.danger, 0.10f) : Mix(pal.chip, pal.accent, 0.12f);
            if (sel) Box({ r.x - 4 * s, r.y - 4 * s, r.w + 8 * s, r.h + 8 * s }, 22 * s, pal.card, ring, 3 * s);   // the outline, a gap, the button
            if (main) RoundRect(r, 18 * s, hv ? Mix(bg, pal.card, 0.12f) : bg);
            else RoundRect(r, 18 * s, sel ? Mix(bg.a > 0 ? bg : pal.card, pal.card, 0.2f) : bg);
            const Color tc = main ? pal.onHeader : danger ? pal.danger : pal.text;
            Text(SemTecla(it.label), r.x + 20 * s, r.y + (r.h - fs) / 2 - 1 * s, fs, tc, 0, F_Bold);
            if (!it.value.empty()) Text(it.value, r.x + r.w - 18 * s, r.y + (r.h - 13 * s) / 2, 13 * s, WithAlpha(tc, 0.75f), 2, F_Bold);
            break;
        }
        case K_Chip: case K_Back:
        {
            if (sel) RoundRect({ r.x - 3 * s, r.y - 3 * s, r.w + 6 * s, r.h + 6 * s }, r.h, ring);
            RoundRect(r, r.h / 2, sel ? pal.rowSel : hv ? Mix(pal.chip, pal.accent, 0.12f) : pal.chip);
            const float fs = 15 * s, ty = r.y + (r.h - fs) / 2 - 1 * s;
            if (it.kind == K_Back)
            {
                Text("‹  " + it.label, r.x + 18 * s, ty, fs, pal.text, 0, F_Bold);
                Text(it.value, r.x + r.w + 18 * s, r.y + (r.h - 24 * s) / 2 - 2 * s, Fit(it.value, 24 * s, V.x + V.w - r.x - r.w - 18 * s), pal.asideTitle, 0, F_Title);
            }
            else
            {
                Text(it.label, r.x + 18 * s, ty, fs, pal.text, 0, F_Bold);
                Text(it.value, r.x + r.w - 18 * s, ty, fs, pal.dim, 2, F_Text);
            }
            break;
        }
        case K_Preset: case K_Card: case K_Layout: case K_Info:
        {
            const bool chosen = it.estilo == 1;
            const float rad = 20 * s;
            if (sel) RoundRect({ r.x - 3 * s, r.y - 3 * s, r.w + 6 * s, r.h + 6 * s }, rad + 3 * s, ring);
            Color bg = it.kind == K_Preset ? (chosen ? pal.presetSel : pal.chip) : pal.row;
            if (sel) bg = it.kind == K_Preset && chosen ? pal.presetSel : pal.rowSel;
            else if (hv && it.kind != K_Info) bg = Mix(bg, pal.accent, 0.08f);
            if (chosen && it.kind != K_Info) Box(r, rad, bg, pal.presetLine, 3 * s);
            else RoundRect(r, rad, bg);
            if (it.kind == K_Preset)
            {
                Text(it.label, r.x + 12 * s, r.y + 12 * s, Fit(it.label, 15 * s, r.w - 24 * s), pal.text, 0, F_Bold);
                Text(it.value, r.x + 12 * s, r.y + 36 * s, Fit(it.value, 12 * s, r.w - 24 * s), WithAlpha(pal.text, 0.8f), 0, F_Text);
            }
            else if (it.kind == K_Card)
            {
                static const unsigned cores[] = { 0x3b7f6a, 0x2d6a73, 0x4a8a77, 0x5a7a66, 0x3d6f80, 0x4f7f5e };
                const bool vazio = it.value == T("vazio", "empty");
                const Rect th { r.x + 10 * s, r.y + 10 * s, r.w - 20 * s, 72 * s };
                const std::string num = it.slot == 11 ? "A" : std::to_string(it.slot);
                if (!vazio && it.slot >= 1 && it.slot <= 12 && gTemMini[it.slot])
                {
                    // (0.5) the miniature: the middle band of the picture (cover), with the slot's number in a corner
                    const float pw = (float)Porte::kPicsW, mw = (float)Porte::kMiniW, mh = (float)Porte::kMiniH;
                    const float cx = ((it.slot - 1) % Porte::kMiniPorLinha) * mw, cy = Porte::kMiniY + ((it.slot - 1) / Porte::kMiniPorLinha) * mh;
                    const float vis = std::min(1.f, (th.h / th.w) * (mw / mh));   // the part of the height that fits the card's shape
                    const float vy0 = cy + mh * (1 - vis) / 2;
                    gUi.shape = 0.f;
                    Quad(th, 4, { 1, 1, 1, 1 }, cx / pw, vy0 / pw, (cx + mw) / pw, (vy0 + mh * vis) / pw);
                    const float ns = 15 * s, nw = TextWidth(num, ns, F_Title) + 12 * s;
                    RoundRect({ th.x + 6 * s, th.y + 6 * s, nw, ns + 6 * s }, 6 * s, WithAlpha(pal.card, 0.9f));
                    Text(num, th.x + 6 * s + nw / 2, th.y + 8 * s, ns, pal.text, 1, F_Title);
                }
                else
                {
                    RoundRect(th, 14 * s, vazio ? (pal.dark ? Hex(0x2a4560) : Hex(0xe9dcc3)) : Hex(cores[(it.slot - 1) % 6]));
                    Text(num, th.x + th.w / 2, th.y + 18 * s, 32 * s, vazio ? pal.dim : Hex(0xfff8ec), 1, F_Title);
                }
                Text(it.label, r.x + 12 * s, r.y + 90 * s, Fit(it.label, 15 * s, r.w - 24 * s), pal.text, 0, F_Bold);
                Text(it.value, r.x + 12 * s, r.y + 110 * s, Fit(it.value, 12 * s, r.w - 24 * s), pal.dim, 0, F_Text);
            }
            else if (it.kind == K_Layout)
            {
                const Rect mr { r.x + 12 * s, r.y + 10 * s, r.w - 24 * s, 56 * s };
                RoundRect(mr, 8 * s, pal.dark ? Hex(0x0e1f2b) : Hex(0xe9dcc3));
                A2MiniLayout(it.slot, { mr.x + 4 * s, mr.y + 4 * s, mr.w - 8 * s, mr.h - 8 * s }, pal.accent, WithAlpha(pal.accent, 0.55f));
                Text(it.label, r.x + r.w / 2, r.y + 74 * s, Fit(it.label, 12 * s, r.w - 16 * s), pal.text, 1, F_Bold);
            }
            else   // K_Info: a number of the save
            {
                Text(it.label, r.x + 14 * s, r.y + 12 * s, Fit(it.label, 12 * s, r.w - 28 * s), pal.dim, 0, F_Bold);
                Text(it.value, r.x + 14 * s, r.y + 32 * s, Fit(it.value, 24 * s, r.w - 28 * s), pal.text, 0, F_Title);
            }
            break;
        }
        case K_Filtro:   // (20/12) Conquistas: a filter pill (the chosen one in the accent colour)
        {
            const bool on = it.estilo == 1;
            if (sel) Box({ r.x - 4 * s, r.y - 4 * s, r.w + 8 * s, r.h + 8 * s }, (r.h + 8 * s) / 2, pal.card, ring, 3 * s);
            RoundRect(r, r.h / 2, on ? pal.accent : hv ? Mix(pal.chip, pal.accent, 0.12f) : pal.chip);
            const float fs = 15 * s, ty = r.y + (r.h - fs) / 2 - 1 * s;
            const Color tc = on ? pal.onHeader : pal.text;
            Text(it.label, r.x + 18 * s, ty, fs, tc, 0, F_Bold);
            Text(it.value, r.x + r.w - 18 * s, ty, fs, WithAlpha(tc, 0.7f), 2, F_Text);
            break;
        }
        case K_AchSum:   // (20/12) Conquistas: the ring, the words, the four difficulties (on the right, or below when narrow)
        {
            if (sel) Box({ r.x - 4 * s, r.y - 4 * s, r.w + 8 * s, r.h + 8 * s }, 28 * s, pal.card, ring, 3 * s);
            RoundRect(r, 24 * s, pal.row);
            int nt[4] = {}, tt[4] = {}, ult = -1, nd = 0, td = 0;
            long long ultT = 0;
            for (int a = 0; a < kAchCount; a++)
            {
                if (!AchAplica(a)) continue;
                const int t = AchTier(a);
                auto g = gAch.got.find(kAch[a].id);
                if (t > 3) { td++; nd += g != gAch.got.end(); continue; }   // (20/12) the challenges: their own line
                tt[t]++;
                if (g != gAch.got.end()) { nt[t]++; if ((long long)g->second >= ultT) { ultT = (long long)g->second; ult = a; } }
            }
            const bool largo = r.h < 200 * s;
            const float R = 50 * s, cx = r.x + 24 * s + R, cy = r.y + (largo ? r.h / 2 : 26 * s + R);
            const float f = std::clamp(it.bar, 0.f, 1.f);
            const int pts = 120;
            for (int k = 0; k < pts; k++)
            {
                const float u = (k + 0.5f) / pts, ang = -1.5707963f + 6.2831853f * u;
                Disc(cx + cosf(ang) * R, cy + sinf(ang) * R, 6 * s, u <= f ? pal.accent : pal.chip);
            }
            const std::string pc = std::to_string((int)std::lround(f * 100)) + "%";
            Text(pc, cx, cy - 22 * s, Fit(pc, 32 * s, R * 1.45f), pal.text, 1, F_Title);
            Text(it.value, cx, cy + 14 * s, 13 * s, pal.dim, 1, F_Bold);
            const float tierW = largo ? 250 * s : 0;
            const float tx = cx + R + 30 * s, tw = r.x + r.w - 24 * s - tierW - (largo ? 24 * s : 0) - tx;
            float ty = r.y + (largo ? 22 * s : 34 * s);
            Text(it.label, tx, ty, Fit(it.label, 24 * s, tw), pal.asideTitle, 0, F_Title);
            ty += 36 * s;
            int n = 0, t = 0;
            for (int k = 0; k < 4; k++) { n += nt[k]; t += tt[k]; }
            const std::string linha = std::to_string(n) + T(" de ", " of ") + std::to_string(t) + T(" conquistas", " achievements");
            Text(linha, tx, ty, Fit(linha, 15 * s, tw), pal.text, 0, F_Bold);
            ty += 26 * s;
            const std::string u = ult >= 0 ? T("Última: ", "Latest: ") + AchName(ult) + "  ·  " + AchData(ult, false)
                                 : std::string(gAch.live ? T("A primeira vem logo no começo da jornada.", "The first one comes right at the start of the journey.")
                                                         : T("Esperando o jogo carregar o save...", "Waiting for the game to load the save..."));
            Text(u, tx, ty, Fit(u, 13 * s, tw), pal.dim, 0, F_Bold);
            if (td)
            {
                ty += 22 * s;
                const std::string dz = T("Desafios extras: ", "Extra challenges: ") + std::to_string(nd) + "/" + std::to_string(td);
                Disc(tx + 6 * s, ty + 8 * s, 6 * s, AchCorNivel(4, true));
                Text(dz, tx + 18 * s, ty, Fit(dz, 13 * s, tw - 18 * s), AchCorNivel(4, true), 0, F_Bold);
            }
            const float bw = largo ? tierW : (r.w - 48 * s - 20 * s) / 2;
            for (int k = 0; k < 4; k++)
            {
                if (!tt[k]) continue;
                const float x = largo ? r.x + r.w - 24 * s - tierW : r.x + 24 * s + (k % 2) * (bw + 20 * s);
                const float y = largo ? r.y + 16 * s + k * 30 * s : cy + R + 24 * s + (k / 2) * 36 * s;
                const Color forte = AchCorNivel(k, true);
                Disc(x + 8 * s, y + 9 * s, 8 * s, forte);
                Disc(x + 8 * s, y + 9 * s, 5 * s, AchCorNivel(k, false));
                const std::string nm = AchTierNameOf(k), c = std::to_string(nt[k]) + "/" + std::to_string(tt[k]);
                Text(nm, x + 24 * s, y + 1 * s, Fit(nm, 13 * s, bw - 80 * s), pal.text, 0, F_Bold);
                Text(c, x + bw, y + 1 * s, 13 * s, pal.dim, 2, F_Bold);
                const Rect bar { x + 24 * s, y + 21 * s, bw - 24 * s, 6 * s };
                RoundRect(bar, 3 * s, pal.chip);
                const float ff = nt[k] / (float)tt[k];
                if (ff > 0) RoundRect({ bar.x, bar.y, std::max(bar.h, bar.w * ff), bar.h }, 3 * s, forte);
            }
            break;
        }
        case K_Ach:   // (20/12) Conquistas: an achievement card (the emblem in a disc of its difficulty, the name, what to do, the state)
        {
            const int a = std::clamp(it.slot, 0, kAchCount - 1);
            const bool has = it.estilo == 1;
            const float rad = 20 * s;
            if (sel) Box({ r.x - 4 * s, r.y - 4 * s, r.w + 8 * s, r.h + 8 * s }, rad + 4 * s, pal.card, ring, 3 * s);
            Color bg = has ? pal.row : Mix(pal.row, pal.card, 0.6f);
            if (hv && !sel) bg = Mix(bg, pal.accent, 0.07f);
            if (has) RoundRect(r, rad, bg);
            else Box(r, rad, bg, WithAlpha(pal.text, 0.08f), 1.5f * s);
            const float D = 68 * s, ex = r.x + 16 * s, ey = r.y + (r.h - D) / 2;
            if (has)   // a rim of the difficulty's strong colour, inside a light mix of it
            {
                Disc(ex + D / 2, ey + D / 2, D / 2, AchTierColor(a, true));
                Disc(ex + D / 2, ey + D / 2, D / 2 - 2.5f * s, Mix(bg, AchTierColor(a), pal.dark ? 0.30f : 0.42f));
            }
            else Disc(ex + D / 2, ey + D / 2, D / 2, Mix(bg, pal.text, 0.06f));
            const float E = 44 * s;
            AchIconDraw(a, !has, ex + (D - E) / 2, ey + (D - E) / 2 - 1 * s, E, has ? 1.f : 0.7f);
            const float tx = ex + D + 14 * s, tw = r.x + r.w - 16 * s - tx;
            Text(it.label, tx, r.y + 14 * s, Fit(it.label, 16 * s, tw), has ? pal.text : WithAlpha(pal.text, 0.72f), 0, F_Bold);
            const auto ls = Wrap(it.hint, 12.5f * s, tw);
            for (int k = 0; k < (int)ls.size() && k < 2; k++)
                Text(k == 1 && ls.size() > 2 ? ls[k] + "..." : ls[k], tx, r.y + 37 * s + k * 16 * s, 12.5f * s, pal.dim, 0, F_Text);
            const float sy = r.y + r.h - 25 * s;
            if (has)
            {
                Disc(tx + 5 * s, sy + 7.5f * s, 5 * s, pal.value);
                Text(it.value, tx + 16 * s, sy, 12.5f * s, pal.value, 0, F_Bold);
            }
            else if (it.bar >= 0)
            {
                const float lw = TextWidth(it.value, 12 * s, F_Bold);
                const Rect bar { tx, sy + 5 * s, std::max(40 * s, tw - lw - 12 * s), 6 * s };
                RoundRect(bar, 3 * s, pal.chip);
                if (it.bar > 0) RoundRect({ bar.x, bar.y, std::max(bar.h, bar.w * it.bar), bar.h }, 3 * s, AchTierColor(a, true));
                Text(it.value, r.x + r.w - 16 * s, sy, 12 * s, pal.dim, 2, F_Bold);
            }
            else Text(T("Bloqueada", "Locked"), tx, sy, 12.5f * s, WithAlpha(pal.dim, 0.85f), 0, F_Bold);
            break;
        }
        case K_Novid:   // (21/12) a new post on GitHub: the tag, what it is, its title and date
        {
            if (sel) Box({ r.x - 4 * s, r.y - 4 * s, r.w + 8 * s, r.h + 8 * s }, 24 * s, pal.card, ring, 3 * s);
            Box(r, 20 * s, hv && !sel ? Mix(pal.row, pal.accent, 0.08f) : sel ? pal.rowSel : pal.row, pal.accent, 2 * s);
            seloDraw(S_Novo, r.x + 18 * s, r.y + 22 * s);
            const std::string que = T("Nova postagem no GitHub", "New post on GitHub");
            Text(que, r.x + 18 * s + seloW(S_Novo) + 10 * s, r.y + 14 * s, 13 * s, pal.accent, 0, F_Bold);
            Text(it.value, r.x + r.w - 18 * s, r.y + 14 * s, 13 * s, pal.dim, 2, F_Text);
            Text(it.label, r.x + 18 * s, r.y + 40 * s, Fit(it.label, 18 * s, r.w - 36 * s), pal.text, 0, F_Bold);
            break;
        }
        case K_Hero:
        {
            RoundRect(r, 24 * s, pal.accent);
            A2Emblema(r.x + 20 * s, r.y + 22 * s, 64 * s, pal.dark, pal.accent);
            Text(it.label, r.x + 104 * s, r.y + 22 * s, Fit(it.label, 40 * s, r.w - 124 * s), pal.onHeader, 0, F_Title);
            Text(it.value, r.x + 106 * s, r.y + 78 * s, Fit(it.value, 15 * s, r.w - 124 * s), WithAlpha(pal.onHeader, 0.85f), 0, F_Bold);
            break;
        }
        case K_Slider:   // (0.5) a big bar (Som > Volume): the value big, a thick track with a knob; ‹ › halves of the bar
        {
            if (sel) Box({ r.x - 3 * s, r.y - 3 * s, r.w + 6 * s, r.h + 6 * s }, 23 * s, pal.rowSel, ring, 3 * s);
            else RoundRect(r, 20 * s, hv ? Mix(pal.row, pal.accent, 0.07f) : pal.row);
            Text(SemTecla(it.label), r.x + 18 * s, r.y + 14 * s, 16 * s, pal.text, 0, F_Bold);
            Text(it.value, r.x + r.w - 18 * s, r.y + 8 * s, 28 * s, pal.accent, 2, F_Title);
            const Rect bar { r.x + 18 * s, r.y + r.h - 30 * s, r.w - 36 * s, 14 * s };
            if (it.change) gMenu.barRects[i] = bar;
            const float f = std::clamp(it.bar, 0.f, 1.f);
            RoundRect(bar, 7 * s, pal.chip);
            if (f > 0) RoundRect({ bar.x, bar.y, std::max(bar.h, bar.w * f), bar.h }, 7 * s, pal.accent);
            Disc(bar.x + bar.w * f, bar.y + bar.h / 2, 11 * s, pal.card);
            Disc(bar.x + bar.w * f, bar.y + bar.h / 2, 7 * s, pal.accent);
            gMenu.leftRects[i] = { r.x, r.y, r.w / 2, r.h };
            gMenu.rightRects[i] = { r.x + r.w / 2, r.y, r.w / 2, r.h };
            break;
        }
        case K_Progress:
        {
            if (sel) RoundRect({ r.x - 3 * s, r.y - 3 * s, r.w + 6 * s, r.h + 6 * s }, 23 * s, ring);
            RoundRect(r, 20 * s, sel ? pal.rowSel : pal.row);
            Text(it.label, r.x + 18 * s, r.y + 14 * s, 15 * s, pal.text, 0, F_Bold);
            Text(it.value, r.x + r.w - 18 * s, r.y + 8 * s, 28 * s, pal.accent, 2, F_Title);
            const Rect bar { r.x + 18 * s, r.y + r.h - 28 * s, r.w - 36 * s, 12 * s };
            RoundRect(bar, 6 * s, pal.chip);
            if (it.bar > 0) RoundRect({ bar.x, bar.y, std::max(bar.h, bar.w * std::clamp(it.bar, 0.f, 1.f)), bar.h }, 6 * s, pal.accent);
            break;
        }
        default:   // K_Row: a setting
        {
            const bool interactive = it.change || it.activate;
            if (sel) Box({ r.x - 3 * s, r.y - 3 * s, r.w + 6 * s, r.h + 6 * s }, 21 * s, pal.rowSel, ring, 3 * s);
            else RoundRect(r, 18 * s, hv && interactive ? Mix(pal.row, pal.accent, 0.07f) : pal.row);
            const float fs = 16 * s;
            float valueX = r.x + r.w - 18 * s;   // where the value ends (right aligned)
            float labelMax = r.w - 36 * s;
            const float cy = r.y + (it.sub.empty() ? r.h / 2 : 24 * s);
            if (IsToggle(it))
            {
                const bool on = it.optIdx == 1;
                const Rect tr { valueX - 46 * s, cy - 13 * s, 46 * s, 26 * s };
                RoundRect(tr, 13 * s, on ? pal.accent : (pal.dark ? Hex(0x0e1f2b) : Hex(0xd9ccb4)));
                Disc(on ? tr.x + tr.w - 13 * s : tr.x + 13 * s, tr.y + 13 * s, 10 * s, pal.card);
                gMenu.valueRects[i] = { tr.x - 6 * s, r.y, tr.w + 12 * s, r.h };
                labelMax = tr.x - r.x - 30 * s;
            }
            else if (!it.value.empty())
            {
                const bool canChange = it.change != nullptr;
                std::string val = it.value;
                const float vmax = std::min(r.w * 0.5f, 260 * s);
                float vs = Fit(canChange ? "‹ " + val + " ›" : val, fs, vmax);
                const Color vc = canChange ? pal.value : it.activate ? pal.accent : pal.dim;
                if (canChange)
                {
                    const float wl = TextWidth("‹ ", vs, F_Bold), wv = TextWidth(val, vs, F_Bold), wr = TextWidth(" ›", vs, F_Bold);
                    const float x0 = valueX - wl - wv - wr;
                    Text("‹", x0, cy - vs * 0.55f, vs, vc, 0, F_Bold);
                    Text(val, x0 + wl, cy - vs * 0.55f, vs, vc, 0, F_Bold);
                    Text("›", x0 + wl + wv + wr - TextWidth("›", vs, F_Bold), cy - vs * 0.55f, vs, vc, 0, F_Bold);
                    gMenu.leftRects[i] = { x0 - 8 * s, r.y, wl + 10 * s, r.h };
                    gMenu.rightRects[i] = { x0 + wl + wv, r.y, wr + 18 * s, r.h };
                    if (!it.opts.empty()) gMenu.valueRects[i] = { x0 + wl, r.y, wv, r.h };
                    labelMax = x0 - r.x - 30 * s;
                }
                else
                {
                    Text(val, valueX, cy - vs * 0.55f, vs, vc, 2, F_Bold);
                    labelMax = valueX - TextWidth(val, vs, F_Bold) - r.x - 30 * s;
                }
            }
            else if (it.activate)
                Text("›", valueX, cy - fs * 0.6f, fs * 1.1f, sel ? pal.accent : pal.dim, 2, F_Bold);
            const std::string lbl = it.label;
            const float sw = seloW(it.selo), lfs = Fit(lbl, fs, std::max(40 * s, labelMax - (sw ? sw + 10 * s : 0)));
            Text(lbl, r.x + 18 * s, cy - fs * 0.58f, lfs, interactive ? pal.text : pal.dim, 0, F_Text);
            seloDraw(it.selo, r.x + 18 * s + TextWidth(lbl, lfs, F_Text) + 10 * s, cy);
            if (!it.sub.empty()) Text(it.sub, r.x + 18 * s, r.y + 40 * s, Fit(it.sub, 12 * s, std::max(40 * s, labelMax)), pal.h2, 0, F_Bold);
            if (it.bar >= 0)
            {
                const Rect bar { r.x + 18 * s, r.y + r.h - 7 * s, r.w - 36 * s, 3 * s };
                if (it.change) gMenu.barRects[i] = bar;
                RoundRect(bar, 1.5f * s, WithAlpha(pal.text, 0.10f));
                RoundRect({ bar.x, bar.y, bar.w * std::clamp(it.bar, 0.f, 1.f), bar.h }, 1.5f * s, WithAlpha(pal.accent, 0.8f));
            }
            break;
        }
        }
    }
    // more below / above: a small arrow at the edge of the view
    if (gMenu.scrollY > 1) Tri(V.x + V.w / 2, V.y - 8 * s, 10 * s, 3, pal.dim);
    if (contentH - gMenu.scrollY > V.h + 1) Tri(V.x + V.w / 2, V.y + V.h + 10 * s, 10 * s, 0, pal.dim);

    // ---- the description (right): what the selected thing is
    RoundRect(A, 24 * s, pal.aside);
    if (gMenu.sel < n && items[gMenu.sel].kind == K_Ach)   // (20/12) Conquistas: the chosen achievement
    {
        const MenuItem& it = items[gMenu.sel];
        const int a = std::clamp(it.slot, 0, kAchCount - 1);
        const bool has = it.estilo == 1;
        // (22/12) drawn smaller, again, until it fits the panel (long texts, bigger menu)
        const float inteiro = s;
        const size_t antes = gUi.out ? gUi.out->size() : 0;
        for (float k = 1;; k -= 0.05f)
        {
        const float s = inteiro * k;
        const float px = A.x + 20 * s, pw = A.w - 40 * s, cx = A.x + A.w / 2;
        float yy = A.y + 20 * s;
        Text(T("CONQUISTA", "ACHIEVEMENT"), px, yy, 12 * s, pal.h2, 0, F_Bold);
        yy += 26 * s;
        const float D = std::min(pw * 0.6f, 116 * s), E = D * 0.62f;
        if (has)
        {
            Disc(cx, yy + D / 2, D / 2, AchTierColor(a, true));
            Disc(cx, yy + D / 2, D / 2 - 3.5f * s, Mix(pal.aside, AchTierColor(a), pal.dark ? 0.32f : 0.45f));
        }
        else Disc(cx, yy + D / 2, D / 2, Mix(pal.aside, pal.text, 0.07f));
        AchIconDraw(a, !has, cx - E / 2, yy + (D - E) / 2 - 2 * s, E, has ? 1.f : 0.75f);
        yy += D + 14 * s;
        { FaceScope face(F_Title); for (const std::string& l : Wrap(it.label, 22 * s, pw)) { Text(l, cx, yy, Fit(l, 22 * s, pw), pal.asideTitle, 1); yy += 28 * s; } }
        yy += 4 * s;
        {
            const std::string nm = AchTierName(a);
            const float w = TextWidth(nm, 12 * s, F_Bold) + 22 * s;
            RoundRect({ cx - w / 2, yy, w, 22 * s }, 11 * s, AchTierColor(a, true));
            Text(nm, cx, yy + 4 * s, 12 * s, Hex(0xffffff), 1, F_Bold);
            yy += 36 * s;
        }
        for (const std::string& l : Wrap(it.hint, 14 * s, pw)) { Text(l, px, yy, 14 * s, pal.asideText, 0, F_Text); yy += 20 * s; }
        yy += 12 * s;
        if (has)
        {
            Text(T("DESBLOQUEADA", "UNLOCKED"), px, yy, 12 * s, pal.h2, 0, F_Bold);
            yy += 20 * s;
            Text(it.def, px, yy, Fit(it.def, 15 * s, pw), pal.value, 0, F_Bold);
            yy += 20 * s;
        }
        else if (it.bar >= 0)
        {
            Text(T("PROGRESSO", "PROGRESS"), px, yy, 12 * s, pal.h2, 0, F_Bold);
            yy += 20 * s;
            Text(it.value, px, yy, Fit(it.value, 15 * s, pw), pal.asideTitle, 0, F_Bold);
            yy += 26 * s;
            const Rect bar { px, yy, pw, 8 * s };
            RoundRect(bar, 4 * s, WithAlpha(pal.text, 0.10f));
            if (it.bar > 0) RoundRect({ bar.x, bar.y, std::max(bar.h, bar.w * it.bar), bar.h }, 4 * s, AchTierColor(a, true));
            yy += bar.h;
        }
        else
        {
            Text(T("AINDA BLOQUEADA", "STILL LOCKED"), px, yy, 12 * s, pal.h2, 0, F_Bold);
            yy += 20 * s;
            const std::string quando = AchDesafio(a) ? T("Desafio extra: não é preciso para os 100% nem para o Mestre de Alola.", "Extra challenge: not needed for the 100% nor the Alola Master.")
                                                     : T("Acontece jogando a história: o aviso aparece na hora.", "It happens as you play the story: the notice shows up right away.");
            for (const std::string& l : Wrap(quando, 13 * s, pw))
            { Text(l, px, yy, 13 * s, pal.dim, 0, F_Bold); yy += 18 * s; }
        }
        if (yy <= A.y + A.h - 10 * inteiro || k < 0.55f || !gUi.out) break;
        gUi.out->erase(gUi.out->begin() + antes, gUi.out->end());
        }
    }
    else if (gMenu.sel < n)
    {
        const MenuItem& it = items[gMenu.sel];
        const float px = A.x + 20 * s, pw = A.w - 40 * s;
        float yy = A.y + 20 * s;
        Text(T("SOBRE ESTA OPÇÃO", "ABOUT THIS OPTION"), px, yy, 12 * s, pal.h2, 0, F_Bold);
        yy += 24 * s;
        std::string titulo = it.kind == K_Back ? it.value : SemTecla(it.label);
        if (it.kind == K_Card || it.kind == K_Info || it.kind == K_Progress || it.kind == K_AchSum || it.kind == K_Filtro) titulo = it.label;
        if (gCfg.lang >= Idiomas::NL) titulo = Idiomas::Maiusculas(titulo, gCfg.lang);   // (22/12: İ, Ł, Ш, Ệ...)
        else for (char& ch : titulo) ch = (char)toupper((unsigned char)ch);
        // (accented capitals: the Latin-1 lower case letters up)
        std::string up;
        for (u32 cp : DecodeUtf8(titulo))
        {
            if (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) cp -= 0x20;
            char b[4];
            const int k = cp < 0x80 ? (b[0] = (char)cp, 1) : cp < 0x800 ? (b[0] = (char)(0xC0 | cp >> 6), b[1] = (char)(0x80 | (cp & 0x3F)), 2)
                                                                 : (b[0] = (char)(0xE0 | cp >> 12), b[1] = (char)(0x80 | (cp >> 6 & 0x3F)), b[2] = (char)(0x80 | (cp & 0x3F)), 3);
            up.append(b, k);
        }
        std::string body = it.hint;
        if (body.empty())
            body = "";   // (no generic button hints: the user's rule for the new menu)
        if (it.kind == K_Chip) body = T("Nesta parte: ", "In here: ") + it.hint;
        // (16/12) what the tag means, after the description
        static const char* seloTxtPt[] = { "", "Beta: funciona, mas ainda está sendo terminado; pode ter defeitos.",
                                           "Instável: pode travar ou dar defeito; salve o jogo antes de usar.",
                                           "Experimental: teste; pode mudar ou sair numa próxima versão.", "Novo nesta versão." };
        static const char* seloTxtEn[] = { "", "Beta: works, but is still being finished; it may have bugs.",
                                           "Unstable: may crash or misbehave; save the game before using it.",
                                           "Experimental: a test; it may change or go away in a later version.", "New in this version." };
        if (it.selo > 0 && it.selo <= S_Novo) body += (body.empty() ? "" : "\n\n") + std::string(Tr((EN() ? seloTxtEn : seloTxtPt)[it.selo]));
        // (22/12) a long text with a bigger menu (115%, 130%) was cut in the middle of a sentence and the lines after it left the
        // panel: the letters get smaller until everything fits. The title is measured with its own (narrower) font
        const bool temDef = !it.def.empty() && (it.kind == K_Row || it.kind == K_Slider);
        const float resto = (temDef ? 26 + (it.change && it.value != it.def ? 20 : 0) : 0) * s + (it.sub.empty() ? 0 : 24) * s;
        const float fim = A.y + A.h - (it.kind == K_Action && !it.value.empty() ? 44 : 14) * s;
        std::vector<std::string> lt, lb;
        float k = 1;
        for (;; k -= 0.04f)
        {
            { FaceScope face(F_Title); lt = Wrap(up, 26 * s * k, pw); }
            lb = body.empty() ? std::vector<std::string>() : Wrap(body, 14 * s * k, pw);
            if (k < 0.62f || yy + (32 * lt.size() + 6 + 20 * lb.size()) * s * k + resto <= fim) break;
        }
        for (const std::string& l : lt)
        {
            FaceScope face(F_Title);
            Text(l, px, yy, Fit(l, 26 * s * k, pw), pal.asideTitle);
            yy += 32 * s * k;
        }
        yy += 6 * s * k;
        for (const std::string& l : lb) { Text(l, px, yy, 14 * s * k, pal.asideText, 0, F_Text); yy += 20 * s * k; }
        if (!it.def.empty() && (it.kind == K_Row || it.kind == K_Slider))
        {
            yy += 6 * s;
            Text(T("Padrão: ", "Default: ") + it.def, px, yy, Fit(T("Padrão: ", "Default: ") + it.def, 13 * s, pw), pal.dim, 0, F_Bold);
            yy += 20 * s;
            if (it.change && it.value != it.def)   // (0.5) how to get it back: Y / Delete
            {
                const std::string volta = (gPad ? PadIcon(SDL_CONTROLLER_BUTTON_Y) : std::string("Delete")) + T("  volta ao padrão", "  back to default");
                Text(volta, px, yy, Fit(volta, 13 * s, pw), pal.h2, 0, F_Bold);
                yy += 20 * s;
            }
        }
        if (!it.sub.empty()) { yy += 4 * s; Text(it.sub, px, yy, Fit(it.sub, 13 * s, pw), pal.h2, 0, F_Bold); }
        if (it.kind == K_Action && !it.value.empty())
            Text(T("Atalho: ", "Shortcut: ") + it.value, px, A.y + A.h - 34 * s, 13 * s, pal.dim, 0, F_Bold);
    }

    gUi.ox = baseOx;
    gUi.alpha = baseAlpha;
    // under the card: the game's speed while it runs behind, or that it is paused
    {
        const bool pausado = gCfg.pauseInMenu;
        const std::string pe = pausado ? T("jogo pausado ao fundo", "game paused behind") : gFpsText;
        if (!pe.empty()) Text(pe, C.x + C.w - 24 * s, C.y + C.h + (myBot - 13 * s) / 2, 13 * s, Hex(0xd7ece8), 2, F_Bold);
    }
    gMenu.btnRects[0] = gMenu.btnRects[1] = Rect { 0, 0, 0, 0 };

    {   // (testing aid) PORTE_MENUPOP=1: the selected row's dropdown opens once
        static bool popTest = getenv("PORTE_MENUPOP") != nullptr;
        if (popTest && gMenu.sel < n && !items[gMenu.sel].opts.empty() && gMenu.itemRects[gMenu.sel].w > 0)
        {
            popTest = false;
            OpenPopup(gMenu.sel, items[gMenu.sel]);
        }
    }
    // the open dropdown: the choices under the row (above it when there is no room), on top of everything
    gMenu.popRects.clear();
    gMenu.popBox = Rect { 0, 0, 0, 0 };
    if (gMenu.popup >= 0 && gMenu.popup < n && !items[gMenu.popup].opts.empty() && gMenu.itemRects[gMenu.popup].w > 0)
    {
        const MenuItem& it = items[gMenu.popup];
        const Rect& row = gMenu.itemRects[gMenu.popup];
        const int count = (int)it.opts.size();
        const float oh = 40 * s;
        const int vis = std::min(count, std::max(3, std::min(9, (int)((h - 40 * s) / oh) - 1)));
        gMenu.popSel = std::clamp(gMenu.popSel, 0, count - 1);
        if (gMenu.popSel < gMenu.popScroll) gMenu.popScroll = gMenu.popSel;
        if (gMenu.popSel >= gMenu.popScroll + vis) gMenu.popScroll = gMenu.popSel - vis + 1;
        gMenu.popScroll = std::clamp(gMenu.popScroll, 0, std::max(0, count - vis));
        const float bw = std::min(row.w, std::max(280 * s, row.w * 0.55f));
        const float bh = vis * oh + 16 * s;
        float by = row.y + row.h + 6 * s;
        const bool up = by + bh > h - 12 * s;
        if (up) by = row.y - 6 * s - bh;
        const float ePop = EaseOut((float)((nowT - gMenu.popT) / (0.14 * slow)));
        const Rect box { row.x + row.w - bw, by, bw, bh };
        gMenu.popBox = box;
        const float saveA = gUi.alpha, saveOy = gUi.oy;
        gUi.alpha = saveA * ePop;
        gUi.oy = saveOy + (1 - ePop) * 14 * s * (up ? 1 : -1);
        RoundRect({ box.x + 4 * s, box.y + 6 * s, box.w, box.h }, 20 * s, WithAlpha({ 0, 0, 0, 1 }, 0.25f));   // shadow
        Box(box, 20 * s, pal.card, pal.accent, 3 * s);
        gMenu.popRects.assign(count, Rect { 0, 0, 0, 0 });
        for (int k = gMenu.popScroll; k < gMenu.popScroll + vis; k++)
        {
            const Rect orr { box.x + 8 * s, box.y + 8 * s + (k - gMenu.popScroll) * oh, box.w - 16 * s, oh - 4 * s };
            gMenu.popRects[k] = orr;
            const bool cur = k == it.optIdx, hl = k == gMenu.popSel || hov(orr);
            if (hl) RoundRect(orr, 14 * s, pal.chip);
            const float fs = 15 * s;
            Text(it.opts[k], orr.x + 14 * s, orr.y + (orr.h - fs) / 2 - 1 * s, Fit(it.opts[k], fs, orr.w - 50 * s), cur ? pal.value : pal.text, 0, cur ? F_Bold : F_Text);
            if (cur) Disc(orr.x + orr.w - 18 * s, orr.y + orr.h / 2, 5 * s, pal.accent);
        }
        if (gMenu.popScroll > 0) Tri(box.x + box.w / 2, box.y + 5 * s, 9 * s, 3, pal.dim);
        if (gMenu.popScroll + vis < count) Tri(box.x + box.w / 2, box.y + box.h - 5 * s, 9 * s, 0, pal.dim);
        gUi.alpha = saveA;
        gUi.oy = saveOy;
    }
    (void)dtA;
    gUi.ox = gUi.oy = 0;
    gUi.alpha = 1;
}

static void DrawOverlay(int w, int h)
{
    const Theme& th = Th();
    const A2Pal& pal = Pal();
    const float u = std::clamp(std::min(h / 26.f, w / 30.f), 10.f, 40.f);
    const float s = std::clamp(std::min(w / 1280.f, h / 720.f) * gCfg.uiScale / 100.f, 0.45f, 3.f);   // (0.5) the A2 drawings' scale
    if (gEdit.on && !gMenu.open)
    {
        auto& v = Settings::values;
        const float bw = std::max(2.f, u * 0.12f);
        auto outline = [&](float x0, float y0, float ww, float hh, Color c) {
            FillRect({ x0, y0, ww, bw }, c); FillRect({ x0, y0 + hh - bw, ww, bw }, c);
            FillRect({ x0, y0, bw, hh }, c); FillRect({ x0 + ww - bw, y0, bw, hh }, c);
        };
        outline(v.custom_top_x.GetValue(), v.custom_top_y.GetValue(), v.custom_top_width.GetValue(), v.custom_top_height.GetValue(), th.accent);
        outline(v.custom_bottom_x.GetValue(), v.custom_bottom_y.GetValue(), v.custom_bottom_width.GetValue(), v.custom_bottom_height.GetValue(), Color { 1.f, 0.8f, 0.3f, 1 });
        {   // (16/12) the screen the arrows move: a second outline inside
            const bool b = gEdit.sel == 1;
            const float x0 = b ? v.custom_bottom_x.GetValue() : v.custom_top_x.GetValue(), y0 = b ? v.custom_bottom_y.GetValue() : v.custom_top_y.GetValue();
            const float ww = b ? v.custom_bottom_width.GetValue() : v.custom_top_width.GetValue(), hh = b ? v.custom_bottom_height.GetValue() : v.custom_top_height.GetValue();
            outline(x0 + bw * 2, y0 + bw * 2, ww - bw * 4, hh - bw * 4, WithAlpha(Hex(0xffffff), 0.8f));
        }
        if (gEdit.cropDrag)   // (16/12) the crop being drawn (R + drag)
        {
            const float x0 = std::min(gEdit.cropA[0], gEdit.cropB[0]), y0 = std::min(gEdit.cropA[1], gEdit.cropB[1]);
            const float ww = std::fabs(gEdit.cropB[0] - gEdit.cropA[0]), hh = std::fabs(gEdit.cropB[1] - gEdit.cropA[1]);
            FillRect({ x0, y0, ww, hh }, WithAlpha(Hex(0x3fc1ff), 0.25f));
            outline(x0, y0, ww, hh, Hex(0x3fc1ff));
        }
        if (gEdit.ajuda)   // (16/12) F1: every key of the editor
        {
            const bool cena = !gEdit.cena.empty();
            // (20/12) with the keys set in Controles > Teclas do editor de telas
            auto K = [](int t) { return TeclaNome(t); };
            std::vector<std::string> ls = {
                T("Arrastar = mover a tela  ·  Roda = tamanho  ·  Ctrl + roda = tamanho fino", "Drag = move a screen  ·  Wheel = size  ·  Ctrl + wheel = fine size"),
                K(TE_Cima) + "/" + K(TE_Baixo) + "/" + K(TE_Esq) + "/" + K(TE_Dir) + T(" = mover 1 pixel (", " = move 1 pixel (") + K(TE_Rapido) +
                    T(": 10)  ·  ", ": 10)  ·  ") + K(TE_Tela) + T(" = qual tela elas movem", " = which screen they move"),
                K(TE_CentroH) + T(" = centralizar na horizontal  ·  ", " = centre across  ·  ") + K(TE_CentroV) + T(" = centralizar na vertical", " = centre up and down"),
                K(TE_OpacMenos) + " / " + K(TE_OpacMais) + T(" = opacidade da tela de baixo  ·  ", " = bottom screen opacity  ·  ") + K(TE_Encher) +
                    T(" = a tela sob o mouse na janela inteira", " = the screen under the mouse fills the window") };
            if (cena)
            {
                ls.push_back(K(TE_Recorte) + T(" + arrastar na tela de baixo = mostrar só aquele pedaço  ·  ", " + drag on the bottom screen = show only that part  ·  ") +
                             K(TE_SemRecorte) + T(" = tela inteira de novo", " = the whole screen again"));
                ls.push_back(K(TE_Camada) + T(" = qual tela fica por cima  ·  ", " = which screen is on top  ·  ") + K(TE_Ocultar) + T(" = esconder uma das telas", " = hide one of the screens"));
            }
            ls.push_back(K(TE_Salvar) + T(" = salvar  ·  Esc = cancelar  ·  ", " = save  ·  Esc = cancel  ·  ") + K(TE_Ajuda) + T(" = fechar esta lista", " = close this list"));
            ls.push_back(T("Todas estas teclas mudam em Controles > Teclas do editor de telas", "All these keys can be changed in Controls > Screen editor keys"));
            const float fs = 14 * s, lh = 22 * s;
            float mw = 0;
            for (const std::string& l : ls) mw = std::max(mw, TextWidth(l, fs, F_Bold));
            const float pw = std::min((float)w - 40 * s, mw + 48 * s), ph = ls.size() * lh + 54 * s;
            const Rect pr { (w - pw) / 2, (h - ph) / 2, pw, ph };
            RoundRect({ pr.x + 2 * s, pr.y + 8 * s, pr.w, pr.h }, 22 * s, WithAlpha({ 0, 0, 0, 1 }, 0.25f));
            RoundRect(pr, 22 * s, WithAlpha(pal.card, 0.97f));
            Text(T("CONTROLES DO EDITOR", "EDITOR CONTROLS"), pr.x + 24 * s, pr.y + 16 * s, 15 * s, pal.h2, 0, F_Bold);
            for (size_t i = 0; i < ls.size(); i++)
                Text(ls[i], pr.x + 24 * s, pr.y + 44 * s + i * lh, Fit(ls[i], fs, pw - 48 * s), pal.text, 0, F_Bold);
            return;
        }
        std::string hint = T("Arraste as telas com o mouse · roda = tamanho · F1 = todos os controles · Enter salva · Esc cancela",
                             "Drag the screens with the mouse · wheel = size · F1 = all the controls · Enter saves · Esc cancels");
        if (!gEdit.cena.empty())
            hint = T("Cena: ", "Scene: ") + NomeDaCena(gEdit.cena) + "   ·   " + hint + "\n" +
                   T("C = camada (", "C = layer (") + (gEdit.camada ? T("cima por cima", "top over") : T("baixo por cima", "bottom over")) + ")   ·   " +
                   T("O = esconder (", "O = hide (") + (gEdit.ocultar == 1 ? T("tela de baixo", "bottom screen") : gEdit.ocultar == 2 ? T("tela de cima", "top screen") : T("nenhuma", "none")) + ")";
        if (const size_t q = hint.find('\n'); q != std::string::npos)   // (two lines)
        {
            const std::string l1 = hint.substr(0, q), l2 = hint.substr(q + 1);
            const float hs = Fit(l1, 15 * s, w - 60 * s), w1 = TextWidth(l1, hs, F_Bold), w2 = TextWidth(l2, hs, F_Bold), ww = std::max(w1, w2);
            RoundRect({ (w - ww) / 2 - 18 * s, 14 * s, ww + 36 * s, hs * 2 + 30 * s }, 20 * s, pal.card);
            Text(l1, (w - w1) / 2, 24 * s, hs, pal.text, 0, F_Bold);
            Text(l2, (w - w2) / 2, 30 * s + hs, hs, pal.text, 0, F_Bold);
            return;
        }
        float hs = Fit(hint, 15 * s, w - 60 * s), hw = TextWidth(hint, hs, F_Bold);
        RoundRect({ (w - hw) / 2 - 18 * s, 14 * s, hw + 36 * s, hs + 20 * s }, 999, pal.card);
        Text(hint, (w - hw) / 2, 24 * s, hs, pal.text, 0, F_Bold);
        return;
    }
    if (gPhoto.on && !gMenu.open)
    {
        // (0.5) Modo foto: a bar at the bottom (A2Tela): the tag, zoom, the game's interface and the picture; all the
        // keys in a line above it for the first seconds
        const bool pad = gPad != nullptr;
        const std::string tag = T("MODO FOTO", "PHOTO MODE");
        const std::string b1 = pad ? PadIcon(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) + "/" + PadIcon(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) + T(" Zoom", " Zoom")
                                   : T("Roda: zoom", "Wheel: zoom");
        const std::string b2 = (pad ? PadIcon(SDL_CONTROLLER_BUTTON_Y) : std::string("H")) + (gPhoto.hideHud ? T("  Mostrar interface", "  Show interface") : T("  Esconder interface", "  Hide interface"));
        const std::string b3 = (pad ? PadIcon(SDL_CONTROLLER_BUTTON_A) : HotName(H_Shot)) + T("  Tirar foto", "  Take picture");
        const float fs = 14 * s, ts = 18 * s, ph = 38 * s, gap = 8 * s;
        const float wt = TextWidth(tag, ts, F_Title) + 60 * s, w1 = TextWidth(b1, fs, F_Bold) + 32 * s, w2 = TextWidth(b2, fs, F_Bold) + 32 * s,
                    w3 = TextWidth(b3, fs, F_Bold) + 40 * s;
        const float bw = wt + w1 + w2 + w3 + gap * 3 + 14 * s, bh = ph + 12 * s;
        const Rect bar { (w - bw) / 2, h - bh - 14 * s, bw, bh };
        RoundRect({ bar.x + 2 * s, bar.y + 8 * s, bar.w, bar.h }, bh / 2, WithAlpha({ 0, 0, 0, 1 }, 0.22f));   // shadow
        RoundRect(bar, bh / 2, pal.card);
        float x = bar.x + 6 * s;
        const float y = bar.y + 6 * s;
        RoundRect({ x, y, wt, ph }, ph / 2, pal.accent);
        {   // a small camera: body, top and lens
            const float cx = x + 20 * s, cy = y + ph / 2;
            RoundRect({ cx - 10 * s, cy - 6 * s, 20 * s, 14 * s }, 3 * s, pal.onHeader);
            FillRect({ cx - 4 * s, cy - 9 * s, 8 * s, 4 * s }, pal.onHeader);
            Disc(cx, cy + 1 * s, 4 * s, pal.accent);
        }
        Text(tag, x + 38 * s, y + (ph - ts) / 2 - 1 * s, ts, pal.onHeader, 0, F_Title);
        x += wt + gap;
        auto botao = [&](const std::string& t, float bwid, Color bg, Color fg) {
            RoundRect({ x, y, bwid, ph }, ph / 2, bg);
            Text(t, x + bwid / 2, y + (ph - fs) / 2 - 1 * s, fs, fg, 1, F_Bold);
            x += bwid + gap;
        };
        botao(b1, w1, pal.chip, pal.text);
        botao(b2, w2, pal.chip, pal.text);
        botao(b3, w3, pal.danger, Hex(0xfff8ec));
        if (NowSec() < gPhoto.hintUntil)
        {
            auto K = [](int t) { return TeclaNome(t); };   // (20/12) the keys set in Controles
            const std::string hint = K(TF_Frente) + K(TF_Esq) + K(TF_Tras) + K(TF_Dir) + T(" andar · ", " move · ") + K(TF_Subir) + "/" + K(TF_Descer) +
                                     T(" subir/descer · ", " up/down · ") + K(TF_Rapido) + T(" rápido · ", " fast · ") + K(TF_GiraEsq) + "/" + K(TF_GiraDir) + "/" +
                                     K(TF_GiraCima) + "/" + K(TF_GiraBaixo) + T(" ou botão direito girar · ", " or right button turn · ") + K(TF_Camera) +
                                     T(" câmera do jogo · ", " game camera · ") + HotName(H_Photo) + T("/Esc sair", "/Esc leave");
            const float hs = Fit(hint, 13 * s, w - 60 * s), hw = TextWidth(hint, hs, F_Bold);
            const Rect hr { (w - hw) / 2 - 16 * s, bar.y - hs - 28 * s, hw + 32 * s, hs + 16 * s };
            RoundRect(hr, 999, WithAlpha(pal.card, 0.92f));
            Text(hint, (w - hw) / 2, hr.y + 8 * s, hs, pal.text, 0, F_Bold);
        }
        return;
    }
    // (16/12, v0.8) the controller's cursor over the bottom screen (CursorPadTick): a ring, filled while touching
    if (gCursorPad.on && !gMenu.open)
    {
        const float cx = gCursorPad.x, cy = gCursorPad.y, r = std::max(7.f, 11 * s);
        Disc(cx + 1.5f * s, cy + 2 * s, r + 3 * s, WithAlpha({ 0, 0, 0, 1 }, 0.30f));   // shadow
        Disc(cx, cy, r + 2.5f * s, Hex(0xffffff));
        Disc(cx, cy, r, gCursorPad.down ? pal.accent : WithAlpha(pal.card, 0.35f));
        Disc(cx, cy, std::max(2.f, 2.5f * s), gCursorPad.down ? Hex(0xffffff) : pal.accent);
    }
    // (0.5) the FPS counter (A2Tela): a cream box at the top right - the screen's frames big, the game's and the speed small
    float topRight = 22 * s;   // where the next thing on the right goes
    if (gCfg.showFps && !gMenu.open && !gFpsText.empty())
    {
        const std::string big = std::to_string(gFpsTela);
        char sm[48];
        snprintf(sm, sizeof(sm), T("jogo %d · %d%%", "game %d · %d%%").c_str(), gFpsJogo, gFpsVel);
        if (const double lim = Settings::values.frame_limit.GetValue(); lim > 0 && std::lround(lim) != 100 && !gTurbo)
        {
            const size_t n = strlen(sm);
            snprintf(sm + n, sizeof(sm) - n, T(" (limite %d%%)", " (limit %d%%)").c_str(), (int)std::lround(lim));
        }
        const float bs = 26 * s, ls = 11 * s;
        const float wb = TextWidth(big, bs, F_Title), wl = std::max(TextWidth("FPS", ls, F_Bold), TextWidth(sm, ls, F_Bold));
        const Rect r { w - 22 * s - (wb + wl + 38 * s), topRight, wb + wl + 38 * s, 44 * s };
        RoundRect(r, 16 * s, WithAlpha(pal.card, 0.95f));
        Text(big, r.x + 14 * s, r.y + (r.h - bs) / 2 - 2 * s, bs, pal.asideTitle, 0, F_Title);
        Text("FPS", r.x + 24 * s + wb, r.y + 9 * s, ls, pal.dim, 0, F_Bold);
        Text(sm, r.x + 24 * s + wb, r.y + 23 * s, ls, pal.dim, 0, F_Bold);
        topRight += r.h + 10 * s;
    }
    if (gTurbo && !gMenu.open)
    {
        std::string t = ">> " + std::to_string((int)Settings::values.turbo_limit.GetValue()) + "%";
        if (Settings::values.turbo_limit.GetValue() <= 0) t = ">> MAX";
        const float ts = 20 * s, tw = TextWidth(t, ts, F_Title);
        const Rect r { w - 22 * s - tw - 32 * s, topRight, tw + 32 * s, 36 * s };
        RoundRect(r, 18 * s, pal.accent);
        Text(t, r.x + 16 * s, r.y + (r.h - ts) / 2 - 1 * s, ts, pal.onHeader, 0, F_Title);
        topRight += r.h + 10 * s;
    }
    // (0.9) achievement notices by difficulty: Normal and Avançado = the card at the top right; Lendário = a bigger card
    // with a golden glow; Mestre de Alola = a celebration in the middle of the screen (once per game). The sound of the
    // difficulty plays when it starts showing. They wait while the menu is open and while a battle goes on (never over
    // the move choice). Sistema > Conquistas > Avisos: Completo / Discreto (no sound) / Desligado
    {
        const Uint64 now = SDL_GetTicks64();
        auto ehMestre = [](int i) { return i >= 0 && i < kAchCount && kAch[i].kind == AK_Mestre; };
        auto tierDe = [](int i) { return i >= 0 && i < kAchCount ? AchTier(i) : 0; };
        const Uint64 kShow = ehMestre(gAch.showing) ? 6500 : tierDe(gAch.showing) >= 2 ? 5500 : 4500;
        if (gCfg.achAviso == 2) { gAch.queue.clear(); gAch.showing = -1; }   // (off: nothing shows, nothing waits)
        if (gAch.showing >= 0 && gMenu.open) gAch.showSince = now;   // (0.5) never over the open menu: it waits, from the start
        if (gAch.showing >= 0 && now - gAch.showSince > kShow) gAch.showing = -1;
        if (gAch.showing < 0 && !gAch.queue.empty() && !gMenu.open && !gInBattle)
        {
            gAch.showing = gAch.queue.front();
            gAch.queue.erase(gAch.queue.begin());
            gAch.showSince = now;
            if (gCfg.achAviso == 0 && (!getenv("PORTE_HIDDEN") || getenv("PORTE_ACH_SOM")))   // (background tests: silent)
                AchSom::Toca(gAch.showing >= kAchCount ? 0 : std::min(tierDe(gAch.showing), 4) == 4 ? 2 : tierDe(gAch.showing), Settings::Volume(), gDataDir);
        }
        if (gAch.showing >= 0 && !gMenu.open)
        {
            const float age = (float)(now - gAch.showSince);
            const float in = std::clamp(age / 250.f, 0.f, 1.f), out = std::clamp(((float)kShow - age) / 400.f, 0.f, 1.f);
            const float k = std::min(in, out), ease = 1 - (1 - k) * (1 - k);
            if (ehMestre(gAch.showing))
            {
                // the celebration: the screen darkens a little, the big emblem with a pulsing platinum glow, the title
                const float kin = std::clamp(age / 600.f, 0.f, 1.f), kk = std::min(kin, out);
                FillRect({ 0, 0, (float)w, (float)h }, Color { 0, 0, 0, 0.55f * kk });
                const float es = std::min((float)w, (float)h) * 0.24f * (0.85f + 0.15f * EaseOut(kin));
                const float cx = w * 0.5f, cy = h * 0.42f;
                const Color pl = AchTierColor(gAch.showing);
                const float pulso = 0.5f + 0.5f * std::sin(age / 260.f);
                for (int g = 3; g >= 1; g--)   // (glow rings)
                {
                    const float gs = es * (1.0f + 0.18f * g + 0.05f * pulso);
                    RoundRect({ cx - gs / 2, cy - gs / 2, gs, gs }, gs / 2, WithAlpha(pl, (0.10f + 0.05f * pulso) * kk / g));
                }
                AchIconDraw(gAch.showing, false, cx - es / 2, cy - es / 2, es, kk);
                const std::string t1 = T("MESTRE DE ALOLA", "ALOLA MASTER");
                const std::string t2 = T("Todas as conquistas de ", "Every achievement of ") + std::string(Jogos::gAtual ? Jogos::gAtual->nome : "Alola");
                const float s1 = std::min(w * 0.075f, Fit(t1, u * 2.6f, w * 0.85f)), s2 = std::min(u * 1.1f, Fit(t2, u * 1.1f, w * 0.85f));
                Text(t1, cx, cy + es * 0.62f, s1, WithAlpha(pl, kk), 1, F_Title);
                Text(t2, cx, cy + es * 0.62f + s1 * 1.15f, s2, WithAlpha(Color { 1, 1, 1, 1 }, 0.92f * kk), 1, F_Bold);
            }
            else
            {
                const bool many = gAch.showing >= kAchCount;
                const int tier = many ? 0 : tierDe(gAch.showing);
                const float big = tier >= 2 ? 1.22f : 1.0f;   // (Lendário: a bigger card)
                const float uu = u * big;
                const std::string l1 = many ? T("Conquistas desbloqueadas!", "Achievements unlocked!")
                                            : AchTierName(gAch.showing) + T("  ·  conquista desbloqueada", "  ·  achievement unlocked");
                const std::string l2 = many ? std::to_string(gAch.several) + T(" do seu progresso no jogo", " from your progress in the game") : AchName(gAch.showing);
                const float s1 = uu * 0.62f, s2 = uu * 0.95f, icon = uu * 1.5f;
                const float tw = std::max(TextWidth(l1, s1), TextWidth(l2, s2));
                const float cw = std::min((float)w - u, tw + icon * 1.6f + uu * 1.9f), ch = uu * 2.9f;
                const float top = topRight;   // (0.5) below the FPS counter and the fast-forward mark
                const Rect r { w - cw - u * 0.6f + (1 - ease) * (cw + u), top, cw, ch };
                const Color cor = many ? AchTierColor(0) : AchTierColor(gAch.showing);
                if (tier >= 2)   // (Lendário: a golden glow that breathes)
                {
                    const float pulso = 0.5f + 0.5f * std::sin(age / 230.f);
                    RoundRect({ r.x - uu * 0.35f, r.y - uu * 0.35f, r.w + uu * 0.7f, r.h + uu * 0.7f }, uu * 0.9f, WithAlpha(cor, (0.18f + 0.14f * pulso) * k));
                }
                RoundRect({ r.x - 2, r.y - 2, r.w + 4, r.h + 4 }, uu * 0.6f, WithAlpha(cor, 0.85f * k));
                RoundRect(r, uu * 0.55f, WithAlpha(th.panel, 0.97f * k));
                // the shine: a light band that crosses the card once, as it arrives
                if (age > 200 && age < 1100)
                {
                    const float p = (age - 200) / 900.f, bx = r.x + (r.w + uu * 2) * p - uu * 2;
                    const float x0 = std::max(r.x, bx), x1 = std::min(r.x + r.w, bx + uu * 1.4f);
                    if (x1 > x0) FillRect({ x0, r.y + 2, x1 - x0, r.h - 4 }, Color { 1, 1, 1, 0.10f * k * (1 - std::fabs(p * 2 - 1)) });
                }
                const float em = ch - uu * 0.9f;   // the emblem: as tall as the card allows
                if (many) Text(PadIcon(kIconTrophy), r.x + uu * 0.5f, r.y + (ch - icon) / 2 - icon * 0.05f, icon, WithAlpha(th.text, k));
                else AchIconDraw(gAch.showing, false, r.x + uu * 0.55f, r.y + (ch - em) / 2, em, k);
                const float tx = r.x + uu * 0.5f + (many ? PadIconWidth(kIconTrophy, icon) : em + uu * 0.25f) + uu * 0.3f;
                Text(l1, tx, r.y + uu * 0.45f, Fit(l1, s1, r.x + r.w - tx - uu * 0.5f), WithAlpha(cor, k));
                Text(l2, tx, r.y + uu * 1.25f, Fit(l2, s2, r.x + r.w - tx - uu * 0.5f), WithAlpha(th.text, k));
            }
        }
    }
    // (0.5) the notice (A2Tela): from the left edge, a coloured part with one word and a cream part with the message,
    // slanted like the menu's header; it slides in and out
    if (!gToast.empty() && SDL_GetTicks64() < gToastUntil)
    {
        const Uint64 now = SDL_GetTicks64();
        const float left = (float)(gToastUntil - now);
        const float k = std::min(1.f, left / 250.f);
        const std::string titulo = gToastTitulo.empty() ? T("AVISO", "NOTICE") : gToastTitulo;
        const float ts = 20 * s, ms = 16 * s;
        const float wt = TextWidth(titulo, ts, F_Title) + 48 * s;
        const float wm = std::min((float)w * 0.6f, TextWidth(gToast, ms, F_Bold) + 42 * s);
        const float hh = 50 * s, lean = hh * 0.2493f, y = 26 * s;
        const float slide = (1 - EaseOut(k)) * (wt + wm + 40 * s);
        const float x0 = -slide;
        RoundRect({ x0 + 4 * s, y + 6 * s, wt + wm, hh }, 10 * s, WithAlpha({ 0, 0, 0, 1 }, 0.18f));   // shadow
        Poly4(x0 + wt - 8 * s + lean / 2, y, x0 + wt + wm + lean / 2, y, x0 + wt + wm - lean / 2, y + hh, x0 + wt - 8 * s - lean / 2, y + hh, pal.card);
        FillRect({ x0, y, wt, hh }, pal.accent);
        Text(titulo, x0 + 30 * s, y + (hh - ts) / 2 - 1 * s, ts, pal.onHeader, 0, F_Title);
        Text(gToast, x0 + wt + 12 * s, y + (hh - ms) / 2 - 1 * s, Fit(gToast, ms, wm - 30 * s), pal.text, 0, F_Bold);
    }
    (void)th;
}

// ---------------------------------------------------------------------------
// input
// ---------------------------------------------------------------------------
// (0.5) the arrows move to the nearest selectable thing in that direction (grids of cards, two columns of rows);
// up / down with nothing there: the previous / next one in the list
static int NavMove(const std::vector<MenuItem>& items, int dx, int dy)
{
    const int n = (int)items.size(), cur = gMenu.sel;
    if (cur < 0 || cur >= n || (int)gMenu.navRects.size() != n || gMenu.navRects[cur].w <= 0)
        return dy ? NextSelectable(items, cur, dy) : cur;
    const Rect& a = gMenu.navRects[cur];
    const float ax = a.x + a.w / 2, ay = a.y + a.h / 2;
    int best = -1;
    float bestScore = 1e30f;
    for (int i = 0; i < n; i++)
    {
        if (i == cur || (items[i].header && !items[i].activate) || gMenu.navRects[i].w <= 0) continue;
        const Rect& b = gMenu.navRects[i];
        const float bx = b.x + b.w / 2, by = b.y + b.h / 2;
        float score;
        if (dy)
        {
            const float d = (by - ay) * dy;
            if (d < std::min(a.h, b.h) * 0.5f) continue;   // not below / above
            const float ov = std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x);   // shared width: same column
            score = d + (ov > 0 ? 0.f : std::fabs(bx - ax) * 2.f);
        }
        else
        {
            const float d = (bx - ax) * dx;
            if (d < 1 || std::fabs(by - ay) > std::max(a.h, b.h) * 0.6f) continue;   // only on the same line
            score = d;
        }
        if (score < bestScore) { bestScore = score; best = i; }
    }
    if (best >= 0) return best;
    return dy ? NextSelectable(items, cur, dy) : cur;
}

// (0.5) the selected setting back to its default (the "Padrão" of the description): through its list, or step by step
// until it shows the default (it stops when the value stops changing or comes back to where it was)
static void VoltaPadrao()
{
    auto items = VisibleItems(gMenu.page);
    if (gMenu.sel >= (int)items.size()) return;
    MenuItem m = items[gMenu.sel];
    if (m.limpa) { m.limpa(); return; }
    if (!m.change || m.def.empty() || m.value == m.def) return;
    if (!m.opts.empty())
        for (int k = 0; k < (int)m.opts.size(); k++)
            if (m.opts[k] == m.def) { ApplyOpt(m, k); Toast(SemTecla(m.label) + ": " + m.def); return; }
    const std::string label = m.label, start = m.value;
    auto valor = [&] { for (const MenuItem& x : VisibleItems(gMenu.page)) if (x.label == label) return x.value; return std::string(); };
    for (int dir : { -1, 1 })
    {
        std::string last = valor();
        for (int k = 0; k < 400; k++)
        {
            for (MenuItem& x : VisibleItems(gMenu.page)) if (x.label == label) { x.change(dir); break; }
            const std::string v = valor();
            if (v == m.def) { ApplyLive(); Toast(SemTecla(label) + ": " + m.def); return; }
            if (v == last || v == start) break;   // (clamped, or round)
            last = v;
        }
        // back to where it was before trying the other way
        for (int k = 0; k < 400 && valor() != start; k++)
            for (MenuItem& x : VisibleItems(gMenu.page)) if (x.label == label) { x.change(-dir); break; }
    }
    ApplyLive();
}

static void MenuKey(SDL_Scancode sc)
{
    auto items = VisibleItems(gMenu.page);
    if (gMenu.waitCombo >= 0) { gMenu.waitCombo = -1; gMenu.combo = 0; return; }
    if (gMenu.waitPad >= 0) { gMenu.waitPad = -1; return; }   // waiting for a controller button: a key cancels
    if (gMenu.waitKey >= 0)
    {
        // (22/12, Astra F05) the key swaps places with whoever had it (another 3DS button, a shortcut); F1 is the menu's
        if (sc == SDL_SCANCODE_F1) Toast(T("Enter e depois a tecla (Esc cancela). Esc e F1 sempre abrem o menu", "Enter, then the key (Esc cancels). Esc and F1 always open the menu"), 4000);
        else if (sc != SDL_SCANCODE_ESCAPE)
        {
            const int b = gMenu.waitKey, velha = gCfg.keys[b], outro = BotaoNaTecla(sc), h = HotNaTecla(sc);
            if (outro >= 0 && outro != b) gCfg.keys[outro] = velha;
            gCfg.keys[b] = sc;
            if (h >= 0 && velha != sc)
            {
                gCfg.hot[h] = BotaoNaTecla(velha) < 0 && velha != SDL_SCANCODE_F1 ? velha : 0;
                Toast(HotNome(h) + ": " + (gCfg.hot[h] ? HotName(h) : std::string("-")), 4000);
            }
            ApplyLive();
        }
        gMenu.waitKey = -1;
        return;
    }
    if (gMenu.waitTecla >= 0)   // (20/12) an editor / photo mode key: Esc cancels; a key already used in the same mode swaps
    {
        if (sc != SDL_SCANCODE_ESCAPE)
        {
            const int t = gMenu.waitTecla, ini = t < TF_Frente ? 0 : TF_Frente, fim = t < TF_Frente ? TF_Frente : T_Count;
            for (int o = ini; o < fim; o++) if (o != t && gCfg.tecla[o] == sc) gCfg.tecla[o] = gCfg.tecla[t];
            gCfg.tecla[t] = sc;
            SaveConfig();
        }
        gMenu.waitTecla = -1;
        return;
    }
    if (gMenu.waitHot >= 0)
    {
        // (Esc cancels; F1 stays the menu key)
        if (sc != SDL_SCANCODE_ESCAPE && sc != SDL_SCANCODE_F1)
        {
            for (int h = 0; h < H_Count; h++) if (h != gMenu.waitHot && gCfg.hot[h] == sc) gCfg.hot[h] = gCfg.hot[gMenu.waitHot];   // (swap)
            const int velho = gCfg.hot[gMenu.waitHot], b = BotaoNaTecla(sc);
            gCfg.hot[gMenu.waitHot] = sc;
            if (b >= 0 && velho != sc)   // (22/12, Astra F05) a 3DS button had it: it gets the shortcut's old key
            {
                gCfg.keys[b] = HotNaTecla(velho) < 0 ? velho : 0;
                Toast("3DS " + BtnName(b) + ": " + (gCfg.keys[b] ? NomeTecla(gCfg.keys[b]) : "-"), 4000);
            }
            ApplyLive();
        }
        gMenu.waitHot = -1;
        return;
    }
    if (gMenu.popup >= 0 && gMenu.popup < (int)items.size() && !items[gMenu.popup].opts.empty())
    {
        MenuItem& pm = items[gMenu.popup];
        const int count = (int)pm.opts.size();
        switch (sc)
        {
        case SDL_SCANCODE_UP: gMenu.popSel = (gMenu.popSel - 1 + count) % count; break;
        case SDL_SCANCODE_DOWN: gMenu.popSel = (gMenu.popSel + 1) % count; break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE:
            ApplyOpt(pm, gMenu.popSel);
            gMenu.popup = -1;
            break;
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_F1: case SDL_SCANCODE_BACKSPACE: gMenu.popup = -1; break;
        default: break;
        }
        return;
    }
    gMenu.popup = -1;
    const bool temSel = gMenu.sel < (int)items.size();
    switch (sc)
    {
    case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_F1: case SDL_SCANCODE_BACKSPACE:
        if (gMenu.sub >= 0 && sc != SDL_SCANCODE_F1) SubVolta();   // (0.5) out of a group first
        else if (sc != SDL_SCANCODE_BACKSPACE) gMenu.open = false;
        break;
    case SDL_SCANCODE_DELETE: VoltaPadrao(); break;   // (0.5) the default back
    case SDL_SCANCODE_UP: gMenu.sel = NavMove(items, 0, -1); break;
    case SDL_SCANCODE_DOWN: gMenu.sel = NavMove(items, 0, 1); break;
    case SDL_SCANCODE_LEFT:
        if (temSel && items[gMenu.sel].change) MenuChange(items[gMenu.sel], -1);
        else gMenu.sel = NavMove(items, -1, 0);
        break;
    case SDL_SCANCODE_RIGHT:
        if (temSel && items[gMenu.sel].change) MenuChange(items[gMenu.sel], 1);
        else gMenu.sel = NavMove(items, 1, 0);
        break;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE:
        if (temSel)
        {
            MenuItem& m = items[gMenu.sel];
            if (IsToggle(m)) MenuChange(m, 1);   // (0.5) a switch flips at once
            else if (!m.opts.empty() && m.change) OpenPopup(gMenu.sel, m);
            else MenuActivate(m);
        }
        break;
    case SDL_SCANCODE_Q: case SDL_SCANCODE_PAGEUP: SetPage((gMenu.page - 1 + P_Count) % P_Count); break;
    case SDL_SCANCODE_E: case SDL_SCANCODE_PAGEDOWN: case SDL_SCANCODE_TAB: SetPage((gMenu.page + 1) % P_Count); break;
    default: break;
    }
}

// (0.5) a bar dragged with the mouse (or clicked on): the setting goes to the step closest to the mouse along its track
static void ArrastaBarra(float x)
{
    if (gMenu.arrasto < 0 || gMenu.arrasto >= (int)gMenu.barRects.size()) return;
    const Rect b = gMenu.barRects[gMenu.arrasto];
    if (b.w <= 0) return;
    const float alvo = std::clamp((x - b.x) / b.w, 0.f, 1.f);
    auto acha = [&](std::vector<MenuItem>& items) -> MenuItem* {
        for (MenuItem& m : items) if (m.label == gMenu.arrastoLabel && m.change && m.bar >= 0) return &m;
        return nullptr;
    };
    bool mudou = false;
    for (int k = 0; k < 200; k++)
    {
        auto items = VisibleItems(gMenu.page);
        MenuItem* m = acha(items);
        if (!m) break;
        const float f = m->bar;
        if (std::fabs(alvo - f) < 1e-4f) break;
        const int dir = alvo > f ? 1 : -1;
        m->change(dir);
        auto depois = VisibleItems(gMenu.page);
        MenuItem* m2 = acha(depois);
        if (!m2) break;
        if (std::fabs(alvo - m2->bar) >= std::fabs(alvo - f) - 1e-5f)   // (no closer: one step back, and stop)
        {
            if (std::fabs(m2->bar - f) > 1e-5f) m2->change(-dir);
            break;
        }
        mudou = true;
    }
    if (mudou) ApplyLive();
}

static void MenuClick(float x, float y, int wheel)
{
    if (gMenu.popup >= 0)
    {
        auto items = VisibleItems(gMenu.page);
        if (gMenu.popup >= (int)items.size()) { gMenu.popup = -1; return; }
        if (wheel)
        {
            const int count = (int)items[gMenu.popup].opts.size();
            gMenu.popSel = std::clamp(gMenu.popSel - wheel, 0, std::max(0, count - 1));
            return;
        }
        for (int k = 0; k < (int)gMenu.popRects.size(); k++)
            if (gMenu.popRects[k].Contains(x, y)) { ApplyOpt(items[gMenu.popup], k); break; }
        gMenu.popup = -1;   // a click anywhere closes it (on a choice: after choosing it)
        return;
    }
    if (wheel)
    {
        auto items = VisibleItems(gMenu.page);
        for (int k = 0; k < std::abs(wheel); k++)
        {
            int next = NextSelectable(items, gMenu.sel, wheel > 0 ? -1 : 1);
            if ((wheel > 0) != (next < gMenu.sel)) break;   // no wrapping with the wheel
            gMenu.sel = next;
        }
        return;
    }
    if (gMenu.btnRects[0].Contains(x, y)) { gMenu.open = false; return; }   // Continue
    if (gMenu.btnRects[1].Contains(x, y)) { gRunning = false; return; }      // Quit game
    for (int p = 0; p < (int)gMenu.tabRects.size(); p++)
        if (gMenu.tabRects[p].Contains(x, y)) { SetPage(p); return; }
    auto items = VisibleItems(gMenu.page);
    // (0.5) a bar: grabbed (a generous strip around its track); it follows the mouse until the button is let go
    for (int i = 0; i < (int)gMenu.barRects.size() && i < (int)items.size(); i++)
    {
        const Rect& b = gMenu.barRects[i];
        if (b.w <= 0) continue;
        const float pad = std::max(10.f, b.h * 2.f);
        if (x >= b.x - 8 && x <= b.x + b.w + 8 && y >= b.y - pad && y <= b.y + b.h + pad)
        {
            gMenu.sel = i;
            gMenu.arrasto = i;
            gMenu.arrastoLabel = items[i].label;
            ArrastaBarra(x);
            return;
        }
    }
    for (int i = 0; i < (int)gMenu.itemRects.size() && i < (int)items.size(); i++)
        if (gMenu.itemRects[i].Contains(x, y))
        {
            gMenu.sel = i;
            if (items[i].header) return;
            if (IsToggle(items[i])) { MenuChange(items[i], 1); return; }   // (0.5) a switch: anywhere on its row
            // (0.5) a setting with "‹ value ›": a click on its name only selects it (it used to count as "next", so a
            // click on the left of the row went up). On the value: a number goes down on its left half and up on its
            // right half; a list: ‹ back, › forward, the value in the middle opens the list
            const Rect& lb = gMenu.leftRects[i];
            const Rect& rb = gMenu.rightRects[i];
            if (items[i].change && lb.w > 0 && rb.w > 0)
            {
                const float v0 = lb.x, v1 = rb.x + rb.w, slack = (v1 - v0) * 0.25f + 12.f;
                if (x < v0 - slack) return;   // the name: selected, nothing changes
                if (items[i].opts.empty()) { MenuChange(items[i], x < (v0 + v1) / 2 ? -1 : 1); return; }
                if (x < lb.x + lb.w) { MenuChange(items[i], -1); return; }
                if (x >= rb.x) { MenuChange(items[i], 1); return; }
                OpenPopup(i, items[i]);
                return;
            }
            if (lb.Contains(x, y)) { MenuChange(items[i], -1); return; }
            if (rb.Contains(x, y)) { MenuChange(items[i], 1); return; }
            if (items[i].change && (gMenu.valueRects[i].Contains(x, y) || !items[i].activate))
            {
                if (!items[i].opts.empty()) OpenPopup(i, items[i]);   // a list: the dropdown with its choices
                else MenuChange(items[i], 1);
                return;
            }
            if (items[i].activate) MenuActivate(items[i]);
            return;
        }
}

static void OpenMenu()
{
#ifdef PORTE_SEM_MENU
    return;   // no menu for now
#endif
    gMenu.open = true;
    gMenu.sub = -1;
    gMenu.arrasto = -1;
    gMenuDiscoGen++;   // (what changed on the disk while the game ran: read again)
    gMenu.scrollY = 0;
    if (const char* p = getenv("PORTE_MENUPAGE")) { gMenu.page = std::clamp(atoi(p), 0, P_Count - 1); gMenu.sel = 0; }   // testing aid
    if (const char* p = getenv("PORTE_MENUSUB")) gMenu.sub = atoi(p);                                                  // testing aid
    if (const char* p = getenv("PORTE_MENUSEL")) gMenu.sel = atoi(p);                                                  // testing aid
    gMenu.waitKey = -1;
    gMenu.waitHot = -1;
    gMenu.waitTecla = -1;
    gMenu.waitPad = -1;
    gMenu.waitCombo = -1;
    gMenu.combo = 0;
    gMenu.popup = -1;
    gMenu.openT = NowSec();
    gMenu.selInit = false;
    SoltaTudo();
}

// game controller -> the keys bound to the 3DS buttons (so remapping covers both)

// a controller was opened: its sensors on (when it has them)
static void PadSensores()
{
    const Uint16 pv = gPad ? SDL_GameControllerGetVendor(gPad) : 0, pp = gPad ? SDL_GameControllerGetProduct(gPad) : 0;
    gPadSteam = pv == 0x28DE && pp >= 0x1302 && pp <= 0x1305;   // (by cable, Bluetooth and the two adapters)
    PorteMotion::temSensor = gPad && SDL_GameControllerHasSensor(gPad, SDL_SENSOR_GYRO) && SDL_GameControllerHasSensor(gPad, SDL_SENSOR_ACCEL);
    if (PorteMotion::temSensor)
    {
        // (04/12, v0.3, Astra 6ª #43) a sensor that does not turn on is not announced as working
        const bool okG = SDL_GameControllerSetSensorEnabled(gPad, SDL_SENSOR_GYRO, SDL_TRUE) == 0;
        const bool okA = SDL_GameControllerSetSensorEnabled(gPad, SDL_SENSOR_ACCEL, SDL_TRUE) == 0;
        if (!okG || !okA)
        {
            fprintf(stderr, "giroscópio: o controle declara o sensor, mas ele não ligou (%s)\n", SDL_GetError());
            PorteMotion::temSensor = false;
        }
    }
    fprintf(stderr, "giroscópio: controle %s %s\n", gPad && SDL_GameControllerName(gPad) ? SDL_GameControllerName(gPad) : "?",
            PorteMotion::temSensor ? "TEM sensor de movimento" : "sem sensor de movimento");
    LOG_INFO(Frontend, "porte: giroscópio: controle {} {}", gPad && SDL_GameControllerName(gPad) ? SDL_GameControllerName(gPad) : "?",
             PorteMotion::temSensor ? "tem sensor de movimento" : "sem sensor");
    // (06/12) sem aviso na tela ao conectar (o usuário pediu): o menu Controles > Giroscópio já mostra "(encontrado)"
}

// every loop: the motion the game reads. Sensor: the controller's gyro / accelerometer turned into 3DS axes (the same
// conversion as Azahar's own SDL input). Right stick: the stick tilts the 3DS up to 45 degrees (like Azahar's mouse
// motion emulation). Nothing: lying still (gravity straight down, no rotation)
static void MotionUpdate()
{
    Common::Vec3<float> a { 0.f, -1.f, 0.f }, g { 0.f, 0.f, 0.f };
    static Common::Quaternion<float> oldQ { { 0.f, 0.f, 0.f }, 1.f };
    static Uint64 oldT = 0;
    const Uint64 now = SDL_GetTicks64();
    const float dt = oldT ? std::clamp((now - oldT) / 1000.f, 0.001f, 0.1f) : 0.016f;
    oldT = now;
    const bool menu = gMenu.open;
    // (04/12, v0.3, Astra 6ª #44) the stick's reference starts again after the menu, a mode change or another controller:
    // the stick moved in the menu no longer turns into one huge rotation in the first frame back
    static int oldMode = -1;
    static SDL_GameController* oldPad = nullptr;
    static bool oldMenu = false;
    const bool resetQ = oldMode != gCfg.gyro || oldPad != gPad || (oldMenu && !menu);
    oldMode = gCfg.gyro; oldPad = gPad; oldMenu = menu;
    if (gCfg.gyro == 0 && gPad && PorteMotion::temSensor && !menu)
    {
        float ac[3], gy[3];
        if (SDL_GameControllerGetSensorData(gPad, SDL_SENSOR_ACCEL, ac, 3) == 0 && SDL_GameControllerGetSensorData(gPad, SDL_SENSOR_GYRO, gy, 3) == 0)
        {
            const float rad = 180.f / Common::PI;
            a = { ac[0] / SDL_STANDARD_GRAVITY, -ac[1] / SDL_STANDARD_GRAVITY, ac[2] / SDL_STANDARD_GRAVITY };
            g = { -gy[0] * rad, gy[1] * rad, -gy[2] * rad };
        }
    }
    else if (gCfg.gyro == 1 && gPad && !menu)
    {
        float x = SDL_GameControllerGetAxis(gPad, SDL_CONTROLLER_AXIS_RIGHTX) / 32767.f, y = SDL_GameControllerGetAxis(gPad, SDL_CONTROLLER_AXIS_RIGHTY) / 32767.f;
        float len = std::sqrt(x * x + y * y);
        Common::Quaternion<float> q { { 0.f, 0.f, 0.f }, 1.f };
        if (len > 0.15f)
        {
            x /= len;
            y /= len;
            const float ang = std::min((len - 0.15f) / 0.85f, 1.f) * Common::PI / 4.f;   // up to 45 degrees
            q = Common::MakeQuaternion(Common::MakeVec(-y, 0.f, x), ang);
        }
        if (resetQ) oldQ = q;   // (the first sample after a reset: no rotation)
        const auto inv = q.Inverse();
        auto rate = ((q - oldQ) * inv).xyz * 2.f;
        rate *= 1.f / dt / Common::PI * 180.f;
        a = Common::QuaternionRotate(inv, Common::MakeVec(0.f, -1.f, 0.f));
        g = Common::QuaternionRotate(inv, rate);
        oldQ = q;
    }
    std::lock_guard<std::mutex> l(PorteMotion::m);
    PorteMotion::accel = a;
    PorteMotion::gyro = g;
}
static void StopPhoto();
static u32 gComboMudo = 0;   // (24/12) the controller buttons held and taken by a shortcut (ComboDesce)
// Modo foto with a controller: left stick moves, right stick looks, LT / RT down / up, LB / RB zoom, Y interface, B leaves
// (the screenshot is the controller button mapped to it? no: F12 / the keyboard shortcut)
static void PhotoPad(float dt, float speed, float turn, float mv[3])
{
    if (!gPad) return;
    auto ax = [](SDL_GameControllerAxis a) {
        const float v = SDL_GameControllerGetAxis(gPad, a) / 32767.f;
        return std::fabs(v) < 0.18f ? 0.f : v;
    };
    mv[0] += ax(SDL_CONTROLLER_AXIS_LEFTX) * speed;
    mv[2] += ax(SDL_CONTROLLER_AXIS_LEFTY) * speed;
    mv[1] += (ax(SDL_CONTROLLER_AXIS_TRIGGERRIGHT) - ax(SDL_CONTROLLER_AXIS_TRIGGERLEFT)) * speed;
    gPhoto.yaw -= ax(SDL_CONTROLLER_AXIS_RIGHTX) * turn * 1.5f;
    gPhoto.pitch = std::clamp(gPhoto.pitch - ax(SDL_CONTROLLER_AXIS_RIGHTY) * turn * 1.5f, -1.5f, 1.5f);
    if (SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) gPhoto.zoom = std::min(6.f, gPhoto.zoom * (1 + dt));
    if (SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) gPhoto.zoom = std::max(0.5f, gPhoto.zoom / (1 + dt));
    static bool yWas = false, bWas = false, aWas = true;
    const bool y = SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_Y), b = SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_B);
    const bool a = SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_A);   // (0.5) the picture from the controller too
    const auto livre = [](int c) { return !(gComboMudo & PadBit(c)); };   // (24/12: LT + B that opened it does not close it)
    if (!livre(SDL_CONTROLLER_BUTTON_Y)) yWas = true;
    if (!livre(SDL_CONTROLLER_BUTTON_B)) bWas = true;
    if (!livre(SDL_CONTROLLER_BUTTON_A)) aWas = true;
    if (y && !yWas) gPhoto.hideHud = !gPhoto.hideHud;
    if (b && !bWas) StopPhoto();
    if (a && !aWas) RequestShot(ShotPath());
    yWas = y; bWas = b; aWas = a;
}
static void EspiarAtualiza() { const bool q = gEspiarTecla || gPeekLt; if (q != gEspiar) { gEspiar = q; TelaUnicaAplica(); } }
#include "entrada_log.h"   // (23/12) what the player tries, for the advanced log
// (23/12, Astra F3) the controller and the keyboard press the same keys of the game: a key is only let go when neither holds it
static bool gTeclaHeld[SDL_NUM_SCANCODES] = {};   // held on the real keyboard, and given to the game
static bool PadSegura(int sc) { for (int b = 0; b < B_Count; b++) if (gPadHeld[b] && gCfg.keys[b] == sc) return true; return false; }
static void PadSet(int b, bool down)
{
    if (gMenu.open && down) return;   // (0.5, Astra F3) not marked as held: the stick still held presses once the menu closes
    if (gPadHeld[b] == down) return;
    gPadHeld[b] = down;
    if (down) EntradaLog::Botao(b, true);
    if (down) InputCommon::GetKeyboard()->PressKey(gCfg.keys[b]);
    else if (const int sc = gCfg.keys[b]; !PadSegura(sc) && !(sc >= 0 && sc < SDL_NUM_SCANCODES && gTeclaHeld[sc])) InputCommon::GetKeyboard()->ReleaseKey(sc);
}
// remapping: the controller button 'code' goes to the 3DS button waiting for it
// (a 3DS button that had it before gets the old one, so no two share a button)
static void PadAssign(int code)
{
    const int b = gMenu.waitPad;
    gMenu.waitPad = -1;
    if (b < 0 || b >= kPadBtns) return;
    for (int i = 0; i < B_Count; i++) PadSet(i, false);
    for (int i = 0; i < kPadBtns; i++)
        if (i != b && gCfg.pad[i] == code) gCfg.pad[i] = gCfg.pad[b];
    gCfg.pad[b] = code;
    SaveConfig();
}
// (24/12, discussion #39) the shortcuts on the controller: any button or buttons pressed together, in any order. When the last one
// goes down the shortcut runs and none of them is the game's until let go. (24/12, the owner: a shortcut's button must not act in the
// game) a button of a combination waits a moment (gEspera): the other one comes = only the shortcut; let go = the game gets a tap; still
// alone after kEsperaMs = it is the game's (B held to run). LT / RT in any shortcut are only the shortcuts' (no peek, no touch)
static bool HotAcao(SDL_Scancode sc, bool repeat);
static const char* const kHotLog[H_Count] = { "salvar estado", "carregar estado", "disposição", "inverter telas", "FPS", "tela cheia", "captura", "acelerar", "modo foto", "voltar no tempo", "espiar" };
static u32 gPadReal = 0, gComboSegura = 0;   // held now; the ones that keep gComboHot on (gComboMudo: taken by a shortcut)
static int gComboHot = -1;   // the shortcut that lasts while held (fast-forward, peek)
constexpr Uint64 kEsperaMs = 300;
static u32 gEspera = 0, gToqueBt = 0;               // waiting for the rest of a combination; tapped, let go when gEsperaT comes
static Uint64 gEsperaT[SDL_CONTROLLER_BUTTON_MAX] = {}, gToqueBtT[SDL_CONTROLLER_BUTTON_MAX] = {};
static void PadButton(int code, bool down);
static bool ComboUsa(int code) { for (int h = 0; h < H_Count; h++) if (gCfg.hotPad[h] & PadBit(code)) return true; return false; }
static void ComboFim(u32 soltos)
{
    if (gComboHot < 0 || !(gComboSegura & soltos)) return;
    if (gComboHot == H_Turbo && !gCfg.turboToggle) { gTurbo = false; ApplyTurbo(); }
    if (gComboHot == H_Espiar && gEspiarTecla) { gEspiarTecla = false; EspiarAtualiza(); }
    gComboHot = -1;
}
static bool ComboDesce(int code)   // true = it completed a shortcut: not for the game
{
    gPadReal |= PadBit(code);
    if (gMenu.open) return false;
    int h = -1, n = 0;   // (the one with more buttons wins: LT + A + B over LT + A)
    for (int k = 0; k < H_Count; k++)
        if (const u32 m = gCfg.hotPad[k]; (m & PadBit(code)) && (m & gPadReal) == m && __builtin_popcount(m) > n && (k != H_Rewind || PORTE_REWIND_HABILITADO))
            { h = k; n = __builtin_popcount(m); }
    if (h < 0 || (gPhoto.on && h != H_Photo && h != H_Shot)) return false;   // (the photo mode has its own buttons)
    const u32 m = gCfg.hotPad[h];
    ComboFim(~0u);
    gComboMudo |= m;
    gEspera &= ~m;
    for (int b = 0; b < kPadBtns; b++) if (PadBit(gCfg.pad[b]) & m) PadSet(b, false);
    if (h == H_Turbo || h == H_Espiar) { gComboHot = h; gComboSegura = m; }
    PorteLog::Line("atalho pelo controle: %s", kHotLog[h]);
    HotAcao((SDL_Scancode)kDefaultHot[h], false);
    return true;
}
// a button of a combination with more than one goes down alone: true = it waits (ComboTick / ComboSoltou decide)
static bool ComboEspera(int code)
{
    if (code < 0 || code >= SDL_CONTROLLER_BUTTON_MAX || gPhoto.on) return false;
    bool usa = false;
    for (int h = 0; h < H_Count; h++) usa |= (gCfg.hotPad[h] & PadBit(code)) && __builtin_popcount(gCfg.hotPad[h]) > 1;
    if (!usa) return false;
    gEspera |= PadBit(code);
    gEsperaT[code] = SDL_GetTicks64();
    return true;
}
static bool ComboSoltou(int code)   // let go while it waited: a tap for the game (long enough for it to see)
{
    if (!(gEspera & PadBit(code))) return false;
    gEspera &= ~PadBit(code);
    PadButton(code, true);
    gToqueBt |= PadBit(code);
    gToqueBtT[code] = SDL_GetTicks64() + 80;
    return true;
}
static void ComboTick()   // every pass of the main loop
{
    if (!(gEspera | gToqueBt)) return;
    if (gMenu.open) gEspera = 0;
    const Uint64 now = SDL_GetTicks64();
    for (int c = 0; c < SDL_CONTROLLER_BUTTON_MAX; c++)
    {
        if ((gToqueBt & PadBit(c)) && now >= gToqueBtT[c]) { gToqueBt &= ~PadBit(c); PadButton(c, false); }
        if ((gEspera & PadBit(c)) && now - gEsperaT[c] >= kEsperaMs) { gEspera &= ~PadBit(c); gToqueBt &= ~PadBit(c); PadButton(c, true); }
    }
}
static void ComboSobe(int code)
{
    gEspera &= ~PadBit(code);
    gPadReal &= ~PadBit(code);
    gComboMudo &= ~PadBit(code);
    ComboFim(PadBit(code));
}
static void ComboZera() { ComboFim(~0u); gPadReal = gComboMudo = gEspera = gToqueBt = 0; }
// the menu waits for the buttons of a shortcut: all the ones pressed until the first of them is let go
static void ComboCaptura(int code, bool down)
{
    const u32 bit = PadBit(code);
    if (down)
    {
        if (!gMenu.combo && (code == SDL_CONTROLLER_BUTTON_GUIDE || code == SDL_CONTROLLER_BUTTON_RIGHTSTICK))   // (pressed first in the game, they open the menu)
            Toast(T("Esse botão abre o menu: escolha outro", "That button opens the menu: choose another one"), 4000);
        else if (__builtin_popcount(gMenu.combo) < 4) gMenu.combo |= bit;
        return;
    }
    if (!(gMenu.combo & bit)) return;   // (the button that chose the line, let go now)
    const int h = gMenu.waitCombo;
    const u32 m = gMenu.combo;
    gMenu.waitCombo = -1;
    gMenu.combo = 0;
    for (int o = 0; o < H_Count; o++) if (o != h && gCfg.hotPad[o] == m) gCfg.hotPad[o] = gCfg.hotPad[h];   // (swap)
    gCfg.hotPad[h] = m;
    SaveConfig();
    for (int b = 0; b < kPadBtns; b++)
        if (PadBit(gCfg.pad[b]) == m && b != B_ZL && b != B_ZR)
            { Toast(T("Esse botão sozinho não vai mais para o jogo: agora é só do atalho", "That button alone no longer goes to the game: it is only the shortcut's now"), 6000); break; }
}
// (16/12, v0.8) Tela única pelo controle: segurar LT espia a tela de baixo; o analógico direito move um cursor sobre a
// tela de baixo (quando ela está à vista) e RT encosta o "dedo" (segurar = arrastar). Para quem não tem o touchpad do
// controle de PlayStation nem mouse à mão. LT / RT só fazem isso se não estiverem mapeados para outro botão do 3DS
// além de ZL / ZR (que estes jogos não usam); com o giroscópio no analógico direito, o cursor fica desligado
static bool CursorPadTick(bool ltNow, bool rtNow, bool rtNew, float dz);   // (after the touch functions; true = RT is the touch)
static void PollPadSticks()
{
    // (test) PORTE_TESTE_ANALOGICO=<angle, 0 = right, 90 = up>,<strength 0-1>[,<from s>]: the stick held there, whatever the controller does
    if (static const char* const teste = getenv("PORTE_TESTE_ANALOGICO"); teste)
    {
        float g = 0, f = 0, de = 0;
        sscanf(teste, "%f,%f,%f", &g, &f, &de);
        if (gMenu.open || gPhoto.on || SDL_GetTicks64() < de * 1000) PorteAnalogico::Solta();
        else if (f < 0) { PorteAnalogico::x = -f * std::cos(g * 0.01745329f); PorteAnalogico::y = -f * std::sin(g * 0.01745329f); }   // (negative: straight to the game, no dead zone)
        else PorteAnalogico::Poe(f * std::cos(g * 0.01745329f), -f * std::sin(g * 0.01745329f), gCfg.deadzone / 100.f);
        return;
    }
    if (!gPad) { PorteAnalogico::Solta(); return; }
    const float lx = SDL_GameControllerGetAxis(gPad, SDL_CONTROLLER_AXIS_LEFTX) / 32767.f;
    const float ly = SDL_GameControllerGetAxis(gPad, SDL_CONTROLLER_AXIS_LEFTY) / 32767.f;
    const float lt = SDL_GameControllerGetAxis(gPad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) / 32767.f;
    const float rt = SDL_GameControllerGetAxis(gPad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) / 32767.f;
    static bool ltWas = false, rtWas = false;   // triggers pressed in the last poll (remapping needs a new press)
    const bool ltNow = lt > 0.5f, rtNow = rt > 0.5f;
    const bool ltNew = ltNow && !ltWas, rtNew = rtNow && !rtWas;
    ltWas = ltNow;
    rtWas = rtNow;
    for (int c = 0; c < SDL_CONTROLLER_BUTTON_MAX; c++)   // (let go while another page had the events)
        if ((gPadReal & PadBit(c)) && !SDL_GameControllerGetButton(gPad, (SDL_GameControllerButton)c)) ComboSobe(c);
    bool jogo[2], novo[2];   // LT / RT as the game (and the single screen) see them: not while a shortcut has them
    static bool jogoWas[2] = {};
    for (int k = 0; k < 2; k++)
    {
        const int c = k ? kPadRT : kPadLT;
        const bool agora = k ? rtNow : ltNow, desceu = k ? rtNew : ltNew;
        if (gMenu.open && gMenu.waitCombo >= 0) { if (desceu || !agora) ComboCaptura(c, desceu); }
        else if (desceu) ComboDesce(c);
        if (desceu) PorteLog::Line("controle: %s", k ? "RT" : "LT");
        if (!agora && (gPadReal & PadBit(c))) { ComboSobe(c); PorteLog::Line("controle: %s solto", k ? "RT" : "LT"); }
        jogo[k] = agora && !ComboUsa(c);
        novo[k] = jogo[k] && !jogoWas[k];
        jogoWas[k] = jogo[k];
    }
    if (gMenu.open)
    {
        PorteAnalogico::Solta();
        if (gMenu.waitPad >= 0 && (ltNew || rtNew)) PadAssign(ltNew ? kPadLT : kPadRT);
        return;
    }
    EntradaLog::Analogico(lx, ly);
    const float dz = gCfg.deadzone / 100.f;   // Controles > Zona morta
    const bool parado = PorteAnalogico::x == 0.f && PorteAnalogico::y == 0.f;
    if (gPhoto.on) PorteAnalogico::Solta(); else PorteAnalogico::Poe(lx, ly, dz);   // (photo mode: the stick is the camera)
    if (parado && (PorteAnalogico::x != 0.f || PorteAnalogico::y != 0.f))   // (the log counts the times the stick was used)
        EntradaLog::Botao(std::fabs(lx) > std::fabs(ly) ? (lx < 0 ? B_CLeft : B_CRight) : (ly < 0 ? B_CUp : B_CDown), true);
    // (16/12, v0.8) LT = espiar (Tela única), RT = toque do cursor: only when not mapped to another 3DS button
    auto outro = [](int code, int menos) { for (int b = 0; b < kPadBtns; b++) if (b != menos && gCfg.pad[b] == code) return true; return false; };
    const bool ltPeek = gCfg.telaUnica && !outro(kPadLT, B_ZL);
    if (ltPeek)
    {
        if (jogo[0] != gPeekLt) { gPeekLt = jogo[0]; EspiarAtualiza(); }
    }
    else if (gPeekLt) { gPeekLt = false; EspiarAtualiza(); }   // (LT was given to another button, or the single screen turned off, while held)
    const bool rtTouch = !outro(kPadRT, B_ZR) && CursorPadTick(jogo[0], jogo[1], novo[1], dz);
    for (int b = 0; b < kPadBtns; b++)
    {
        if (gCfg.pad[b] == kPadLT && ltPeek) { PadSet(b, false); continue; }
        if (gCfg.pad[b] == kPadRT && rtTouch) { PadSet(b, false); continue; }
        if (gCfg.pad[b] == kPadLT || gCfg.pad[b] == kPadRT) PadSet(b, jogo[gCfg.pad[b] == kPadLT ? 0 : 1]);
    }
}
// (0.5) a touch on the bottom screen lasts at least kToqueMinMs. The mouse events are handled between two emulated
// frames (~16 ms) and the game reads the touch screen at its own pace (30 a second): a quick click (button down and up
// in the same batch, or between two reads of the game) was a touch of zero length and was missed now and then
constexpr Uint64 kToqueMinMs = 80;
struct ToqueMin { Uint64 down = 0, upAt = 0; };
static ToqueMin gToque[2];   // 0 = the main window, 1 = the second window
// (v0.8) the minimap shows only a part of the bottom screen: a point on it becomes the point of the whole screen it shows
// (the core maps the bottom screen's rectangle to the whole touch screen)
static void ToqueNoRecorte(unsigned& x, unsigned& y)
{
    if (!Layout::g_porte_recorte_baixo) return;
    const auto& r = gWindow.GetFramebufferLayout().bottom_screen;
    if (x < r.left || x >= r.right || y < r.top || y >= r.bottom || r.right <= r.left || r.bottom <= r.top) return;
    const float* c = Layout::g_porte_recorte;
    const float u = (float)(x - r.left) / (r.right - r.left), v = (float)(y - r.top) / (r.bottom - r.top);
    x = r.left + (unsigned)((c[0] + u * (c[2] - c[0])) * (r.right - r.left));
    y = r.top + (unsigned)((c[1] + v * (c[3] - c[1])) * (r.bottom - r.top));
}
template <class W> static bool ToqueDesce(W& win, int k, unsigned x, unsigned y)
{
    EntradaLog::gToque++;
    if (k == 0) ToqueNoRecorte(x, y);
    if (gToqueBloqueado && k == 0) return false;   // (v0.8: the minimap is not touchable)
    const bool ok = win.TouchPressed(x, y);
    if (ok) { gToque[k].down = SDL_GetTicks64(); gToque[k].upAt = 0; }
    return ok;
}
template <class W> static void ToqueSobe(W& win, int k)
{
    const Uint64 now = SDL_GetTicks64();
    if (gToque[k].down && now - gToque[k].down < kToqueMinMs) gToque[k].upAt = gToque[k].down + kToqueMinMs;   // (let go later)
    else { win.TouchReleased(); gToque[k].upAt = 0; }
    gToque[k].down = 0;
}
// (16/12, v0.8) the right stick's cursor over the bottom screen; true = RT is the cursor's touch now (not ZR)
static bool CursorPadTick(bool, bool rtNow, bool rtNew, float dz)
{
    const auto& bs = gWindow.GetFramebufferLayout().bottom_screen;
    // (17/12, revisão) only with the Tela única on and outside the photo mode: before, with it off, the right stick showed
    // the cursor and RT stopped being ZR for 4 s
    const bool podeTocar = gCfg.telaUnica && gTelaUnicaAtiva && !gPhoto.on && gPad && gCfg.gyro != 1 && !gToqueBloqueado && Layout::g_porte_ocultar != 1 &&
                           bs.right > bs.left + 8 && bs.bottom > bs.top + 8;
    const Uint64 agora = SDL_GetTicks64();
    static Uint64 ultimo = agora;
    const float dt = std::min(0.1f, (agora - ultimo) / 1000.f);
    ultimo = agora;
    if (!podeTocar)
    {
        if (gCursorPad.down) { ToqueSobe(gWindow, 0); gCursorPad.down = false; }
        gCursorPad.on = false;
        return false;
    }
    const float rx = SDL_GameControllerGetAxis(gPad, SDL_CONTROLLER_AXIS_RIGHTX) / 32767.f;
    const float ry = SDL_GameControllerGetAxis(gPad, SDL_CONTROLLER_AXIS_RIGHTY) / 32767.f;
    const float mag = std::sqrt(rx * rx + ry * ry), zona = std::max(dz, 0.2f);
    const float x0 = (float)bs.left, x1 = (float)bs.right - 1, y0 = (float)bs.top, y1 = (float)bs.bottom - 1;
    if (mag > zona)
    {
        if (!gCursorPad.on) { gCursorPad.on = true; gCursorPad.x = (x0 + x1) / 2; gCursorPad.y = (y0 + y1) / 2; }
        // the whole width in ~0.8 s at full tilt; slow near the centre (precise)
        const float k = std::min(1.f, (mag - zona) / (1.f - zona));
        const float vel = (x1 - x0) / 0.8f * k * k;
        gCursorPad.x = std::clamp(gCursorPad.x + rx / mag * vel * dt, x0, x1);
        gCursorPad.y = std::clamp(gCursorPad.y + ry / mag * vel * dt, y0, y1);
        gCursorPad.lastMove = agora;
        if (gCursorPad.down)
        {
            unsigned tx = (unsigned)gCursorPad.x, ty = (unsigned)gCursorPad.y;
            ToqueNoRecorte(tx, ty);
            gWindow.TouchMoved(tx, ty);
        }
    }
    else if (gCursorPad.on)   // (a cursor that left the screen's rectangle - the layout changed - comes back inside)
    {
        gCursorPad.x = std::clamp(gCursorPad.x, x0, x1);
        gCursorPad.y = std::clamp(gCursorPad.y, y0, y1);
    }
    if (gCursorPad.on && !gCursorPad.down && agora - gCursorPad.lastMove > 4000) gCursorPad.on = false;
    if (!gCursorPad.on && !gCursorPad.down) return false;
    if (rtNew && !gCursorPad.down)
    {
        gCursorPad.down = ToqueDesce(gWindow, 0, (unsigned)gCursorPad.x, (unsigned)gCursorPad.y);
        gCursorPad.lastMove = agora;
    }
    else if (!rtNow && gCursorPad.down) { ToqueSobe(gWindow, 0); gCursorPad.down = false; gCursorPad.lastMove = agora; }
    return true;
}
// the controller went away (unplugged, battery, out of range): everything it held is let go; the search opens it again when it is back
static void PadSaiu()
{
    SDL_GameControllerClose(gPad);
    gPad = nullptr;
    PorteAnalogico::Solta();
    PorteMotion::temSensor = false;
    gPadType = (int)SDL_CONTROLLER_TYPE_UNKNOWN;
    for (int b = 0; b < B_Count; b++) PadSet(b, false);
    ComboZera();
    // (22/12) LT / RT held when it went away: the bottom screen was left on view, the touch down
    if (gPeekLt) { gPeekLt = false; EspiarAtualiza(); }
    if (gCursorPad.down) ToqueSobe(gWindow, 0);
    gCursorPad.on = gCursorPad.down = false;
}
// every pass of the main loop: the touches that waited for their minimum length end now
static void ToquesPendentes()
{
    const Uint64 now = SDL_GetTicks64();
    if (gToque[0].upAt && now >= gToque[0].upAt) { gWindow.TouchReleased(); gToque[0].upAt = 0; }
    if (gToque[1].upAt && now >= gToque[1].upAt) { if (Window2Shown()) gWindow2.TouchReleased(); gToque[1].upAt = 0; }
}
static void SoltaTudo()
{
    InputCommon::GetKeyboard()->ReleaseAllKeys();
    gWindow.TouchReleased();
    if (Window2Shown()) gWindow2.TouchReleased();
    gToque[0] = gToque[1] = ToqueMin {};
    std::fill(std::begin(gPadHeld), std::end(gPadHeld), false);
    std::fill(std::begin(gTeclaHeld), std::end(gTeclaHeld), false);
}
// controller button pressed / released in the game: every 3DS button on it
static void PadButton(int code, bool down)
{
    for (int b = 0; b < kPadBtns; b++)
        if (gCfg.pad[b] == code) PadSet(b, down);
}
static void PadMenuButton(int b)
{
    switch (b)
    {
    case SDL_CONTROLLER_BUTTON_DPAD_UP: MenuKey(SDL_SCANCODE_UP); break;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: MenuKey(SDL_SCANCODE_DOWN); break;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: MenuKey(SDL_SCANCODE_LEFT); break;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: MenuKey(SDL_SCANCODE_RIGHT); break;
    case SDL_CONTROLLER_BUTTON_B: MenuKey(SDL_SCANCODE_RETURN); break;   // 3DS A position confirms
    case SDL_CONTROLLER_BUTTON_A: MenuKey(SDL_SCANCODE_ESCAPE); break;   // (0.5) back: out of a group first, then the game
    case SDL_CONTROLLER_BUTTON_GUIDE: case SDL_CONTROLLER_BUTTON_RIGHTSTICK: gMenu.open = false; break;
    case SDL_CONTROLLER_BUTTON_Y: MenuKey(SDL_SCANCODE_DELETE); break;   // (0.5) the default back
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: MenuKey(SDL_SCANCODE_Q); break;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: MenuKey(SDL_SCANCODE_E); break;
    default: break;
    }
}

// keys the game never sees
static bool HotKey(SDL_Scancode sc, bool repeat)
{
    // configurable shortcuts: the key pressed becomes the default key of its action (the cases below); a default key
    // whose action moved to another key goes to the game
    {
        bool mapped = false;
        for (int h = 0; h < H_Count; h++)
            if (gCfg.hot[h] == sc) { sc = (SDL_Scancode)kDefaultHot[h]; mapped = true; break; }
        if (!mapped)
            for (int h = 0; h < H_Count; h++)
                if (kDefaultHot[h] == sc) return false;
    }
    return HotAcao(sc, repeat);
}
// what a shortcut does; 'sc' = its default key (the keyboard's way, above, and the controller's, ComboDesce)
static bool HotAcao(SDL_Scancode sc, bool repeat)
{
    using namespace Settings;
    switch (sc)
    {
    case SDL_SCANCODE_F1:
        if (!repeat && (SDL_GetModState() & KMOD_CTRL))
        {
            // Ctrl+F1: try the achievement card (the next one at each press; nothing is unlocked)
            static int next = 0;
            std::lock_guard<std::recursive_mutex> lk(gUiMutex);
            for (int k = 0; k < kAchCount && !AchAplica(next); k++) next = (next + 1) % kAchCount;   // (0.9) this game's only
            gAch.queue.push_back(next);
            next = (next + 1) % kAchCount;
            return true;
        }
        if (!repeat) OpenMenu();
        return true;
    case SDL_SCANCODE_ESCAPE: if (!repeat) OpenMenu(); return true;
    case SDL_SCANCODE_F9: if (!repeat) { if (gPhoto.on) StopPhoto(); else StartPhoto(); } return true;   // (Modo foto; configurable)
    case SDL_SCANCODE_BACKSPACE: if (!PORTE_REWIND_HABILITADO) return false; RewindPress(repeat); return true;   // (Voltar no tempo; configurable)
    case SDL_SCANCODE_F5: if (!repeat) SaveState(gCfg.stateSlot); return true;
    case SDL_SCANCODE_F8: if (!repeat) LoadState(gCfg.stateSlot); return true;
    case SDL_SCANCODE_E: if (!repeat && gCfg.telaUnica) { gEspiarTecla = true; EspiarAtualiza(); } return gCfg.telaUnica;   // (v0.8: peek, held)
    case SDL_SCANCODE_F6:
        if (!repeat && gCfg.telaUnica) { Toast(T("A Tela única escolhe a disposição: desligue em Tela > Tela única", "Single screen picks the layout: turn it off in Screen > Single screen")); return true; }
        if (!repeat && gCfg.dualWindow) Toast(T("Com duas janelas cada tela fica na sua", "With two windows each screen has its own"));
        else if (!repeat)
        {
            static const LayoutOption lo[] = { LayoutOption::Default, LayoutOption::SingleScreen, LayoutOption::LargeScreen,
                                               LayoutOption::SideScreen, LayoutOption::HybridScreen, LayoutOption::CustomLayout };
            DesligaTelaUnicaParaDisposicao();
            int cur = 0;
            for (int i = 0; i < 6; i++) if (values.layout_option.GetValue() == lo[i]) cur = i;
            values.layout_option.SetValue(lo[(cur + 1) % 6]);
            ApplyLive();
        }
        return true;
    case SDL_SCANCODE_F7: if (!repeat) { InverterTelas(!(gTelaUnicaAtiva ? gTelaAntes.swap : values.swap_screen.GetValue())); ApplyLive(); } return true;
    case SDL_SCANCODE_F10: if (!repeat) { gCfg.showFps = !gCfg.showFps; SaveConfig(); } return true;
    case SDL_SCANCODE_F11: if (!repeat) { ToggleFullscreenFocused(); SaveConfig(); } return true;
    case SDL_SCANCODE_F12: if (!repeat) RequestShot(ShotPath()); return true;
    case SDL_SCANCODE_TAB:
        if (!repeat) { gTurbo = gCfg.turboToggle ? !gTurbo : true; ApplyTurbo(); }
        return true;
    case SDL_SCANCODE_EQUALS: case SDL_SCANCODE_KP_PLUS: case SDL_SCANCODE_MINUS: case SDL_SCANCODE_KP_MINUS:
    {
        if (BotaoNaTecla(sc) >= 0) return false;   // (22/12) the player put a 3DS button there: the button wins
        float d = (sc == SDL_SCANCODE_EQUALS || sc == SDL_SCANCODE_KP_PLUS) ? 0.05f : -0.05f;
        if (gMuteSaved >= 0) gMuteSaved = std::clamp(gMuteSaved + d, 0.f, 1.f);   // (muted: change the volume it goes back to)
        else values.volume.SetValue(std::clamp(values.volume.GetValue() + d, 0.f, 1.f));
        ApplyLive();
        Toast("Volume " + std::to_string((int)std::lround((gMuteSaved >= 0 ? gMuteSaved : values.volume.GetValue()) * 100)) + "%");
        return true;
    }
    default: return false;
    }
}

// ---------------------------------------------------------------------------
// frames: the core's Vulkan renderer hands every finished frame to the presenter
// (vk_present_window.cpp, its own thread), which makes the in-between frames and shows
// them at the chosen rate. This side tells it what it needs (OnSwap: new picture?
// triangles?), builds the menu for it (BuildUi) and keeps the speed counters.
// ---------------------------------------------------------------------------
static double NowSec() { static const double inv = 1.0 / (double)SDL_GetPerformanceFrequency(); return (double)SDL_GetPerformanceCounter() * inv; }   // (22/12: the frequency never changes)
static int MonitorHz()
{
    SDL_DisplayMode m;
    int idx = gWindow.win ? SDL_GetWindowDisplayIndex(gWindow.win) : 0;
    if (SDL_GetCurrentDisplayMode(std::max(0, idx), &m) == 0 && m.refresh_rate > 0) return m.refresh_rate;
    return 60;
}
static int FgRate() { return gCfg.fgRate > 0 ? gCfg.fgRate : MonitorHz(); }

// (12/12) avaliações "very laggy and stutters" em PCs bons: a interpolação fazia 200 FPS numa grade própria, solta do
// monitor - num de 60/144/165/240 Hz cada atualização mostrava 1 ou 2 passos (ou repetia), um tranco constante; só num
// monitor de 200 Hz ficava liso. Aqui: quando foi a última atualização do monitor (relógio QPC, o mesmo de NowS) e o
// intervalo exato entre elas, pelo DWM. Falso sem DWM, com VSync desligado ou se o DWM fala de outro monitor (Hz diferente
// do monitor da janela). PORTE_INTERP_VBLANK=0 = grade antiga (teste)
bool PorteVblank(double& base, double& period)
{
    static const bool off = getenv("PORTE_INTERP_VBLANK") && atoi(getenv("PORTE_INTERP_VBLANK")) == 0;
    if (off || !Porte::gVsync.load()) return false;
    using Fn = HRESULT(WINAPI*)(HWND, DWM_TIMING_INFO*);   // (por LoadLibrary: nada novo no link)
    static Fn fn = [] { HMODULE m = LoadLibraryA("dwmapi.dll"); return m ? (Fn)(void*)GetProcAddress(m, "DwmGetCompositionTimingInfo") : (Fn) nullptr; }();
    static double at = -10, sBase = 0, sPer = 0;
    static bool ok = false;
    const double now = NowSec();
    if (now - at > 0.5)   // (o DWM e o Hz relidos a cada 0,5 s; a emulação roda na thread principal: SDL ok aqui)
    {
        at = now;
        ok = false;
        const int hz = MonitorHz();
        DWM_TIMING_INFO ti{};
        ti.cbSize = sizeof(ti);
        if (fn && SUCCEEDED(fn(nullptr, &ti)) && ti.qpcRefreshPeriod > 0 && ti.qpcVBlank > 0)
        {
            const double f = (double)SDL_GetPerformanceFrequency();
            const double p = (double)ti.qpcRefreshPeriod / f;
            if (p > 1.0 / 600 && p < 1.0 / 30 && std::fabs(1.0 / p - hz) < 3.0)
            {
                // (diagnóstico) a nova leitura fora da grade da anterior = o DWM mudou de fase (VRR, troca de modo...)
                // Medido no PC do dono (200 Hz): pulos de 0,5-1,7 ms a cada poucos segundos com o período parado. A fase
                // é suavizada (1/4 do desvio por leitura): um pulo solto mexe pouco na grade, uma deriva real é seguida
                static int shifts = 0;
                const double vb = (double)ti.qpcVBlank / f;
                if (sPer > 0 && std::fabs(p - sPer) < 0.00002)
                {
                    double ph = std::fmod(vb - sBase, p);
                    if (ph < 0) ph += p;
                    const double off = ph > 0.5 * p ? ph - p : ph;   // (-p/2, p/2]
                    if (std::fabs(off) > 0.0003 && shifts < 20) { shifts++; fprintf(stderr, "interp: fase do monitor mudou %.2f ms (DWM %.3f Hz)\n", off * 1000, 1.0 / p); }
                    sBase += 0.25 * off;
                }
                else sBase = vb;
                ok = true;
                sPer = p;
            }
        }
        static int logged = -1;
        if (logged != (int)ok)
        {
            logged = ok;
            fprintf(stderr, "interp: grade %s (monitor %d Hz, DWM %.2f Hz)\n", ok ? "presa ao monitor" : "livre", hz, ok ? 1.0 / sPer : 0.0);
        }
    }
    if (!ok) return false;
    base = sBase;
    period = sPer;
    return true;
}

// --- shared by the emulation (main) thread and the presenter thread ---
static std::atomic<int> gGenCount{0}, gPresents{0};
static DWORD gMainThreadId = 0;
static std::atomic<DWORD> gPresentThreadId{0};   // for the crash log
// main thread only
#ifdef PORTE_GAME_UM
static double gAccGameFrames = 0;   // (no rounding per frame: it distorted the sum)
#else
static int gAccGameFrames = 0;
#endif
static double gAccSpeed = 0, gAccTime = 0, gLastTickSec = 0;
static u64 gLastPubId = ~0ull;
// (22/12) the CPU cycles this (the game's) thread used per game frame since the last call: unlike the speed, it does not
// change with what else the PC is doing (to compare builds)
static double MegaciclosPorQuadro(double quadros)
{
    static ULONG64 antes = 0;
    ULONG64 c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    const double d = (double)(c - antes);
    antes = c;
    return quadros > 0 ? d / quadros / 1e6 : 0.0;
}
static int gProfVoltas = 0, gProfFatias = 0;   // (22/12) passes of the main loop / slices of the core per stats period
static double gProfRun = 0, gProfWait = 0;   // seconds per stats period (main thread)
// testing aids
static Uint64 gStart = 0;
static int gShotAt = 0;
static std::atomic<bool> gShotDone{false};

// Main thread, once per emulated frame: the core's speed counters, added up per second.
static double gAccVbl = 0;
static void UpdateStats()
{
    auto& system = Core::System::GetInstance();
    const u64 id = system.GPU().Renderer().GetCurrentFrame();
    if (id == gLastPubId) return;
    gLastPubId = id;
    const double now = NowSec();
    const double dt = gLastTickSec > 0 ? now - gLastTickSec : 0.0;
    gLastTickSec = now;
    const auto st = system.GetAndResetPerfStats();
#ifdef PORTE_GAME_UM
    // right after a state load (or a long pause) the core's clock jumps: not a real reading.
    // Slow frames (loading, heavy scenes: more than 0.25 s apart) count too -- dropping them made
    // the counter show "0 FPS / 0%" exactly when the game was slow
    if (dt > 0 && dt < 5.0 && st.emulation_speed >= 0 && st.emulation_speed < 20)
    {
        gAccGameFrames += st.game_fps * dt;
#else
    // right after a state load (or a long pause) the core's clock jumps: not a real reading
    if (dt > 0 && dt < 0.25 && st.emulation_speed >= 0 && st.emulation_speed < 20)
    {
        gAccGameFrames += (int)std::lround(st.game_fps * dt);
#endif
        gAccSpeed += st.emulation_speed * dt;
        gAccTime += dt;
        gAccVbl += st.system_fps * dt;   // (diagnosis) emulated VBlanks
    }
}

// Emulation (main) thread, from the presenter's PresentWindow::Present: the core just drew
// a frame. Whether the game delivered a new picture in it comes from the core itself (the
// flag behind "skip duplicate frames"); the triangles drawn since the previous new picture
// belong to it.
// (22/11) the game's own button icons (A, B, X, Y, R on the touch screen menus) drawn in the style of the connected
// controller: bin/icones_controle/<xbox|ps>/<texture hash>_<controller button>.png (made by ferramentas/
// gerar_icones_controle.py). Each icon shows the controller button the 3DS button is MAPPED to (Controles). Only with a
// controller connected (Xbox / PlayStation); without one, or a Nintendo one, the 3DS icons stay
static void PadIconsUpdate()
{
    static const struct { const char* hash; int btn; } kIcons[] = {
        { "0E8403331BFE0087", B_A }, { "65C87B93AF6B164B", B_B }, { "B3F60FFA9BF73C9C", B_X },
        { "89AE7C33AE138E83", B_Y }, { "D0917714C6CBEFED", B_R },
        { "A0379692CF9CF7DD", B_A } };   // (the "A" balloon over doors / people)
    auto& sys = Core::System::GetInstance();
    if (!sys.IsPoweredOn()) return;
    static const int forced = getenv("PORTE_ICONES_TESTE") ? atoi(getenv("PORTE_ICONES_TESTE")) : 0;   // (test: no controller needed)
    const int style = forced ? forced : gPad ? PadStyle() : 0;
    const char* dir = style == 1 ? "xbox" : style == 2 ? "ps" : nullptr;
    std::string sig = std::to_string(style);
    for (const auto& ic : kIcons) sig += "," + std::to_string(gCfg.pad[ic.btn]);
    static std::string lastSig;
    static const void* lastMgr = nullptr;
    const void* mgr = &sys.CustomTexManager();
    if (sig == lastSig && mgr == lastMgr) return;
    lastSig = sig;
    lastMgr = mgr;
    std::vector<std::pair<u64, std::string>> list;
    if (dir)
    {
        static const std::wstring base = [] {
            wchar_t exe[MAX_PATH * 2] = L"";
            GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
            std::wstring d = exe;
            return d.substr(0, d.find_last_of(L"\\/") + 1) + L"icones_controle\\";
        }();
        for (const auto& ic : kIcons)
        {
            const int code = gCfg.pad[ic.btn];
            if (code < 0) continue;
            const std::wstring f = base + Widen(dir) + L"\\" + Widen(ic.hash) + L"_" + std::to_wstring(code) + L".png";
            if (GetFileAttributesW(f.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            list.push_back({ std::strtoull(ic.hash, nullptr, 16), Narrow(f) });
        }
    }
    fprintf(stderr, "ícones de controle: %s (%zu)\n", dir ? dir : "3DS", list.size());
    LOG_INFO(Frontend, "porte: ícones de controle: estilo {} controle {} tipo {} -> {} ({} figuras)", style, gPad ? "sim" : "não", gPadType.load(),
             dir ? dir : "3DS", list.size());
    sys.CustomTexManager().PorteSetIcons(std::move(list));
}

static Porte::FrameMeta OnSwap()
{
    Porte::FrameMeta m;
    PadIconsUpdate();   // (22/11) the game's button icons in the controller's style
    if (gNovaAvisar.exchange(false))   // (03/12) a newer version was found
        Toast(T("Nova versão ", "New version ") + NovaVersao() + T(" disponível: Esc > Sistema > Atualizar", " available: Esc > System > Update"), 9000);
    const bool gameNew = Core::PerfStats::game_frames_updated;
    const bool extra60 = InterpRec::TakeExtraFlag();   // quadro do meio da interpolação (60): também é imagem nova
    m.changed = gameNew || extra60;
    // interpolação acima de 60: os quadros do meio vêm com hora marcada; enquanto ela está ativa, os quadros
    // normais do VBlank não são mostrados (os mesmos quadros já saem na sequência com hora)
    m.showAt = InterpRec::TakeShowAt();
    m.phase = InterpRec::TakeShowT();
    // (02/12, revisão do Astra) the game's own pictures are counted once, here, when the game delivers them (the VBlank
    // swap, before any of them is hidden); the timed ones and the 60 FPS middle one are in-between pictures
    if (m.showAt <= 0 && gameNew) Porte::gGameNew++;
    if (m.showAt > 0) { m.changed = true; m.kind = m.phase >= 0.999f ? 1 : 2; }
    else if (InterpRec::SuppressNormal()) m.changed = false;
    else if (m.changed) m.kind = gameNew ? 1 : 2;
    m.time = NowSec();
#ifdef PORTE_SEM_GERADOR
    m.geo = nullptr;   // no frame generator: the triangles are not captured
    InterpRec::OnFrameEnd(m.changed);   // interpolação no jogo (etapa A: gravador)
    InterpRec::Install();
#else
    m.geo = GeoCap::OnFrameEnd(m.changed);
    GeoCap::Install();
#endif
    // the generator's screen mapping is the plain top screen: with stereoscopic 3D (two
    // pictures of it) or rotated screens it pauses and the game's own frames are shown
    if (Settings::values.render_3d.GetValue() != Settings::StereoRenderOption::Off || Settings::values.upright_screen.GetValue())
        m.geo = nullptr;
    const auto& L = gWindow.GetFramebufferLayout();
    m.top[0] = (float)L.top_screen.left;
    m.top[1] = (float)L.top_screen.top;
    m.top[2] = (float)L.top_screen.right;
    m.top[3] = (float)L.top_screen.bottom;
    return m;
}

// The core's frame limiter waits here (main thread) instead of sleeping by itself.
// (20/11 noite) getenv walks the whole environment block: the main loop asked for ~16 test variables on every turn
// (thousands of times a second) - 23% of the emulation thread's time, measured. Each call site now reads its
// variable once (a static of its own) - the values never change while the game runs
#define GETENV_ONCE(name) ([]() -> const char* { static const char* v = getenv(name); return v; }())

namespace Porte {
bool SleepPrecise(double seconds)
{
    static const bool old = getenv("PORTE_ESPERA_ANTIGA") != nullptr;
    if (old) return false;
    thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!timer) return false;
    if (seconds <= 0) return true;
    LARGE_INTEGER due;
    due.QuadPart = -(LONGLONG)(seconds * 1e7);   // relative, in 100 ns
    if (!SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0)) return false;
    WaitForSingleObject(timer, INFINITE);
    return true;
}
}   // namespace Porte

static void LimiterWait(std::chrono::steady_clock::time_point deadline)
{
    using clock = std::chrono::steady_clock;
    UpdateStats();
    struct WaitTimer { double t0; ~WaitTimer() { gProfWait += NowSec() - t0; } } waitTimer{ NowSec() };
    for (;;)
    {
        const auto left = deadline - clock::now();
        if (left <= std::chrono::microseconds(0)) break;
        // (04/12) the precise timer: sleeps to ~0.25 ms before the deadline, then the short spin (was: 1-1.5 ms spin)
        if (left > std::chrono::microseconds(600) && Porte::SleepPrecise(std::chrono::duration<double>(left - std::chrono::microseconds(250)).count()))
            continue;
        if (left > std::chrono::microseconds(1500)) std::this_thread::sleep_for(left - std::chrono::microseconds(1000));
        else std::this_thread::yield();
    }
}

#include "ram_vigia.h"   // (23/12) a ceiling for the RAM, against leaks
#include "aviso_controles.h"   // (23/12) the page with the controls before the first game

// Presenter thread: the menu / overlay of one frame.
static void BuildUi(int w, int h, std::vector<Porte::UiVert>& out)
{
    gPresentThreadId = GetCurrentThreadId();
    std::lock_guard<std::recursive_mutex> lk(gUiMutex);
    BeginUi(w, h, out);
    if (gAvisoCtl) DrawAvisoCtl(w, h);
    else
    {
        if (gMenu.open) DrawMenu(w, h);
        DrawOverlay(w, h);
    }
    gUi.out = nullptr;
}
static void OnPresented(bool generated, bool fresh)
{
    PorteLog::Present(generated);
    gPresents++;
    if (generated) gGenCount++;
    // (02/12, revisão do Astra) "ENGASGO" only when a new picture came late: the game stopped (few VBlanks in the gap)
    // or it made pictures that did not reach the screen. A picture that stays still on purpose (the game drew nothing
    // new while running normally) is no hitch - the raw times stay in the present stats as they were
    if (!fresh || !PorteLog::on) return;
    static double lastFresh = 0;
    static unsigned long long vbAt = 0;
    static int gameAt = 0;
    static int gameCount = 0;
    {
        // (gGameNew is reset once a second by the stats: keep our own running sum)
        const int cur = Porte::gGameNew.load();
        gameCount += cur >= gameAt ? cur - gameAt : cur;
        gameAt = cur;
    }
    static int gameLast = 0;
    const double now = NowSec();
    const unsigned long long vb = InterpRec::VblankCount();
    if (lastFresh > 0)
    {
        const double ms = (now - lastFresh) * 1000.0;
        const double vbExpected = ms / 16.7;
        const unsigned long long vbs = vb - vbAt;
        const int pics = gameCount - gameLast;
        static int perSec = 0; static double secStart = 0;
        if (now - secStart > 1) { secStart = now; perSec = 0; }
        if (ms >= 50 && PorteLog::T() > 8 && !PorteLog::holdFlag && lastFresh > PorteLog::holdT && !PorteLog::Turbo() && perSec < 10)   // (24/12: leaving the menu or coming back to the window is no hitch)
        {
            // (12/12, Astra) o contador só anda com a interpolação ligada (gancho BeforeSwap): desligada, todo engasgo virava
            // "o jogo parou" sem prova. Sem a fonte, a causa fica desconhecida
            if (!InterpRec::VblankActive()) { perSec++; PorteLog::Line("ENGASGO na tela: %.0f ms sem imagem nova (causa desconhecida: contador de VBlanks desligado com a interpolação)", ms); }
            else if (vbs < vbExpected * 0.6) { perSec++; PorteLog::Line("ENGASGO na tela: %.0f ms sem imagem nova - o jogo parou (%llu VBlanks de ~%.0f)", ms, vbs, vbExpected); }
            else if (pics >= 2) { perSec++; PorteLog::Line("ENGASGO na tela: %.0f ms sem imagem nova - o jogo fez %d imagens que não chegaram à tela", ms, pics); }
        }
    }
    lastFresh = now;
    vbAt = vb;
    gameLast = gameCount;
}
// testing aids: PORTE_SHOTEVERY=N saves the window every N seconds (shot_K.raw),
// PORTE_SHOTAT=N once (shot.raw); raw = int w, int h, BGRA rows from the top
static std::string ShotWanted()
{
    static const int shotEvery = getenv("PORTE_SHOTEVERY") ? atoi(getenv("PORTE_SHOTEVERY")) : 0;
    static int shotK = 0;
    const Uint64 el = SDL_GetTicks64() - gStart;
    if (shotEvery && el >= (Uint64)(shotK + 1) * shotEvery * 1000 && shotK < 60)
    {
        shotK++;
        return gDataDir + "shot_" + std::to_string(shotK) + ".raw";
    }
    // (testing aid) PORTE_SHOTMS=<start s>,<every ms>,<count>: a burst of window pictures (burst_K.raw)
    static double bStart = -1, bEvery = 0; static int bLeft = 0, bK = 0;
    if (bStart < 0) { bStart = 0; if (const char* b = getenv("PORTE_SHOTMS")) { sscanf(b, "%lf,%lf,%d", &bStart, &bEvery, &bLeft); } }
    if (bLeft > 0 && el >= (Uint64)(bStart * 1000 + bK * bEvery)) { bLeft--; bK++; return gDataDir + "burst_" + std::to_string(bK) + ".raw"; }
    if (gShotAt && !gShotDone && el >= (Uint64)gShotAt * 1000)
    {
        gShotDone = true;
        return gDataDir + "shot.raw";
    }
    return {};
}
// what the presenter reads every frame
static void SyncPresenter()
{
#ifdef PORTE_SEM_GERADOR
    Porte::gGenOn = false;
#else
    Porte::gGenOn = gCfg.frameGen && !gTurbo;
#endif
    Porte::gRate = FgRate();
    Porte::gVsync = gCfg.vsync;
    Porte::gMenuOpen = gMenu.open || gAvisoCtl;
    // (0.5) the menu moves at the player's frame rate: their smoothness (Gráficos > Fluidez), else the monitor's
    // (it was 60 with the game paused behind it)
    Porte::gMenuHz = std::clamp(gCfg.interpFps > 0 ? std::min(gCfg.interpFps, std::max(60, MonitorHz())) : std::max(60, MonitorHz()), 30, 400);
    Porte::gHold = (gMenu.open && gCfg.pauseInMenu) || gUnfocusedPause || AvisoCtlSegura();
    PorteLog::holdFlag = Porte::gHold || gPhoto.on;
    if (PorteLog::holdFlag) PorteLog::holdT = PorteLog::Now();
}

// ---------------------------------------------------------------------------
static std::string PickRom()
{
    wchar_t buf[MAX_PATH * 4] = L"";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = EN() ? Idiomas::AchaW(L"3DS ROM (*.3ds;*.cci;*.cxi;*.cia)\0*.3ds;*.cci;*.cxi;*.cia\0All files\0*.*\0", gCfg.lang)
                           : L"ROM de 3DS (*.3ds;*.cci;*.cxi;*.cia)\0*.3ds;*.cci;*.cxi;*.cia\0Todos os arquivos\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH * 4;
    const std::wstring outra = std::wstring(Idiomas::AchaW(L"Choose your ROM (decrypted): Pokémon ", gCfg.lang)) + PORTE_GAME_WLETTER;
    ofn.lpstrTitle = gCfg.lang > Idiomas::EN ? outra.c_str() : EN() ? L"Choose your Pokémon " PORTE_GAME_WLETTER L" ROM (decrypted)" : L"Escolha a sua ROM de Pokémon " PORTE_GAME_WLETTER L" (descriptografada)";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (getenv("PORTE_HIDDEN")) return {};   // (background tests never open windows)
    return GetOpenFileNameW(&ofn) ? Narrow(buf) : std::string();
}

static void Error(const std::string& msg)
{
    fprintf(stderr, "ERRO: %s\n", msg.c_str());
    if (!getenv("PORTE_HIDDEN")) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kGameName, msg.c_str(), nullptr);
}

// (27/12) the video or the window that Windows refused: SDL's own words are in English and technical, they go last
static std::string ErroDoWindows()
{
    return T("O Windows não deixou o jogo abrir a tela. Reinicie o PC; se continuar assim, atualize o driver da placa de vídeo.",
             "Windows did not let the game open its screen. Restart the PC; if it stays like this, update the graphics card driver.") + "\n\n(" + SDL_GetError() + ")";
}
// (27/12) the emulation stopped: was "Emulation stopped (error 14): ..." with the emulator's English text
static std::string TextoParou(Core::System::ResultStatus s)
{
    if (s == Core::System::ResultStatus::ErrorCoreExceptionRaised)
        return T("O jogo travou por dentro. Isso pode ser um erro do porte ou de um mod: se você usa mods, desligue e tente de novo.",
                 "The game itself froze. It can be an error of this port or of a mod: if you use mods, turn them off and try again.");
    return T("O jogo parou por um erro interno. Abra de novo; se acontecer outra vez, mande o relatório.",
             "The game stopped because of an internal error. Open it again; if it happens once more, send the report.");
}

// the ROM path is remembered; Shift held at start asks again
std::string PorteDataDir() { return gDataDir; }   // (interp_rec.cpp)
static std::string RomPathFile() { return gDataDir + "rom.txt"; }

// When the program crashes, write where (module offset + thread) to stderr, so a
// crash in a background test can be traced to a function (nm on the .exe).
static LONG WINAPI CrashLog(EXCEPTION_POINTERS* e)
{
    const auto at = (uintptr_t)e->ExceptionRecord->ExceptionAddress;
    HMODULE mod = nullptr;
    wchar_t name[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)at, &mod))
        GetModuleFileNameW(mod, name, MAX_PATH);
    // (23/12) only the file name: the full path took the Windows user name into the report (no allocation here: it is crashing)
    const wchar_t* barra = wcsrchr(name, L'\\');
    const DWORD tid = GetCurrentThreadId();
    const char* who = tid == gMainThreadId ? "principal" : tid == gPresentThreadId ? "apresentacao" : "outra";
    fprintf(stderr, "FALHA: codigo %08lX em %ls +0x%llx (thread %s)\n", e->ExceptionRecord->ExceptionCode, barra ? barra + 1 : name,
            (unsigned long long)(at - (uintptr_t)mod), who);
    static int stacks = 0;
    if (PorteLog::on && stacks++ < 4) PorteLog::CrashStack(e);
    fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}
namespace PorteLog { void ReplayHook(float t, double ms, int mixed, int jumped) { Replay(t, ms, mixed, jumped); } }
// (0.9) Launcher > Shaders > Pré-compilar: PORTE_PRECOMPILAR=<progress file> (only with PORTE_HIDDEN). The game opens
// hidden and runs until the core has loaded this game's shader cache (the switch happens when the game takes the GPU,
// ~2 s in) and every pipeline queued from it was built (Common::g_porte_compilando back to 0), then closes normally:
// the driver's pipeline cache is written on the way out (~PipelineCache). The file gets "fase restante total" a few
// times per second (fase 0 opening, 1 compiling, 2 done); the event Local\PokemonAlolaPC_precompilar_parar stops it
// early. Exit code: 0 done, 5 stopped, 6 took too long, 7 disk shader cache off in the game's menu, 8 no cache switch
namespace Precomp
{
static std::wstring arquivo;              // empty = a normal run
static std::atomic<bool> carregado{false};
static int total = 0, resultado = 0;
static Uint64 inicio = 0, zeroDesde = 0, ultima = 0;
static HANDLE parar = nullptr;
static void Escreve(int fase, int restante)
{
    const std::wstring tmp = arquivo + L".tmp";
    if (FILE* f = _wfopen(tmp.c_str(), L"wb"))
    {
        fprintf(f, "%d %d %d\n", fase, restante, total);
        fclose(f);
        MoveFileExW(tmp.c_str(), arquivo.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
}
// once per pass of the main loop; false = time to close
static bool Passo(Uint64 now)
{
    if (arquivo.empty()) return true;
    const int rest = std::max(0, Common::g_porte_compilando.load(std::memory_order_relaxed));
    if (carregado) total = std::max(total, rest);
    bool fim = false;
    if (parar && WaitForSingleObject(parar, 0) == WAIT_OBJECT_0) { resultado = 5; fim = true; }
    else if (now - inicio > 600000) { resultado = 6; fim = true; }
    else if (!carregado && now - inicio > 90000) { resultado = 8; fim = true; }
    else if (carregado && rest == 0)
    {
        if (!zeroDesde) zeroDesde = now;
        if (now - zeroDesde >= 500) fim = true;   // (half a second empty: nothing more is coming from the cache)
    }
    else zeroDesde = 0;
    if (fim || now - ultima >= 200)
    {
        ultima = now;
        Escreve(fim && resultado == 0 ? 2 : carregado ? 1 : 0, rest);
    }
    if (fim) fprintf(stderr, "precompilar: fim (código %d), %d pipelines do cache em %.1f s\n", resultado, total, (now - inicio) / 1000.0);
    return !fim;
}
}
// (03/12) <dados>\sessao.txt for the launcher's crash report: "aberta" while the game runs, "fechada" after a normal
// exit, "queda" (with the code) when it crashes. Left at "aberta" (killed, power cut) also counts as not closed well
static int gEmuParou = 0;   // (03/12) "A emulação parou": its status code
// (04/12, v0.3, Astra 6ª #20) the launcher restored a save of this game (sem_retomar_<id>.txt): "Continue where you
// left off" skips once. The mark is read and removed at every start, with the option on or off (never left behind)
static bool gSaveRestaurado = false;
static void LeMarcaRestauracao()
{
    char mark[48];
    snprintf(mark, sizeof(mark), "sem_retomar_%08x.txt", (unsigned)(gProgramId & 0xFFFFFFFF));
    const std::wstring markPath = Widen(gDataDir + mark);
    if (GetFileAttributesW(markPath.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    DeleteFileW(markPath.c_str());
    gSaveRestaurado = true;
}
#ifdef PORTE_GAME_UM
static bool gJogoConfirmado = false;   // (v0.7, Astra L12) the four games share this exe: the name is known only after the ROM is read
#else
static const bool gJogoConfirmado = true;
#endif
static void Sessao(const char* estado, unsigned long codigo = 0)
{
    if (strcmp(estado, "fechada") == 0) PorteLog::RelFim("fechou normalmente");
    if (FILE* f = _wfopen(Widen(gDataDir + "sessao.txt").c_str(), L"w"))
    {
        char quando[32];
        const time_t t = time(nullptr);
        strftime(quando, sizeof(quando), "%Y-%m-%d %H:%M:%S", localtime(&t));
        fprintf(f, "estado=%s\ncodigo=%08lX\nquando=%s\njogo=%s\nversao=%s\n", estado, codigo, quando, gJogoConfirmado ? kGameName : "?", kVersion);
        fclose(f);
    }
}

#include "relatorio_queda.h"   // (0.8.1) "Ai não, o Alola PC crashou!"

// (0.8.1) an error the game itself ends the session with ("A emulação parou", the video card): said by the crash
// window after the game closes (before: a plain message box, and the report only through the launcher)
// (27/12) msg = plain words, in the player's language; detalhe = the technical part, only for the logs and the report
static std::string gErroFatal, gErroDetalhe;
static void ErroFatal(const std::string& msg, const std::string& detalhe)
{
    fprintf(stderr, "ERRO: %s | %s\n", msg.c_str(), detalhe.c_str());
    PorteLog::Rel("%s ERRO: %s | %s", PorteLog::RelHora().c_str(), detalhe.c_str(), msg.c_str());
    gErroFatal = msg;
    gErroDetalhe = detalhe;
}

static LONG WINAPI CrashFinal(EXCEPTION_POINTERS* e)
{
    if (!getenv("PORTE_HIDDEN") || getenv("PORTE_TESTE_SESSAO")) Sessao("queda", e->ExceptionRecord->ExceptionCode);
    CrashLog(e);
    PorteLog::Line("QUEDA: o jogo vai fechar (código %08lX)", e->ExceptionRecord->ExceptionCode);
    PorteLog::CrashDump(e);
    // (0.8.1) the crash window, in a process of its own (after the minidump: it offers to send it)
    const DWORD tid = GetCurrentThreadId();
    const char* quem = tid == gMainThreadId ? "principal" : tid == gPresentThreadId ? "apresentacao" : "outra";
    PorteLog::RelQueda(e, quem);
    Queda::NaQueda(e, quem, gJogoConfirmado);
    return EXCEPTION_CONTINUE_SEARCH;
}

// (09/12) RecompLauncher's setup step: "PokemonUltraMoon-Recomp.exe --prepare ..." (one program for the game and its
// setup, as its guide asks) runs the package's Instalador.exe without a window, passing the arguments and its output
// through (progress lines), and returns its exit code
static int Preparar()
{
    wchar_t exe[MAX_PATH * 2] = L"";
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    std::wstring dir = exe;
    dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);   // <pacote>\bin\  ->  <pacote>\Instalador.exe
    // (10/12, v0.6.1, Astra R05) the one next to this exe first (the flat package since 0.6); the folder above only in
    // the old layout <package>\bin\ (before, the folder above came first: any Instalador.exe there was run)
    std::wstring inst = dir + L"Instalador.exe";
    if (GetFileAttributesW(inst.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        std::wstring pasta = dir.substr(0, dir.size() - 1);
        pasta = pasta.substr(pasta.find_last_of(L"\\/") + 1);
        if (_wcsicmp(pasta.c_str(), L"bin") == 0) inst = dir + L"..\\Instalador.exe";
    }
    std::wstring cmd = L"\"" + inst + L"\"";
    int n = 0;
    if (LPWSTR* wa = CommandLineToArgvW(GetCommandLineW(), &n))
    {
        for (int i = 1; i < n; i++)   // each argument quoted the way CommandLineToArgvW reads it back
        {
            const std::wstring a = wa[i];
            std::wstring q = L"\"";
            size_t bs = 0;
            for (wchar_t c : a)
            {
                if (c == L'\\') { bs++; continue; }
                q.append(c == L'"' ? bs * 2 + 1 : bs, L'\\');
                bs = 0;
                q += c;
            }
            q.append(bs * 2, L'\\');
            cmd += L" " + q + L"\"";
        }
        LocalFree(wa);
    }
    STARTUPINFOW si { sizeof(si) };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi))
    {
        printf("The setup program (Instalador.exe) was not found next to the game. Download the package again.\n");
        return 3;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}

int main(int argc, char** argv)
{
    if (argc > 1 && strcmp(argv[1], "--prepare") == 0) return Preparar();   // (09/12) RecompLauncher's setup step
    // (0.8.1) the crash window: "--relatorio-queda <summary>" (started by the game that crashed; nothing of the emulator)
    if (argc > 2 && strcmp(argv[1], "--relatorio-queda") == 0)
    {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        gDataDir = DataDir();
        if (FILE* f = _wfopen(Widen(gDataDir + "config.ini").c_str(), L"rb"))   // (the game's language)
        {
            char b[512];
            while (fgets(b, sizeof(b), f)) if (strncmp(b, "idioma=", 7) == 0) gCfg.lang = atoi(b + 7);
            fclose(f);
        }
        if (gCfg.lang < 0) gCfg.lang = Idiomas::DoSistema();   // (27/12: a crash on the very first run, before the language was saved)
        std::wstring resumo;
        int n = 0;
        if (LPWSTR* wa = CommandLineToArgvW(GetCommandLineW(), &n)) { if (n > 2) resumo = wa[2]; LocalFree(wa); }   // (UTF-16: accents)
        return Queda::Relator(resumo);
    }
    SetUnhandledExceptionFilter(CrashFinal);
    gMainThreadId = GetCurrentThreadId();
    AddVectoredExceptionHandler(0, [](EXCEPTION_POINTERS* e) -> LONG {
        if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) CrashLog(e);
        return EXCEPTION_CONTINUE_SEARCH; });
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const bool hidden = getenv("PORTE_HIDDEN") != nullptr;   // background tests
    const int testSecs = getenv("PORTE_SECONDS") ? atoi(getenv("PORTE_SECONDS")) : 0;
    if (const wchar_t* pc = _wgetenv(L"PORTE_PRECOMPILAR"); pc && *pc && hidden)   // (0.9) Launcher > Shaders
    {
        Precomp::arquivo = pc;
        Precomp::parar = OpenEventW(SYNCHRONIZE, FALSE, L"Local\\PokemonAlolaPC_precompilar_parar");
        Precomp::inicio = SDL_GetTicks64();
        // static (the renderer is made inside system.Load, and the switch may come from there too): set before it
        VideoCore::RasterizerInterface::SetSwitchDiskResourcesCallback([](VideoCore::LoadCallbackStage st, std::size_t, std::size_t, const std::string&) {
            if (st == VideoCore::LoadCallbackStage::Complete) Precomp::carregado = true; });
    }

#ifdef PORTE_RECOMP_ON
    {   // (04/12) the conferência's Unicorn must be created before anything else takes memory (recomp_host.cpp: CriaUc)
        wchar_t exe[MAX_PATH * 2] = L"";
        GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
        std::wstring dir = exe;
        Recomp::PrepareConferencia(dir.substr(0, dir.find_last_of(L"\\/") + 1));
    }
#endif
    gDataDir = DataDir();
    FileUtil::SetUserPath(gDataDir);
    Common::Log::Initialize();
    Common::Log::Start();
    // (23/12) an error nobody caught ends the game: its text goes to the log first (it was only "código 20474343")
    std::set_terminate([] {
        try { if (const auto e = std::current_exception()) std::rethrow_exception(e); }
        catch (const std::exception& e)
        {
            fprintf(stderr, "ERRO SEM TRATAMENTO: %s: %s\n", typeid(e).name(), e.what());
            PorteLog::Rel("%s ERRO SEM TRATAMENTO: %s: %s", PorteLog::RelHora().c_str(), typeid(e).name(), e.what());   // (27/12: the short log goes in the report)
        }
        catch (...) { fprintf(stderr, "ERRO SEM TRATAMENTO: tipo desconhecido\n"); }
        fflush(stderr);
        // (23/12) std::abort just ended the program: no crash window, no report ("it closes by itself and nothing shows"). It happens when an
        // error leaves a function that promised not to fail. An exception of Windows goes through CrashFinal like the other crashes
        // (E0A1C0DE = nobody caught it; what it was is in the line above)
        RaiseException(0xE0A1C0DE, EXCEPTION_NONCONTINUABLE, 0, nullptr);
        std::abort();
    });
    LoadConfig();
    // (v0.7; 05/12 study) --instalar-cia <file.cia> (the installer) / PORTE_INSTALAR_CIA (test aid): install it (the 1.2
    // update) into THIS data folder - the same NAND/SD the game reads (RECOMPLAUNCHER_DATA / PORTE_DATA when given) - and
    // quit. Read as UTF-16 from the command line: a path with accents works
    {
        std::string cia;
        int n = 0;
        if (LPWSTR* wa = CommandLineToArgvW(GetCommandLineW(), &n))
        {
            for (int i = 1; i + 1 < n; i++)
                if (wcscmp(wa[i], L"--instalar-cia") == 0) cia = Narrow(wa[i + 1]);
            LocalFree(wa);
        }
        if (cia.empty())
            if (const wchar_t* e = _wgetenv(L"PORTE_INSTALAR_CIA")) cia = Narrow(e);
        if (!cia.empty())
        {
            const auto r = Service::AM::InstallCIA(cia);
            fprintf(stderr, "instalar cia: %s (código %d)\n", r == Service::AM::InstallStatus::Success ? "ok" : "FALHOU", (int)r);
            printf("instalar cia: %s (codigo %d)\n", r == Service::AM::InstallStatus::Success ? "ok" : "FALHOU", (int)r);
            return r == Service::AM::InstallStatus::Success ? 0 : 5;
        }
    }
    // (22/11) Sistema > Log avançado (or PORTE_LOG=1): stderr and everything else to <dados>\log\porte_*.txt
    if ((gCfg.logAdv && !hidden) || getenv("PORTE_LOG"))
        if (PorteLog::Start(Widen(gDataDir))) PorteLog::Header(kVersion, kGameName, Widen(ConfigPath()));
    if (!hidden || getenv("PORTE_LOG")) PorteLog::RelInicio(Widen(gDataDir), kVersion, Widen(ConfigPath()));   // (24/12) the short one, always
    // (23/11) English by default; (21/12) Japanese, Korean, Chinese, Spanish, French, German and Italian follow Windows the first time
    if (gCfg.lang < 0) gCfg.lang = Idiomas::DoSistema();
    gCfg.lang = Idiomas::Valido(gCfg.lang);
    // (0.5) RecompLauncher tells how the game was started: from its big screen mode (full screen, for the controller)
    // and which controller is plugged in (its button icons from the first frame, before SDL finds it)
    if (const char* m = getenv("RECOMPLAUNCHER_MODE"); m && strcmp(m, "bigpicture") == 0) gCfg.fullscreen = true;
    if (const char* pd = getenv("RECOMPLAUNCHER_PAD"))
        gPadType = strcmp(pd, "playstation") == 0 ? SDL_CONTROLLER_TYPE_PS4 : strcmp(pd, "xbox") == 0 ? SDL_CONTROLLER_TYPE_XBOXONE : gPadType.load();
    // (20/11) one copy of the game at a time: two would share the same save folder (a save could be overwritten by
    // the other). Background tests run several at once and are allowed
    // (0.9) the precompile writes the same cache files the game does: never next to a running game
    if (!hidden || getenv("PORTE_TESTE_TRAVA") || !Precomp::arquivo.empty())
    {
        CreateMutexW(nullptr, TRUE, L"Local\\PokemonAlolaPC_jogo");
        if (const DWORD e = GetLastError(); e == ERROR_ALREADY_EXISTS || e == ERROR_ACCESS_DENIED)   // (22/12: denied = open as administrator)
        {
            Error(T("O jogo já está aberto (veja na barra de tarefas). Use a janela que já está aberta.",
                    "The game is already running (check the taskbar). Use the window that is already open."));
            return 4;
        }
    }
    {
        // (21/12, 0.9) the project's posts. PORTE_NOVIDADES=1: asks GitHub in a hidden test run too
        bool (*baixa)(const std::wstring&, std::string&) = !hidden || getenv("PORTE_NOVIDADES") ? HttpGetTexto : nullptr;
        NovidadesJogo::Inicia(P(gDataDir), baixa);
    }
    // (09/12) never under RecompLauncher: it installs every release by itself (its rule: no self-update there)
    if ((!hidden || getenv("PORTE_TESTE_ATUALIZA")) && !Jogos::SobRecompLauncher()) ChecaAtualizacaoJogo();   // (03/12) a newer version? (background)
    if (getenv("PORTE_SCALE")) Settings::values.resolution_factor.SetValue(atoi(getenv("PORTE_SCALE")));
    // (testing aid, 22/11) PORTE_API=software|opengl: another renderer, to compare the picture (e.g. the gray skin)
    if (const char* api = getenv("PORTE_API"))
    {
        if (!strcmp(api, "software")) Settings::values.graphics_api.SetValue(Settings::GraphicsAPI::Software);
        else if (!strcmp(api, "opengl")) Settings::values.graphics_api.SetValue(Settings::GraphicsAPI::OpenGL);
    }
    if (const char* hr = getenv("PORTE_HORA"))   // (testing aid, 22/11) fixed 3DS clock (epoch seconds) - same time as a reference
    {
        Settings::values.init_clock.SetValue(Settings::InitClock::FixedTime);
        Settings::values.init_time.SetValue(strtoull(hr, nullptr, 10));
    }
    if (getenv("PORTE_DUMPTEX")) Settings::values.dump_textures.SetValue(true);   // (testing aid, 22/11) textures -> <dados>/dump/textures
    if (const char* sp = getenv("PORTE_SPIRV")) Settings::values.spirv_shader_gen.SetValue(atoi(sp) != 0);   // (testing aid: 0 = GLSL path)
    if (hidden && !getenv("PORTE_NOMUTE")) Settings::values.volume.SetValue(0.f);   // background tests are silent
    // the frame generator needs the game's finished triangles: the core's CPU vertex path hands them over
#ifdef PORTE_SEM_GERADOR
    // without the frame generator the shaders can run on the GPU (on the CPU they were most of the
    // emulation time); PORTE_SWSHADER=1 puts them back on the CPU
    Settings::values.use_hw_shader.SetValue(getenv("PORTE_SWSHADER") == nullptr);
    Porte::gSemGerador = getenv("PORTE_VRAM_ANTIGA") == nullptr;   // (04/12, Astra 9ª #1) its geometry images 1 x 1
#else
    Settings::values.use_hw_shader.SetValue(getenv("PORTE_HWSHADER") != nullptr);   // (testing aid: compare with the GPU path)
#endif
#ifndef PORTE_SEM_MENU
    if (getenv("PORTE_MENU")) { gMenu.open = true; gMenu.page = atoi(getenv("PORTE_MENU")); }   // testing aid
#endif
    if (getenv("PORTE_MENUSEL")) gMenu.sel = atoi(getenv("PORTE_MENUSEL"));                     // testing aid

    // the ROM / cxi given on the command line, in UTF-8 like every other path here: the narrow argv
    // comes in the ANSI code page, and an accent in the path (a user named "João", a folder "Pokémon")
    // turned into bytes no file has -> "Não consegui carregar a ROM (erro 2)" on other people's PCs
    std::string rom;
    {
        int n = 0;
        if (LPWSTR* wa = CommandLineToArgvW(GetCommandLineW(), &n))
        {
            if (n > 1) rom = Narrow(wa[1]);
            LocalFree(wa);
        }
        else if (argc > 1) rom = argv[1];
    }
#ifdef PORTE_GAME_UM
    // (10/12, v0.5.0.1) RecompLauncher fills only {input:...} in a game's own arguments, not {data}: the release of
    // 0.5 passed "{data}/build/jogo/<cxi>" and the game got it as it was (GitHub issue: "Failed to load file
    // {data}/build/jogo/ultrasun.cxi"). Now each game is "--jogo=<id>" (its built copy in the data folder), and a
    // "{data}" that still arrives is filled here with RECOMPLAUNCHER_DATA (or recompdata next to the exe)
    {
        wchar_t exe[MAX_PATH * 2] = L"";
        GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
        std::wstring dir = exe;
        dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
        if (rom.rfind("--jogo=", 0) == 0)
        {
            const std::string id = rom.substr(7);
            static const struct { const char* id; uint32_t tid; } kIds[] = {
                { "ultramoon", 0x001B5100 }, { "ultrasun", 0x001B5000 }, { "sun", 0x00164800 }, { "moon", 0x00175E00 } };
            rom.clear();
            for (const auto& k : kIds)
                if (id == k.id)
                    if (const Jogos::Jogo* j = Jogos::Por(0x0004000000000000ull | k.tid))
                        rom = Narrow(Jogos::PastaMontada(dir) + L"jogo\\" + j->cxi);
            if (rom.empty() || !FileUtil::Exists(rom))
            {
                LOG_CRITICAL(Frontend, "--jogo={}: o jogo preparado nao foi encontrado ({})", id, rom);
                return 2;   // (RecompLauncher shows recomplauncher.json's exit_codes "2": press Set Up Again)
            }
        }
        else if (const size_t p = rom.find("{data}"); p != std::string::npos)
        {
            const wchar_t* d = _wgetenv(L"RECOMPLAUNCHER_DATA");
            std::wstring base = d && *d ? std::wstring(d) : dir + L"recompdata";
            while (!base.empty() && (base.back() == L'\\' || base.back() == L'/')) base.pop_back();
            rom.replace(p, 6, Narrow(base));
            // (v0.7, Astra R08) one data folder for everything: with the fallback, the native code (PastaMontada, the
            // recomp host) is looked for in that same folder's build\, not next to the exe while the game came from it
            if (!d || !*d) _wputenv_s(L"RECOMPLAUNCHER_DATA", base.c_str());
        }
    }
    // installed by the installer: the game next to the exe (jogo\<cxi>), no ROM needed.
    // Each installed game has its own "Jogar Pokemon <jogo>.bat" that passes its cxi; opened
    // without one, the first installed game of jogos.h (Ultra Moon, Ultra Sun, Sun, Moon) is used.
    if (rom.empty())
    {
        wchar_t exe[MAX_PATH * 2] = L"";
        GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
        std::wstring dir = exe;
        dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
        for (const Jogos::Jogo& j : Jogos::kJogos)
        {
            const std::string installed = Narrow(Jogos::PastaMontada(dir) + L"jogo\\" + j.cxi);
            if (FileUtil::Exists(installed)) { rom = installed; break; }
        }
    }
#endif
    if (rom.empty())
    {
        std::ifstream f(P(RomPathFile()));
        std::getline(f, rom);
        // (background tests never ask: the person may be typing with Shift held)
        if ((!rom.empty() && !FileUtil::Exists(rom)) || (!hidden && (GetAsyncKeyState(VK_SHIFT) & 0x8000))) rom.clear();
    }
    if (rom.empty() && !hidden)
    {
        rom = PickRom();
        if (!rom.empty()) { std::ofstream f(P(RomPathFile())); f << rom; }
    }
    if (rom.empty()) return 2;   // (cancelled: no session was opened, so the launcher sees no crash)
    // (03/12) the launcher's crash report. (04/12, v0.3, Astra 6ª #36) opened only after the ROM was chosen
    if (!hidden || getenv("PORTE_TESTE_SESSAO")) Sessao("aberta");

    // (25/12, issue #53) the Steam Controllers (2015 and 2026): outside Steam they are only a mouse and a keyboard to Windows, unless the game talks to
    // them itself. SDL 2 has the 2015 one, off by default; the 2026 one was brought from SDL 3. PORTE_STEAM_CONTROLLER=0: as before
    if (!(getenv("PORTE_STEAM_CONTROLLER") && atoi(getenv("PORTE_STEAM_CONTROLLER")) == 0)) SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_STEAM, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMECONTROLLER) != 0)
    {
        Error(ErroDoWindows());
        if (!hidden || getenv("PORTE_TESTE_SESSAO")) Sessao("fechada");   // (explained on screen, not a crash)
        return 1;
    }
    for (const auto& m : Service::service_module_map) Settings::values.lle_modules.emplace(m.name, false);
    InputCommon::Init();   // after SDL_Init: it then leaves the event loop to us
    Input::RegisterFactory<Input::MotionDevice>("porte_motion", std::make_shared<PorteMotion::Factory>());   // (03/12) Controles > Giroscópio
    Input::RegisterFactory<Input::AnalogDevice>("porte_analogico", std::make_shared<PorteAnalogico::Factory>());
    ApplyKeys();
    ApplyBgColor();

    Settings::values.use_vsync.SetValue(gCfg.vsync);
    // (22/12) the first window (800x960) was taller than a 1366x768 screen: its title bar was above the top edge, out of reach.
    // It gets smaller (same shape) until it fits above the taskbar with its title bar. PORTE_TELA_TESTE=<w>,<h>: that space (test)
    int winX = SDL_WINDOWPOS_CENTERED, winY = SDL_WINDOWPOS_CENTERED;
    {
        SDL_Rect d { 0, 0, 0, 0 };
        const char* tt = getenv("PORTE_TELA_TESTE");
        const bool ok = tt ? sscanf(tt, "%d,%d", &d.w, &d.h) == 2 : !hidden && SDL_GetDisplayUsableBounds(0, &d) == 0;
        const int borda = GetSystemMetrics(SM_CYCAPTION) + GetSystemMetrics(SM_CYSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
        if (ok && d.w >= 320 && d.h - borda >= 240)
        {
            const float f = std::min({ 1.f, d.w / (float)gCfg.winW, (d.h - borda) / (float)gCfg.winH });
            if (f < 1.f)
            {
                fprintf(stderr, "janela: %dx%d não cabe na tela (%dx%d livres)", gCfg.winW, gCfg.winH, d.w, d.h - borda);
                gCfg.winW = std::max(320, (int)(gCfg.winW * f));
                gCfg.winH = std::max(240, (int)(gCfg.winH * f));
                fprintf(stderr, " -> %dx%d\n", gCfg.winW, gCfg.winH);
            }
            winX = d.x + (d.w - gCfg.winW) / 2;
            winY = d.y + borda + (d.h - borda - gCfg.winH) / 2;
        }
    }
    if (!gWindow.Create(gCfg.winW, gCfg.winH, hidden, kGameName, winX, winY))
    {
        Error(ErroDoWindows());
        if (!hidden) Sessao("fechada");   // (an error already explained on screen, not a crash)
        return 1;
    }
    gHiddenRun = hidden;
    if (getenv("PORTE_DUAL")) gCfg.dualWindow = atoi(getenv("PORTE_DUAL")) != 0;   // testing aid
    if (!CreateWindow2())
    {
        Error(ErroDoWindows());
        if (!hidden) Sessao("fechada");
        return 1;
    }
    SyncDual();
    InitUi();
    AchLoadPics();
    if (getenv("PORTE_FRAMEGEN")) gCfg.frameGen = atoi(getenv("PORTE_FRAMEGEN")) != 0;   // testing aid
    if (getenv("PORTE_RATE")) gCfg.fgRate = atoi(getenv("PORTE_RATE"));                   // testing aid
    Porte::gHooks.onSwap = OnSwap;
    Porte::gHooks.buildUi = BuildUi;
    Porte::gHooks.onPresented = OnPresented;
    Porte::gHooks.shotWanted = ShotWanted;
    AvisoCtlInicia();
    CameraQr::Prepara();
    SyncPresenter();
    if (gCfg.maximizada && !hidden) SDL_MaximizeWindow(gWindow.win);
    if (gCfg.fullscreen && !hidden) SetFullscreen(true);

    auto& system = Core::System::GetInstance();
    Frontend::RegisterDefaultApplets(system);
    system.RegisterImageInterface(std::make_shared<Frontend::ImageInterface>());

#ifdef PORTE_RECOMP_ON
    {
        // MotoResenhaZ (fase B): with the native code next to the exe there is no JIT -- Azahar's
        // interpreter only runs what is not native. PORTE_MOTOR=jit: the hybrid of before
        wchar_t exe[MAX_PATH * 2] = L"";
        GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
        std::wstring dir = exe;
        dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
        const char* motor = getenv("PORTE_MOTOR");
        const char* rec = getenv("PORTE_RECOMP");
        // which game (read from the ROM's header): each one has its own native code
        if (const Jogos::Jogo* j = Jogos::Por(Jogos::TitleDoArquivo(Widen(rom)))) Jogos::gAtual = j;
        bool nativeDll = GetFileAttributesW((Jogos::PastaMontada(dir) + Jogos::gAtual->dll).c_str()) != INVALID_FILE_ATTRIBUTES;
        {
            // (05/12; v0.7) an update of this game installed (1.2): native code only with that version's DLL
            // (<name>_v12.dll, made by the installer from the update); without it the JIT (fast) - the 1.0 DLL is refused
            // anyway by the code fingerprint, and the interpreter alone ran at ~70%
            char sub[64];
            snprintf(sub, sizeof(sub), "title/0004000e/%08x", (unsigned)Jogos::gAtual->tidLow);
            const std::string upd = FileUtil::GetUserPath(FileUtil::UserPath::SDMCDir) +
                                    "Nintendo 3DS/00000000000000000000000000000000/00000000000000000000000000000000/" + sub;
            if (FileUtil::Exists(upd))
            {
                PorteLog::Rel("%s atualização 1.2 do jogo instalada", PorteLog::RelHora().c_str());
                std::wstring v12 = Jogos::gAtual->dll;
                v12 = v12.substr(0, v12.size() - 4) + L"_v12.dll";
                const bool temV12 = GetFileAttributesW((Jogos::PastaMontada(dir) + v12).c_str()) != INVALID_FILE_ATTRIBUTES;
                // (11/12, v0.7) the update lives in the data folder all installs share: an install WITHOUT its native code
                // (another folder, an older version) runs the base game instead - fast and with its 1.0 states - rather
                // than the update through the slow JIT. PORTE_USAR_ATUALIZACAO=1: the update anyway (test)
                const char* forca = getenv("PORTE_USAR_ATUALIZACAO");
                if (temV12 || (forca && atoi(forca) == 1))
                {
                    nativeDll = temV12;
                    fprintf(stderr, "motor: atualização instalada; código nativo da atualização %s\n", nativeDll ? "presente" : "ausente: JIT");
                }
                else
                {
                    Common::g_porte_sem_atualizacao = true;
                    fprintf(stderr, "motor: atualização instalada, mas esta instalação não tem o código nativo dela: roda a versão base (1.0)\n");
                }
            }
        }
        const bool useJit = !nativeDll || (rec && atoi(rec) == 0) || (motor && strcmp(motor, "jit") == 0);
        Settings::values.use_cpu_jit.SetValue(useJit);
        fprintf(stderr, "motor: %s\n", useJit ? "JIT (híbrido)" : "MotoResenhaZ (nativo + interpretador, sem JIT)");
    }
#endif
    ApplyInterp();   // the menu's interpolation (Gráficos > Fluidez), before the first renderer
    Common::g_porte_som_antigo = getenv("PORTE_SOM_ANTIGO") != nullptr;   // (v0.7, test aid)
    if (getenv("PORTE_16X9")) gCfg.widescreen = atoi(getenv("PORTE_16X9")) != 0;   // (testing aid)
    ApplyWide();
    // (0.9) the mods folder the emulator reads is built from the list BEFORE the ROM loads (its LayeredFS reads it then)
    {
        u64 tid = 0;
        if (auto ld = Loader::GetLoader(rom)) ld->ReadProgramId(tid);
        if (const Jogos::Jogo* j = Jogos::Por(tid)) ModMonta(tid, j->nome);
    }
    if (!Precomp::arquivo.empty() && !Settings::values.use_disk_shader_cache.GetValue())   // (0.9) nothing to precompile
    {
        fprintf(stderr, "precompilar: o cache de shaders no disco está desligado\n");
        return 7;
    }
    EscolhePlacaVideo();   // (21/12) Settings::physical_device before the renderer is made (inside system.Load)
    // (23/12, issue #47) a PC with no Vulkan at all (old graphics card, or its driver missing): the renderer throws, and that was a crash
    // window with nothing the player could use. Only when no card was found: any other error keeps the crash report
    const auto result = [&] {
        try { return system.Load(gWindow, rom, &gWindow2); }
        catch (const std::exception& e)
        {
            if (!gPlacas.empty()) throw;
            fprintf(stderr, "vídeo: %s\n", e.what());
        }
        std::string placa;
        DISPLAY_DEVICEW d { sizeof(d) };
        for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &d, 0); i++)
            if (d.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) placa = Narrow(d.DeviceString);
        Error(T("O jogo precisa de uma placa de vídeo com Vulkan, e não encontrei nenhuma neste PC.", "The game needs a graphics card with Vulkan, and none was found on this PC.") +
              (placa.empty() ? std::string() : "\n\n" + std::string(T("Placa do Windows: ", "Card seen by Windows: ")) + placa) +
              T("\n\n1. Instale o driver mais novo da placa, pelo site da NVIDIA, AMD ou Intel, e reinicie o PC.\n2. Se continuar assim, a placa é antiga demais e não tem Vulkan: infelizmente o jogo não roda nela.",
                "\n\n1. Install the newest driver for the card, from the NVIDIA, AMD or Intel website, and restart the PC.\n2. If this message comes back, the card is too old to have Vulkan: unfortunately the game cannot run on it."));
        if (!hidden || getenv("PORTE_TESTE_SESSAO")) Sessao("fechada");
        fflush(stderr);
        TerminateProcess(GetCurrentProcess(), 5);   // (the half-made system cannot be taken apart: that was a second crash)
        return Core::System::ResultStatus::ErrorUnknown;
    }();
    if (result != Core::System::ResultStatus::Success)
    {
        if (result == Core::System::ResultStatus::ErrorLoader_ErrorEncrypted)
            Error(T("Essa ROM está criptografada. Use a sua cópia descriptografada (extraída do seu console).",
                    "This ROM is encrypted. Use your decrypted copy (dumped from your console)."));
        else if (result == Core::System::ResultStatus::ErrorLoader_ErrorInvalidFormat)
            Error(T("Esse arquivo não é uma ROM de 3DS que o jogo consegue abrir (.3ds, .cci ou .cxi). Escolha a ROM do jogo.",
                    "That file is not a 3DS ROM the game can open (.3ds, .cci or .cxi). Choose the game's ROM."));
        else if (GetFileAttributesW(Widen(rom).c_str()) == INVALID_FILE_ATTRIBUTES)   // (27/12: it was "error 2")
            Error(T("Não encontrei o arquivo da ROM. Ele pode ter sido movido, renomeado ou estar num disco desconectado. Abra o jogo de novo e escolha a ROM.",
                    "The ROM file was not found. It may have been moved or renamed, or be on a disconnected drive. Open the game again and choose the ROM."));
        else if (result == Core::System::ResultStatus::ErrorLoader_ErrorPatches || result == Core::System::ResultStatus::ErrorLoader_ErrorPatchesInvalidTitle)
            Error(T("Um dos mods não serve para esta versão do jogo. Desligue os mods e tente de novo.", "One of the mods is not for this version of the game. Turn the mods off and try again."));
        else
            Error(T("Não consegui abrir a ROM. O arquivo pode estar incompleto ou danificado: copie a ROM do seu console de novo.",
                    "Could not open the ROM. The file may be incomplete or damaged: copy the ROM from your console again.") + "\n\n(" + T("Erro", "Error") + " " + std::to_string((int)result) + ")");
        DeleteFileW(Widen(RomPathFile()).c_str());   // ask again next time
        if (!hidden) Sessao("fechada");
        return 3;
    }
    system.GetAppLoader().ReadProgramId(gProgramId);
    // (20/12, issue #34, testing aid) PORTE_IDIOMA_SISTEMA=<n>: the 3DS system language (0 JP, 1 EN, 2 FR, 3 DE, 4 IT, 5 ES,
    // 6 ZH, 7 KO...) set before the game first runs (it reads it at start); not written to the NAND
    if (const char* il = getenv("PORTE_IDIOMA_SISTEMA"))
        if (auto cfgm = Service::CFG::GetModule(system))
        {
            cfgm->SetSystemLanguage((Service::CFG::SystemLanguage)atoi(il));
            fprintf(stderr, "idioma do sistema (teste): %d\n", atoi(il));
        }
    // (05/12) the code version's fingerprint for the save states, taken NOW: the game's module loader rewrites stubs of the
    // main program while it runs, so a later reading differs inside the same version
    gAssinatura = AssinaturaCodigo();
    fprintf(stderr, "program_id=%016llX\n", (unsigned long long)gProgramId);
    gModNoBoot = ModActiveNameDisco();
    if (!gModNoBoot.empty())
        fprintf(stderr, "mods: no início = %s (%s)\n", gModNoBoot.c_str(),
                ModTemRomfs(ModActiveDir()) ? "com romfs" : "SEM romfs: o jogo não vai mudar");
    PorteLog::Rel("%s mods: %s", PorteLog::RelHora().c_str(), gModNoBoot.empty() ? "nenhum" : gModNoBoot.c_str());
#ifdef PORTE_GAME_UM
    // the four Alola games: the window says which one is running
    if (const Jogos::Jogo* j = Jogos::Por(gProgramId))
    {
        Jogos::gAtual = j;
        static const std::string& name = *new std::string(std::string("Pokémon ") + j->nome);   // (never destroyed: the crash report uses it)
        kGameName = name.c_str();
        gJogoConfirmado = true;
        if (!getenv("PORTE_HIDDEN") || getenv("PORTE_TESTE_SESSAO")) Sessao("aberta");   // (Astra L12) now with the real title
        SDL_SetWindowTitle(gWindow.win, kGameName);
        {   // (27/12) the save before the game reads it: a read-only file (copied from somewhere) could not be saved over, and with the file
            // deleted but its folder still there the game said "corrupted" forever instead of starting a new adventure
            const std::wstring save = Widen(GameSavePath());
            const DWORD at = GetFileAttributesW(save.c_str());
            if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW(save.c_str(), at & ~FILE_ATTRIBUTE_READONLY);
            if (at == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND)
                RemoveDirectoryW(std::filesystem::path(save).parent_path().c_str());   // (only an EMPTY folder can go this way)
        }
        if (gCfg.saveBackup && (!getenv("PORTE_HIDDEN") || getenv("PORTE_AUTOLOAD_TESTE"))) BackupGameSave();   // Saves > Backup automático
        fprintf(stderr, "jogo: %s\n", kGameName);
        PorteLog::Rel("%s jogo: %s", PorteLog::RelHora().c_str(), kGameName);
        if (!getenv("PORTE_HIDDEN") || getenv("PORTE_TELE_URL")) ContagemAnonima(j->nome, AtualizacaoInstalada() ? "1.2" : "1.0");   // (v0.6) moved from the launcher; (0.8.1) + 1.0 / 1.2
    }
    else
        Toast(T("Aviso: essa ROM não parece ser Pokémon Sun, Moon, Ultra Sun ou Ultra Moon",
                "Warning: this ROM does not look like Pokémon Sun, Moon, Ultra Sun or Ultra Moon"));
#else
    if ((gProgramId & 0xFFFFFFFF) != kGameTitleLow)
        Toast(T("Aviso: essa ROM não parece ser Pokémon " PORTE_GAME_LETTER, "Warning: this ROM does not look like Pokémon " PORTE_GAME_LETTER));
#endif
    system.GPU().ApplyPerProgramSettings(gProgramId);
    ApplyLive();
    if (!hidden || getenv("PORTE_AUTOLOAD_TESTE")) LeMarcaRestauracao();
    // (22/11) Discord: background tests only with PORTE_DISCORD_TESTE=<id>. (04/12, v0.3, Astra 6ª #35/#42) started
    // only now, with the game known from the ROM (no thread alive on the early exits, and the right name)
    if (const char* dt = getenv("PORTE_DISCORD_TESTE")) DiscordRpc::Start(dt, kGameName);
    else if (gCfg.discord && !hidden) DiscordRpc::Start(gCfg.discordId.empty() ? DiscordRpc::kDiscordIdPadrao : gCfg.discordId, kGameName);
#ifdef PORTE_RECOMP_ON
    {
        wchar_t exe[MAX_PATH * 2] = L"";
        GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
        std::wstring dir = exe;
        dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
        Recomp::SemBorrao(gCfg.semBorrao);   // (04/12) Gráficos > Remover borrão (applied when the native code goes on)
        Recomp::SemContorno(gCfg.semContorno);   // (22/12) Gráficos > Remover contornos (idem)
        CarregaMinis();   // (0.5) the save states' miniatures of this game
        if (Recomp::Start(system, dir)) fprintf(stderr, "código nativo ligado\n");
    }
#endif

    gShotAt = getenv("PORTE_SHOTAT") ? atoi(getenv("PORTE_SHOTAT")) : 0;
    const Uint64 start = SDL_GetTicks64();
    gStart = start;
    RewindStart(system);
    gSessionStart = start;
    Uint64 lastStats = start;
    timeBeginPeriod(1);   // 1 ms sleeps, for in-between frames every few ms
    system.frame_limiter.SetWaitCallback(LimiterWait);
    while (gRunning)
    {
        gProfVoltas++;
        std::unique_lock<std::recursive_mutex> uiLock(gUiMutex);
        // (22/11) a controller that never sent its "added" event to this loop (already plugged in / taken by something
        // else) stayed unopened: no controller as far as the button icons knew. Looked for every half second
        {
            static Uint64 lastPadScan = 0;
            const Uint64 nowPad = SDL_GetTicks64();
            if (gPad && !SDL_GameControllerGetAttached(gPad)) PadSaiu();   // (24/12: whatever happened to its "removed" event)
            if (!gPad && nowPad - lastPadScan > 500)
            {
                lastPadScan = nowPad;
                for (int i = 0; i < SDL_NumJoysticks(); i++)
                    if (PadServe(i) && (gPad = SDL_GameControllerOpen(i)) != nullptr)
                    {
                        gPadType = (int)SDL_GameControllerGetType(gPad);
                        PadSensores();
                        LOG_INFO(Frontend, "porte: controle aberto pela busca: {} (tipo {})", SDL_GameControllerName(gPad) ? SDL_GameControllerName(gPad) : "?", gPadType.load());
                        break;
                    }
            }
        }
        MotionUpdate();   // (03/12) the 3DS motion sensor
        if (system.IsPoweredOn()) system.DSP().porte_volume.store(Settings::Volume(), std::memory_order_relaxed);   // (04/12, Astra 7ª #11)
        if (Porte::gApresentadorFalhou.exchange(false))   // (04/12, Astra 6ª #11) nothing could ever reach the screen
        {
            ErroFatal(T("A placa de vídeo não conseguiu iniciar a tela do jogo (Vulkan). Atualize o driver da placa de vídeo e abra de novo.",
                    "The graphics card could not start the game screen (Vulkan). Update the graphics driver and open the game again."), "Vulkan: the presenter could not start");
            gEmuParou = -1;   // (the session ends as "erro": the launcher offers the report)
            gRunning = false;
        }
        if (static bool dito = false; !dito && Common::g_porte_efeitos_recusados > 0)   // (30/12, issue #57) in the short log: it goes with the reports
        {
            dito = true;
            PorteLog::Rel("%s a placa recusou preparar um efeito (%s): ele fica de fora", PorteLog::RelHora().c_str(), Common::g_porte_efeito_erro);
        }
        RamVigia();   // (23/12) the ceiling for the RAM
        CameraQr::Tick();
        {
            static double falhaEm = 0;   // (24/12: nobody was told)
            if (gModsFalha) { gModsFalha = false; falhaEm = NowSec() + 5; }
            if (falhaEm && NowSec() > falhaEm)
            {
                falhaEm = 0;
                Toast(T("Os mods não entraram por inteiro: um arquivo está em uso por outro programa, ou o disco está cheio. Reinicie o jogo para tentar de novo.",
                        "The mods did not go in completely: a file is in use by another program, or the disk is full. Restart the game to try again."), 12000);
            }
        }
        SaveConfigFlush();   // (12/12) a gravação do config.ini adiada por uma rajada (no máximo a cada 0,5 s)
        AvisosPlacaVideo();  // (21/12) integrated card / low VRAM notices
        SDL_Event e;
        while (SDL_PollEvent(&e))
        {
            if (PorteLog::on)   // (log avançado: keys, controllers, window)
            {
                if (e.type == SDL_KEYDOWN && !e.key.repeat) PorteLog::Line("tecla: %s%s", SDL_GetScancodeName(e.key.keysym.scancode), gMenu.open ? " (menu)" : "");
                else if (e.type == SDL_CONTROLLERDEVICEADDED) PorteLog::Line("controle conectado: %s", SDL_GameControllerNameForIndex(e.cdevice.which) ? SDL_GameControllerNameForIndex(e.cdevice.which) : "?");
                else if (e.type == SDL_CONTROLLERDEVICEREMOVED) PorteLog::Line("controle desconectado");
                else if (e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONUP)
                    PorteLog::Line("controle: %s%s", SDL_GameControllerGetStringForButton((SDL_GameControllerButton)e.cbutton.button), e.type == SDL_CONTROLLERBUTTONUP ? " solto" : "");
                else if (e.type == SDL_RENDER_DEVICE_RESET) PorteLog::Line("AVISO: dispositivo de vídeo reiniciado");
                else if (e.type == SDL_WINDOWEVENT)
                {
                    static const char* wn[] = { "?", "mostrada", "escondida", "exposta", "movida", "redimensionada", "tamanho mudou", "minimizada",
                                                "maximizada", "restaurada", "mouse entrou", "mouse saiu", "ganhou foco", "perdeu foco", "fechar", "foco", "teste", "monitor" };
                    const int we = e.window.event;
                    if (we != SDL_WINDOWEVENT_EXPOSED && we != SDL_WINDOWEVENT_ENTER && we != SDL_WINDOWEVENT_LEAVE && we != SDL_WINDOWEVENT_MOVED)
                        PorteLog::Line("janela: %s %d %d", we < 18 ? wn[we] : "?", e.window.data1, e.window.data2);
                }
            }
            if (AvisoCtlEvento(e)) continue;   // (23/12, the page with the controls)
            if (!gMenu.open && LayoutEditEvent(e)) continue;   // (Personalizar posição das telas)
            if (!gMenu.open && PhotoEvent(e)) continue;   // (modo foto: its keys and mouse)
            // Controles > Touchpad como toque: the controller's touchpad (0..1 on both axes) is the bottom screen
            if ((e.type == SDL_CONTROLLERTOUCHPADDOWN || e.type == SDL_CONTROLLERTOUCHPADMOTION || e.type == SDL_CONTROLLERTOUCHPADUP) && gCfg.padTouch && !gMenu.open)
            {
                if (e.ctouchpad.finger == 0)
                {
                    // (22/12, Astra F03) with two windows the bottom screen is on the other one (the core refuses the touch on
                    // the window without it); a touch ends on the window it started on
                    static int janela = 0;
                    if (e.type == SDL_CONTROLLERTOUCHPADDOWN) janela = Window2Shown() && !gWindow.GetFramebufferLayout().bottom_screen_enabled ? 1 : 0;
                    SdlWindow& W = janela ? gWindow2 : gWindow;
                    const auto& r = W.GetFramebufferLayout().bottom_screen;
                    const unsigned fx = r.left + (unsigned)(std::clamp(e.ctouchpad.x, 0.f, 1.f) * (r.right - r.left - 1));
                    const unsigned fy = r.top + (unsigned)(std::clamp(e.ctouchpad.y, 0.f, 1.f) * (r.bottom - r.top - 1));
                    if (e.type == SDL_CONTROLLERTOUCHPADDOWN)
                    {
                        const bool ok = ToqueDesce(W, janela, fx, fy);
                        fprintf(stderr, "touchpad: toque na janela %d em %u,%u: %s\n", janela + 1, fx, fy, ok ? "aceito" : "recusado");
                    }
                    else if (e.type == SDL_CONTROLLERTOUCHPADMOTION) { unsigned tx = (unsigned)fx, ty = (unsigned)fy; if (!janela) ToqueNoRecorte(tx, ty); W.TouchMoved(tx, ty); }
                    else ToqueSobe(W, janela);
                }
                continue;
            }
            switch (e.type)
            {
            case SDL_QUIT: gRunning = false; break;
            case SDL_WINDOWEVENT:
                // the X of the window
                if (e.window.event == SDL_WINDOWEVENT_CLOSE && e.window.windowID == SDL_GetWindowID(gWindow.win))
                    gRunning = false;
                // closing the second window turns two-window mode off
                else if (e.window.event == SDL_WINDOWEVENT_CLOSE && gWindow2.win && e.window.windowID == SDL_GetWindowID(gWindow2.win))
                {
                    gCfg.dualWindow = false;
                    ApplyLive();
                }
                else if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED && gWindow2.win && e.window.windowID == SDL_GetWindowID(gWindow2.win))
                    gWindow2.Resized();
                else if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
                {
                    gWindow.Resized();
                    // (22/12) maximized: remembered as that, and the size to go back to stays (before, the next start
                    // opened a loose window as big as the screen)
                    if (!gCfg.fullscreen && !IsIconic(gWindow.hwnd))
                    {
                        gCfg.maximizada = IsZoomed(gWindow.hwnd) != 0;
                        if (!gCfg.maximizada) SDL_GetWindowSize(gWindow.win, &gCfg.winW, &gCfg.winH);
                    }
                }
                else if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
                {
                    SoltaTudo();
                    ComboFim(~0u);
                    if (gTurbo && !gCfg.turboToggle) { gTurbo = false; ApplyTurbo(); }
                }
                break;
            case SDL_DROPFILE:
                if (CameraQr::Ativa()) CameraQr::Arquivo(Widen(e.drop.file));
                else Toast(T("Para ler um QR: abra o QR Scanner do jogo (menu X) e solte a imagem de novo", "To read a QR code: open the game's QR Scanner (X menu) and drop the picture again"), 5000);
                SDL_free(e.drop.file);
                break;
            case SDL_KEYDOWN:
                if (e.key.keysym.scancode == SDL_SCANCODE_V && (e.key.keysym.mod & KMOD_CTRL) && !gMenu.open && CameraQr::Ativa())
                {
                    if (!e.key.repeat) CameraQr::Cola();
                    break;
                }
                if (gMenu.open)
                {
                    // (10/12, v0.6.1, Astra S02/F08) a held Enter / Space repeats: those repeats never activate an item
                    // (a long press confirmed a backup restore by itself) and nothing repeated is taken as a new key
                    const SDL_Scancode sc = e.key.keysym.scancode;
                    const bool ativa = sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_SPACE;
                    if (!(e.key.repeat && (ativa || gMenu.waitKey >= 0 || gMenu.waitHot >= 0 || gMenu.waitTecla >= 0))) MenuKey(sc);
                }
                else if (!HotKey(e.key.keysym.scancode, e.key.repeat) && !e.key.repeat)
                {
                    EntradaLog::Tecla(e.key.keysym.scancode);
                    gTeclaHeld[e.key.keysym.scancode] = true;
                    InputCommon::GetKeyboard()->PressKey(e.key.keysym.scancode);
                }
                break;
            case SDL_KEYUP:
                if (e.key.keysym.scancode == gCfg.hot[H_Turbo] && !gCfg.turboToggle) { gTurbo = false; ApplyTurbo(); }
                if (e.key.keysym.scancode == gCfg.hot[H_Espiar] && gEspiarTecla) { gEspiarTecla = false; EspiarAtualiza(); }
                gTeclaHeld[e.key.keysym.scancode] = false;
                if (!PadSegura(e.key.keysym.scancode)) InputCommon::GetKeyboard()->ReleaseKey(e.key.keysym.scancode);
                break;
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEMOTION:
            case SDL_MOUSEBUTTONUP:
            case SDL_MOUSEWHEEL:
            {
                float x = 0, y = 0;
                int mx, my;
                SDL_GetMouseState(&mx, &my);   // (the wheel: where the mouse is now)
                // (0.5, Astra F2) a click / movement: its own position, not the mouse's when the queue gets to it
                if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) { mx = e.button.x; my = e.button.y; }
                else if (e.type == SDL_MOUSEMOTION) { mx = e.motion.x; my = e.motion.y; }
                const Uint32 wid = e.type == SDL_MOUSEMOTION ? e.motion.windowID : e.type == SDL_MOUSEWHEEL ? e.wheel.windowID : e.button.windowID;
                if (Window2Shown() && wid == SDL_GetWindowID(gWindow2.win))
                {
                    gWindow2.ToDrawable(mx, my, x, y);
                    if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_RIGHT) OpenMenu();
                    else if (gMenu.open) break;
                    else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) ToqueDesce(gWindow2, 1, (unsigned)x, (unsigned)y);
                    else if (e.type == SDL_MOUSEMOTION && (e.motion.state & SDL_BUTTON_LMASK)) gWindow2.TouchMoved((unsigned)x, (unsigned)y);
                    else if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) ToqueSobe(gWindow2, 1);
                    break;
                }
                gWindow.ToDrawable(mx, my, x, y);
                if (gMenu.open)
                {
                    if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) MenuClick(x, y, 0);
                    else if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) gMenu.arrasto = -1;   // (0.5) the bar let go
                    else if (e.type == SDL_MOUSEWHEEL) MenuClick(x, y, e.wheel.y);
                    else if (e.type == SDL_MOUSEMOTION)
                    {
                        if (gMenu.arrasto >= 0 && (e.motion.state & SDL_BUTTON_LMASK)) ArrastaBarra(x);   // (0.5) dragging a bar
                        else gMenu.arrasto = -1;
                        {
                            std::lock_guard<std::recursive_mutex> lk(gUiMutex);
                            gMenu.mx = x;
                            gMenu.my = y;
                        }
                        gMenu.hover = -1;
                        for (int i = 0; i < (int)gMenu.itemRects.size(); i++) if (gMenu.itemRects[i].Contains(x, y)) gMenu.hover = i;
                    }
                    break;
                }
                if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) ToqueDesce(gWindow, 0, (unsigned)x, (unsigned)y);
                else if (e.type == SDL_MOUSEMOTION && (e.motion.state & SDL_BUTTON_LMASK)) { unsigned tx = (unsigned)x, ty = (unsigned)y; ToqueNoRecorte(tx, ty); gWindow.TouchMoved(tx, ty); }
                else if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) ToqueSobe(gWindow, 0);
                else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_RIGHT) OpenMenu();
                break;
            }
            case SDL_CONTROLLERDEVICEADDED:
                if (!gPad && PadServe(e.cdevice.which))
                {
                    gPad = SDL_GameControllerOpen(e.cdevice.which);
                    if (gPad) { gPadType = (int)SDL_GameControllerGetType(gPad); PadSensores(); }
                }
                break;
            case SDL_CONTROLLERDEVICEREMOVED:
                if (gPad && !SDL_GameControllerGetAttached(gPad)) PadSaiu();
                break;
            case SDL_CONTROLLERBUTTONDOWN:
                if (gMenu.open && gMenu.waitCombo >= 0) ComboCaptura(e.cbutton.button, true);
                else if (ComboDesce(e.cbutton.button)) {}
                else if (gMenu.open && gMenu.waitPad >= 0)
                {
                    if (e.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE) gMenu.waitPad = -1;   // cancels
                    // (23/12, Astra F2) the right stick's click always opens the menu: it was taken here and then never worked in the game
                    else if (e.cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSTICK) Toast(T("Esse botão abre o menu: escolha outro", "That button opens the menu: choose another one"), 4000);
                    else PadAssign(e.cbutton.button);
                }
                else if (gMenu.open) PadMenuButton(e.cbutton.button);
                else if (e.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE || e.cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSTICK) OpenMenu();
                else if (!ComboEspera(e.cbutton.button)) PadButton(e.cbutton.button, true);
                break;
            case SDL_CONTROLLERBUTTONUP:
                if (gMenu.open && gMenu.waitCombo >= 0) ComboCaptura(e.cbutton.button, false);
                {
                    const bool toque = ComboSoltou(e.cbutton.button);   // (its release comes a moment later, ComboTick)
                    ComboSobe(e.cbutton.button);
                    if (!toque) PadButton(e.cbutton.button, false);
                }
                break;
            }
        }
        PollPadSticks();
        ComboTick();
        AchTick(system);
        RewindTick(system, !gPhoto.on && !(gMenu.open && gCfg.pauseInMenu) && !gUnfocusedPause);
        if (gTelaAnimando) TelaUnicaAplica();   // (v0.8: the slide between two layouts, every frame)
        // (v0.8) Tela única: what the game's UI says the player is looking at (tela_unica.h). Every 100 ms; a new
        // moment counts after two equal readings (no flicker). PORTE_DIAG_UI=1 also logs the whole view tree
        // (17/12, revisão) only with the Tela única on: it reads the game's views every 100 ms and, while the manager
        // is not found, scans the code every 3 s - nothing else uses it
        if (system.IsPoweredOn() && gCfg.telaUnica)
        {
            static Uint64 proxima = 0, proximaProcura = 0;
            static u64 jogoDoDetector = 0;
            static TelaUnica::Momento candidato = TelaUnica::Momento::Desconhecido;
            static std::string arvoreAntes;
            const Uint64 agora = SDL_GetTicks64();
            if (agora >= proxima)
                if (auto proc = system.Kernel().GetCurrentProcess())
                {
                    proxima = agora + 100;
                    auto& mem = system.Memory();
                    TelaUnica::Acesso ac;
                    ac.valido = [&](u32 a) { return a != 0 && mem.IsValidVirtualAddress(*proc, a); };
                    ac.r32 = [&](u32 a) -> u32 { return mem.IsValidVirtualAddress(*proc, a) ? mem.Read32(a) : 0; };
                    ac.r8 = [&](u32 a) -> u8 { return mem.IsValidVirtualAddress(*proc, a) ? mem.Read8(a) : 0; };
                    ac.bloco = [&](u32 a, u8* d, size_t n) { if (!mem.IsValidVirtualAddress(*proc, a)) return false; mem.ReadBlock(*proc, a, d, n); return true; };
                    if (jogoDoDetector != gProgramId) { gTelaDet = TelaUnica::Detector(); jogoDoDetector = gProgramId; proximaProcura = 0; }
                    if (!gTelaDet.Ponteiro() && agora >= proximaProcura && gProgramId)
                    {
                        proximaProcura = agora + 3000;
                        const bool achou = gTelaDet.Procura(ac);
                        fprintf(stderr, "tela única: gerenciador de views %s %08X (padrão achado %d vezes)\n", achou ? "em" : "NÃO achado",
                                gTelaDet.Ponteiro(), gTelaDet.Achados());
                    }
                    if (gTelaDet.Ponteiro())
                    {
                        const auto views = gTelaDet.Views(ac);
                        const TelaUnica::Momento m0 = TelaUnica::Detector::Classifica(views);
                        {
                            // (16/12 noite 6) which buttons the battle panel shows: the move list while it is on screen,
                            // else the choice; neither (the game's slides, the turn) keeps the last; none out of battle
                            // The move list's view has one word per move (+0x138, every 0x24) that turns 1 when the list
                            // becomes the Z moves (measured 16/12: states 7 and 8, the only words that differ besides the
                            // cursor): then the Z-POWER button is gone and the Z move's bar crosses the screen (shape 3)
                            bool btl = false, golpes = false, escolha = false, z = false;
                            int temGolpe = 0, zSlot = -1;
                            bool temZ = false;   // (17/12) bit k = move k exists: its word at +0x120 + 0x24 k (move number, low half)
                            for (const auto& vw : views)
                            {
                                btl = btl || vw.classe.rfind("btl::", 0) == 0;
                                if (!vw.visivel) continue;
                                if (vw.classe.find("BattleUISkillSelectLowerDraw") != std::string::npos)
                                {
                                    golpes = true;
                                    for (u32 k = 0; k < 4; k++) z = z || ac.r32(vw.endereco + 0x138 + 0x24 * k) == 1;
                                    for (u32 k = 0; k < 4; k++) if (ac.r32(vw.endereco + 0x120 + 0x24 * k) & 0xFFFF) temGolpe |= 1 << k;
                                    // (17/12) +0x128 of the move's block = its Z move (All-Out Pummeling 0x270 for Aura
                                    // Sphere on Sun): a Z move exists (the Z-POWER button), and which bar becomes it
                                    for (u32 k = 0; k < 4; k++) if (ac.r32(vw.endereco + 0x128 + 0x24 * k) & 0xFFFF) { temZ = true; if (zSlot < 0) zSlot = (int)k; }
                                }
                                escolha = escolha || vw.classe.find("BattleUIActSelectLowerDraw") != std::string::npos;
                            }
                            // value: 1 choice / 2 moves / 3 Z move chosen, + the moves that exist << 4, + 0x100 on Sun / Moon
                            const bool sunMoon = (gProgramId & 0xFFFFFFFF) == 0x00164800 || (gProgramId & 0xFFFFFFFF) == 0x00175E00;
                            gFormaBatalha = !btl ? 0 : golpes ? ((z ? 3 : 2) | (temGolpe << 4) | (sunMoon ? 0x100 : 0) | (temZ ? 0x200 : 0) | ((zSlot + 1) << 12))
                                          : escolha ? (1 | (sunMoon ? 0x100 : 0)) : gFormaBatalha;

                            gSelecaoBatalha = btl && (golpes || escolha);
                            bool outra = false;   // (17/12, revisão) counts after 2 readings: one that flashes does not blink the panel
                            if (btl)
                                for (const auto& vw : views)
                                {
                                    if (!vw.visivel) continue;
                                    const std::string& c = vw.classe;
                                    if (c.rfind("app::bag::", 0) == 0 || c.find("PokeList") != std::string::npos || c == "app::tool::MenuWindow" ||
                                        (vw.entrada && c.rfind("btl::", 0) == 0 && c.find("Lower") != std::string::npos && c.find("BG") == std::string::npos &&
                                         c.find("BattleUIActSelect") == std::string::npos && c.find("BattleUISkillSelect") == std::string::npos))
                                    { outra = true; break; }
                                }
                            static int outraN = 0;
                            outraN = outra ? std::min(outraN + 1, 9) : 0;
                            gOutraTelaBatalha = outraN >= 2;
                            // (testing aid) PORTE_DIAG_DUMPVIEW=<part of a class>: the view object's first 0x800 bytes
                            // (u32 words), once every 2 s, to compare two states of the same view
                            if (static const char* dv = getenv("PORTE_DIAG_DUMPVIEW"); dv)
                            {
                                static Uint64 dumpProx = 0;
                                if (agora >= dumpProx)
                                    for (const auto& vw : views)
                                        if (vw.visivel && vw.classe.find(dv) != std::string::npos)
                                        {
                                            dumpProx = agora + 2000;
                                            std::string t = "DUMPVIEW " + vw.classe + " @" + std::to_string(vw.endereco) + ":";
                                            for (u32 o = 0; o < 0x800; o += 4) { char b[16]; snprintf(b, sizeof b, " %08X", ac.r32(vw.endereco + o)); t += b; }
                                            fprintf(stderr, "%s\n", t.c_str());
                                            break;
                                        }
                            }
                        }
                        // a new moment and scene count after a few equal readings: 2 (0.2 s) for a clear one; 8 (0.8 s) for
                        // the weak ones - nothing waiting / not recognized - that the game also passes through in its own
                        // animations (paging the X menu turns its input off for a moment: the menu blinked out and back)
                        // (v0.8) paging the X menu turns its input off for a moment (it read as a field event and the menu
                        // blinked out and back): from inside the X menu there is no event without closing it first (closing
                        // gives the field back), so a "field event" while the menu is open is still the menu
                        TelaUnica::Momento m = m0;
                        if (gMomento == TelaUnica::Momento::MenuX && m == TelaUnica::Momento::CampoEvento) m = TelaUnica::Momento::MenuX;
                        const std::string chave = TelaUnica::Detector::Chave(m, views);
                        static std::string chaveCand;
                        static int iguais = 0;
                        iguais = (m == candidato && chave == chaveCand) ? iguais + 1 : 1;
                        candidato = m;
                        chaveCand = chave;
                        const bool fraco = m == TelaUnica::Momento::Desconhecido;   // (only the unknown waits longer now)
                        // (16/12) a small window that opens over a menu ("tela de baixo ativa") waits 0.4 s: one that just
                        // flashes open and closed no longer moves the screens
                        const bool janela = m == TelaUnica::Momento::BaixoAtivo;
                        if (iguais >= (fraco ? 8 : janela ? 4 : 2))
                        {
                            if (m != gMomento) { gMomento = m; fprintf(stderr, "tela única: momento = %s\n", TelaUnica::Nome(m)); }
                            if (chave != gCenaAtual) { gCenaAtual = chave; fprintf(stderr, "tela única: cena = %s\n", chave.c_str()); }
                        }
                        TelaUnicaAplica();   // (v0.8: only acts when the layout to show changed, or the window size)
                        if (static const bool diagRotom = getenv("PORTE_DIAG_ROTOM") != nullptr; diagRotom)   // (v0.8 study: the Rotom talk)
                        {
                            static std::string antes;
                            std::string t;
                            for (const auto& v : views)
                                if (v.classe.find("FieldMenu::") != std::string::npos)
                                {
                                    char b[48];
                                    t += " | " + v.classe.substr(v.classe.rfind(':') + 1);
                                    for (u32 o = 0xA0; o <= 0xD8; o += 4) { snprintf(b, sizeof(b), " %X=%X", o, ac.r32(v.endereco + o)); t += b; }
                                }
                            if (t != antes) { fprintf(stderr, "DIAGROTOM%s\n", t.c_str()); antes = t; }
                        }
                        if (static const bool diagUi = getenv("PORTE_DIAG_UI") != nullptr; diagUi)
                        {
                            std::string t;
                            for (const auto& v : views)
                                t += " |" + std::string(v.nivel, '>') + v.classe + (v.visivel ? " vis1" : " vis0") + (v.entrada ? " in1" : " in0");
                            if (t != arvoreAntes) { fprintf(stderr, "DIAGUI%s\n", t.c_str()); arvoreAntes = t; }
                        }
                    }
                }
        }
        {
            // scene detector: in a battle while the Battle module is loaded (the same in the four games)
            const bool battle = system.IsPoweredOn() && Recomp::ModuleLoaded("Battle");
            if (battle != gInBattle)
            {
                gInBattle = battle;
                if (battle)
                {
                    if (gBattles < 0) StatsLoad();
                    gBattles++;
                    StatsSave();
                }
                fprintf(stderr, "cena: %s (batalhas contadas: %lld)\n", battle ? "batalha" : "fora de batalha", gBattles);
                ApplyTurbo();   // (automatic / only-in-battle fast-forward)
            }
        }
        // Sistema > Continuar de onde parou: the "automático" state (slot 11) once the game has started (6 s)
        if (gCfg.autoLoadStart && (!gHiddenRun || getenv("PORTE_AUTOLOAD_TESTE")))
        {
            static bool autoDone = false;
            if (!autoDone && SDL_GetTicks64() - gStart > 6000)
            {
                autoDone = true;
                // (04/12, v0.3, Astra 6ª #20) the launcher has just restored a save of this game: the automatic state
                // is from before it, so this time the game starts from the restored save (the state stays for later)
                if (gSaveRestaurado)
                {
                    Toast(T("Save restaurado pelo launcher: começando por ele (o estado automático ficou guardado)",
                            "Save restored by the launcher: starting from it (the automatic state was kept)"));
                    fprintf(stderr, "estado automático NÃO carregado: save restaurado pelo launcher\n");
                }
                else if (Core::GetSaveStateInfo(gProgramId, 0, 11).time != 0 && EstadoDaVersao(11) && !EstadoDeOutraCompilacao(11))   // (0.8.1, S14)
                {
                    system.SendSignal(Core::System::Signal::Load, 11);
                    Toast(T("Continuando de onde você parou", "Continuing where you left off"));
                    fprintf(stderr, "estado automático carregado\n");
                }
            }
        }
#ifdef PORTE_RECOMP_ON
        Recomp::Tick(system);
#endif
        // testing aids for scripted play (background runs):
        //   PORTE_LOADSTATE=N  load state N after PORTE_LOADAT seconds (default 8: the game must be running)
        //   PORTE_PATH="U2000,A100,W500"  keys after PORTE_PATHAT seconds (default 3):
        //     U D L R A B X Y S(tart) E (select) + milliseconds held; W = wait;
        //     lower case u d l r = Circle Pad
        //   PORTE_SAVEAT=N  save state PORTE_SAVESLOT (default 9) at N seconds
        //   PORTE_FAST=1    no speed limit
        {
            const Uint64 el = SDL_GetTicks64() - start;
            static bool loaded = false, saved = false, fast = false;
            if (!fast && GETENV_ONCE("PORTE_FAST")) { fast = true; Settings::values.frame_limit.SetValue(0); }
            if (const char* ls = GETENV_ONCE("PORTE_LOADSTATE"); ls && !loaded && el >= (Uint64)(GETENV_ONCE("PORTE_LOADAT") ? atof(GETENV_ONCE("PORTE_LOADAT")) * 1000 : 8000))
            {
                loaded = true;
                system.SendSignal(Core::System::Signal::Load, (u32)atoi(ls));
                fprintf(stderr, "teste: carregar estado %s\n", ls);
            }
            if (const char* sa = GETENV_ONCE("PORTE_SAVEAT"); sa && !saved && el >= (Uint64)atoi(sa) * 1000)
            {
                saved = true;
                const int slot = GETENV_ONCE("PORTE_SAVESLOT") ? atoi(GETENV_ONCE("PORTE_SAVESLOT")) : 9;
                PedeSalvar(slot, false);
                fprintf(stderr, "teste: salvar estado %d\n", slot);
            }
            {
                static std::vector<double> fsAt;
                static size_t fsN = 0;
                static bool fsRead = false;
                if (!fsRead) { fsRead = true; if (const char* ft = getenv("PORTE_FS_TOGGLE")) for (const char* q = ft; *q;) { fsAt.push_back(atof(q)); while (*q && *q != ',') q++; if (*q) q++; } }
                if (fsN < fsAt.size() && el >= (Uint64)(fsAt[fsN] * 1000)) { fsN++; std::lock_guard<std::recursive_mutex> lk(gUiMutex); SetFullscreen(!gCfg.fullscreen); }
            }
            {   // testing aid: PORTE_POKE="08066628=1.7777778,..." writes those floats into the game's memory every pass
                static std::vector<std::pair<u32, float>> pokes;
                static bool pokeRead = false;
                if (!pokeRead)
                {
                    pokeRead = true;
                    if (const char* pk = getenv("PORTE_POKE"))
                        for (const char* q = pk; *q;)
                        {
                            char* e = nullptr;
                            const u32 a = (u32)strtoul(q, &e, 16);
                            if (!e || *e != '=') break;
                            pokes.push_back({ a, (float)atof(e + 1) });
                            while (*q && *q != ',') q++;
                            if (*q) q++;
                        }
                }
                if (!pokes.empty() && system.IsPoweredOn())
                    if (auto proc = system.Kernel().GetCurrentProcess())
                        for (auto [a, v] : pokes)
                            if (system.Memory().IsValidVirtualAddress(*proc, a)) { u32 bits; memcpy(&bits, &v, 4); system.Memory().Write32(a, bits); }
            }
            {   // (16/12, A1 teleporte) PORTE_POKE32="08123456=7,f:3FC1FD4=270:2,..." writes whole numbers ONCE at
                // PORTE_POKEAT seconds (default 0 = as soon as the game runs): ADDR = virtual address of the game,
                // f:OFFSET = physical offset in the FCRAM (as in PORTE_DUMPRAMAT's ram.bin); :1 / :2 / :4 = bytes (4)
                static bool poke32Done = false;
                if (const char* pk = GETENV_ONCE("PORTE_POKE32"); pk && !poke32Done && system.IsPoweredOn())
                {
                    const char* at = GETENV_ONCE("PORTE_POKEAT");
                    if (el >= (Uint64)((at ? atof(at) : 0.0) * 1000))
                        if (auto proc = system.Kernel().GetCurrentProcess())
                        {
                            poke32Done = true;
                            auto& mem = system.Memory();
                            const size_t fc = Core::g_porte_modo_3ds ? Memory::FCRAM_N3DS_SIZE : Memory::FCRAM_SIZE;
                            for (const char* q = pk; *q;)
                            {
                                const bool fis = (q[0] == 'f' || q[0] == 'F') && q[1] == ':';
                                if (fis) q += 2;
                                char* e = nullptr;
                                const u32 a = (u32)strtoul(q, &e, 16);
                                if (!e || *e != '=') break;
                                const u32 v = (u32)strtoul(e + 1, &e, 0);
                                int n = 4;
                                if (e && *e == ':') n = (int)strtol(e + 1, &e, 10);
                                if (n != 1 && n != 2) n = 4;
                                bool ok = false;
                                if (fis) { if ((size_t)a + n <= fc) { memcpy(mem.GetFCRAMPointer(a), &v, n); ok = true; } }
                                else if (mem.IsValidVirtualAddress(*proc, a))
                                {
                                    if (n == 1) mem.Write8(a, (u8)v); else if (n == 2) mem.Write16(a, (u16)v); else mem.Write32(a, v);
                                    ok = true;
                                }
                                fprintf(stderr, "poke32: %s%08X = %u (%d bytes) %s\n", fis ? "f:" : "", a, v, n, ok ? "escrito" : "RECUSADO (endereço inválido)");
                                while (*q && *q != ',') q++;
                                if (*q) q++;
                            }
                        }
                }
            }
            // PORTE_MENUOPENAT=s / PORTE_MENUTABAT=s: open the menu / go to the next tab at s seconds (animation test)
            static bool menuOpened = false, menuTabbed = false;
            if (const char* mo = GETENV_ONCE("PORTE_MENUOPENAT"); mo && !menuOpened && el >= (Uint64)(atof(mo) * 1000)) { menuOpened = true; std::lock_guard<std::recursive_mutex> lk(gUiMutex); OpenMenu(); }
            if (const char* mt = GETENV_ONCE("PORTE_MENUTABAT"); mt && !menuTabbed && el >= (Uint64)(atof(mt) * 1000)) { menuTabbed = true; std::lock_guard<std::recursive_mutex> lk(gUiMutex); SetPage((gMenu.page + 1) % P_Count); }
            // (0.5) PORTE_AVISO_TESTE=s: the "saved" notice at s seconds (what F5 shows)
            // (16/12, testing aids) PORTE_EDITAR_CENA=<s>: the scene editor opens at s seconds; PORTE_TECLAS="s:Nome;s:Nome:ms;...":
            // a key (SDL name: Right, Tab, F1, Return, Left Shift...) pressed at s seconds for ms milliseconds (100), as real events
            if (const char* ec = GETENV_ONCE("PORTE_EDITAR_CENA"); ec && el >= (Uint64)(atof(ec) * 1000))
            {
                static bool feito = false;
                if (!feito) { feito = true; std::lock_guard<std::recursive_mutex> lk(gUiMutex); IniciaEditorCena(); fprintf(stderr, "teste: editor da cena %s\n", gCenaAtual.c_str()); }
            }
            // (0.8.1, crash window tests) PORTE_TESTE_QUEDA=<s>: a real crash (null write) at s seconds;
            // PORTE_TESTE_ERRO=<s>: "A emulação parou" at s seconds (the session ends as an error)
            if (const char* tq = GETENV_ONCE("PORTE_TESTE_QUEDA"); tq && el >= (Uint64)(atof(tq) * 1000))
            {
                fprintf(stderr, "teste: queda de propósito\n");
                fflush(stderr);
                *(volatile int*)nullptr = 0;
            }
            // PORTE_TESTE_EXCECAO=<s>: an error nobody catches, in a thread of its own (it ends in std::terminate, not in an access violation)
            if (const char* tx = GETENV_ONCE("PORTE_TESTE_EXCECAO"); tx && el >= (Uint64)(atof(tx) * 1000))
            {
                static bool feito = false;
                if (!feito) { feito = true; std::thread([]() noexcept { throw std::runtime_error("teste: exceção de propósito"); }).detach(); }   // (noexcept: straight to std::terminate)
            }
            if (const char* te = GETENV_ONCE("PORTE_TESTE_ERRO"); te && el >= (Uint64)(atof(te) * 1000) && !gEmuParou)
            {
                ErroFatal(TextoParou(Core::System::ResultStatus::ErrorUnknown), "error 99: test");
                gEmuParou = 99;
                gRunning = false;
            }
            // (0.8.1, Astra F07 test) PORTE_EDITOR_TESTE=<s>: Tela > Personalizar posição das telas opens at s seconds
            // (its log line has both rectangles) and closes with Esc 1 s later
            if (const char* et = GETENV_ONCE("PORTE_EDITOR_TESTE"))
            {
                static int passo = 0;
                if (passo == 0 && el >= (Uint64)(atof(et) * 1000)) { passo = 1; std::lock_guard<std::recursive_mutex> lk(gUiMutex); StartLayoutEdit(); }
                else if (passo == 1 && el >= (Uint64)(atof(et) * 1000 + 1000)) { passo = 2; std::lock_guard<std::recursive_mutex> lk(gUiMutex); StopLayoutEdit(false); fprintf(stderr, "teste: editor fechado (Esc)\n"); }
            }
            // (23/12, testing aid, Astra F1-F4) PORTE_TESTE_ENTRADA="<s>:<what>,...": B<n> / b<n> controller button down / up, K<n> / k<n> key (scancode)
            // down / up, C1 / C0 left stick to the right, L1 / L0 the LT that peeks, W<n> the menu waits for the button of 3DS button n, M0 menu
            // closed, P<n> n names of screenshots in the same second (made as empty files), E0 says how things are
            if (const char* te2 = GETENV_ONCE("PORTE_TESTE_ENTRADA"))
            {
                static size_t feito = 0;
                std::istringstream lst(te2);
                std::string it2;
                for (size_t k = 0; std::getline(lst, it2, ','); k++)
                {
                    double q = 0; char o = 0; int n = 0;
                    if (k < feito || sscanf(it2.c_str(), "%lf:%c%d", &q, &o, &n) != 3) continue;
                    if (el < (Uint64)(q * 1000)) break;
                    feito = k + 1;
                    SDL_Event ev{};
                    if (o == 'B' || o == 'b') { ev.type = o == 'B' ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP; ev.cbutton.button = (Uint8)n; SDL_PushEvent(&ev); }
                    else if (o == 'K' || o == 'k') { ev.type = o == 'K' ? SDL_KEYDOWN : SDL_KEYUP; ev.key.keysym.scancode = (SDL_Scancode)n; SDL_PushEvent(&ev); }
                    else if (o == 'V')   // (24/12) V1: a virtual controller (the real path, with LT / RT); J<n> / j<n> its buttons, 64 / 65 = the triggers
                    {
                        // V0 = it goes away (its battery died), V1 again = it is back; H<n> = its left stick, n% to the right
                        static SDL_JoystickID vid = -1;
                        if (n == 0) { for (int i = 0; i < SDL_NumJoysticks(); i++) if (SDL_JoystickGetDeviceInstanceID(i) == vid) { SDL_JoystickDetachVirtual(i); break; } }
                        else
                        {
                            const int d = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
                            fprintf(stderr, "entrada: controle virtual %d (%s)\n", d, d < 0 ? SDL_GetError() : "ok");
                            vid = d < 0 ? -1 : SDL_JoystickGetDeviceInstanceID(d);
                        }
                    }
                    else if (o == 'H' && gPad) SDL_JoystickSetVirtualAxis(SDL_GameControllerGetJoystick(gPad), SDL_CONTROLLER_AXIS_LEFTX, (Sint16)(n * 327));
                    else if ((o == 'J' || o == 'j') && gPad)
                    {
                        SDL_Joystick* js = SDL_GameControllerGetJoystick(gPad);
                        if (n >= kPadLT) SDL_JoystickSetVirtualAxis(js, n == kPadLT ? SDL_CONTROLLER_AXIS_TRIGGERLEFT : SDL_CONTROLLER_AXIS_TRIGGERRIGHT, o == 'J' ? 32767 : -32768);
                        else SDL_JoystickSetVirtualButton(js, n, o == 'J');
                    }
                    else if (o == 'X') { std::lock_guard<std::recursive_mutex> lk(gUiMutex); OpenMenu(); gMenu.waitCombo = n; }   // the menu waits for the buttons of shortcut n
                    else if (o == 'C') PadSet(B_CRight, n != 0);
                    else if (o == 'L') { gPeekLt = n != 0; EspiarAtualiza(); }
                    else if (o == 'W') { std::lock_guard<std::recursive_mutex> lk(gUiMutex); OpenMenu(); gMenu.waitPad = n; }
                    else if (o == 'M') { std::lock_guard<std::recursive_mutex> lk(gUiMutex); gMenu.open = false; gMenu.waitPad = -1; }
                    else if (o == 'P') for (int i = 0; i < n; i++) { const std::string c = ShotPath(); if (FILE* f = _wfopen(Widen(c).c_str(), L"wb")) fclose(f); fprintf(stderr, "entrada: captura %s\n", c.substr(c.find_last_of('\\') + 1).c_str()); }
                    fprintf(stderr, "entrada: %s | A do 3DS = botão %d, esperando %d, menu %d, espiar %d (tecla %d, LT %d), direita: controle %d teclado %d\n", it2.c_str(), gCfg.pad[B_A], gMenu.waitPad, (int)gMenu.open,
                            (int)gEspiar, (int)gEspiarTecla, (int)gPeekLt, (int)gPadHeld[B_CRight], (int)gTeclaHeld[gCfg.keys[B_CRight]]);
                    fprintf(stderr, "pad: %s, analógico %d\n", !gPad ? "nenhum" : SDL_GameControllerGetAttached(gPad) ? "ligado" : "PRESO NO ANTIGO", gPad ? SDL_GameControllerGetAxis(gPad, SDL_CONTROLLER_AXIS_LEFTX) : 0);
                    std::string at;
                    for (int h = 0; h < H_Count; h++) if (gCfg.hotPad[h]) at += " " + std::to_string(h) + "=" + std::to_string(gCfg.hotPad[h]);
                    fprintf(stderr, "combo: turbo %d fps %d foto %d | jogo A %d B %d L %d ZL %d | reais %x mudos %x | atalhos%s\n", (int)gTurbo, (int)gCfg.showFps, (int)gPhoto.on, (int)gPadHeld[B_A], (int)gPadHeld[B_B],
                            (int)gPadHeld[B_L], (int)gPadHeld[B_ZL], gPadReal, gComboMudo, at.c_str());
                }
            }
            // (22/12, testing aid) PORTE_TOUCHPAD=<s>:<x>:<y> : a touch of 200 ms on the controller's touchpad (0..1)
            if (const char* tp = GETENV_ONCE("PORTE_TOUCHPAD"))
            {
                static int passo = 0;
                float ts = 0, tx = 0, ty = 0;
                if (sscanf(tp, "%f:%f:%f", &ts, &tx, &ty) == 3 && passo < 2 && el >= (Uint64)(ts * 1000) + passo * 200)
                {
                    SDL_Event ev {};
                    ev.type = passo ? SDL_CONTROLLERTOUCHPADUP : SDL_CONTROLLERTOUCHPADDOWN;
                    ev.ctouchpad.x = tx;
                    ev.ctouchpad.y = ty;
                    SDL_PushEvent(&ev);
                    passo++;
                }
            }
            if (const char* tc = GETENV_ONCE("PORTE_TECLAS"))
            {
                struct Tec { double at, solta; SDL_Scancode sc; int st; };
                static std::vector<Tec> tecs;
                static bool lidas = false;
                if (!lidas)
                {
                    lidas = true;
                    for (const char* q = tc; *q;)
                    {
                        const char* f = q;
                        while (*f && *f != ';') f++;
                        std::string item(q, f);
                        q = *f ? f + 1 : f;
                        const size_t a = item.find(':');
                        if (a == std::string::npos) continue;
                        const size_t b = item.find(':', a + 1);
                        const double s0 = atof(item.c_str());
                        const std::string nome = item.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
                        const double ms = b == std::string::npos ? 100 : atof(item.c_str() + b + 1);
                        const SDL_Scancode sc = SDL_GetScancodeFromName(nome.c_str());
                        if (sc != SDL_SCANCODE_UNKNOWN) tecs.push_back({ s0, s0 + ms / 1000.0, sc, 0 });
                    }
                }
                for (Tec& t : tecs)
                {
                    auto manda = [&](Uint32 tipo) {
                        SDL_Event ev {};
                        ev.type = tipo;
                        ev.key.windowID = SDL_GetWindowID(gWindow.win);
                        ev.key.keysym.scancode = t.sc;
                        ev.key.keysym.sym = SDL_GetKeyFromScancode(t.sc);
                        ev.key.state = tipo == SDL_KEYDOWN ? SDL_PRESSED : SDL_RELEASED;
                        SDL_PushEvent(&ev);
                    };
                    if (t.st == 0 && el >= (Uint64)(t.at * 1000)) { manda(SDL_KEYDOWN); t.st = 1; }
                    else if (t.st == 1 && el >= (Uint64)(t.solta * 1000)) { manda(SDL_KEYUP); t.st = 2; }
                }
            }
            if (const char* at = GETENV_ONCE("PORTE_AVISO_TESTE"); at && el >= (Uint64)(atof(at) * 1000))
            {
                static bool avisoFeito = false;
                if (!avisoFeito) { avisoFeito = true; ToastT(T("SALVO", "SAVED"), T("Estado 3  ·  ", "State 3  ·  ") + HotName(H_Load) + T(" para carregar", " to load"), 4000); }
            }
            // PORTE_FOTO_TESTE="t,yaw,pitch,x,y,z,zoom,hud": the photo mode at t seconds with that camera (hud 1 = shown)
            {
                static bool photoDone = false;
                if (const char* ft = GETENV_ONCE("PORTE_FOTO_TESTE"); ft && !photoDone && el >= (Uint64)(atof(ft) * 1000))
                {
                    photoDone = true;
                    float v[8] = { 0, 0, 0, 0, 0, 0, 1, 0 };
                    sscanf(ft, "%f,%f,%f,%f,%f,%f,%f,%f", &v[7], &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]);
                    std::lock_guard<std::recursive_mutex> lk(gUiMutex);
                    StartPhoto();
                    gPhoto.yaw = v[0]; gPhoto.pitch = v[1]; gPhoto.pos[0] = v[2]; gPhoto.pos[1] = v[3]; gPhoto.pos[2] = v[4];
                    gPhoto.zoom = v[5] > 0 ? v[5] : 1; gPhoto.hideHud = v[6] == 0;
                    fprintf(stderr, "teste: modo foto yaw %.2f pitch %.2f pos %.0f %.0f %.0f zoom %.2f\n", v[0], v[1], v[2], v[3], v[4], gPhoto.zoom);
                }
            }
            // PORTE_MOD_TESTE=name: turns that library mod on (or "-" = none) at 3 s (the mods manager test)
            {
                static bool modDone = false;
                if (const char* mt = GETENV_ONCE("PORTE_MOD_TESTE"); mt && !modDone && el >= 3000 && gProgramId)
                {
                    modDone = true;
                    ModSet(strcmp(mt, "-") == 0 ? std::string() : std::string(mt));
                }
            }
            // PORTE_TELAS_TESTE="t,topX,topY,topW,botX,botY,botW,opacity": the custom layout at t seconds (edit mode + save)
            {
                static bool telasDone = false;
                if (const char* tt = GETENV_ONCE("PORTE_TELAS_TESTE"); tt && !telasDone && el >= (Uint64)(atof(tt) * 1000))
                {
                    telasDone = true;
                    float v8[8] = {};
                    sscanf(tt, "%f,%f,%f,%f,%f,%f,%f,%f", &v8[0], &v8[1], &v8[2], &v8[3], &v8[4], &v8[5], &v8[6], &v8[7]);
                    std::lock_guard<std::recursive_mutex> lk(gUiMutex);
                    StartLayoutEdit();
                    const u16 r[8] = { (u16)v8[1], (u16)v8[2], (u16)v8[3], (u16)(v8[3] * 0.6f), (u16)v8[4], (u16)v8[5], (u16)v8[6], (u16)(v8[6] * 0.75f) };
                    EditSet(r);
                    Settings::values.custom_second_layer_opacity.SetValue((u16)v8[7]);
                    StopLayoutEdit(true);
                    fprintf(stderr, "teste: telas personalizadas\n");
                }
            }
            // PORTE_TECLAAT="s,scancode": press that key at s seconds (shortcut tests)
            {
                // PORTE_TECLAREP="every_s,count": the same key again every every_s seconds, count more times (stress tests)
                static bool keyDone = false;
                static int keyRepLeft = -1;
                static double keyNext = 0;
                if (keyRepLeft < 0) { keyRepLeft = 0; if (const char* kr = GETENV_ONCE("PORTE_TECLAREP")) { keyRepLeft = strchr(kr, ',') ? atoi(strchr(kr, ',') + 1) : 0; } }
                if (const char* ka = GETENV_ONCE("PORTE_TECLAAT"); ka && keyDone && keyRepLeft > 0 && el >= (Uint64)(keyNext * 1000)) { keyDone = false; keyRepLeft--; }
                if (const char* ka = GETENV_ONCE("PORTE_TECLAAT"); ka && !keyDone && el >= (Uint64)(std::max(atof(ka), keyNext) * 1000))
                {
                    keyDone = true;
                    if (const char* kr = GETENV_ONCE("PORTE_TECLAREP")) keyNext = el / 1000.0 + atof(kr);
                    const char* c = strchr(ka, ',');
                    SDL_Event ke {};
                    ke.type = SDL_KEYDOWN;
                    ke.key.keysym.scancode = (SDL_Scancode)(c ? atoi(c + 1) : 0);
                    ke.key.windowID = SDL_GetWindowID(gWindow.win);
                    SDL_PushEvent(&ke);
                    SDL_Event ku = ke;
                    ku.type = SDL_KEYUP;
                    SDL_PushEvent(&ku);
                    fprintf(stderr, "teste: tecla %d\n", (int)ke.key.keysym.scancode);
                }
            }
            // PORTE_CTRLF1AT=N: press Ctrl+F1 at N seconds (the achievement card test)
            static bool ctrlF1 = false;
            if (const char* cf = GETENV_ONCE("PORTE_CTRLF1AT"); cf && !ctrlF1 && el >= (Uint64)(atof(cf) * 1000))
            {
                ctrlF1 = true;
                SDL_SetModState(KMOD_LCTRL);
                SDL_Event ke {};
                ke.type = SDL_KEYDOWN;
                ke.key.keysym.scancode = SDL_SCANCODE_F1;
                ke.key.keysym.sym = SDLK_F1;
                ke.key.keysym.mod = KMOD_LCTRL;
                ke.key.windowID = SDL_GetWindowID(gWindow.win);
                SDL_PushEvent(&ke);
                fprintf(stderr, "teste: Ctrl+F1\n");
            }
            // PORTE_DUMPRAMAT=N: at N seconds write the emulated FCRAM (ram.bin) and the game's
            // heap by virtual address from 0x08000000 (heap.bin, unmapped pages = 0)
            static bool dumped = false;
            // PORTE_DUMPRAMAT=30 or "30,31,32": several dumps (ram_1.bin, ram_2.bin...; the first also ram.bin)
            static int dumpN = 0;
            static std::vector<double> dumpAt;
            if (const char* da = GETENV_ONCE("PORTE_DUMPRAMAT"); da && dumpAt.empty())
                for (const char* q = da; *q;) { dumpAt.push_back(atof(q)); while (*q && *q != ',') q++; if (*q) q++; }
            if (dumpN < (int)dumpAt.size() && el >= (Uint64)(dumpAt[dumpN] * 1000))
            {
                dumpN++;
                dumped = dumpN >= (int)dumpAt.size();
                auto& mem = system.Memory();
                const size_t fc = Core::g_porte_modo_3ds ? Memory::FCRAM_N3DS_SIZE : Memory::FCRAM_SIZE;
                if (FILE* f = _wfopen(Widen(gDataDir + "ram_" + std::to_string(dumpN) + ".bin").c_str(), L"wb")) { fwrite(mem.GetFCRAMPointer(0), 1, fc, f); fclose(f); }
                if (dumpN == 1)
                if (FILE* f = _wfopen(Widen(gDataDir + "ram.bin").c_str(), L"wb")) { fwrite(mem.GetFCRAMPointer(0), 1, fc, f); fclose(f); }
                if (auto proc = system.Kernel().GetCurrentProcess())
                    if (FILE* f = _wfopen(Widen(gDataDir + "heap.bin").c_str(), L"wb"))
                    {
                        std::vector<u8> page(Memory::CITRA_PAGE_SIZE);
                        for (VAddr a = Memory::HEAP_VADDR; a < Memory::HEAP_VADDR_END; a += Memory::CITRA_PAGE_SIZE)
                        {
                            if (mem.IsValidVirtualAddress(*proc, a)) mem.ReadBlock(*proc, a, page.data(), page.size());
                            else std::fill(page.begin(), page.end(), 0);
                            fwrite(page.data(), 1, page.size(), f);
                        }
                        fclose(f);
                    }
                fprintf(stderr, "teste: memoria gravada (%zu MB de FCRAM)\n", fc >> 20);
            }
            static std::vector<std::pair<int, Uint64>> path;   // button (-1 = wait), end time (ms after start)
            static std::vector<int> path2;                       // (11/12) a second key held with it ("r+B2000" = run right)
            static bool pathRead = false;
            static int pathHeld = -1, pathHeld2 = -1;
            if (!pathRead)
            {
                pathRead = true;
                if (const char* ps = GETENV_ONCE("PORTE_PATH"))
                {
                    Uint64 end = (Uint64)(GETENV_ONCE("PORTE_PATHAT") ? atof(GETENV_ONCE("PORTE_PATHAT")) * 1000 : 3000);
                    auto tecla = [](char k) {
                        int b = -1;
                        switch (k)
                        {
                        case 'U': b = B_Up; break; case 'D': b = B_Down; break; case 'L': b = B_Left; break; case 'R': b = B_Right; break;
                        case 'u': b = B_CUp; break; case 'd': b = B_CDown; break; case 'l': b = B_CLeft; break; case 'r': b = B_CRight; break;
                        case 'A': b = B_A; break; case 'B': b = B_B; break; case 'X': b = B_X; break; case 'Y': b = B_Y; break;
                        case 'S': b = B_Start; break; case 'E': b = B_Select; break;
                        default: b = -1; break;
                        }
                        return b;
                    };
                    for (const char* c = ps; *c;)
                    {
                        const int b = tecla(*c++);
                        int b2 = -1;
                        if (*c == '+' && c[1]) { b2 = tecla(c[1]); c += 2; }
                        end += strtoul(c, (char**)&c, 10);
                        path.push_back({ b, end });
                        path2.push_back(b2);
                        if (*c == ',') c++;
                    }
                    fprintf(stderr, "teste: roteiro de %zu passos, termina em %.1f s\n", path.size(), path.empty() ? 0.0 : path.back().second / 1000.0);
                }
            }
            int want = -1, want2 = -1;
            Uint64 begin = (Uint64)(GETENV_ONCE("PORTE_PATHAT") ? atof(GETENV_ONCE("PORTE_PATHAT")) * 1000 : 3000);
            for (size_t pi = 0; pi < path.size(); pi++)
            {
                const auto& [b, end] = path[pi];
                if (el < end)
                {
                    // a press is released for the last 60 ms so the same key twice counts twice
                    if (el >= begin && el + 60 < end) { want = b; want2 = path2[pi]; }
                    break;
                }
                begin = end;
            }
            if (want2 != pathHeld2)
            {
                if (pathHeld2 >= 0) InputCommon::GetKeyboard()->ReleaseKey(gCfg.keys[pathHeld2]);
                if (want2 >= 0) InputCommon::GetKeyboard()->PressKey(gCfg.keys[want2]);
                pathHeld2 = want2;
            }
            // test (PORTE_LATENCIA=<s>): the presenter logs each picture from s-0,3 to s+0,8; the key pressed at s is logged
            static const double latAt = getenv("PORTE_LATENCIA") ? atof(getenv("PORTE_LATENCIA")) : -1;
            if (latAt > 0)
            {
                static bool latKey = false;
                Porte::gLatRec = el + 300 >= (Uint64)(latAt * 1000) && el <= (Uint64)(latAt * 1000) + 800;
                if (!latKey && want >= 0 && want != pathHeld && el + 5 >= (Uint64)(latAt * 1000))
                {
                    latKey = true;
                    fprintf(stderr, "lat: tecla t=%.6f\n", NowSec());
                }
            }
            if (want != pathHeld)
            {
                if (pathHeld >= 0) InputCommon::GetKeyboard()->ReleaseKey(gCfg.keys[pathHeld]);
                if (want >= 0) InputCommon::GetKeyboard()->PressKey(gCfg.keys[want]);
                pathHeld = want;
            }
        }
        // (22/11) testing aid: PORTE_CONTROLE=<folder> = remote control for Claude to play (a copy of the save). Every
        // 100 ms the game reads <folder>/cmd.txt (and deletes it); one command per line:
        //   botao <A|B|X|Y|L|R|S|E|U|D|Lt|Rt|u|d|l|r> <ms>   hold (u d l r = Circle Pad, U D Lt Rt = D-pad; S start E select)
        //   toque <x> <y>          touch the bottom screen (3DS point, 150 ms)
        //   espera <ms>            do nothing for a while
        //   foto <nome>            window picture -> <folder>/<nome>.bmp (after the commands before it)
        //   salvar <slot> | carregar <slot> | sair
        // When the list is done it writes <folder>/pronto.txt (time, scene, FPS). Commands run one after the other.
        if (const char* cdir = GETENV_ONCE("PORTE_CONTROLE"))
        {
            struct Cmd { std::string op; std::string a; int n = 0, m = 0; };
            static std::deque<Cmd> q;
            static Uint64 busyUntil = 0, lastPoll = 0;
            static int held = -1, touchState = 0;
            static bool reportPending = false;
            const Uint64 now = SDL_GetTicks64();
            const std::string dir = std::string(cdir) + "\\";
            if (q.empty() && now - lastPoll >= 100)
            {
                lastPoll = now;
                std::ifstream f(P(dir + "cmd.txt"));
                if (f)
                {
                    for (std::string line; std::getline(f, line);)
                    {
                        std::istringstream ls(line); Cmd c; ls >> c.op;
                        if (c.op == "botao") ls >> c.a >> c.n;
                        else if (c.op == "toque") ls >> c.n >> c.m;
                        else if (c.op == "espera" || c.op == "salvar" || c.op == "carregar" || c.op == "turbo") ls >> c.n;   // (v0.7: turbo <ms> = fast-forward held, test aid)
                        else if (c.op == "foto" || c.op == "soltar") ls >> c.a;
                        if (!c.op.empty()) q.push_back(c);
                    }
                    f.close();
                    std::error_code ec; std::filesystem::remove(P(dir + "cmd.txt"), ec); std::filesystem::remove(P(dir + "pronto.txt"), ec);
                    reportPending = true;
                }
            }
            if (now >= busyUntil)
            {
                if (held >= 0) { InputCommon::GetKeyboard()->ReleaseKey(gCfg.keys[held]); held = -1; busyUntil = now + 60; }
                else if (gTurboTeste) { gTurboTeste = false; gTurbo = false; ApplyTurbo(); busyUntil = now + 60; }
                else if (touchState == 1) { gWindow.TouchReleased(); touchState = 0; busyUntil = now + 60; }
                else if (!q.empty())
                {
                    Cmd c = q.front(); q.pop_front();
                    static const std::map<std::string, int> btn = { {"A", B_A}, {"B", B_B}, {"X", B_X}, {"Y", B_Y}, {"L", B_L}, {"R", B_R},
                        {"S", B_Start}, {"E", B_Select}, {"U", B_Up}, {"D", B_Down}, {"Lt", B_Left}, {"Rt", B_Right},
                        {"u", B_CUp}, {"d", B_CDown}, {"l", B_CLeft}, {"r", B_CRight} };
                    if (c.op == "botao" && btn.count(c.a)) { held = btn.at(c.a); InputCommon::GetKeyboard()->PressKey(gCfg.keys[held]); busyUntil = now + std::max(c.n, 30); }
                    else if (c.op == "toque")
                    {
                        const auto& r = gWindow.GetFramebufferLayout().bottom_screen;
                        gWindow.TouchPressed(r.left + (unsigned)(c.n / 320.f * (r.right - r.left)), r.top + (unsigned)(c.m / 240.f * (r.bottom - r.top)));
                        touchState = 1; busyUntil = now + 150;
                    }
                    else if (c.op == "espera") busyUntil = now + c.n;
                    else if (c.op == "turbo") { gTurboTeste = true; gTurbo = true; ApplyTurbo(); busyUntil = now + c.n; }
                    else if (c.op == "foto") { RequestShot(dir + c.a + ".bmp"); busyUntil = now + 400; }
                    else if (c.op == "salvar") { SaveState(c.n); busyUntil = now + 1500; }
                    else if (c.op == "carregar") { LoadState(c.n); busyUntil = now + 3000; }
                    else if (c.op == "soltar") { SDL_Event d {}; d.type = SDL_DROPFILE; d.drop.file = SDL_strdup((dir + c.a).c_str()); SDL_PushEvent(&d); busyUntil = now + 800; }   // (a file of the control folder dropped on the window)
                    else if (c.op == "colar") { SDL_Event d {}; d.type = SDL_KEYDOWN; d.key.state = SDL_PRESSED; d.key.keysym.scancode = SDL_SCANCODE_V; d.key.keysym.mod = KMOD_LCTRL; SDL_PushEvent(&d); busyUntil = now + 800; }
                    else if (c.op == "sair") gRunning = false;
                }
                else if (reportPending)
                {
                    reportPending = false;
                    std::ofstream o(P(dir + "pronto.txt"));
                    o << "t=" << (now - start) / 1000.0 << " cena=" << (gInBattle ? "batalha" : "campo") << " tela=" << gFpsText << "\n";
                }
            }
        }
        // testing aid: PORTE_TAP="SEC:X:Y" touches the bottom screen at 3DS point (X, Y) for 150 ms
        // PORTE_TAP="s:x:y" or several "s:x:y;s:x:y;..." (16/12: a battle menu not ready yet lost the only tap)
        if (const char* tp = GETENV_ONCE("PORTE_TAP"))
        {
            static int tapState = 0;
            static size_t tapIdx = 0;
            static std::vector<std::array<float, 3>> taps;
            if (taps.empty())
                for (const char* q = tp; *q;)
                {
                    float ts = 0, tx = 0, ty = 0;
                    if (sscanf(q, "%f:%f:%f", &ts, &tx, &ty) == 3) taps.push_back({ ts, tx, ty });
                    while (*q && *q != ';') q++;
                    if (*q) q++;
                }
            const Uint64 el = SDL_GetTicks64() - start;
            const auto& L = gWindow.GetFramebufferLayout();
            const auto& r = L.bottom_screen;
            if (tapIdx < taps.size())
            {
                const float ts = taps[tapIdx][0], tx = taps[tapIdx][1], ty = taps[tapIdx][2];
                if (tapState == 0 && el >= (Uint64)(ts * 1000))
                {
                    const unsigned fx = r.left + (unsigned)(tx / 320.f * (r.right - r.left));
                    const unsigned fy = r.top + (unsigned)(ty / 240.f * (r.bottom - r.top));
                    fprintf(stderr, "teste: toque em %u,%u (tela de baixo %u,%u-%u,%u) -> %d\n", fx, fy, r.left, r.top, r.right, r.bottom,
                            (int)gWindow.TouchPressed(fx, fy));
                    tapState = 1;
                }
                else if (tapState == 1 && el >= (Uint64)(ts * 1000 + 150)) { gWindow.TouchReleased(); tapState = 0; tapIdx++; }
            }
        }
        // (0.5) testing aid: PORTE_CLIQUE="SEC:X:Y:MS" a REAL left click (SDL mouse events, the way the player's mouse
        // comes in) on the bottom screen at 3DS point (X, Y), held MS milliseconds
        if (const char* cq = GETENV_ONCE("PORTE_CLIQUE"))
        {
            static int cqState = 0;
            static int cqX = 0, cqY = 0;
            float ts = 0, tx = 0, ty = 0, ms = 0;
            sscanf(cq, "%f:%f:%f:%f", &ts, &tx, &ty, &ms);
            const Uint64 el = SDL_GetTicks64() - start;
            auto push = [&](Uint32 type) {
                SDL_Event ev {};
                ev.type = type;
                ev.button.windowID = SDL_GetWindowID(gWindow.win);
                ev.button.button = SDL_BUTTON_LEFT;
                ev.button.state = type == SDL_MOUSEBUTTONDOWN ? SDL_PRESSED : SDL_RELEASED;
                ev.button.clicks = 1;
                ev.button.x = cqX;
                ev.button.y = cqY;
                SDL_PushEvent(&ev);
            };
            if (cqState == 0 && el >= (Uint64)(ts * 1000))
            {
                const auto& r = gWindow.GetFramebufferLayout().bottom_screen;
                int ww, wh, dw, dh;
                SDL_GetWindowSize(gWindow.win, &ww, &wh);
                gWindow.DrawableSize(dw, dh);
                const float fx = r.left + tx / 320.f * (r.right - r.left), fy = r.top + ty / 240.f * (r.bottom - r.top);
                cqX = (int)std::lround(fx * ww / std::max(1, dw));
                cqY = (int)std::lround(fy * wh / std::max(1, dh));
                push(SDL_MOUSEBUTTONDOWN);
                fprintf(stderr, "teste: clique em %d,%d (janela) por %.0f ms\n", cqX, cqY, ms);
                cqState = 1;
            }
            else if (cqState == 1 && el >= (Uint64)(ts * 1000 + ms)) { push(SDL_MOUSEBUTTONUP); cqState = 2; }
        }
        // (0.5) testing aid: PORTE_ARRASTA="SEC:X1:Y:X2" a real mouse drag: down at (X1, Y), moving to X2 in 10 steps of
        // 30 ms with the button held, then up
        if (const char* ar = GETENV_ONCE("PORTE_ARRASTA"))
        {
            static int ast = -1;
            static float at = 0, ax1 = 0, ay = 0, ax2 = 0;
            if (ast < 0) { sscanf(ar, "%f:%f:%f:%f", &at, &ax1, &ay, &ax2); ast = 0; }
            const Uint64 el = SDL_GetTicks64() - start;
            if (ast <= 11 && el >= (Uint64)(at * 1000) + (Uint64)ast * 30)
            {
                SDL_Event ev {};
                const Uint32 wid = SDL_GetWindowID(gWindow.win);
                if (ast == 0 || ast == 11)
                {
                    ev.type = ast == 0 ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
                    ev.button.windowID = wid; ev.button.button = SDL_BUTTON_LEFT; ev.button.clicks = 1;
                    ev.button.state = ast == 0 ? SDL_PRESSED : SDL_RELEASED;
                    ev.button.x = (int)(ast == 0 ? ax1 : ax2); ev.button.y = (int)ay;
                }
                else
                {
                    ev.type = SDL_MOUSEMOTION;
                    ev.motion.windowID = wid; ev.motion.state = SDL_BUTTON_LMASK;
                    ev.motion.x = (int)(ax1 + (ax2 - ax1) * ast / 10.f); ev.motion.y = (int)ay;
                }
                SDL_PushEvent(&ev);
                if (ast == 11) fprintf(stderr, "teste: arrasto %.0f -> %.0f em y %.0f\n", ax1, ax2, ay);
                ast++;
            }
        }
        // (0.5) testing aid: PORTE_CLIQUEJ="SEC:X:Y;SEC:X:Y..." real left clicks (SDL events, 60 ms each) at window point
        // (X, Y) - the menu's mouse handling as the player's mouse gets it
        if (const char* cj = GETENV_ONCE("PORTE_CLIQUEJ"))
        {
            struct Cl { float t; int x, y; };
            static std::vector<Cl> cls;
            static size_t next = 0;
            static bool parsed = false, up = false;
            if (!parsed)
            {
                parsed = true;
                for (const char* c = cj; *c;)
                {
                    Cl k {};
                    if (sscanf(c, "%f:%d:%d", &k.t, &k.x, &k.y) == 3) cls.push_back(k);
                    const char* sc = strchr(c, ';');
                    if (!sc) break;
                    c = sc + 1;
                }
            }
            const Uint64 el = SDL_GetTicks64() - start;
            if (next < cls.size())
            {
                const Cl& k = cls[next];
                const Uint64 at = (Uint64)(k.t * 1000);
                if (!up && el >= at || up && el >= at + 60)
                {
                    SDL_Event ev {};
                    ev.type = up ? SDL_MOUSEBUTTONUP : SDL_MOUSEBUTTONDOWN;
                    ev.button.windowID = SDL_GetWindowID(gWindow.win);
                    ev.button.button = SDL_BUTTON_LEFT;
                    ev.button.state = up ? SDL_RELEASED : SDL_PRESSED;
                    ev.button.clicks = 1;
                    ev.button.x = k.x;
                    ev.button.y = k.y;
                    SDL_PushEvent(&ev);
                    if (up) { fprintf(stderr, "teste: clique na janela %d,%d\n", k.x, k.y); next++; }
                    up = !up;
                }
            }
        }
        // testing aid: PORTE_TESTOPTS=N changes options once a second, 6 times, from N seconds on
        if (const char* to = GETENV_ONCE("PORTE_TESTOPTS"))
        {
            static int done = 0;
            const Uint64 el = SDL_GetTicks64() - start;
            if (done < 6 && el >= (Uint64)(atof(to) * 1000) + (Uint64)done * 1000)
            {
                auto& v = Settings::values;
                switch (done % 4)
                {
                case 0: v.swap_screen.SetValue(!v.swap_screen.GetValue()); break;
                case 1: v.volume.SetValue(v.volume.GetValue() > 0.5f ? 0.3f : 0.8f); break;
                case 2: gCfg.bgColor = (gCfg.bgColor + 1) % 4; break;
                case 3: v.screen_gap.SetValue(v.screen_gap.GetValue() ? 0 : 10); break;
                }
                ApplyLive();
                fprintf(stderr, "teste: opcao trocada %d\n", done + 1);
                done++;
            }
        }
        // testing aid: PORTE_TURBO=SEC holds fast-forward from SEC seconds on
        static bool turboTestDone = false;
        if (const char* tt = GETENV_ONCE("PORTE_TURBO"); tt && !turboTestDone && SDL_GetTicks64() - start >= (Uint64)(atof(tt) * 1000))
        {
            turboTestDone = true;
            gTurbo = true;
            ApplyTurbo();
            fprintf(stderr, "teste: acelerar ligado (%.0f%%), resolucao agora = %u\n", Settings::values.turbo_limit.GetValue(),
                    Settings::values.resolution_factor.GetValue());
        }
        if (const char* to = GETENV_ONCE("PORTE_TURBOOFF"); to && gTurbo && SDL_GetTicks64() - start >= (Uint64)(atof(to) * 1000))
        {
            gTurbo = false;
            ApplyTurbo();
            fprintf(stderr, "teste: acelerar desligado, resolucao de volta = %u\n", Settings::values.resolution_factor.GetValue());
        }
        // testing aid: PORTE_TESTMENU=SEC goes through every option of every tab from SEC on, the
        // way a player does (Right on it, a second later Left back), logging the value before,
        // after and back; then the actions: screenshot, save / load state 7, restart.
        // (Nothing that opens other programs or waits for a real key is pressed.)
        if (const char* tm = GETENV_ONCE("PORTE_TESTMENU"))
        {
            // (0.5) every view: each tab's first view, then each of its "Avançado" groups
            static int page = 0, sub = -1, sel = -1, step = 0, action = 0, options = 0, problems = 0;
            static Uint64 next = 0;
            static std::string label, before, after;
            const Uint64 el = SDL_GetTicks64() - start;
            const auto viewOf = [](int p, int sb) {
                const int keepSub = gMenu.sub;
                gMenu.sub = sb;
                auto it = VisibleItems(p);
                gMenu.sub = keepSub;
                return it;
            };
            const auto valueOf = [&](int p, int s) {
                auto it = viewOf(p, sub);
                return s < (int)it.size() ? it[s].value : std::string("?");
            };
            if (step >= 0 && el >= (Uint64)(atof(tm) * 1000) && el >= next)
            {
                if (step == 1)
                {
                    after = valueOf(page, sel);
                    MenuKey(SDL_SCANCODE_LEFT);
                    const std::string back = valueOf(page, sel);
                    const char* note = after == before ? "  <- SEM EFEITO" : back != before ? "  <- NAO VOLTOU" : "";
                    if (*note) problems++;
                    fprintf(stderr, "menu: [%s%s] %s: %s -> %s -> %s%s\n", PageName(page).c_str(), sub >= 0 ? (" > " + std::to_string(sub + 1)).c_str() : "",
                            label.c_str(), before.c_str(), after.c_str(), back.c_str(), note);
                    step = 0;
                    next = el + 500;
                }
                else if (step == 0)
                {
                    // the next option that can be changed
                    bool found = false;
                    while (page < P_Count && !found)
                    {
                        auto items = viewOf(page, sub);
                        while (++sel < (int)items.size())
                            if (items[sel].change && !items[sel].header && (items[sel].kind == K_Row || items[sel].kind == K_Slider)) { found = true; label = items[sel].label; break; }
                        if (!found)
                        {
                            int chips = 0;
                            for (const MenuItem& m : viewOf(page, -1)) chips += m.kind == K_Chip;
                            if (sub + 1 < chips) sub++;
                            else { page++; sub = -1; }
                            sel = -1;
                        }
                    }
                    if (found)
                    {
                        OpenMenu();
                        gMenu.page = page;
                        gMenu.sub = sub;
                        gMenu.sel = sel;
                        before = valueOf(page, sel);
                        MenuKey(SDL_SCANCODE_RIGHT);
                        options++;
                        step = 1;
                        next = el + 1200;
                    }
                    else
                    {
                        MenuKey(SDL_SCANCODE_ESCAPE);
                        fprintf(stderr, "menu: %d opcoes testadas, %d com problema\n", options, problems);
                        step = 2;
                        next = el + 1000;
                    }
                }
                else if (step == 2)
                {
                    // the actions of the Game tab
                    const std::string shot = gDataDir + "teste_captura.bmp";
                    switch (action++)
                    {
                    case 0:
                        DeleteFileW(Widen(shot).c_str());
                        RequestShot(shot);
                        fprintf(stderr, "menu: [Jogo] Captura de tela pedida\n");
                        next = el + 1500;
                        break;
                    case 1:
                        fprintf(stderr, "menu: [Jogo] Captura de tela: %s\n", FileUtil::Exists(shot) ? "arquivo criado" : "FALHOU (sem arquivo)");
                        gCfg.stateSlot = 7;
                        SaveState(7);
                        fprintf(stderr, "menu: [Jogo] Salvar estado 7 pedido\n");
                        next = el + 3000;
                        break;
                    case 2:
                        fprintf(stderr, "menu: [Jogo] Salvar estado 7: %s\n", Core::GetSaveStateInfo(gProgramId, 0, 7).time ? "salvo" : "FALHOU");
                        LoadState(7);
                        fprintf(stderr, "menu: [Jogo] Carregar estado 7 pedido\n");
                        next = el + 5000;
                        break;
                    case 3:
                        fprintf(stderr, "menu: [Jogo] Reiniciar o jogo pedido\n");
                        Core::System::GetInstance().SendSignal(Core::System::Signal::Reset);
                        next = el + 6000;
                        break;
                    default:
                        fprintf(stderr, "menu: teste completo\n");
                        step = -1;
                        break;
                    }
                }
            }
        }
        const bool menuOpen = gMenu.open;
        UpdateFocusEffects();
        ToquesPendentes();   // (0.5) quick clicks: the touch ends after its minimum length
        // (16/12, v0.8, revisão de áudio do Astra nº 4) the sound output failed after opening (headset unplugged, Bluetooth
        // gone): reopened on the system's default output, here (never in the sound card's callbacks). At most once every
        // 5 s and 5 times a session (a default output that keeps failing would loop). The choice in Som > Saída is kept
        // (next start tries it again). PORTE_TESTE_AUDIO_FALHA=<s>: one failure faked at that second (test)
        {
            static int vistas = 0, tentativas = 0;
            static Uint64 proxima = 0;
            if (const char* tf = GETENV_ONCE("PORTE_TESTE_AUDIO_FALHA"))
            {
                static bool feito = false;
                if (!feito && SDL_GetTicks64() - start >= (Uint64)(atof(tf) * 1000)) { feito = true; AudioCore::g_porte_audio_falhas++; }
            }
            const int f = AudioCore::g_porte_audio_falhas.load();
            if (f != vistas && SDL_GetTicks64() >= proxima && system.IsPoweredOn())
            {
                vistas = f;
                proxima = SDL_GetTicks64() + 5000;
                if (tentativas < 5)
                {
                    tentativas++;
                    fprintf(stderr, "som: a saída falhou (%d); reabrindo na saída padrão do sistema (tentativa %d de 5)\n", f, tentativas);
                    system.DSP().SetSink(Settings::values.output_type.GetValue(), AudioCore::auto_device_name);
                    Toast(T("A saída de som falhou: usando a saída padrão do Windows", "The sound output failed: using the Windows default output"), 4000);
                }
            }
        }
        SyncPresenter();
        uiLock.unlock();
        // testing aid: PORTE_AUTOPRESS=N taps A every 2 s from N seconds on
        if (static const int ap = getenv("PORTE_AUTOPRESS") ? atoi(getenv("PORTE_AUTOPRESS")) : 0; ap)
        {
            static bool down = false;
            const Uint64 el = SDL_GetTicks64() - start;
            const double until = GETENV_ONCE("PORTE_AUTOPRESS_UNTIL") ? atof(GETENV_ONCE("PORTE_AUTOPRESS_UNTIL")) : 1e9;
            const bool want = el >= (Uint64)ap * 1000 && el < (Uint64)(until * 1000) && el % 2000 < 120;
            if (want != down)
            {
                down = want;
                if (down) InputCommon::GetKeyboard()->PressKey(gCfg.keys[B_A]);
                else InputCommon::GetKeyboard()->ReleaseKey(gCfg.keys[B_A]);
            }
        }

        // the game runs only while the menu is closed
        if ((!menuOpen || !gCfg.pauseInMenu) && !gUnfocusedPause && !gPhoto.on && !AvisoCtlSegura())
        {
            const double r0 = NowSec();
            TentaReiniciar();
            // (22/12) the core returns after every tiny slice (thousands a second); the window's work around it (events,
            // controller, detectors) is needed about once a millisecond, not at each slice. PORTE_FATIAS=0: as before
            static const bool lote = !(getenv("PORTE_FATIAS") && atoi(getenv("PORTE_FATIAS")) == 0);
            auto status = system.RunLoop();
            ConfereSalvar();
            gProfFatias++;
            for (int k = 0; lote && status == Core::System::ResultStatus::Success && NowSec() - r0 < 0.001 && k < 4096; k++)
            {
                status = system.RunLoop();
                ConfereSalvar();
                gProfFatias++;
            }
            gProfRun += NowSec() - r0;
            PorteLog::CoreSlow((NowSec() - r0) * 1000.0);
            if (status == Core::System::ResultStatus::ShutdownRequested) break;
            if (status != Core::System::ResultStatus::Success) gCarregandoSlot = -1;   // (its error is said below)
            if (status == Core::System::ResultStatus::ErrorSavestate)
                Toast(T("Não foi possível usar o estado salvo", "Could not use the save state"));
            else if (status == Core::System::ResultStatus::ErrorSavestateBuildMismatch)   // (0.8.1, Astra S14)
            {
                // the core refused it before touching anything: the game goes on (it used to end as "parou")
                Toast(T("Esse estado foi feito por outro programa (outro emulador ou versão) e não pode ser carregado aqui",
                        "That state was made by another program (another emulator or build) and cannot be loaded here"), 5000);
                fprintf(stderr, "estado: de outra compilação (%s), recusado pelo núcleo; o jogo continua\n", system.GetStatusDetails().c_str());
            }
            else if (status != Core::System::ResultStatus::Success)
            {
                ErroFatal(TextoParou(status), "error " + std::to_string((int)status) + ": " + system.GetStatusDetails());
                gEmuParou = (int)status;   // (03/12) the session ends as "erro": the launcher offers the report
                break;
            }
        }
        else if (gPhoto.on)
        {
            PhotoTick();      // (the game paused: its last picture with the free camera)
            SDL_Delay(8);
        }
        else SDL_Delay(5);
        UpdateStats();   // when the frame limiter did not wait (fast forward)
        FinishShot();

        const Uint64 now = SDL_GetTicks64();
        // testing aid: PORTE_TESTSTATE=N saves state 1 at N s, loads it at N+5 s,
        // and switches the resolution to 4x at N+8 s
        if (static const int ts = getenv("PORTE_TESTSTATE") ? atoi(getenv("PORTE_TESTSTATE")) : 0; ts)
        {
            std::lock_guard<std::recursive_mutex> lk(gUiMutex);
            static int step = 0;
            const Uint64 el = now - start;
            if (step == 0 && el >= (Uint64)ts * 1000) { step = 1; SaveState(1); fprintf(stderr, "teste: salvar estado 1\n"); }
            if (step == 1 && el >= (Uint64)(ts + 5) * 1000)
            {
                step = 2;
                const auto info = Core::GetSaveStateInfo(gProgramId, 0, 1);
                fprintf(stderr, "teste: estado 1 existe=%d\n", info.time != 0);
                LoadState(1);
            }
            if (step == 2 && el >= (Uint64)(ts + 8) * 1000)
            {
                step = 3;
                Settings::values.resolution_factor.SetValue(4);
                ApplyLive();
                fprintf(stderr, "teste: resolucao 4x\n");
            }
        }
        if (now - lastStats >= 1000)
        {
            // the core's stats are read every frame (see above); add them up per second here
            char b[96];
            const double secs = (now - lastStats) / 1000.0;
            const int gen = (int)std::lround(gGenCount.exchange(0) / secs);
#ifdef PORTE_GAME_UM
            // Ultra Moon: the core's game_fps does not follow how this game swaps its frames (it showed
            // ~8 with 30 on screen): the game's number is the new pictures the presenter really got
            // (the core's "frame changed" flag)
            // (02/12, revisão do Astra) the game's own new pictures (the presenter's count included the in-between ones)
            const int fps = (int)std::lround(Porte::gGameNew.exchange(0) / secs);
            const int ingested = (int)std::lround(Porte::gIngested.exchange(0) / secs);
#else
            const int fps = (int)std::lround(gAccGameFrames / secs);
#endif
            int speed = gAccTime > 0 ? (int)std::lround(gAccSpeed / gAccTime * 100) : 0;
            {
                // (20/11 noite) the speed straight from the core's clock (emulated time / real time over this second).
                // The core's per-frame average read 74-93% with the interpolation on while the game really ran at 100%
                // (this reading, the VBlanks and the game's pictures all said 100%): people saw "slow" where it was not
                static long long sysPrev = 0;
                static double tPrev = 0;
                const long long sysNow = (long long)Core::System::GetInstance().CoreTiming().GetGlobalTimeUs().count();
                const double tNow = NowSec();
                if (sysPrev > 0 && tPrev > 0 && sysNow >= sysPrev && tNow > tPrev)
                {
                    const double sp = (sysNow - sysPrev) / 1e6 / (tNow - tPrev);
                    if (sp >= 0 && sp < 20) speed = (int)std::lround(sp * 100);
                }
                sysPrev = sysNow;
                tPrev = tNow;
            }
            if ((hidden || PorteLog::on) && gAccTime > 0) fprintf(stderr, "stats: tempo emulado %.1f%%, VBlanks %.1f/s (= %.1f%%), janela %.2f s de %.2f s\n",
                                                gAccSpeed / gAccTime * 100, gAccVbl / gAccTime, gAccVbl / gAccTime / 59.83 * 100, gAccTime, secs);
            gAccVbl = 0;
            {
                static unsigned long long vb0 = 0;
                const unsigned long long vb = InterpRec::VblankCount();
                static long long sysP = 0;
                const long long sysN = (long long)Core::System::GetInstance().CoreTiming().GetGlobalTimeUs().count();
                if (hidden && sysP > 0) fprintf(stderr, "stats: relógio do núcleo direto %.1f%%\n", (sysN - sysP) / 1e6 / secs * 100);
                sysP = sysN;
                if (hidden) fprintf(stderr, "stats: VBlanks vistos pela interpolação %.1f/s\n", (vb - vb0) / secs);
                vb0 = vb;
            }
            const int shown = (int)std::lround(gPresents.exchange(0) / secs);
            if (hidden) fprintf(stderr, "stats: tela %d FPS (menu %s)\n", shown, gMenu.open ? "aberto" : "fechado");   // (testing: the menu's rate)
            if (hidden && getenv("PORTE_LAYOUT_LOG"))   // (testing) where the touch thinks the bottom screen is
            {
                const auto& fl = gWindow.GetFramebufferLayout();
                fprintf(stderr, "layout: janela %ux%u  cima %u,%u-%u,%u  baixo %u,%u-%u,%u\n", fl.width, fl.height, fl.top_screen.left, fl.top_screen.top,
                        fl.top_screen.right, fl.top_screen.bottom, fl.bottom_screen.left, fl.bottom_screen.top, fl.bottom_screen.right, fl.bottom_screen.bottom);
            }
            gAccGameFrames = 0;
            gAccSpeed = gAccTime = 0;
            // what the screen shows in total first, then what the game itself draws
#ifdef PORTE_GAME_UM
            // Ultra Moon: always both -- the screen (pictures sent to the monitor: what tools like MSI
            // Afterburner count) and the game's own frames
            if (true)
#else
            if (gen > 0)
#endif
                snprintf(b, sizeof(b), T("Tela: %d FPS  ·  jogo: %d  ·  %d%%", "Screen: %d FPS  ·  game: %d  ·  %d%%").c_str(), shown, fps, speed);
            else
                snprintf(b, sizeof(b), "%d FPS  ·  %d%%", fps, speed);
            if (const double lim = Settings::values.frame_limit.GetValue(); lim > 0 && std::lround(lim) != 100 && !gTurbo)
            {
                const size_t n = strlen(b);
                snprintf(b + n, sizeof(b) - n, T("  (limite %d%%)", "  (limit %d%%)").c_str(), (int)std::lround(lim));
            }
            {
                std::lock_guard<std::recursive_mutex> lk(gUiMutex);
                if (!gMenu.open) { gFpsText = b; gFpsTela = shown; gFpsJogo = fps; gFpsVel = speed; }
            }
            std::string title = std::string(kGameName) + (gCfg.showFps ? std::string("  -  ") + b : "");
            SDL_SetWindowTitle(gWindow.win, title.c_str());
            if (hidden || PorteLog::on)
                fprintf(stderr, "t=%llus %s  [tela: %d/s; gerados: %d/s; imagens novas: %d/s; acumuladas: %d] [ms/s: loop %.0f espera %.0f] [voltas %d fatias %d] [Mciclos/quadro %.2f]\n",
#ifdef PORTE_GAME_UM
                        (unsigned long long)((now - start) / 1000), b, shown, gen, ingested,
#else
                        (unsigned long long)((now - start) / 1000), b, shown, gen, (int)std::lround(Porte::gIngested.exchange(0) / secs),
#endif
                        Porte::gFrameSkip.exchange(0), gProfRun * 1000 / secs, gProfWait * 1000 / secs, gProfVoltas, gProfFatias, MegaciclosPorQuadro(fps * secs));
            // (06/12, Astra 10ª) PORTE_CONTADORES=1: the repeat counters of this second
            static const bool contadores = getenv("PORTE_CONTADORES") != nullptr;
            if (contadores)
            {
                const unsigned long long tc = Common::g_porte_touch_calls.exchange(0), tv = Common::g_porte_touch_visits.exchange(0),
                                         rc = Common::g_porte_rep_calls.exchange(0), rq = Common::g_porte_rep_req.exchange(0),
                                         ru = Common::g_porte_rep_used.exchange(0), rr = Common::g_porte_rep_refused.exchange(0),
                                         rt = Common::g_porte_rep_tables.exchange(0);
                fprintf(stderr, "contadores: touch %llu/s (%.1f registros/chamada) | repetir %llu/s, pedido %llu KB/s, escrito %llu KB/s, recusas %llu, tabelas %llu\n",
                        tc, tc ? (double)tv / tc : 0.0, rc, rq >> 10, ru >> 10, rr, rt);
            }
            if (PorteLog::on)
            {
                static unsigned long long pb0 = 0, pu0 = 0, sn0 = 0, sr0 = 0, sb0 = 0;
                const unsigned long long pb = Common::g_porte_pipe_builds, pu = Common::g_porte_pipe_us, sn = Common::g_porte_surf_new,
                                         sr = Common::g_porte_surf_rec, sb = Common::g_porte_surf_rec_big;
                // (0.8.1 diag) binds over 1 ms this second, by kind of draw (2D / 3D quads / background off / 3D in the background)
                static unsigned long long sn0w[4] = {}, su0w[4] = {};
                unsigned long long swn[4], swu[4];
                for (int k = 0; k < 4; k++)
                {
                    const unsigned long long n = Common::g_porte_esp_n[k] + Common::g_porte_sinc_n[k], u = Common::g_porte_esp_us[k] + Common::g_porte_sinc_us[k];   // (waits in the recorded bind + binds over 1 ms)
                    swn[k] = n - sn0w[k]; swu[k] = u - su0w[k]; sn0w[k] = n; su0w[k] = u;
                }
                char ex[384];
                snprintf(ex, sizeof(ex), "%s%s%s%s%s | res %ux interp %d | janela %dx%d%s | esperas 2D %llu (%.0f ms) 3D-poucos %llu (%.0f ms) sem-paralelo %llu (%.0f ms) 3D-fundo %llu (%.0f ms) | compilando %d",
                         gInBattle ? "batalha" : "campo", gMenu.open ? " menu" : "",
                         gTurbo ? " ACELERANDO" : "", gUnfocusedPause ? " pausado(sem foco)" : "", gPhoto.on ? " modo-foto" : "",
                         Settings::values.resolution_factor.GetValue(), gCfg.interpFps, gCfg.winW, gCfg.winH,
                         (SDL_GetWindowFlags(gWindow.win) & SDL_WINDOW_FULLSCREEN) ? " tela cheia" : "",
                         swn[0], swu[0] / 1000.0, swn[1], swu[1] / 1000.0, swn[2], swu[2] / 1000.0, swn[3], swu[3] / 1000.0, Common::g_porte_compilando.load());
                EntradaLog::Segundo();
                PorteLog::Second(shown, fps, speed, ex, pb - pb0, (pu - pu0) / 1000.0, sn - sn0, sr - sr0, sb - sb0);
                pb0 = pb; pu0 = pu; sn0 = sn; sr0 = sr; sb0 = sb;
                // (04/12, v0.3, Astra 7ª #04/#05) sound queue: frames thrown away (full) / missing (empty) this second
                if (system.IsPoweredOn())
                {
                    const unsigned long long sd = system.DSP().porte_descartados.exchange(0), sf = system.DSP().porte_faltantes.exchange(0);
                    const bool pausado = (gMenu.open && gCfg.pauseInMenu) || gUnfocusedPause || gPhoto.on;   // (no samples then: expected)
                    if ((sd || sf) && !pausado) PorteLog::Line("som: fila cheia descartou %llu, faltaram %llu (amostras estéreo)%s", sd, sf,
                                                 TurboEfetivo() ? " [acelerando]" : gUnfocusedPause ? " [pausado]" : "");
                }
                static int modStep = 0;
                const Uint64 el = now - start;
                if ((modStep == 0 && el > 10000) || (modStep == 1 && el > 120000)) { PorteLog::Modules(modStep ? "2 min" : "10 s"); modStep++; }
            }
            if (DiscordRpc::running)
                DiscordRpc::SetActivity(gInBattle ? T("Em batalha", "In a battle") : T("Explorando Alola", "Exploring Alola"),
                                        gPhoto.on ? T("Modo foto", "Photo mode") : gTurbo ? T("Acelerando", "Fast-forwarding") : "");
            gProfRun = gProfWait = 0;
            gProfVoltas = gProfFatias = 0;
            lastStats = now;
        }

        if (testSecs && now - start >= (Uint64)testSecs * 1000) gRunning = false;
        if (!Precomp::Passo(SDL_GetTicks64())) gRunning = false;   // (0.9) Launcher > Shaders > Pré-compilar
    }

    // Sistema > Salvar estado ao sair: the "automático" state (slot 11); the core handles the request at the start of
    // a pass of its loop
    // (04/12, v0.3, Astra 6ª #21) never after "A emulação parou": a good state would be replaced by a broken session
    // (07/12, revisão S2) wait until the core really wrote the slot (one pass of the loop may not reach the safe
    // point: before, the mark and "salvo" came even when nothing was written). The core gives up after 5 s.
    auto espera = [&] {
        const Uint64 t0 = SDL_GetTicks64();
        while (gSalvandoSlot >= 0 && SDL_GetTicks64() - t0 < 6000)
        {
            const auto st = system.RunLoop();
            ConfereSalvar();
            FinishShot();   // (0.5) the state's miniature
            if (st != Core::System::ResultStatus::Success && st != Core::System::ResultStatus::ErrorSavestate &&
                st != Core::System::ResultStatus::ErrorSavestateBuildMismatch) break;
        }
    };
    // (0.8.1, Astra S12) a slot save asked just before closing (F5) finishes also with "save state on exit" off
    // (before, only that option waited for it: closing right after F5 could quit before the state was written)
    if (gSalvandoSlot >= 0 && !gEmuParou && system.IsPoweredOn())
    {
        fprintf(stderr, "ao sair: esperando o estado %d terminar de salvar\n", gSalvandoSlot);
        espera();
    }
    if (gCfg.autoSaveExit && !gEmuParou && system.IsPoweredOn() && (!gHiddenRun || getenv("PORTE_AUTOLOAD_TESTE")))
    {
        const bool pediu = PedeSalvar(11, false);
        if (pediu) espera();
        if (pediu && gSalvandoSlot < 0 && system.porte_saves_done != gSalvandoAntes)
            fprintf(stderr, "estado automático salvo\n");
        else
            fprintf(stderr, "estado automático NÃO salvo (o anterior continua)\n");
    }
    RememberWindow2();
    SaveConfigNow();   // (12/12) ao sair: sempre, com o que estiver pendente
    gCfgPendente = false;
    DiscordRpc::Stop();
    RewindStop(system);
    system.frame_limiter.SetWaitCallback(nullptr);
    system.Shutdown();   // the renderer (and with it the presenter thread) goes away here
    InputCommon::Shutdown();
    if (gPad) SDL_GameControllerClose(gPad);
    SDL_DestroyWindow(gWindow.win);
    SDL_Quit();
    // stop the core's log thread now; left to the exit-time destructors it throws
    // (the thread is already gone by then) and the program ends with an error
    Common::Log::Stop();
    if (gEmuParou) PorteLog::RelFim(("parou com erro: " + gErroFatal).c_str());
    if (!gHiddenRun || getenv("PORTE_TESTE_SESSAO")) Sessao(gEmuParou ? "erro" : "fechada", (unsigned long)gEmuParou);   // (03/12) a normal exit
    if (gEmuParou) Queda::NoErro(gErroFatal, gErroDetalhe, gEmuParou, gJogoConfirmado);   // (0.8.1) the crash window, with the error
    if (gAbrirLauncher)   // (03/12) Sistema > Atualizar: the launcher (next to this exe) shows the update button
    {
        wchar_t exe[MAX_PATH * 2] = L"";
        GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
        std::wstring dir = exe;
        dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
        if (!gHiddenRun) ShellExecuteW(nullptr, L"open", (dir + L"Pokemon Alola PC.exe").c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
        fprintf(stderr, "atualização: abrindo o launcher\n");
    }
    return Precomp::arquivo.empty() ? 0 : Precomp::resultado;   // (0.9) the precompile's result for the launcher
}
