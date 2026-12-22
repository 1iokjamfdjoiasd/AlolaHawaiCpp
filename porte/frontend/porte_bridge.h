// Between the frontend (main.cpp) and the Vulkan presenter (vk_present_window.cpp, which
// replaces Azahar's own PresentWindow inside this program only).
//
// The core's Vulkan renderer draws both 3DS screens into a "Frame" image once per emulated
// frame and hands it to PresentWindow::Present. Here that image, together with what the
// frontend knows about it (did the game deliver a new picture, its triangles, where the
// screens are), goes to the presenter thread: it keeps the real images, makes the
// in-between ones (geometric frame generation), draws the menu on top and presents at the
// chosen rate (200 FPS by default) on its own swapchain.
#pragma once

#include <atomic>
#include <mutex>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace GeoCap { struct Image; }

namespace Porte
{
struct FrameMeta
{
    bool changed = false;     // the game delivered a new picture in this emulated frame
    double time = 0;          // seconds (performance counter) when the core finished it
    double showAt = 0;        // > 0: an in-between picture of the interpolation, to be shown at this time (performance counter)
    // (02/12, revisão do Astra) what this picture is: 0 nothing new, 1 a picture of the game, 2 an in-between picture
    uint8_t kind = 0;
    float phase = 1.0f;       // in-between pictures: t between the two game pictures
    std::shared_ptr<const GeoCap::Image> geo;   // its triangles (Geometric mode), else null
    float top[4] = {};                          // the top screen in the image: left, top, right, bottom (pixels, y down)
};

// one vertex of the menu / overlay (pixels, y down)
struct UiVert
{
    float x, y;       // position
    float u, v;       // font atlas
    float lx, ly;     // position inside the rectangle (rounded corners)
    float sw, sh;     // rectangle size
    float r, g, b, a;
    float mode;       // 0 = colour, 1 = text, 2 = rounded rectangle, 3 = controller symbol
    float radius;     // (mode 3: which symbol)
};

struct Hooks
{
    // emulation thread, from PresentWindow::Present (the core just finished a frame)
    FrameMeta (*onSwap)() = nullptr;
    // presenter thread: the menu / overlay for a w x h frame
    void (*buildUi)(int w, int h, std::vector<UiVert>& out) = nullptr;
    // presenter thread: a frame went to the screen (generated = an in-between one)
    void (*onPresented)(bool generated, bool fresh) = nullptr;   // (02/12) fresh = this one carries a new picture
    // presenter thread, after each frame: a file name = save what was just shown there
    // (raw: int w, int h, then BGRA rows, top first); empty = nothing to save
    std::string (*shotWanted)() = nullptr;
};
extern Hooks gHooks;

// options the presenter reads every frame (written by the frontend)
extern std::atomic<bool> gGenOn;       // frame generation on (and not fast-forwarding)
extern std::atomic<int> gRate;         // frames per second when generating
extern std::atomic<bool> gVsync;       // no tearing (mailbox), else immediate
extern std::atomic<bool> gHold;        // menu open with "pause": keep showing the last image
extern std::atomic<bool> gMenuOpen;    // redraw at least gMenuHz times a second
extern std::atomic<int> gMenuHz;       // (0.5) the menu's frame rate: the player's (their smoothness, else the monitor's)
extern std::atomic<int> gFrameSkip;    // stats: frames the presenter dropped (more than one waiting)
extern std::atomic<int> gIngested;     // stats: new pictures the presenter got
// (02/12) stats: time between two new pictures reaching the presenter (a picture held on the screen = a big gap)
inline std::atomic<int> gGapMaxUs{ 0 };   // the biggest gap since the last read, in microseconds
inline std::atomic<int> gGapOver{ 0 };    // gaps over 45 ms (more than a whole game frame with no new picture)
inline std::atomic<int> gGapN{ 0 };       // gaps measured
// (02/12) stats: the main window could not get an image of the screen (the frame was put off, nothing sent)
inline std::atomic<int> gAcqFailed{ 0 };
// (02/12) stats: how long the emulation waited for a free frame of the main window (GPU still using it), since the last read
inline std::atomic<int> gCoreWaitUs{ 0 };
inline std::atomic<int> gCoreWaitMaxUs{ 0 };
// (02/12) the game's own new pictures (counted once, when the game delivers them; not the in-between ones)
inline std::atomic<int> gGameNew{ 0 };
// (02/12) presents the swapchain refused (surface out of date / lost): not counted as shown
inline std::atomic<int> gPresentFailed{ 0 };
// (02/12) how long the presenter waited for its own fences before drawing a frame (since the last read)
inline std::atomic<int> gPresWaitUs{ 0 };
inline std::atomic<int> gPresWaitMaxUs{ 0 };
// test (PORTE_LATENCIA): while true the presenter reads a small piece of each picture it shows and logs when
inline std::atomic<bool> gLatRec{ false };

// the menu font (R8), set before the core starts
extern const uint8_t* gAtlas;
extern int gAtlasW, gAtlasH;
// (21/12) letters from the fonts of Windows are added to it while the game runs (fonte_sistema.h): gFontVer goes up, the rows
// [gFontY0, gFontY1) are the new ones; gFontMutex guards the writes
inline std::atomic<int> gFontVer{ 0 };
inline std::mutex gFontMutex;
inline int gFontY0 = 1 << 30, gFontY1 = 0;
// achievement pictures (RGBA8, kPicsW x kPicsW, cells of kPicCell), set before the core starts
// (0.5) 1024 x 1024: the achievements in the top half, the save states' miniatures (kMiniW x kMiniH, 4 a row) from
// kMiniY down. gPicsVer goes up when something in it changed (the presenter sends it again); gPicsMutex guards the writes
constexpr int kPicsW = 1024, kPicCell = 128;
constexpr int kMiniY = 512, kMiniW = 240, kMiniH = 144, kMiniPorLinha = 4;
extern const uint8_t* gPics;
inline std::atomic<int> gPicsVer{ 0 };
inline std::mutex gPicsMutex;
// (04/12) sleep 'seconds' with a high-resolution waitable timer (~0.5 ms accuracy) instead of sleeping 1 ms short and
// spinning: the frame limiter and the presenter spun 1-1.5 ms before every deadline. Returns false when no such timer
// (older Windows, or PORTE_ESPERA_ANTIGA=1): the caller keeps its old way. Defined in main.cpp
bool SleepPrecise(double seconds);
// (04/12, Astra 6ª #11) the presenter could not start (FGV::Init failed): the main loop says so and quits (was: a black window)
inline std::atomic<bool> gApresentadorFalhou{false};
// (04/12, Astra 9ª #1) the old frame generator is off for good (Alola: the in-between pictures come from InterpRec): its
// geometry images are made 1 x 1 instead of the screen's size (~122 MB less in 1080p). Set by main before the renderer.
// PORTE_VRAM_ANTIGA=1: full size as before
inline std::atomic<bool> gSemGerador{false};
}
