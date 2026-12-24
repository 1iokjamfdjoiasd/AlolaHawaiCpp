#include <set>
// Interpolação dentro do jogo (alternativa 3). Plano: estudo/plano_interpolacao.md
//
// Etapa A (análise): PORTE_INTERP_GRAVAR=<s> grava os 3 quadros novos seguintes em <dados>/interp_quadro_<n>.bin
//   (programa, malha, textura, 96 uniforms por desenho; ferramenta: job tmp interp_ver.py).
// Etapa C (prova): PORTE_INTERP_TESTE=1 refaz cada quadro 3D igual logo antes do display transfer (imagem idêntica);
//   =2 refaz com a câmera afastada (a imagem muda: prova que refez).
// Etapa D: PORTE_INTERP=1 -> 60 FPS. Guarda o quadro atual (N) e o anterior (N-1) como listas de operações
//   (desenhos com registradores/uniforms/shader/tabelas/atributos fixos, limpezas, cópias, display transfer final).
//   No primeiro VBlank depois de N (jogo ocioso, esperando o VBlank), refaz N com as uniforms misturadas entre N-1 e N
//   (t = 0,5) e manda para o framebuffer que está na tela; depois do SwapBuffers refaz o quadro real para restaurar.
#define NOMINMAX
#include <winsock2.h>   // (coop_fantasma.h, test)
#include <ws2tcpip.h>
#undef near
#undef far
#include "interp_rec.h"
#include "porte_bridge.h"   // (02/12) presenter stats (gaps between new pictures)

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/common_types.h"
#include "core/core.h"
#include "core/memory.h"
#include "video_core/gpu.h"
#include "video_core/pica/pica_core.h"
#include "video_core/pica/regs_external.h"
#include "video_core/rasterizer_interface.h"
#include "video_core/renderer_base.h"
#include "core/frontend/framebuffer_layout.h"
#include "common/settings.h"
#include "common/hash.h"
#include "common/porte_counters.h"
#include "video_core/rasterizer_cache/pixel_format.h"
#include <SDL.h>
#include <algorithm>

// (12/12, main.cpp) a última atualização do monitor e o intervalo entre elas (s, relógio de NowS); falso = grade livre
bool PorteVblank(double& base, double& period);
namespace PorteLog { void ReplayHook(float t, double ms, int mixed, int jumped); }   // (main.cpp: advanced log)

std::string PorteDataDir();   // main.cpp
namespace Vulkan
{
void PorteExtraPresent(VideoCore::RendererBase* r);
int PorteFreeFrames();   // vk_present_window.cpp: frames of the main window free right now
// texture lookups noted by the first redraw of a sequence and reused by the next ones (vk_rasterizer.cpp, PORTE);
// only with PORTE_INTERP_MEMO_TESTE (off by default) - see estudo/estudo_desempenho_interpolacao.md
extern int g_porte_memo_mode;
// "gravar e repetir" (porte_repeat.h): record the first redraw of a sequence, repeat it with other uniforms
void PorteCaptureBegin(VideoCore::RasterizerInterface* r);
bool PorteCaptureEnd(VideoCore::RasterizerInterface* r);
bool PorteRepeat(VideoCore::RasterizerInterface* r, const Pica::Uniforms* const* per_draw, std::size_t count);
void PorteSetDrawIdx(int index);
extern u32 g_porte_memo_idx;
extern u64 g_porte_memo_hit, g_porte_memo_miss, g_porte_memo_stale;
}   // renderer_vulkan.cpp / vk_rasterizer.cpp (PORTE)
namespace VideoCore
{
extern RasterizerInterface* g_porte_rasterizer_override;   // gpu.cpp (ganchos PORTE)
extern void (*g_porte_before_swap)();
extern void (*g_porte_after_swap)();
}

namespace InterpRec
{

// ---------------------------------------------------------------- etapa A: gravação p/ análise
#pragma pack(push, 1)
struct DrawRec
{
    u32 index;       // ordem no quadro
    u32 accel;       // 1 = shader na GPU, 0 = CPU
    u64 prog;        // hash do programa do vertex shader
    u64 swz;         // hash do swizzle
    u32 mesh;        // endereço dos vértices + deslocamento (identidade da malha)
    u32 tex0;        // textura 0
    u32 nverts;
    u32 color;       // buffer de cor de destino
    float f[96][4];  // uniforms float (c0..c95)
};
#pragma pack(pop)

static std::vector<DrawRec> sDraws;
static u32 sIndex = 0;
static double sStartAt = -1;
static int sSaved = 0;
static auto sT0 = std::chrono::steady_clock::now();

static u32 MeshId(const Pica::RegsInternal& regs)
{
    const auto& pl = regs.pipeline;
    return pl.vertex_attributes.GetPhysicalBaseAddress() + (u32)pl.vertex_attributes.attribute_loaders[0].data_offset
           + (u32)pl.index_array.offset * 31u;
}

static void RecordForFile(bool accel)
{
    auto& pica = Core::System::GetInstance().GPU().PicaCore();
    const auto& regs = pica.regs.internal;
    DrawRec d{};
    d.index = sIndex++;
    d.accel = accel ? 1 : 0;
    d.prog = pica.vs_setup.GetProgramCodeHash();
    d.swz = pica.vs_setup.GetSwizzleDataHash();
    d.mesh = MeshId(regs);
    d.tex0 = regs.texturing.main_config.texture0_enable ? regs.texturing.texture0.GetPhysicalAddress() : 0;
    d.nverts = regs.pipeline.num_vertices;
    d.color = regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress();
    for (int i = 0; i < 96; i++)
        for (int k = 0; k < 4; k++) d.f[i][k] = pica.vs_setup.uniforms.f[i][k].ToFloat32();
    sDraws.push_back(d);
}

// ---------------------------------------------------------------- listas de operações (etapas C e D)
// tables that live outside the registers (lighting / fog / procedural texture): the game changes them
// between draws, so each draw keeps the version it was drawn with
struct TableSnap
{
    decltype(Pica::PicaCore::Lighting::luts) light;
    decltype(Pica::PicaCore::Fog::lut) fog;
    decltype(Pica::PicaCore::ProcTex::noise_table) pnoise, pcolor, palpha;
    decltype(Pica::PicaCore::ProcTex::color_table) pct;
    decltype(Pica::PicaCore::ProcTex::color_diff_table) pcd;
};
static bool SameTables(const TableSnap& t, const Pica::PicaCore& p)
{
    return memcmp(&t.light, &p.lighting.luts, sizeof(t.light)) == 0 && memcmp(&t.fog, &p.fog.lut, sizeof(t.fog)) == 0 &&
           memcmp(&t.pnoise, &p.proctex.noise_table, sizeof(t.pnoise)) == 0 &&
           memcmp(&t.pcolor, &p.proctex.color_map_table, sizeof(t.pcolor)) == 0 &&
           memcmp(&t.palpha, &p.proctex.alpha_map_table, sizeof(t.palpha)) == 0 &&
           memcmp(&t.pct, &p.proctex.color_table, sizeof(t.pct)) == 0 &&
           memcmp(&t.pcd, &p.proctex.color_diff_table, sizeof(t.pcd)) == 0;
}
static void TakeTables(TableSnap& t, const Pica::PicaCore& p)
{
    t.light = p.lighting.luts;
    t.fog = p.fog.lut;
    t.pnoise = p.proctex.noise_table;
    t.pcolor = p.proctex.color_map_table;
    t.palpha = p.proctex.alpha_map_table;
    t.pct = p.proctex.color_table;
    t.pcd = p.proctex.color_diff_table;
}
static void PutTables(const TableSnap& t, Pica::PicaCore& p)
{
    p.lighting.luts = t.light;
    p.fog.lut = t.fog;
    p.proctex.noise_table = t.pnoise;
    p.proctex.color_map_table = t.pcolor;
    p.proctex.alpha_map_table = t.palpha;
    p.proctex.color_table = t.pct;
    p.proctex.color_diff_table = t.pcd;
    p.lighting.lut_dirty = Pica::PicaCore::Lighting::LutAllDirty;
    p.fog.lut_dirty = true;
    p.proctex.table_dirty = Pica::PicaCore::ProcTex::TableAllDirty;
}

// (22/11) the vertex / index memory a draw reads: the redraws read it from the game's memory AT REDRAW TIME - when the
// game has already rewritten it (text that changed: the play time on the save screen; particles; anything built by the
// CPU every frame) the in-between picture drew the new geometry with the old state: garbled digits, lines across.
struct MemRange { u32 addr, len; };
static int DrawRanges(const Pica::RegsInternal& regs, bool indexed, MemRange out[13])
{
    auto& mem = Core::System::GetInstance().Memory();
    const auto& va = regs.pipeline.vertex_attributes;
    const PAddr base = va.GetPhysicalBaseAddress();
    const u32 n = regs.pipeline.num_vertices;
    if (!n) return 0;
    int k = 0;
    u32 vmin, vmax;
    if (indexed)
    {
        const PAddr ia = base + regs.pipeline.index_array.offset;
        const bool wide = regs.pipeline.index_array.format != 0;
        const u8* p = mem.GetPhysicalPointer(ia);
        if (!p) return 0;
        out[k++] = { ia, n * (wide ? 2u : 1u) };
        vmin = 0xFFFF; vmax = 0;
        if (wide) { const u16* q = (const u16*)p; for (u32 i = 0; i < n; i++) { vmin = std::min<u32>(vmin, q[i]); vmax = std::max<u32>(vmax, q[i]); } }
        else for (u32 i = 0; i < n; i++) { vmin = std::min<u32>(vmin, p[i]); vmax = std::max<u32>(vmax, p[i]); }
        if (vmax < vmin) return 0;
    }
    else { vmin = regs.pipeline.vertex_offset; vmax = vmin + n - 1; }
    for (int i = 0; i < 12; i++)
    {
        const auto& ld = va.attribute_loaders[i];
        if (ld.component_count == 0 || ld.byte_count == 0) continue;
        out[k++] = { base + (u32)ld.data_offset + vmin * (u32)ld.byte_count, (vmax - vmin + 1) * (u32)ld.byte_count };
    }
    return k;
}
static u64 HashRanges(const MemRange* r, int n)
{
    auto& mem = Core::System::GetInstance().Memory();
    u64 h = 0x9E3779B97F4A7C15ull;
    for (int i = 0; i < n; i++)
    {
        const u8* p = mem.GetPhysicalPointer(r[i].addr);
        if (!p || !mem.GetPhysicalPointer(r[i].addr + r[i].len - 1)) { h = h * 31 + 1; continue; }
        h = (h ^ Common::ComputeHash64(p, r[i].len)) * 0x100000001B3ull;
    }
    return h;
}
// the textures it samples, read from the game's memory (a glyph cache the CPU rewrites, for one)
static int TexRanges(const Pica::RegsInternal& regs, MemRange out[3])
{
    int k = 0;
    for (const auto& t : regs.texturing.GetTextures())
    {
        if (!t.enabled) continue;
        const u32 bpp = VideoCore::GetFormatBpp(VideoCore::PixelFormatFromTextureFormat(t.format));
        const u32 len = (u32)t.config.width * (u32)t.config.height * bpp / 8;
        if (len) out[k++] = { t.config.GetPhysicalAddress(), len };
    }
    return k;
}
static u64 sMemChangedPairs = 0, sMemChangedDraws = 0, sTexChangedDraws = 0;
// (22/11) measured: it never fired (the in-between pictures are made right when N is complete, before the game writes
// again) - off by default (diagnosis: PORTE_INTERP_MEMCHECK=1)
static const bool sMemCheck = getenv("PORTE_INTERP_MEMCHECK") && atoi(getenv("PORTE_INTERP_MEMCHECK")) != 0;
static u64 sHudKept = 0;   // 2D draws not mixed (something other than the position changed)
// (17/12) the paired draws shown as they are ("com salto"), by cause, for the log line of each second
static u64 sSalOsso = 0, sSal2D = 0, sSalPart = 0, sSalCorte = 0; static u64 s2DSeguro = 0, s2DDesliza = 0, s2DJunto = 0, s2DJuntoVeto = 0, s2DBarra = 0;   // (17/12) 2D draws mixed by PORTE_INTERP_2DSEGURO

struct OpDraw
{
    MemRange mr[13]; int nmr = 0; u64 memHash = 0;
    MemRange tr[3]; int ntr = 0; u64 texHash = 0;   // the textures   // (22/11) what it reads from the game's memory, and its hash
    Pica::RegsInternal regs;
    Pica::Uniforms uni;
    u64 prog = 0, swz = 0;
    u32 entry = 0;
    bool indexed = false;
    size_t tables = 0;                  // index in FrameList::snaps
    Pica::AttributeBuffer fixedAttr;    // fixed vertex attributes (bone of rigid meshes, constant colour)
    u32 mesh = 0;                       // identity for pairing with the previous picture
    bool hud = false;
    bool fita = false;                  // (23/12) a ribbon's shader (see ProgInfo)
    u16 peca = 0;                       // (23/12) an effect shader: which registers of a piece it reads (see ProgInfo)
    u64 progK = 0;                      // (23/12) prog, or the one its partner had: the number it is paired by (see MesmoShader)
    u64 progId = 0;                     // (21/12) the program's own number (StableProg): the same in every session
    bool lyt = false;                   // (22/11) a menu / layout piece (its quad mesh is shared by many small draws)
    float uf[96][4];                    // the uniforms as floats (converted once, when recorded)
    float sig[3];                       // where it is placed (sums of the matrix rows): to tell identical objects apart
    // (16/12, estudo do quadro do meio) the step of each texture row's offset (c1-c9 .w) from ITS previous picture: a
    // scroll moves the same amount every picture, a cell swap jumps once (PORTE_INTERP_ROLAGEM_CONSTANTE)
    float texStep[10] = {};
    bool texStepOk[10] = {};
    // (16/12, estudo do quadro do meio) the step of every row's .w (translations) from ITS previous picture: a teleport is a
    // step much bigger than the one before (the Hydro Pump jet: still, then 420 units at once), a fast move keeps the same
    // step (the Charizard flight) - PORTE_INTERP_SALTO_VEL
    u64 usa[2] = {};      // (22/12) the constant registers (c0-c95) this draw's program can read; relative reads: all of them
    float wStep[96] = {};
    float uvStep[21][4] = {}; bool uvStepOk = false;   // (23/12) a 2D draw: the step of its texture places (c64-c84) from ITS previous picture
    float hudPasso = 0.0f;   // (23/12) a 2D piece that slid whole: how far, from ITS previous picture (0 = it did not)
    bool wStepOk = false;
    u32 wStepN = 1;       // over how many pictures wStep was measured
    float wEsc = 1.0f;    // wStep x this = the step over as many pictures as the pair being made now
    float wPred = 0.0f;   // how much of wStep leads to the picture being paired now (0 = not known: compared where it was)
};
enum OpType { OP_DRAW, OP_FILL, OP_TEXCOPY, OP_DT, OP_SWDRAW };
// (22/11) a draw the Azahar did on the CPU (geometry shader: the particles of a Z move's arrow volley): its finished
// triangles and its registers are kept and sent again as they are in the redraws - before, the whole picture was
// "unsafe" and those parts of the battle stayed at 30 FPS. The triangles keep the current picture's positions
struct SwDraw
{
    Pica::RegsInternal regs;
    size_t tables = 0;
    std::vector<Pica::OutputVertex> verts;
};
struct Op
{
    OpType type;
    size_t draw = 0;   // index in FrameList::draws
    Pica::MemoryFillConfig fill{};
    Pica::DisplayTransferConfig copy{};
};

// one picture's worth of operations (pools are kept between pictures: no allocation after warm-up)
struct FrameList
{
    std::vector<Op> ops;
    std::vector<std::unique_ptr<OpDraw>> draws;
    size_t drawsUsed = 0;
    std::vector<std::unique_ptr<TableSnap>> snaps;
    size_t snapsUsed = 0;
    std::vector<std::unique_ptr<SwDraw>> sws;   // (22/11) draws done on the CPU (OP_SWDRAW)
    size_t swsUsed = 0;
    Pica::DisplayTransferConfig dt{};   // the display transfer that ended it (render target -> framebuffer)
    bool valid = false;
    bool unsafe = false;   // something in it cannot be redrawn faithfully (a draw went to the CPU, geometry shader)
    u64 gen = 0;           // which picture this is (changes every time the list is reused)
    // pairing with the previous picture, worked out once per pair of pictures (not once per in-between picture)
    const struct FrameList* pairedWith = nullptr;
    u64 pairedWithGen = 0, pairedGen = 0;
    std::vector<const OpDraw*> pairP;          // per draw: its previous version (null = none)
    std::vector<u8> pairState;                 // 0 = not mixed (none / HUD), 1 = mixed, 2 = jumped (shown as it is)
    std::vector<std::vector<u16>> pairDiff;    // per draw: the uniform components (r * 4 + k) that change
    std::vector<std::vector<struct RotGroup>> pairRot;   // per draw: the rotation matrices that change (mixed by slerp)
    std::vector<std::vector<u16>> pairIdx;     // (22/11) per draw: whole-number values that change (indices): always the current value
    // (21/12) effect particles, 8 in a draw: where each slot was in the picture before (another draw, another slot)
    struct PartFrom { bool on = false; const OpDraw* cam = nullptr; const OpDraw* d[8] = {}; u8 slot[8] = {};
                       u8 nasce = 0;   // (23/12) the pieces that are born in this picture, a bit each: they come in little by little
                       bool fita = false; const OpDraw* fd[9] = {}; u8 fs[9] = {}; };   // (23/12) a ribbon: where each of its points comes from
    std::vector<PartFrom> partFrom;
    void Clear() { ops.clear(); drawsUsed = 0; snapsUsed = 0; swsUsed = 0; valid = false; unsafe = false; }
};
static u64 sGenCounter = 0;
static FrameList sLists[4];
static FrameList* sBuild = &sLists[0];   // being recorded
static FrameList* sCur = &sLists[1];     // N (last whole 3D picture)
static FrameList* sPrev = &sLists[2];    // N-1
static FrameList* sPrev2 = &sLists[3];   // (02/12) N-2: only kept for the A/B/C test (PORTE_INTERP_ABC=1)
// (02/12, revisão do Astra) A/B/C TEST: the real picture B (N-1) is rebuilt from A (N-2) and C (N) at t = 0.5 and
// compared with the real one - the error of the interpolation anywhere in the game, with no special save. Test only:
// while on, no in-between pictures are shown
static bool AbcOn()
{
    static const bool on = getenv("PORTE_INTERP_ABC") != nullptr;
    return on;
}
static std::vector<u8> sAvMask;          // (22/11, AutoCheck) per draw of N in this pair: 1 = changes at once in the middle, 2 = new draw hidden before the middle
static bool sAvAnySkip = false;
static unsigned long long sReplaySkips = 0;   // (22/11) draws our redraws skipped (shader compiling); the rest were the game's

struct ProgCopy { Pica::ProgramCode code; u32 size; };
struct SwzCopy { Pica::SwizzleData data; u32 size; };
static std::map<u64, std::unique_ptr<ProgCopy>> sProgs;
static std::map<u64, std::unique_ptr<SwzCopy>> sSwzs;

static int sTest = 0;     // PORTE_INTERP_TESTE
static int sInterp = 0;   // PORTE_INTERP
static bool sReplaying = false;
static u64 sReplays = 0, sReplayedDraws = 0, sSkippedSw = 0, sRefused = 0, sSkippedSeg = 0, sMixed = 0, sUnpaired = 0;
static u64 sExtraShown = 0, sNotIdle = 0, sNoAddr = 0, sNotIdleEscrita = 0;   // (04/12) not idle by a write (Astra 6ª #07)
static double sReplayMs = 0;
static bool sNewPicture = false;            // a whole 3D picture arrived since the last VBlank
static FrameList* sRestore = nullptr;       // after the swap: redraw this one exactly
static bool sExtraFlag = false;             // the swap that just happened showed an in-between picture
static bool sExtraShownThis = false;
static void BeforeSwapMix();
static void AbcTest(VideoCore::RasterizerInterface* in, FrameList* real);   // (02/12)
static void AbcReport();
// above 60 (PORTE_INTERP_FPS): pictures with a time to be shown (same clock as the presenter)
static double NowS() { return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency(); }
static int sTargetFps = 60;
static double sEffFps = 0;   // (12/12) a cadência usada de fato na última sequência (Cadence): o menu e o log mostram esta

// (12/12, revisão do Astra 12-12-microtravadas) quantas atualizações do monitor entre dois quadros (n), ou 0 = grade livre.
// Antes era round(Hz / pedido): a 200 Hz, 130 dava 100 e 135 dava 200 (o dobro de trabalho por 5 FPS), 144 dava 200, e o
// ajuste automático baixava o orçamento duas vezes sem aliviar nada. Agora um divisor só vale se a cadência dele CABE no
// pedido: até +20% acima ou -25% abaixo (só n = 1 passa do pedido: mostrar o que o monitor mostra), e com pedido baixo
// (<= 90: PC fraco, modo 60, modo leve) só +-5% - 60 num de 200 Hz NÃO vira 66,7 (nem 50): fica 60 com horários iguais.
// Não cabe = grade livre no pedido (a carga segue o pedido sem saltos). Troca de decisão só depois de ~0,5 s firme
static int CadencePick(double bud, double vbPer)
{
    if (!(bud > 0) || !(vbPer > 0)) return 0;
    const double hz = 1.0 / vbPer;
    const bool low = bud <= 90.5;
    const double up = low ? 1.05 : 1.2, dn = low ? 0.95 : 0.745;   // (0,745: 300 Hz com 200 pedido = 150, mesmo a 299,9 Hz)
    const int n1 = std::max(1, (int)std::floor(hz / bud + 1e-6));   // o maior n com hz/n >= pedido (ou 1)
    if (hz / n1 <= bud * up && (n1 == 1 || hz / n1 <= bud * 1.05)) return n1;   // (n > 1 acima só com 5%: 60 a 200 Hz = 66,7 não)
    if (hz / (n1 + 1) >= bud * dn) return n1 + 1;
    return 0;
}
// a cadência (FPS) que um orçamento daria agora (sem a espera de 0,5 s) - para o ajuste automático saber se alivia
static double CadenceFps(double bud)
{
    double b = 0, p = 0;
    const int n = PorteVblank(b, p) ? CadencePick(bud, p) : 0;
    return n > 0 ? 1.0 / (n * p) : bud;
}
static int Cadence(double bud, double& vbBase, double& vbPer)
{
    static int cur = -1, pend = -1, pendN = 0;
    int want = 0;
    if (bud > 0 && PorteVblank(vbBase, vbPer)) want = CadencePick(bud, vbPer);
    if (cur < 0) cur = want;
    if (want != cur)
    {
        if (want != pend) { pend = want; pendN = 0; }
        if (++pendN >= 15) { cur = want; pendN = 0; fprintf(stderr, "interp: cadência %s\n", cur ? "presa ao monitor" : "livre"); }
    }
    else pendN = 0;
    if (cur > 0 && !(vbPer > 0)) cur = 0;   // (o DWM sumiu entre uma leitura e outra)
    sEffFps = cur > 0 ? 1.0 / (cur * vbPer) : bud;
    return cur;
}
static std::vector<std::pair<u32, u32>> sFrozen;   // (02/12) effect buffers frozen for this pair (see FreezeOk)
static u64 sFxFrozen = 0;
static bool sReplayBad = false;   // (02/12, Astra 5ª nº 1) a fill / copy of the last Replay was refused by the rasterizer
static u64 sCopyRefused = 0;      // pictures / checks dropped because a copy was refused
// (02/12, Astra 4ª nº 3) real byte ranges instead of a fixed 512 KiB window: [lo, hi), half-open, in 64 bits.
// A frozen buffer is the exact color buffer of the effect draw; a draw is skipped only when it writes that same buffer,
// a fill only when it lies wholly inside it (FreezeOk refuses any partial overlap)
struct Rng { u64 lo, hi; };
static inline bool Meets(const Rng& a, const Rng& b) { return a.lo < a.hi && b.lo < b.hi && a.lo < b.hi && b.lo < a.hi; }
static inline bool Within(const Rng& a, const Rng& b) { return a.lo >= b.lo && a.hi <= b.hi; }
static bool FrozenTarget(u32 cb)
{
    for (const auto& [lo, hi] : sFrozen)
        if (cb == lo) return true;
    return false;
}
static bool FrozenFill(u32 start, u32 end)
{
    for (const auto& [lo, hi] : sFrozen)
        if (start >= lo && end <= hi && start < end) return true;
    return false;
}
static std::vector<char> sPartMark;   // (02/12) per draw of the pair being built: stepped as a particle
// (23/12) the effects by what their shader IS (ProgInfo::peca) and not by a list of known ones. PORTE_INTERP_LOTE_GERAL=0: the list
static bool LoteGeral() { static const bool on = !(getenv("PORTE_INTERP_LOTE_GERAL") && atoi(getenv("PORTE_INTERP_LOTE_GERAL")) == 0); return on; }
static double sPairMs = 0, sPairMax = 0; static u64 sPairN = 0;   // (02/12) time spent pairing the draws
static u64 sFxFreed = 0;   // (02/12) new effect models nothing uses: no veto
static u64 sTexWrap = 0, sSwOverflow = 0;   // (02/12) texture scrolls mixed across the edge; CPU draws too big to record
static u64 sSkippedFree = 0;   // in-between pictures skipped: the presenter had no free frame (the game never waits)
static u64 sSeqN = 0, sSeqEmpty = 0;   // (02/12) sequences of timed pictures, and those where not one picture went out
static double sPeriod = 1.0 / 30, sLastPicTime = 0;   // real time between game pictures (for the times)
static double sPeriodEmu = 1.0 / 30;                   // emulated time between them (VBlanks / 60: for K)
static u64 sVbCount = 0, sLastPicVb = 0;
static double sShowAtPending = 0, sTimedUntil = 0;
static u64 sSeqLate = 0, sSeqLeadN = 0;          // (16/12) sequences whose first picture was already due; sequences counted
static double sSeqLateMs = 0, sSeqLeadMs = 0;    // how late (ms) / where the timeline started against "now" (ms)
static float sShowTPending = 1.0f;   // (02/12) the t of the timed picture being sent
static int sLastK = 0;
static double sSeqEnd = 0;          // where the current sequence of timed pictures ends
static bool sAutoBudget = true;      // the menu's "Ajuste automático do FPS"
static double sBudget = 0;           // pictures per second actually generated (<= target; lowered if the game falls behind)
static u64 sStill = 0;               // game pictures where nothing moved (nothing generated)
static double sInnerMs = 0;
static double sPresentMs = 0;
static bool sCapOk = false;                     // the 1st picture of this sequence was recorded and can be repeated
static u64 sRepeats = 0, sRepeatStopped = 0, sCaptures = 0, sCaptureBad = 0;
static double sRepeatMs = 0;
static std::vector<Pica::Uniforms> sRepUni;
static std::vector<const Pica::Uniforms*> sRepPtr;         // time spent handing the extra pictures to the presenter
static u64 sPresents = 0;          // time spent inside the Azahar rasterizer while redrawing
static bool sProf = false;           // PORTE_INTERP_PERFIL: time of each step of the Azahar draw
static bool sNoMemo = false;         // PORTE_INTERP_SEM_MEMO: every redraw looks the textures up again (test)

static bool IsHud(const Pica::Uniforms& u)
{
    // HUD 2D: projeção ortográfica (c89 = 0 0 0 1); a 3D tem c89 = 0 0 -1 0
    return u.f[89][3].ToFloat32() > 0.5f;
}

// (21/12) the number of a vertex program that is always the same: only the code it can reach from its entry point. The
// program hash (OpDraw::prog) covers the whole shader memory, with what earlier scenes left there: the same effect shader
// had another number from one session to the next. Worked out once per program
// (22/12) + usa: which constant registers that code reads
// (23/12) + peca: what an effect's piece is made of. Every effect shader of the game adds to the register number an offset that comes with
// each corner (a0.x): c1 colour, c2.xy size, c2.z / c2.w turn of the 1st / 2nd texture, c3 / c4 where in that texture (xy place, zw scale;
// one cell of its sheet = c83.xy / c83.zw), c5 place in the world (w = which way it is flipped: drawn at its birth, never changes), c6 the
// way it flies, c7 its turn (three angles), c8-c10 a matrix. Bit r = it reads c<r>[a0.x]; 0 = not an effect shader. The registers whose bit is 0
// hold what other draws left there
// + fita: a ribbon (the trails of the attacks): it reads c1-c4 by the corner's offset and no other. Two corners a point, 8 registers a
// point from c1 on, the newest first: place + transparency, direction, side + half width, textures (and the same for the other side)
struct ProgInfo { u64 id = 0; u64 usa[2] = {}; u16 peca = 0; bool fita = false; };
static const ProgInfo& StableProg(Pica::ShaderSetup& vs)
{
    static std::unordered_map<u64, ProgInfo> known;
    static u64 lastKey = 0;
    static ProgInfo last;
    const u64 key = vs.GetProgramCodeHash() * 0x9E3779B97F4A7C15ull + vs.entry_point + 1;
    if (key == lastKey) return last;
    lastKey = key;
    if (const auto it = known.find(key); it != known.end()) return last = it->second;
    const auto& code = vs.GetProgramCode();
    std::vector<bool> seen(code.size(), false);
    std::vector<std::pair<u32, u32>> todo { { vs.entry_point, (u32)code.size() } };
    while (!todo.empty())
    {
        auto [pc, end] = todo.back();
        todo.pop_back();
        for (; pc < end && pc < code.size() && !seen[pc]; pc++)
        {
            seen[pc] = true;
            // (PICA code: the operation in the top 6 bits; calls and jumps: where to in bits 10-21, how many in bits 0-7)
            const u32 op = code[pc] >> 26, dest = (code[pc] >> 10) & 0xFFF, num = code[pc] & 0xFF;
            if (op == 0x22) break;                                                      // END
            if (op == 0x24 || op == 0x25 || op == 0x26) todo.emplace_back(dest, dest + num);   // CALL, CALLC, CALLU
            else if (op == 0x2C || op == 0x2D) todo.emplace_back(dest, end);            // JMPC, JMPU
        }
    }
    u64 h = 0xCBF29CE484222325ull;
    ProgInfo info;
    for (u32 pc = 0; pc < code.size(); pc++)
    {
        if (!seen[pc]) continue;
        const u32 c = code[pc], op = c >> 26;
        h = ((h ^ c) * 0x100000001B3ull) ^ (h >> 29);
        // the one wide (7 bits) source of each form can be a constant (0x20 + n), with or without an address register
        u32 src = 0, rel = 0;
        if (op >= 0x38) { src = (c >> 10) & 0x7F; rel = (c >> 22) & 3; }            // MAD
        else if (op >= 0x30) { src = (c >> 5) & 0x7F; rel = (c >> 22) & 3; }        // MADI
        else if (op >= 0x18 && op <= 0x1B) { src = (c >> 7) & 0x7F; rel = (c >> 19) & 3; }   // DPHI, DSTI, SGEI, SLTI
        else if (op <= 0x13 || op == 0x2E || op == 0x2F) { src = (c >> 12) & 0x7F; rel = (c >> 19) & 3; }
        if (src < 0x20) continue;
        if (rel == 1 && src - 0x20 < 16) info.peca |= (u16)(1u << (src - 0x20));
        if (rel) info.usa[0] = info.usa[1] = ~0ull;
        else info.usa[(src - 0x20) >> 6] |= 1ull << ((src - 0x20) & 63);
    }
    info.fita = info.peca == 0x1E;
    if ((info.peca & 0x3E) != 0x3E) info.peca = 0;   // (c1-c5 all by the corner's offset: only the effects)
    info.id = h;
    known.emplace(key, info);
    return last = info;
}

static void RecordDraw(bool indexed)
{
    auto& pica = Core::System::GetInstance().GPU().PicaCore();
    auto& vs = pica.vs_setup;
    FrameList& L = *sBuild;
    if (L.drawsUsed == L.draws.size()) L.draws.push_back(std::make_unique<OpDraw>());
    OpDraw& d = *L.draws[L.drawsUsed];
    d.regs = pica.regs.internal;
    d.uni = vs.uniforms;
    d.progK = d.prog = vs.GetProgramCodeHash();
    { const ProgInfo& pi = StableProg(vs); d.progId = pi.id; d.usa[0] = pi.usa[0]; d.usa[1] = pi.usa[1]; d.peca = pi.peca; d.fita = pi.fita; }
    // (study) PORTE_INTERP_DUMPVS=<folder>: each vertex shader program once: vs_<progId>.bin = entry, sizes, code, operand table, b/i, c0-c95
    if (static const char* pasta = getenv("PORTE_INTERP_DUMPVS"); pasta)
    {
        static std::set<u64> feitos;
        if (feitos.insert(d.progId).second)
        {
            char nome[600];
            snprintf(nome, sizeof(nome), "%s/vs_%016llX.bin", pasta, (unsigned long long)d.progId);
            if (FILE* f = fopen(nome, "wb"))
            {
                const u32 cab[4] = { (u32)vs.entry_point, (u32)vs.GetProgramCode().size(), (u32)vs.GetSwizzleData().size(), (u32)d.regs.pipeline.num_vertices };
                fwrite(cab, 4, 4, f);
                fwrite(vs.GetProgramCode().data(), 4, cab[1], f);
                fwrite(vs.GetSwizzleData().data(), 4, cab[2], f);
                fwrite(&d.regs.vs, 1, sizeof(d.regs.vs), f);
                fclose(f);
            }
        }
    }
    d.swz = vs.GetSwizzleDataHash();
    d.entry = vs.entry_point;
    d.indexed = indexed;
    d.fixedAttr = pica.input_default_attributes;
    d.mesh = MeshId(d.regs);
    d.nmr = d.ntr = 0;
    for (int r = 0; r < 10; r++) { d.texStep[r] = 0; d.texStepOk[r] = false; }   // (a reused draw: no step known yet)
    d.wStepOk = false;
    d.uvStepOk = false;
    d.hudPasso = 0.0f;
    d.wPred = 0.0f;
    if (sMemCheck)
    {
        d.nmr = DrawRanges(d.regs, indexed, d.mr);
        d.memHash = HashRanges(d.mr, d.nmr);
        d.ntr = TexRanges(d.regs, d.tr);
        d.texHash = HashRanges(d.tr, d.ntr);
    }
    d.hud = IsHud(d.uni);
    for (int r = 0; r < 96; r++)
        for (int k = 0; k < 4; k++) d.uf[r][k] = d.uni.f[r][k].ToFloat32();
    {
        const bool gfl2 = d.uf[89][2] == -1.0f && d.uf[89][3] == 0.0f;
        // gfl2: where the placing matrix (c10-c12) puts it - the other registers may hold values left over from
        // earlier draws (other objects), which made identical objects pair with the wrong one
        if (gfl2) { d.sig[0] = d.uf[10][3]; d.sig[1] = d.uf[11][3]; d.sig[2] = d.uf[12][3]; }
        else
        {
            d.sig[0] = d.sig[1] = d.sig[2] = 0;
            for (int r = 0; r < 96; r++) { d.sig[0] += d.uf[r][3]; d.sig[1] += d.uf[r][0]; d.sig[2] += d.uf[r][1]; }
        }
    }
    if (L.snapsUsed == 0 || !SameTables(*L.snaps[L.snapsUsed - 1], pica))
    {
        if (L.snapsUsed == L.snaps.size()) L.snaps.push_back(std::make_unique<TableSnap>());
        TakeTables(*L.snaps[L.snapsUsed++], pica);
    }
    d.tables = L.snapsUsed - 1;
    if (!sProgs.count(d.prog))
        sProgs[d.prog] = std::make_unique<ProgCopy>(ProgCopy{ vs.GetProgramCode(), vs.GetBiggestProgramSize() });
    if (!sSwzs.count(d.swz))
        sSwzs[d.swz] = std::make_unique<SwzCopy>(SwzCopy{ vs.GetSwizzleData(), vs.GetBiggestSwizzleSize() });
    Op op{ OP_DRAW };
    op.draw = L.drawsUsed++;
    L.ops.push_back(op);
}

// a list worth keeping: starts by clearing its target and has 3D (the bottom screen / 2D are drawn over
// what is already there and are not interpolated)
static bool WholePicture(const FrameList& L)
{
    bool cleared = false, has3d = false;
    for (const Op& op : L.ops) { if (op.type == OP_FILL) { cleared = true; break; } if (op.type == OP_DRAW) break; }
    for (const Op& op : L.ops)
        if (op.type == OP_DRAW && !L.draws[op.draw]->hud) { has3d = true; break; }
    return cleared && has3d;
}

// ---------------------------------------------------------------- mixing rules (etapa E)
// identity of a draw: same shader, same mesh, same vertex count, same texture
static u64 DrawKey(const OpDraw& d, u64 prog)
{
    const auto& tx = d.regs.texturing;
    const u64 tex0 = tx.main_config.texture0_enable ? tx.texture0.GetPhysicalAddress() : 0;
    // (20/11 noite) + where it is drawn (color buffer, depth buffer): a model drawn twice in one picture (the screen
    // and an effect texture / shadow, seen from another place - the bones come already in view space) was paired
    // across the two passes, and the in-between pictures showed the character from the other viewpoint (the bag
    // close-up of the opening)
    const auto& fb = d.regs.framebuffer.framebuffer;
    const u64 target = ((u64)fb.GetColorBufferPhysicalAddress() << 32) ^ (u64)fb.GetDepthBufferPhysicalAddress();
    // (04/12, Astra 6ª #08) + the shader variant (operand table, entry point): the same program and mesh with another
    // variant runs another transformation, and mixing the two distorted that one object. A draw whose variant changed
    // between the two pictures is then just not mixed. OFF by default (04/12 A/B in the tall grass: 5-234 draws a run
    // lost their pair, ~7% fewer mixed - some objects change variant often and would drop to 30 FPS among the others;
    // not known yet whether those pairs were wrong). PORTE_INTERP_CHAVE_NOVA=1 turns it on (study)
    static const bool chaveAntiga = getenv("PORTE_INTERP_CHAVE_NOVA") == nullptr;
    const u64 variante = chaveAntiga ? 0 : (d.swz * 0xD6E8FEB86659FD93ull) ^ ((u64)d.entry << 7);
    return (prog * 0x9E3779B97F4A7C15ull) ^ ((u64)d.mesh << 21) ^ ((u64)d.regs.pipeline.num_vertices << 3) ^ (tex0 * 0x100000001B3ull) ^
           (target * 0xC2B2AE3D27D4EB4Full) ^ variante;
}
static u64 DrawKey(const OpDraw& d) { return DrawKey(d, d.progK); }

// (23/12, the Poke Ball that turned black for a moment) prog is the hash of the whole shader memory: when an effect starts, the game loads
// its shader next to the ones there and every object drawn after that has another number, with the same shader. Without a partner it
// stopped being mixed for a picture, while its other layers went on: the layers no longer matched and patches came out black. A kind of
// draw that is nowhere in the other picture takes the number that the same shader (progId: only the code it runs) had there, when that
// one is nowhere in this picture. Pairs that already exist are not touched. PORTE_INTERP_MESMOSHADER=0: the old way
static u64 sMesmoShader = 0;
static void MesmoShader(const FrameList& L, const FrameList& W)
{
    static const bool on = !(getenv("PORTE_INTERP_MESMOSHADER") && atoi(getenv("PORTE_INTERP_MESMOSHADER")) == 0);
    if (!on) return;
    static std::unordered_map<u64, u64> aqui, la, livre;   // the kinds here; there; (by progId) those only there -> their number
    aqui.clear(); la.clear(); livre.clear();
    for (size_t i = 0; i < W.drawsUsed; i++) la.emplace(DrawKey(*W.draws[i]), 0);
    bool falta = false;
    for (size_t i = 0; i < L.drawsUsed; i++)
    {
        const u64 k = DrawKey(*L.draws[i]);
        aqui.emplace(k, 0);
        falta = falta || !la.count(k);
    }
    if (!falta) return;
    for (size_t i = 0; i < W.drawsUsed; i++)
    {
        const OpDraw& w = *W.draws[i];
        if (w.progId && !aqui.count(DrawKey(w))) livre.emplace(DrawKey(w, w.progId), w.progK);
    }
    if (livre.empty()) return;
    for (size_t i = 0; i < L.drawsUsed; i++)
    {
        OpDraw& d = *L.draws[i];
        if (!d.progId || la.count(DrawKey(d))) continue;
        if (const auto it = livre.find(DrawKey(d, d.progId)); it != livre.end()) { d.progK = it->second; sMesmoShader++; }
    }
}

static constexpr float kRotJump = 0.6f;    // (rows that are not a rotation matrix) ~35 degrees in one game frame = a cut
static u64 sLoteMix = 0, sLoteOutra = 0, sLoteMundo = 0, sLoteOrdem = 0, sFitaMix = 0, sFitaNova = 0, sCutParado = 0;   // (23/12) effect pieces of a batch mixed / slots taken by another piece
static u64 sPecaMix = 0, sPecaNova = 0;   // (22/12) lone effect pieces mixed / shown as they are
static u64 sCutWild = 0;   // draws shown as they are: a bone turned more than 45 degrees with the camera still
static bool sCamStill = false;   // the camera (c90-c92) turned less than ~2.5 degrees between W and L
static constexpr float kMoveJump = 40.0f;  // translation in one game frame (view space): a teleport or a camera cut
static constexpr float kRotCut = 0.5f;     // rotation matrices: quaternion dot < cos(60) = turned more than 120 degrees = a cut
// a whole draw turning more than 90 degrees in one game frame (the character turning around): near 180 degrees each
// bone takes its own shortest way - some turn one way, some the other, and halfway the arms open ("T pose").
// When most of its turning matrices turn that much, the draw is shown as it is now (quaternion dot < cos(45))
static constexpr float kTurnAround = 0.7071f;
static u64 sTurnArounds = 0;
static u64 sIndexStepped = 0;
static u64 sParticles = 0;   // (22/11) particle draws not mixed
static u64 sPartFollowed = 0, sPartBorn = 0, sPartCrowd = 0;   // (21/12) particles paired by their real place and mixed / with no clear partner
static u64 sFxCam = 0;       // (21/12) effect quads taken as a menu that follow the world's camera (PORTE_INTERP_CAMEFEITO)
static u64 sCells = 0;       // (22/12) effect pieces that changed their cell of the sheet: the cell is not mixed
static u64 sPartMixed = 0;   // (16/12) particles mixed anyway: their pair was clear (PORTE_INTERP_PARTMIX)
static u64 sTexConst = 0;    // (16/12) texture scrolls over 0.02 mixed because their step is steady (PORTE_INTERP_ROLAGEM_CONSTANTE)
static u64 sVelJump = 0, sVelMove = 0;   // (16/12) bones taken as a teleport / as a steady big move by their step (PORTE_INTERP_SALTO_VEL)
static u64 sSmallOwner = 0;   // (11/12) contact-shadow groups that changed owner: they change in the middle
static u64 sShadowRepaired = 0;   // (11/12) contact-shadow groups paired again with the same person's old group
static u64 sSwReplayed = 0;   // (22/11) CPU draws sent again in the redraws
static u64 sOtherProg = 0;   // (22/11) draws paired with another shader program: current values only   // (22/11) whole-number values that change (indices): not mixed
static u64 sSteadyTurn = 0;  // (21/12) bones mixed although the radius guard said teleport: they were already moving like that
static u64 sEmbalo = 0;      // (22/12) bones over the limit mixed because they go on with the step they had
static u64 sTeleWhole = 0;   // (21/12) draws whose bones all step together (a teleport of the whole model)
static u64 sFlipMixed = 0;   // (22/11) bones that flipped > 120 degrees alone and were mixed (the bag)
static u64 sTexScroll = 0;   // texture rows mixed as a scroll
static u64 sTexSnaps = 0, sJumps = 0, sUnsafe = 0, sRotMixed = 0;
static u64 sCutRot = 0, sCutMove = 0, sCutScale = 0, sCutRow = 0;   // why draws were shown as they are (diagnostics)

// the gfl2 model shaders keep the projection in c86-c89 (c89 = 0 0 -1 0) and the texture matrices in c1-c9
// (22/11) some menu / layout draws carry the same c89 mark as the 3D models (the save screen's 3D-looking card): they
// were mixed as models - their tables of letter positions with the 3D rules (jumps of 24-30 units unseen) - garbled
// numbers. A layout piece is told apart by its mesh: the same small quad mesh drawn by many draws in one picture.
static bool Gfl2Layout(const OpDraw& d) { return !d.lyt && d.uf[89][2] == -1.0f && d.uf[89][3] == 0.0f; }
static void MarkLayout(struct FrameList& L);

// ---- rotation matrices (gfl2: model / bone matrices in c10-c84 as groups of 3 rows, the camera in c90-c92):
// mixing their numbers one by one shrinks and bends what turns (a limb turning 60 degrees is 13% shorter halfway)
// - they are mixed as rotations instead (quaternion slerp), with the scale and the translation mixed linearly
struct RotGroup
{
    u8 r;              // first register (rows r, r+1, r+2)
    float q0[4], q1[4];
    float s0, s1;
    float t0[3], t1[3];
    bool step = false;   // (22/11) this bone changes at once in the middle (a violent move of this bone only)
    bool rotCut = false;   // (22/11) ...because it turned more than 120 degrees (may be a local flip: see RotGroups)
    bool moveCut = false;  // ...because it moved too far
    bool radiusOnly = false;   // ...only the screw radius guard said "teleport" (the slide itself was small)
    float moveRatio = 0;       // raw move / limit (to tell a whole-model teleport from one swinging part)
};
// a rotation times a uniform scale? -> its quaternion and scale
static bool ToRot(const float (*m)[4], float q[4], float& s)
{
    float n[3];
    for (int i = 0; i < 3; i++)
    {
        n[i] = std::sqrt(m[i][0] * m[i][0] + m[i][1] * m[i][1] + m[i][2] * m[i][2]);
        if (!std::isfinite(n[i]) || !std::isfinite(m[i][3])) return false;
    }
    s = (n[0] + n[1] + n[2]) / 3.0f;
    if (!(s > 1e-6f)) return false;
    for (int i = 0; i < 3; i++)
        if (std::fabs(n[i] - s) > 0.02f * s) return false;
    const float ss = s * s;
    for (int i = 0; i < 3; i++)
        for (int j = i + 1; j < 3; j++)
            if (std::fabs(m[i][0] * m[j][0] + m[i][1] * m[j][1] + m[i][2] * m[j][2]) > 0.02f * ss) return false;
    float R[3][3];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) R[i][j] = m[i][j] / s;
    const float det = R[0][0] * (R[1][1] * R[2][2] - R[1][2] * R[2][1]) - R[0][1] * (R[1][0] * R[2][2] - R[1][2] * R[2][0]) +
                      R[0][2] * (R[1][0] * R[2][1] - R[1][1] * R[2][0]);
    if (det < 0.9f) return false;   // a mirror (or not a rotation)
    float x, y, z, w;
    const float tr = R[0][0] + R[1][1] + R[2][2];
    if (tr > 0)
    {
        const float S = std::sqrt(tr + 1.0f) * 2.0f;
        w = 0.25f * S; x = (R[2][1] - R[1][2]) / S; y = (R[0][2] - R[2][0]) / S; z = (R[1][0] - R[0][1]) / S;
    }
    else if (R[0][0] > R[1][1] && R[0][0] > R[2][2])
    {
        const float S = std::sqrt(1.0f + R[0][0] - R[1][1] - R[2][2]) * 2.0f;
        w = (R[2][1] - R[1][2]) / S; x = 0.25f * S; y = (R[0][1] + R[1][0]) / S; z = (R[0][2] + R[2][0]) / S;
    }
    else if (R[1][1] > R[2][2])
    {
        const float S = std::sqrt(1.0f + R[1][1] - R[0][0] - R[2][2]) * 2.0f;
        w = (R[0][2] - R[2][0]) / S; x = (R[0][1] + R[1][0]) / S; y = 0.25f * S; z = (R[1][2] + R[2][1]) / S;
    }
    else
    {
        const float S = std::sqrt(1.0f + R[2][2] - R[0][0] - R[1][1]) * 2.0f;
        w = (R[1][0] - R[0][1]) / S; x = (R[0][2] + R[2][0]) / S; y = (R[1][2] + R[2][1]) / S; z = 0.25f * S;
    }
    const float qn = std::sqrt(x * x + y * y + z * z + w * w);
    if (!(qn > 0.5f)) return false;
    q[0] = x / qn; q[1] = y / qn; q[2] = z / qn; q[3] = w / qn;
    return true;
}
// the mixed matrix at t -> three rows
static void MixRot(const RotGroup& g, float t, float out[3][4])
{
    const float d = g.q0[0] * g.q1[0] + g.q0[1] * g.q1[1] + g.q0[2] * g.q1[2] + g.q0[3] * g.q1[3];   // >= 0 (q1 flipped)
    float a = 1.0f - t, b = t;
    if (d < 0.9995f)
    {
        const float th = std::acos(std::min(d, 1.0f)), sn = std::sin(th);
        a = std::sin((1.0f - t) * th) / sn;
        b = std::sin(t * th) / sn;
    }
    float x = a * g.q0[0] + b * g.q1[0], y = a * g.q0[1] + b * g.q1[1], z = a * g.q0[2] + b * g.q1[2], w = a * g.q0[3] + b * g.q1[3];
    const float qn = std::sqrt(x * x + y * y + z * z + w * w);
    x /= qn; y /= qn; z /= qn; w /= qn;
    const float s = g.s0 + (g.s1 - g.s0) * t;
    const float R[3][3] = { { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w) },
                            { 2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w) },
                            { 2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) } };
    for (int i = 0; i < 3; i++)
    {
        for (int j = 0; j < 3; j++) out[i][j] = s * R[i][j];
        out[i][3] = g.t0[i] + (g.t1[i] - g.t0[i]) * t;
    }
    // (22/11) SCREW MOTION for the translation: a skinned bone's matrix carries the model's bind pose, so it turns about the
    // MODEL's origin (Lillie's feet), not about the joint. Turning about that origin while the translation goes in a straight
    // line sent the points of a bone that turns a lot (the bag: 60-90 degrees a game frame) along a huge arc - the bag flew
    // over her shoulder, big in front of the camera, in pictures where neither real one shows it. A rigid move from pose 0
    // to pose 1 is a turn about one axis plus a slide along it (Chasles): the points now follow THAT (about the strap for the
    // bag, about the orbit's centre for a camera baked into the bones). t = 0 and t = 1 are exactly as before; small turns
    // (walking) barely change. PORTE_INTERP_SEMPARAFUSO=1: the old straight line
    static const bool noScrew = getenv("PORTE_INTERP_SEMPARAFUSO") != nullptr;
    if (noScrew || d >= 0.99991f) return;   // (< ~1.5 degrees: the straight line is the same)
    // relative turn qd = q1 * conj(q0): axis u, angle th
    const float* p = g.q0; const float* q = g.q1;
    const float cx = -p[0], cy = -p[1], cz = -p[2], cw = p[3];
    const float dx = q[3] * cx + q[0] * cw + q[1] * cz - q[2] * cy;
    const float dy = q[3] * cy - q[0] * cz + q[1] * cw + q[2] * cx;
    const float dz = q[3] * cz + q[0] * cy - q[1] * cx + q[2] * cw;
    const float dw = q[3] * cw - q[0] * cx - q[1] * cy - q[2] * cz;
    const float vn = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!(vn > 1e-6f)) return;
    const float u[3] = { dx / vn, dy / vn, dz / vn };
    const float th = 2.0f * std::atan2(vn, dw);
    auto rotv = [&](float ang, const float v[3], float o[3]) {   // Rodrigues: v turned by ang about u
        const float c = std::cos(ang), sn = std::sin(ang), ud = u[0] * v[0] + u[1] * v[1] + u[2] * v[2];
        const float cr[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
        for (int i = 0; i < 3; i++) o[i] = v[i] * c + cr[i] * sn + u[i] * ud * (1 - c);
    };
    float rt0[3];
    rotv(th, g.t0, rt0);
    float td[3], tp[3];
    for (int i = 0; i < 3; i++) td[i] = g.t1[i] - rt0[i];
    const float along = u[0] * td[0] + u[1] * td[1] + u[2] * td[2];
    for (int i = 0; i < 3; i++) tp[i] = td[i] - along * u[i];
    const float ct = std::cos(th * 0.5f) / std::sin(th * 0.5f);
    const float uxt[3] = { u[1] * tp[2] - u[2] * tp[1], u[2] * tp[0] - u[0] * tp[2], u[0] * tp[1] - u[1] * tp[0] };
    float c[3];
    for (int i = 0; i < 3; i++) c[i] = 0.5f * (tp[i] + ct * uxt[i]);   // a point on the axis: (I - Rd) c = tp
    // T(t) = Rd(t) (t0 - c) + c + t * along * u
    float rel[3], rr[3];
    for (int i = 0; i < 3; i++) rel[i] = g.t0[i] - c[i];
    rotv(th * t, rel, rr);
    float T[3];
    for (int i = 0; i < 3; i++) T[i] = rr[i] + c[i] + t * along * u[i];
    if (!std::isfinite(T[0]) || !std::isfinite(T[1]) || !std::isfinite(T[2])) return;
    for (int i = 0; i < 3; i++) out[i][3] = T[i];
}
// (22/11) how far a bone moves that its turn does NOT explain: the slide along the screw axis (see MixRot). A skinned bone
// turning 60-90 degrees about the model's origin changes its translation by a lot without going anywhere (the bag) -
// judged by the raw translation it was a "teleport" and stepped in the middle: the bag at 30 FPS. -1 = no real turn
static float ScrewSlide(const RotGroup& g, float far, float* noGuard = nullptr)
{
    const float* p = g.q0; const float* q = g.q1;
    const float cx = -p[0], cy = -p[1], cz = -p[2], cw = p[3];
    const float dx = q[3] * cx + q[0] * cw + q[1] * cz - q[2] * cy;
    const float dy = q[3] * cy - q[0] * cz + q[1] * cw + q[2] * cx;
    const float dz = q[3] * cz + q[0] * cy - q[1] * cx + q[2] * cw;
    const float dw = q[3] * cw - q[0] * cx - q[1] * cy - q[2] * cz;
    const float vn = std::sqrt(dx * dx + dy * dy + dz * dz);
    const float th = 2.0f * std::atan2(vn, std::fabs(dw));
    if (!(vn > 1e-6f) || th < 0.026f) return -1.0f;   // (< ~1.5 degrees: the raw translation is the measure; a bone far from the
    // model's origin (lever ~15000 units: Lillie's bag bone c13) moves 1100-3400 units turning only 5-12 degrees)
    const float u[3] = { dx / vn, dy / vn, dz / vn };
    // along = u . (t1 - Rd t0) = u . t1 - u . t0 (a turn about u keeps the part along u)
    const float along = u[0] * (g.t1[0] - g.t0[0]) + u[1] * (g.t1[1] - g.t0[1]) + u[2] * (g.t1[2] - g.t0[2]);
    // a teleport that also turns: the axis that would explain it is absurdly far (radius > 1.5x the distance to the camera)
    float ch = 0;
    for (int i = 0; i < 3; i++) { const float v = g.t1[i] - g.t0[i] - along * u[i]; ch += v * v; }   // (|tp|: the turn keeps |t0|, close enough for a guard)
    const float radius = std::sqrt(ch) / (2.0f * std::sin(th * 0.5f));
    if (noGuard) *noGuard = std::fabs(along);
    // (continuous turns up to 25 degrees a frame - a camera orbiting a close-up, baked into the bones - can have their axis
    // several times farther than the camera distance; bigger turns keep the tight guard)
    if (radius > (th < 0.44f ? 6.0f : 1.5f) * far + kMoveJump) return 1e9f;
    return std::fabs(along);
}
// the rotation groups of a gfl2 draw that change between the two versions; false = a cut (shown as it is)
static bool RotGroups(const OpDraw& p, const OpDraw& d, std::vector<RotGroup>& out, u8 isRot[96], bool* violent = nullptr)
{
    out.clear();
    memset(isRot, 0, 96);
    if (!Gfl2Layout(d)) return true;
    static const bool linear = getenv("PORTE_INTERP_LINEAR") != nullptr;   // (test) the old way: number by number
    if (linear) return true;
    int turned = 0, big = 0;   // matrices that turn, and those that turn more than 90 degrees
    auto one = [&](int r) -> bool {
        if (memcmp(p.uf[r], d.uf[r], sizeof(float) * 12) == 0) return true;   // unchanged
        RotGroup g{};
        if (!ToRot(&p.uf[r], g.q0, g.s0) || !ToRot(&d.uf[r], g.q1, g.s1)) return true;   // not a rotation: number by number
        float dot = g.q0[0] * g.q1[0] + g.q0[1] * g.q1[1] + g.q0[2] * g.q1[2] + g.q0[3] * g.q1[3];
        if (dot < 0) { for (float& c : g.q1) c = -c; dot = -dot; }
        auto snap = [&]() { isRot[r] = isRot[r + 1] = isRot[r + 2] = 1; return true; };   // keeps the current value
        turned++;
        if (dot < kTurnAround) big++;
        // (21/11) a violent move of one bone changes the pose of the WHOLE draw at once (state 3: its bones step from the
        // old pose to the new one at the middle of the interval) - freezing only that bone at the new value mixed the
        // others around it: the opening's swinging bag came out bigger and out of place, neither old nor new
        bool v = false;
        // (22/11 night) Lillie's bag flips ~180 degrees in 1-2 game frames at every running step (the game itself does it:
        // seen with the interpolation off). Mixed, it took a wrong way; snapped, it lagged; the whole model stepping made
        // all of Lillie lag. Now a violent bone of a big draw changes at once IN THE MIDDLE, alone (bone step); the other
        // bones keep mixing. Small draws (the beach shadows) still step whole (violent pointer given).
        // (diagnosis) PORTE_INTERP_DIAGANG=<from s>,<to s>: every bone that turns more than 30 degrees in one game frame
        {
            static double gA = -1, gB = -1;
            if (gA < 0) { gA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGANG")) sscanf(e, "%lf,%lf", &gA, &gB); }
            if (gB > 0 && dot < 0.966f)
            {
                const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count();
                if (el >= gA && el <= gB)
                {
                    float dt = 0;
                    for (int i = 0; i < 3; i++) dt += std::fabs(d.uf[r + i][3] - p.uf[r + i][3]);
                    fprintf(stderr, "ANG t=%.3f mesh %08X nv %u c%d gira %.0f graus mov %.1f escala %.3f>%.3f cam_parada %d\n", el, d.mesh,
                            (u32)d.regs.pipeline.num_vertices, r, 2.0 * std::acos(std::min(dot, 1.0f)) * 57.2958, dt, g.s0, g.s1, (int)sCamStill);
                }
            }
        }
        bool boneStep = false;
        if (dot < kRotCut) { sCutRot++; if (violent) v = true; else { boneStep = true; g.rotCut = true; } }   // turned more than 120 degrees in one game frame
        // (20/11 noite, safety net) with the camera still, a bone turning more than 45 degrees in one game frame is a
        // violent move (the opening's swinging bag: 37-71 degrees a frame) - the in-between poses invented for it
        // were wrong; the draw is shown as the game drew it (30 per second, like the original) instead
        // (22/11 night, measured on the running close) the camera is baked into the bone matrices in cutscenes: the camera
        // registers stay still while it orbits Lillie, so "camera still" was wrong and the whole body (34-62 degrees a frame,
        // every bone together) was treated as violent -> Lillie at 30 FPS on fast turns, the bag half stepping / half mixing.
        // No bone turned more than 92 degrees in the whole close (only camera cuts: 170). Rule off; PORTE_INTERP_REGRA60=1 = old
        static const bool rule60 = getenv("PORTE_INTERP_REGRA60") != nullptr;
        if (rule60 && !v && !boneStep && sCamStill && dot < 0.866f) { sCutWild++; if (violent) v = true; else boneStep = true; }   // cos(30): the half-angle of 60 degrees
        for (int i = 0; i < 3; i++)
        {
            g.t0[i] = p.uf[r + i][3];
            g.t1[i] = d.uf[r + i][3];
        }
        // (how far it is from the camera: when the camera turns, far things move a lot)
        const float far = std::max(std::sqrt(g.t0[0] * g.t0[0] + g.t0[1] * g.t0[1] + g.t0[2] * g.t0[2]),
                                   std::sqrt(g.t1[0] * g.t1[0] + g.t1[1] * g.t1[1] + g.t1[2] * g.t1[2]));
        // (20/11 noite) 50% of the distance is room for the camera TURNING (far things then move a lot in view space);
        // with the camera still (less than ~2.5 degrees this frame) nothing real moves more than 10% of its
        // distance in one game frame - the opening's bag parts jumped 3394 units (camera: 13) and swept the screen
        const float farRoom = sCamStill ? 0.05f : 0.5f;
        { float mvr = 0; for (int i = 0; i < 3; i++) mvr = std::max(mvr, std::fabs(g.t1[i] - g.t0[i])); g.moveRatio = mvr / (kMoveJump + farRoom * far); }
        // (22/11) a bone that turns more than ~1.5 degrees: only the move its turn does not explain counts (ScrewSlide)
        static const bool noScrewJ = getenv("PORTE_INTERP_SEMPARAFUSO") != nullptr;
        float slideNoGuard = -1.0f;
        const float slide = (noScrewJ || violent) ? -1.0f : ScrewSlide(g, far, &slideNoGuard);   // (small draws that may step whole - the beach shadows - keep the raw test)
        // (16/12, estudo do quadro do meio) PORTE_INTERP_SALTO_VEL=1: when this bone's step one picture before is known,
        // compare with it instead of fixed limits. Much bigger than before (x4, over kMoveJump) = a teleport, even if a turn
        // "explains" it (the Hydro Pump jet turned AND jumped 420 units: mixed, a ghost crossed the screen); about the same
        // as before (up to x2.5) = a steady move, mixed even if big (the Charizard flight was cut by the fixed limit)
        static const bool velOn = getenv("PORTE_INTERP_SALTO_VEL") && atoi(getenv("PORTE_INTERP_SALTO_VEL")) != 0;
        int vel = 0;   // 0 = the old rules, 1 = teleport, 2 = steady move
        if (velOn && p.wStepOk)
        {
            float mv = 0, prev = 0;
            for (int i = 0; i < 3; i++) { mv = std::max(mv, std::fabs(g.t1[i] - g.t0[i])); prev = std::max(prev, std::fabs(p.wStep[r + i])); }
            // (a teleport only from (nearly) STILL: in the Charizard flight the step changes size from one picture to the
            // next - 1475 false teleports with "x4" alone, the flight 50 -> 40)
            static const float paradoMax = getenv("PORTE_INTERP_SALTO_PARADO") ? (float)atof(getenv("PORTE_INTERP_SALTO_PARADO")) : 10.0f;
            if (mv > kMoveJump && mv > 4.0f * prev + 1.0f && prev < paradoMax) vel = 1;
            else if (mv <= 2.5f * prev + 1.0f) vel = 2;
            if (vel == 1) sVelJump++; else if (vel == 2 && mv > kMoveJump) sVelMove++;
        }
        // (21/12, the opening's close-up of Lillie running) the guard compares the turn's axis with the bone's own distance,
        // and a skinned bone's translation is not where the bone is: the bag's said 2750 while the rest of her was at 12900.
        // In one picture the axis went just past the guard: a part of the bag changed at once and the rest was mixed - its
        // grey outline hull covered the whole bag for 4 pictures. When ONLY that guard says teleport and the bone moved about
        // as much one picture before (up to x2.5), it is the same move going on: mixed. PORTE_INTERP_RITMO=0: the old way
        static const bool steadyOn = !(getenv("PORTE_INTERP_RITMO") && atoi(getenv("PORTE_INTERP_RITMO")) == 0);
        bool steady = false;
        if (steadyOn && slide >= 1e8f && slideNoGuard >= 0 && slideNoGuard <= kMoveJump + farRoom * far && p.wStepOk)
        {
            float mv = 0, prev = 0;
            for (int i = 0; i < 3; i++) { mv = std::max(mv, std::fabs(g.t1[i] - g.t0[i])); prev = std::max(prev, std::fabs(p.wStep[r + i])); }
            steady = prev > 1.0f && mv <= 2.5f * prev;
        }
        // (22/12, the Charizard flight) the limit is for a jump out of nowhere: a move that goes on with the step it already had is
        // no teleport, however big (the flight speeds up 59, 77, 91, 98, 100 units a picture: over the limit, the body changed
        // at once in the middle, 30 per second, in front of a smooth sky). The same limit is then asked of the DIFFERENCE from
        // the last step. It only saves moves, never cuts one. PORTE_INTERP_EMBALO=0: the old way
        static const bool embaloOn = !(getenv("PORTE_INTERP_EMBALO") && atoi(getenv("PORTE_INTERP_EMBALO")) == 0);
        bool embalo = false;
        if (embaloOn && p.wStepOk)
        {
            float err = 0, prev = 0;
            for (int i = 0; i < 3; i++)
            {
                const float antes = p.wStep[r + i] * p.wEsc;
                err = std::max(err, std::fabs(g.t1[i] - g.t0[i] - antes));
                prev = std::max(prev, std::fabs(antes));
            }
            embalo = err <= kMoveJump + farRoom * far && err <= prev;
        }
        if (vel == 1)
        {
            sCutMove++;
            if (violent) v = true;
            else { boneStep = true; g.moveCut = true; }
        }
        else if (vel == 2) {}   // (a steady move: mixed)
        else if (slide >= 0 && slide <= kMoveJump + farRoom * far) {}   // (explained by the turn: no teleport)
        else if (embalo) sEmbalo++;
        else if (steady) sSteadyTurn++;   // (21/12) only the radius guard says "teleport", but it was already moving like this
        else
        for (int i = 0; i < 3 && !v; i++)
        {
            if (slide >= 0 || std::fabs(g.t1[i] - g.t0[i]) > kMoveJump + farRoom * far)
            {
                static int left = getenv("PORTE_INTERP_DIAG") ? 60 : 0;
                if (left > 0)
                {
                    left--;
                    fprintf(stderr, "interp: grupo c%d malha %08X vértices %u: (%.1f %.1f %.1f) -> (%.1f %.1f %.1f) fica no valor novo\n", r, d.mesh, (u32)d.regs.pipeline.num_vertices,
                            p.uf[r][3], p.uf[r + 1][3], p.uf[r + 2][3], d.uf[r][3], d.uf[r + 1][3], d.uf[r + 2][3]);
                }
                sCutMove++;
                if (violent) { v = true; break; }
                boneStep = true;
                g.moveCut = true;
                if (slide >= 1e8f && slideNoGuard >= 0 && slideNoGuard <= kMoveJump + farRoom * far) g.radiusOnly = true;
                break;
            }
        }
        if (v) *violent = true;
        if (std::fabs(g.s1 - g.s0) > 0.5f * std::max(g.s0, g.s1)) { sCutScale++; return snap(); }   // scale popped (appear / vanish)
        // (diagnosis) PORTE_INTERP_DIAGPASSO=<from s>,<to s>: why a bone steps (angle, screw slide, raw move, distance)
        if (boneStep)
        {
            static double pA = -1, pB = -1;
            if (pA < 0) { pA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGPASSO")) sscanf(e, "%lf,%lf", &pA, &pB); }
            const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count();
            if (pB > 0 && el >= pA && el <= pB)
            {
                float mv = 0;
                for (int i = 0; i < 3; i++) mv = std::max(mv, std::fabs(g.t1[i] - g.t0[i]));
                fprintf(stderr, "PASSO t=%.3f mesh %08X nv %u c%d gira %.0f desliza %.1f mov %.1f limite %.1f dist %.1f cam_parada %d escala %.3f>%.3f\n", el, d.mesh,
                        (u32)d.regs.pipeline.num_vertices, r, 2.0 * std::acos(std::min(dot, 1.0f)) * 57.2958, slide, mv, kMoveJump + farRoom * far, far, (int)sCamStill, g.s0, g.s1);
            }
        }
        g.step = boneStep;
        g.r = (u8)r;
        out.push_back(g);
        isRot[r] = isRot[r + 1] = isRot[r + 2] = 1;
        return true;
    };
    for (int r = 10; r + 2 <= 84; r += 3)
        if (!one(r)) return false;
    if (!one(90)) return false;
    // (22/11) a bone that turned more than 120 degrees while the draw's TYPICAL bone (median) turned little is a local flip -
    // Lillie's bag swinging round (c13/c16: 140-150 degrees, the body a few) - not a camera cut (then every bone turns
    // together, the camera is baked into them). It is mixed the short way (with the screw) instead of changing at once in
    // the middle: stepped, the bag flipped at every game frame (the bag "at 30 FPS" on the bridge run).
    // PORTE_INTERP_VIRADA=0: the old step
    static const bool flipMix = !(getenv("PORTE_INTERP_VIRADA") && atoi(getenv("PORTE_INTERP_VIRADA")) == 0);
    if (flipMix && !violent)
    {
        bool anyCut = false;
        for (const RotGroup& g : out) anyCut |= g.rotCut;
        if (anyCut)
        {
            std::vector<float> ang;
            for (const RotGroup& g : out)
                if (g.r < 86)
                {
                    const float dd = std::min(1.0f, std::fabs(g.q0[0] * g.q1[0] + g.q0[1] * g.q1[1] + g.q0[2] * g.q1[2] + g.q0[3] * g.q1[3]));
                    ang.push_back(2.0f * std::acos(dd));
                }
            if (ang.size() >= 3)
            {
                std::nth_element(ang.begin(), ang.begin() + ang.size() / 2, ang.end());
                if (ang[ang.size() / 2] < 1.047f)   // (median < 60 degrees)
                    for (RotGroup& g : out)
                        if (g.rotCut && (!g.moveCut || g.radiusOnly) && g.r < 86) { g.step = false; g.rotCut = false; sFlipMixed++; }
            }
        }
    }
    // (22/11) the same for the screw radius guard: in a close-up (camera very near) a swinging part's turn axis can lie
    // farther than the guard allows; if the draw's TYPICAL bone neither jumped nor turned much, it is one part swinging
    // (the bag on the bridge run: c13/c16/c19 turning 9 degrees, 1600 units), not the model teleporting -> mixed
    if (flipMix && !violent)
    {
        bool anyR = false;
        for (const RotGroup& g : out) anyR |= g.radiusOnly && g.step;
        if (anyR)
        {
            std::vector<float> ratio, ang;
            for (const RotGroup& g : out)
                if (g.r < 86)
                {
                    ratio.push_back(g.moveRatio);
                    const float dd = std::min(1.0f, std::fabs(g.q0[0] * g.q1[0] + g.q0[1] * g.q1[1] + g.q0[2] * g.q1[2] + g.q0[3] * g.q1[3]));
                    ang.push_back(2.0f * std::acos(dd));
                }
            if (ratio.size() >= 3)
            {
                std::nth_element(ratio.begin(), ratio.begin() + ratio.size() / 2, ratio.end());
                std::nth_element(ang.begin(), ang.begin() + ang.size() / 2, ang.end());
                if (ratio[ratio.size() / 2] < 1.0f && ang[ang.size() / 2] < 1.047f)
                    for (RotGroup& g : out)
                        if (g.radiusOnly && g.step) { g.step = false; sFlipMixed++; }
            }
        }
    }
    // (21/12, Festival Plaza) a character that comes in: the game keeps it far away (the world's origin), all its bones on
    // the same spot (no pose yet), and one picture later it stands in the scene. Judged bone by bone, most of them "jumped"
    // (step) but a few had a turn that seemed to explain the move and were mixed: half of the body here, half there - black
    // streaks of its outline across the screen. When the bones that moved past the limit were all on one spot (the same
    // matrix) in only one of the two pictures, the WHOLE model was put in place (or taken away): all of them step.
    // (Tried and dropped: "a third of them step, so all step" - the Charizard flight moves that fast for real: its wings
    // and tail changed at once.) PORTE_INTERP_TELE_INTEIRO=0: the old way
    static const bool teleWhole = !(getenv("PORTE_INTERP_TELE_INTEIRO") && atoi(getenv("PORTE_INTERP_TELE_INTEIRO")) == 0);
    if (teleWhole && !violent)
    {
        const RotGroup* first = nullptr;
        int moved = 0;
        bool mixed = false;
        bool same0 = true, same1 = true;
        const auto spot = [](const float a[3], const float b[3], const float qa[4], const float qb[4]) {
            return std::fabs(a[0] - b[0]) < 1.0f && std::fabs(a[1] - b[1]) < 1.0f && std::fabs(a[2] - b[2]) < 1.0f &&
                   std::fabs(qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3]) > 0.9999f;
        };
        for (const RotGroup& g : out)
        {
            if (g.r >= 86 || g.moveRatio <= 1.0f) continue;
            moved++;
            mixed |= !g.step;
            if (!first) { first = &g; continue; }
            same0 &= spot(first->t0, g.t0, first->q0, g.q0);
            same1 &= spot(first->t1, g.t1, first->q1, g.q1);
        }
        if (moved >= 2 && mixed && same0 != same1)
        {
            for (RotGroup& g : out)
                if (g.r < 86 && g.moveRatio > 1.0f) g.step = true;
            sTeleWhole++;
        }
    }
    // (diagnosis) PORTE_INTERP_DIAGOSSOS=<gen>: every bone of every 3D draw of that picture, with its verdict
    {
        static const unsigned long long dg = getenv("PORTE_INTERP_DIAGOSSOS") ? strtoull(getenv("PORTE_INTERP_DIAGOSSOS"), nullptr, 10) : 0;
        if (dg && sCur && (unsigned long long)sCur->gen >= dg && (unsigned long long)sCur->gen < dg + 40)
        {
            fprintf(stderr, "OSSOS g%llu mesh %08X nv %u viol %d:", (unsigned long long)sCur->gen, d.mesh, (u32)d.regs.pipeline.num_vertices, (int)(violent != nullptr));
            for (const RotGroup& g : out)
                fprintf(stderr, " c%d%s%s%s %.0fg r%.2f", g.r, g.step ? "P" : "m", g.rotCut ? "r" : "", g.moveCut ? "v" : "",
                        2.0 * std::acos(std::min(1.0f, std::fabs(g.q0[0] * g.q1[0] + g.q0[1] * g.q1[1] + g.q0[2] * g.q1[2] + g.q0[3] * g.q1[3]))) * 57.2958, g.moveRatio);
            fprintf(stderr, "\n");
        }
    }
    // (20/11: "most bones turn > 90 degrees -> whole draw as it is now" was REMOVED at the user's request - it seemed
    // to cause texture glitches on 180-degree turns; turned/big are only counted)
    (void)turned; (void)big;
    return true;
}

// a row (not part of a rotation) that jumped between the two versions keeps its current value - only that row
// (often a register the draw does not even use, left over from an earlier draw)
static bool RowJumped(const OpDraw& p, const OpDraw& d, int r)
{
    for (int k = 0; k < 4; k++)
    {
        const float a = p.uf[r][k], b = d.uf[r][k];
        if (a == b) continue;
        if (!std::isfinite(a) || !std::isfinite(b)) return true;
        const float diff = std::fabs(b - a);
        const float far = std::max(std::fabs(a), std::fabs(b));
        // small values (matrix rotation part) jump by angle; big ones (translations, 2D positions in pixels) by distance
        const bool small = k < 3 && std::fabs(a) <= 1.5f && std::fabs(b) <= 1.5f;
        if (small ? diff > kRotJump : diff > kMoveJump + 0.5f * far)
        {
            static int left = getenv("PORTE_INTERP_DIAG") ? 40 : 0;
            if (left > 0) { left--; fprintf(stderr, "interp: linha c%d.%d %.4f -> %.4f fica no valor novo\n", r, k, a, b); }
            return true;
        }
    }
    return false;
}

// how far apart two versions are (positions of everything the draw is placed by): picks, among identical
// objects (same kind of NPC, tree, grass...), the one that really is the same object - the game may draw
// them in a different order from one picture to the next (sorted by distance)
// (22/12, the stars of the Mantine Surf tricks) an effect piece drawn ALONE (one quad per draw): c1 colour, c2 size, c4 turn (the
// same for its whole life), c5 place; the registers of the bones are leftovers of other draws. Each star is three of them
// on the same spot (one plain, two of light), and they were paired by those leftovers: with another star, or another
// layer of it. In the first half of every interval the stars had colours that are in neither real picture (a flicker,
// 30 times a second). PORTE_INTERP_ESTRELA=0: the old way
static bool PecaSo(const OpDraw& d)
{
    static const bool on = !(getenv("PORTE_INTERP_ESTRELA") && atoi(getenv("PORTE_INTERP_ESTRELA")) == 0);
    return on && !d.hud && d.regs.pipeline.num_vertices == 6 && (d.progId == 0x86714D5BE8A89FF0ull || d.progId == 0x280027B88EE374E9ull);
}
// which layer of its star a piece is: how many of the same star, with the same blending, are smaller than it (the layers
// shrink fast at the end: the size alone took one for the other)
static std::unordered_map<const OpDraw*, int> sPecaCamada;
static void PecaCamadas(const FrameList& A, const FrameList& B)
{
    sPecaCamada.clear();
    for (const FrameList* L : { &A, &B })
    {
        static std::vector<const OpDraw*> v;
        v.clear();
        for (size_t i = 0; i < L->drawsUsed; i++) if (PecaSo(*L->draws[i])) v.push_back(L->draws[i].get());
        for (const OpDraw* a : v)
        {
            int n = 0;
            for (const OpDraw* b : v)
                n += b != a && b->regs.reg_array[0x101] == a->regs.reg_array[0x101] && std::fabs(b->uf[4][0] - a->uf[4][0]) + std::fabs(b->uf[4][1] - a->uf[4][1]) <= 0.002f &&
                     std::fabs(b->uf[5][0] - a->uf[5][0]) + std::fabs(b->uf[5][1] - a->uf[5][1]) + std::fabs(b->uf[5][2] - a->uf[5][2]) < 1.0f && b->uf[2][0] < a->uf[2][0];
            sPecaCamada[a] = n;
        }
    }
}
// the same piece in another picture? (same kind of blending, same layer, same turn, about the same size and place)
static float PecaDist(const OpDraw& p, const OpDraw& d)
{
    float s = 0;
    const auto cp = sPecaCamada.find(&p), cd = sPecaCamada.find(&d);
    if (cp != sPecaCamada.end() && cd != sPecaCamada.end() && cp->second != cd->second) s += 5e5f;
    if (p.progId != d.progId || p.regs.reg_array[0x101] != d.regs.reg_array[0x101]) s += 1e6f;   // (another layer)
    if (std::fabs(p.uf[4][0] - d.uf[4][0]) + std::fabs(p.uf[4][1] - d.uf[4][1]) > 0.002f) s += 1e5f;   // (another piece)
    const float a = std::fabs(p.uf[2][0]), b = std::fabs(d.uf[2][0]);
    s += a > 1e-3f && b > 1e-3f ? 300.0f * std::fabs(std::log(a / b)) : (a > 1e-3f) != (b > 1e-3f) ? 3000.0f : 0.0f;
    for (int k = 0; k < 3; k++) s += std::fabs(p.uf[5][k] - d.uf[5][k]);
    return std::isfinite(s) ? s : 1e7f;
}
static float Distance(const OpDraw& p, const OpDraw& d)
{
    if (PecaSo(p) && PecaSo(d)) return PecaDist(p, d);
    // (20/11 noite) gfl2: all the placing / bone matrices (c10-c85), not only the first translation - a model drawn
    // twice with the same mesh (Lillie and her mirrored reflection on the corridor floor, opening) often has the same
    // c10-c12 in both; the pair was then decided by the draw order, and when the game sorted them the other way the
    // bones of the mirrored copy were mixed in (the bag swung to the other side in the in-between pictures)
    if (Gfl2Layout(p) && Gfl2Layout(d))
    {
        float s = 0;
        // (22/12) another kind of blending (a glow, a smoke) = another piece, taken only when nothing else is left.
        // OFF (no difference, 22/12); PORTE_INTERP_BLEND=1 turns it on
        static const bool blendOn = getenv("PORTE_INTERP_BLEND") && atoi(getenv("PORTE_INTERP_BLEND")) != 0;
        if (blendOn && p.regs.reg_array[0x101] != d.regs.reg_array[0x101]) s += 1e6f;
        // (22/12) only the registers its program reads: the others hold what other objects left there, and that chose the
        // pair (the stars of the surf). A program that places the draw with c1-c9 is compared by those.
        // OFF (no difference, 22/12); PORTE_INTERP_LIDOS=1 turns it on
        static const bool lidosOn = getenv("PORTE_INTERP_LIDOS") && atoi(getenv("PORTE_INTERP_LIDOS")) != 0;
        // (a program that reads neither c1-c9 nor c10-c85: nothing to tell its draws apart by, all as before)
        const u64 usa0 = p.usa[0] | d.usa[0], usa1 = p.usa[1] | d.usa[1];
        const bool nada = !(usa0 & ~1ull) && !(usa1 & ((1ull << (86 - 64)) - 1));
        const auto le = [&](int r) { return !lidosOn || nada || ((r < 64 ? usa0 >> r : usa1 >> (r - 64)) & 1); };
        bool ossos = false;
        for (int r = 10; r < 86 && !ossos; r++) ossos = le(r);
        if (!ossos)
        {
            for (int r = 1; r < 10; r++)
                if (le(r))
                    for (int k = 0; k < 4; k++)
                        if (std::isfinite(p.uf[r][k]) && std::isfinite(d.uf[r][k])) s += std::fabs(p.uf[r][k] - d.uf[r][k]);
            return s;
        }
        for (int r = 10; r < 86; r++)
            for (int k = 0; k < 4 && le(r); k++)
            {
                const float a = k == 3 && p.wPred != 0.0f ? p.uf[r][3] + p.wPred * p.wStep[r] : p.uf[r][k], b = d.uf[r][k];
                if (std::isfinite(a) && std::isfinite(b)) s += std::fabs(a - b) * (k == 3 ? 0.01f : 1.0f);   // (translations are large numbers)
            }
        return s;
    }
    return std::fabs(p.sig[0] - d.sig[0]) + std::fabs(p.sig[1] - d.sig[1]) + std::fabs(p.sig[2] - d.sig[2]);
}

static void CheckCut(FrameList& L);
static u64 sCamCuts = 0, sCutZoom = 0, sCutJump = 0, sCutCamRot = 0, sCutCamJump = 0;   // (cuts by zoom / by the camera jumping)

// pairs each draw of L with its previous version in W, once per pair of pictures
// (02/12) a texture offset that went across the edge of a repeating texture by a short step (both ends in 0..1)
// (02/12, Astra 5ª nº 6) the short way across the edge is right only for a texture that REPEATS: with clamp, border
// or mirror the two ends are different colors. The matrix row is not tied to one sampler here, so every enabled texture
// of the draw must repeat on both axes; else the row keeps the value of the real picture (the rule before 02/12)
static bool AllRepeat(const Pica::RegsInternal& r)
{
    const auto& tx = r.texturing;
    const auto rp = [](u32 m) { return m == 2 || m == 6 || m == 7; };   // Repeat, Repeat2, Repeat3
    const auto both = [&](const Pica::TexturingRegs::TextureConfig& c) { return rp((u32)c.wrap_s.Value()) && rp((u32)c.wrap_t.Value()); };
    if (tx.main_config.texture0_enable && !both(tx.texture0)) return false;
    if (tx.main_config.texture1_enable && !both(tx.texture1)) return false;
    if (tx.main_config.texture2_enable && !both(tx.texture2)) return false;
    return true;
}
static bool ScrollWraps(float a, float b)
{
    if (!(a >= 0.0f && a < 1.0f && b >= 0.0f && b < 1.0f)) return false;
    const float dv = b - a;
    return std::fabs(dv) > 0.5f && std::fabs(dv - std::round(dv)) < 0.02f;
}
// (23/12) RULES FROM A FILE, for tests without building again: PORTE_INTERP_REGRAS=<file>, read again whenever it is saved, with the
// game running. One rule a line (# = comment): <program hex or *> <malha hex or *> <what> [registers: 5  or  11-15]
//   lote            the draw is a batch of effect pieces (8 of 10 registers)
//   mistura <regs>  always mixed, number by number (or as a turn, if it was a bone that stepped)
//   troca <regs>    never mixed: changes at once in the middle
//   inteiro         the whole draw changes at once in the middle
// Off (no variable): one test per pair of pictures
struct Regra { u64 prog; u32 mesh; bool todosP, todasM; char oq; int r0, r1; };
static std::vector<Regra> sRegras;
static void LeRegras()
{
    static const char* nome = getenv("PORTE_INTERP_REGRAS");
    if (!nome) return;
    static std::string antes;
    static double olhou = -1;
    const double agora = std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count();
    if (olhou >= 0 && agora - olhou < 0.5) return;
    olhou = agora;
    std::string txt;
    if (FILE* f = fopen(nome, "rb")) { char b[4096]; for (size_t n; (n = fread(b, 1, sizeof(b), f)) > 0;) txt.append(b, n); fclose(f); }
    if (txt == antes) return;
    antes = txt;
    sRegras.clear();
    int ruins = 0;
    for (size_t i = 0; i < txt.size();)
    {
        size_t e = txt.find('\n', i);
        if (e == std::string::npos) e = txt.size();
        std::string l = txt.substr(i, e - i);
        i = e + 1;
        if (const size_t c = l.find('#'); c != std::string::npos) l.resize(c);
        char p[32] = {}, m[32] = {}, q[32] = {};
        int a = -1, b = -1;
        const int n = sscanf(l.c_str(), "%31s %31s %31s %d-%d", p, m, q, &a, &b);
        if (n <= 0) continue;
        if (n == 4) b = a;
        Regra r { strtoull(p, nullptr, 16), (u32)strtoul(m, nullptr, 16), p[0] == '*', m[0] == '*', q[0], a, b };
        const bool regs = !strcmp(q, "mistura") || !strcmp(q, "troca");
        if ((!regs && strcmp(q, "lote") && strcmp(q, "inteiro")) || (regs && (n < 4 || a < 0 || b > 95 || a > b))) { ruins++; continue; }
        sRegras.push_back(r);
    }
    fprintf(stderr, "interp: %zu regras lidas do arquivo%s\n", sRegras.size(), ruins ? " (há linhas que não entendi)" : "");
}
static bool RegraLote(const OpDraw& d)
{
    for (const Regra& r : sRegras) if (r.oq == 'l' && (r.todosP || r.prog == d.progId) && (r.todasM || r.mesh == d.mesh)) return true;
    return false;
}
static void AplicaRegras(FrameList& L)
{
    for (size_t i = 0; !sRegras.empty() && i < L.drawsUsed && i < L.pairState.size(); i++)
    {
        const OpDraw& d = *L.draws[i];
        if (!L.pairP[i] || (L.pairState[i] != 1 && L.pairState[i] != 3) || (i < L.partFrom.size() && L.partFrom[i].on)) continue;
        const OpDraw& p = *L.pairP[i];
        for (const Regra& r : sRegras)
        {
            if (r.oq == 'l' || !(r.todosP || r.prog == d.progId) || !(r.todasM || r.mesh == d.mesh)) continue;
            auto& df = L.pairDiff[i];
            auto& ro = L.pairRot[i];
            if (r.oq == 'i') { L.pairState[i] = 2; ro.clear(); df.clear(); break; }
            const auto dentro = [&](int x) { return x >= r.r0 && x <= r.r1; };
            const auto grupo = [&](int x) { for (const RotGroup& g : ro) if (x >= g.r && x < g.r + 3) return true; return false; };
            for (RotGroup& g : ro) if (dentro(g.r) || dentro(g.r + 1) || dentro(g.r + 2)) g.step = r.oq == 't';
            df.erase(std::remove_if(df.begin(), df.end(), [&](u16 x) { return dentro(x >> 2); }), df.end());
            if (r.oq != 'm') continue;
            auto& ix = L.pairIdx[i];
            ix.erase(std::remove_if(ix.begin(), ix.end(), [&](u16 x) { return dentro(x >> 2); }), ix.end());
            for (int x = r.r0; x <= r.r1; x++)
                for (int k = 0; k < 4 && !grupo(x); k++)
                    if (p.uf[x][k] != d.uf[x][k] && std::isfinite(p.uf[x][k]) && std::isfinite(d.uf[x][k])) df.push_back((u16)(x * 4 + k));
        }
    }
}
// (22/12) THE BLACK BOX: PORTE_INTERP_CAIXA=<file>[,<from s>,<to s>] writes, for every 3D draw of every picture, who its pair was, the 96
// registers and what was done with each value. estudo/kit_testes/laboratorio/caixa.py reads it and lists by itself the values
// that moved smoothly and were not mixed, and the ones mixed across a jump. Off = one test per pair of pictures
static void Caixa(const FrameList& L, const FrameList& W)
{
    static FILE* f = nullptr;
    static double de = 0, ate = 1e9;
    static bool lido = false;
    if (!lido)
    {
        lido = true;
        if (const char* e = getenv("PORTE_INTERP_CAIXA"))
        {
            std::string n = e;
            if (const size_t v = n.find(','); v != std::string::npos) { sscanf(n.c_str() + v, ",%lf,%lf", &de, &ate); n.resize(v); }
            f = fopen(n.c_str(), "wb");
        }
    }
    if (!f) return;
    const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count();
    if (el < de || el > ate) return;
    static std::unordered_map<const OpDraw*, int> onde;
    onde.clear();
    for (size_t i = 0; i < W.drawsUsed; i++) onde[W.draws[i].get()] = (int)i;
    static u64 cortes = 0;
    const bool corte = sCamCuts != cortes;
    cortes = sCamCuts;
    for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
    {
        const OpDraw& d = *L.draws[i];
        if (d.hud || !(d.uf[89][2] == -1.0f && d.uf[89][3] == 0.0f)) continue;   // (also the ones taken for a menu: flag 8)
        const OpDraw* p = L.pairP[i];
        const bool lote = i < L.partFrom.size() && L.partFrom[i].on;
        const auto it = p ? onde.find(p) : onde.end();
        const u32 cab[16] = { 0x31415843u, (u32)L.gen, (u32)W.gen, (u32)i, it == onde.end() ? ~0u : (u32)it->second, (u32)d.progId, (u32)(d.progId >> 32), d.mesh,
                              (u32)d.regs.pipeline.num_vertices, d.regs.texturing.texture0.GetPhysicalAddress(), d.regs.reg_array[0x101], (u32)L.pairState[i],
                              (i < sPartMark.size() && sPartMark[i] ? 1u : 0u) | (lote ? 2u : 0u) | (corte ? 4u : 0u) | (d.lyt ? 8u : 0u), (u32)(el * 1000), 0, 0 };
        // 0 equal, 1 mixed, 2 mixed as a turn, 3 bone steps (turned too much), 4 bone steps (moved too far), 5 index, 6 left out by a
        // rule, 7 no pair, 8 the whole draw steps, 9 particle followed one by one
        u8 como[384];
        for (int c = 0; c < 384; c++)
        {
            const bool igual = p && p->uf[c >> 2][c & 3] == d.uf[c >> 2][c & 3];
            como[c] = igual ? 0 : !p ? 7 : lote ? 9 : L.pairState[i] != 1 ? 8 : 6;
        }
        if (p && !lote && L.pairState[i] == 1)
        {
            for (const u16 c : L.pairDiff[i]) como[c] = 1;
            for (const u16 c : L.pairIdx[i]) como[c] = 5;
            for (const RotGroup& g : L.pairRot[i])
                for (int c = g.r * 4; c < g.r * 4 + 12; c++) if (como[c]) como[c] = !g.step ? 2 : g.rotCut ? 3 : 4;
        }
        fwrite(cab, 4, 16, f);
        fwrite(d.uf, 4, 384, f);
        fwrite(como, 1, 384, f);
    }
}
static void EnsurePairs(FrameList& L, const FrameList& W)
{
    if (L.pairedWith == &W && L.pairedWithGen == W.gen && L.pairedGen == L.gen) return;
    PecaCamadas(L, W);
    L.pairedWith = &W;
    L.pairedWithGen = W.gen;
    L.pairedGen = L.gen;
    const size_t n = L.drawsUsed;
    L.pairP.assign(n, nullptr);
    L.pairState.assign(n, 0);
    L.partFrom.assign(n, FrameList::PartFrom{});
    if (L.pairDiff.size() < n) L.pairDiff.resize(n);
    if (L.pairRot.size() < n) L.pairRot.resize(n);
    if (L.pairIdx.size() < n) L.pairIdx.resize(n);
    for (size_t i = 0; i < n; i++) { L.pairDiff[i].clear(); L.pairRot[i].clear(); L.pairIdx[i].clear(); }

    // how much the camera turned between the two pictures (gfl2: c90-c92, the same for every 3D draw)
    sCamStill = false;
    for (size_t i = 0; i < L.drawsUsed && i < W.drawsUsed; i++)
    {
        const OpDraw& a = *L.draws[i];
        if (a.hud || !Gfl2Layout(a)) continue;
        const OpDraw* b = nullptr;
        for (size_t j = 0; j < W.drawsUsed && !b; j++) if (!W.draws[j]->hud && Gfl2Layout(*W.draws[j])) b = W.draws[j].get();
        if (!b) break;
        float tr = 0;
        for (int r = 90; r <= 92; r++) tr += a.uf[r][0] * b->uf[r][0] + a.uf[r][1] * b->uf[r][1] + a.uf[r][2] * b->uf[r][2];
        sCamStill = std::isfinite(tr) && tr > 2.997f;   // 1 + 2 cos(2.5 degrees)
        break;
    }
    struct Cand { const OpDraw* d; bool used; };
    static std::unordered_map<u64, std::vector<Cand>> byKey;
    for (auto& [k, v] : byKey) v.clear();
    // (22/12) an object is looked for where it SHOULD be now (its place + its last step), not where it was: among equal
    // pieces that move by about the distance between them, the nearest one to the old place is the neighbour (RT64 does
    // the same). Only a step that was really mixed counts: a teleport is not a speed. OFF: no difference in the 38 scenes of
    // the middle-picture test (22/12); PORTE_INTERP_PREVER=1 turns it on
    static const bool prever = getenv("PORTE_INTERP_PREVER") && atoi(getenv("PORTE_INTERP_PREVER")) != 0;
    for (size_t i = 0; i < W.drawsUsed; i++)
    {
        OpDraw& w = *W.draws[i];
        const bool ok = prever && w.wStepOk && L.gen > W.gen && W.pairedGen == W.gen && i < W.pairState.size() && W.pairState[i] == 1;
        w.wEsc = L.gen > W.gen ? (float)(L.gen - W.gen) / (float)std::max<u32>(w.wStepN, 1) : 1.0f;
        w.wPred = ok ? (float)(L.gen - W.gen) / (float)std::max<u32>(w.wStepN, 1) : 0.0f;
    }
    MesmoShader(L, W);
    for (size_t i = 0; i < W.drawsUsed; i++) byKey[DrawKey(*W.draws[i])].push_back({ W.draws[i].get(), false });
    // 2D (HUD) draws are mixed only when they are the ONLY one of their kind in both pictures: a sprite that
    // follows the world (the yellow "A" over a door) moves with the 3D at the in-between pictures; text glyphs and
    // other repeated pieces are not mixed (they could slide into each other's place)
    static std::unordered_map<u64, int> hudCount;
    hudCount.clear();
    for (size_t i = 0; i < n; i++)
        if (L.draws[i]->hud) hudCount[DrawKey(*L.draws[i])]++;

    // (20/11 noite) pairs chosen for the whole group of draws that share a key, closest pair first - picking in draw
    // order let a hidden copy of a model (the same mesh drawn again: a reflection, a shadow) take the pair of the
    // visible one, and the visible model got the other copy's bones (the opening: Lillie's bag on the wrong side)
    static std::vector<const OpDraw*> chosen;
    chosen.assign(n, nullptr);
    {
        static std::unordered_map<u64, std::vector<size_t>> mine;
        for (auto& [k, v] : mine) v.clear();
        for (size_t i = 0; i < n; i++) mine[DrawKey(*L.draws[i])].push_back(i);
        struct PairD { float dist; size_t i; size_t c; };
        static std::vector<PairD> all;
        for (auto& [k, idx] : mine)
        {
            if (idx.empty()) continue;
            auto it = byKey.find(k);
            if (it == byKey.end() || it->second.empty()) continue;
            std::vector<Cand>& cands = it->second;
            if (idx.size() == 1 && cands.size() == 1) { chosen[idx[0]] = cands[0].d; cands[0].used = true; continue; }
            all.clear();
            for (size_t i : idx)
                for (size_t c = 0; c < cands.size(); c++) all.push_back({ Distance(*cands[c].d, *L.draws[i]), i, c });
            std::sort(all.begin(), all.end(), [](const PairD& x, const PairD& y) { return x.dist < y.dist; });
            for (const PairD& pd : all)
                if (!chosen[pd.i] && !cands[pd.c].used) { chosen[pd.i] = cands[pd.c].d; cands[pd.c].used = true; }
        }
        // (04/12, Astra 6ª #10 / 9ª #5) keys of scenes already gone stayed in both maps (emptied, never removed) and were
        // walked on every pair: a long session got slower and bigger. Each key pairs only with its own candidates, so
        // dropping the empty ones now and then changes no choice
        static int prune = 0;
        if (++prune >= 600)
        {
            prune = 0;
            for (auto it = mine.begin(); it != mine.end();) it = it->second.empty() ? mine.erase(it) : std::next(it);
            for (auto it = byKey.begin(); it != byKey.end();) it = it->second.empty() ? byKey.erase(it) : std::next(it);
        }
    }
    // (diagnosis) PORTE_INTERP_DIAGPEQ=<from s>,<to s>: every small 3D draw (<= 16 vertices), how many of its kind there are
    // in L and in W, and its pair
    {
        static double eA = -1, eB = -1;
        if (eA < 0) { eA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGPEQ")) sscanf(e, "%lf,%lf", &eA, &eB); }
        const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count();
        if (eB > 0 && el >= eA && el <= eB)
        {
            static std::unordered_map<u64, int> inL;
            inL.clear();
            for (size_t i = 0; i < n; i++) inL[DrawKey(*L.draws[i])]++;
            for (size_t i = 0; i < n; i++)
            {
                const OpDraw& d = *L.draws[i];
                if (d.regs.pipeline.num_vertices > 16 || !Gfl2Layout(d) || d.mesh == 0x25560CB0u) continue;
                auto it = byKey.find(DrawKey(d));
                const int nW = it == byKey.end() ? 0 : (int)it->second.size();
                char x[64] = " sem par";
                if (chosen[i]) snprintf(x, sizeof(x), " <- (%.0f %.0f %.0f)", chosen[i]->uf[10][3], chosen[i]->uf[11][3], chosen[i]->uf[12][3]);
                fprintf(stderr, "PEQ t=%.2f g%u d%zu mesh %08X nv %u tex %08X L%d W%d (%.0f %.0f %.0f)%s\n", el, (u32)L.gen, i, d.mesh,
                        (u32)d.regs.pipeline.num_vertices, d.regs.texturing.texture0.GetPhysicalAddress(), inL[DrawKey(d)], nW, d.uf[10][3], d.uf[11][3], d.uf[12][3], x);
            }
        }
    }
    // (22/11) the pose step for the WHOLE model: the draws of one character (body, outline, Lillie's bag...) share bone
    // matrices - identical 3-row groups in the same picture. If any of them has a violent bone, all of them step together
    // (state 3). Stepping one draw while the others of the same model kept mixing drew lines across / a ghost outline;
    // not stepping at all left the bag behind at 30 per second and broken on fast turns.
    static std::vector<int> grp;
    static std::vector<u8> grpViolent;
    grp.assign(n, -1);
    static const bool noGroup = getenv("PORTE_INTERP_GRUPO") == nullptr;   // (off: all of Lillie lagged; =1 turns it on, test)
    if (!noGroup)
    {
        std::vector<int> parent(n);
        for (size_t i = 0; i < n; i++) parent[i] = (int)i;
        auto find = [&](int x) { while (parent[x] != x) x = parent[x] = parent[parent[x]]; return x; };
        static std::unordered_map<u64, int> owner;
        owner.clear();
        for (size_t i = 0; i < n; i++)
        {
            const OpDraw& d = *L.draws[i];
            if (d.hud || !Gfl2Layout(d)) continue;
            for (int r = 10; r + 2 <= 84; r += 3)
            {
                // a real bone: a finite matrix with a translation (leftover zero / identity rows are not used to join)
                bool ok = true; float tsum = 0;
                for (int k = 0; k < 3 && ok; k++)
                    for (int c = 0; c < 4; c++) if (!std::isfinite(d.uf[r + k][c])) { ok = false; break; }
                if (!ok) continue;
                for (int k = 0; k < 3; k++) tsum += std::fabs(d.uf[r + k][3]);
                if (tsum < 1.0f) continue;
                const u64 h = Common::ComputeHash64(&d.uf[r][0], sizeof(float) * 12);
                auto [it2, fresh] = owner.emplace(h, (int)i);
                if (!fresh) { const int a = find((int)i), b = find(it2->second); if (a != b) parent[a] = b; }
            }
        }
        grpViolent.assign(n, 0);
        for (size_t i = 0; i < n; i++)
        {
            grp[i] = find((int)i);
            if (!chosen[i] || !Gfl2Layout(*L.draws[i]) || !Gfl2Layout(*chosen[i])) continue;
            std::vector<RotGroup> tmp; u8 tr[96]; bool v = false;
            RotGroups(*chosen[i], *L.draws[i], tmp, tr, &v);
            if (v) grpViolent[grp[i]] = 1;
        }
    }
    // (16/12, poeira das montarias) PORTE_INTERP_DIAGSEMPAR=<from s>,<to s>: every 3D draw left WITHOUT a pair (drawn as
    // it is: 30 per second), with how many of its kind there are in this picture (L) and in the one before (W)
    static double spA = -1, spB = -1;
    if (spA < 0) { spA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGSEMPAR")) sscanf(e, "%lf,%lf", &spA, &spB); }
    const double spEl = std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count();
    const bool spOn = spB > 0 && spEl >= spA && spEl <= spB;
    if (spOn)
    {
        static std::unordered_map<u64, int> inL;
        inL.clear();
        for (size_t i = 0; i < n; i++) inL[DrawKey(*L.draws[i])]++;
        for (size_t i = 0; i < n; i++)
        {
            const OpDraw& d = *L.draws[i];
            if (d.hud || chosen[i]) continue;
            auto it = byKey.find(DrawKey(d));
            fprintf(stderr, "SEMPAR t=%.3f g%u d%zu mesh %08X nv %u prog %llX tex %08X L%d W%d pos (%.0f %.0f %.0f)\n", spEl, (u32)L.gen, i, d.mesh,
                    (u32)d.regs.pipeline.num_vertices, (unsigned long long)d.prog, d.regs.texturing.texture0.GetPhysicalAddress(), inL[DrawKey(d)],
                    it == byKey.end() ? 0 : (int)it->second.size(), d.uf[10][3], d.uf[11][3], d.uf[12][3]);
        }
    }
    for (size_t i = 0; i < n; i++)
    {
        const OpDraw& d = *L.draws[i];
        auto it = byKey.find(DrawKey(d));
        if (it == byKey.end()) continue;
        if (d.hud && (hudCount[DrawKey(d)] != 1 || it->second.size() != 1)) continue;
        if (!chosen[i]) continue;
        const OpDraw& p = *chosen[i];
        L.pairP[i] = &p;
        // (17/12, revisão) only for the PORTE_INTERP_SALTO_VEL rule (off by default): 96 subtractions per paired draw
        // every picture otherwise for nothing
        // (21/12) + the steady-move rule (PORTE_INTERP_RITMO, on): 3D draws only
        if (Gfl2Layout(d))
        {   // (16/12) this draw's step from its pair, kept for the next picture's teleport / fast-move check
            OpDraw& dm = *L.draws[i];
            for (int r = 0; r < 96; r++) dm.wStep[r] = std::isfinite(d.uf[r][3]) && std::isfinite(p.uf[r][3]) ? d.uf[r][3] - p.uf[r][3] : 0.0f;
            dm.wStepOk = true;
            dm.wStepN = L.gen > W.gen ? (u32)(L.gen - W.gen) : 1;
        }
        if (d.hud)
        {
            OpDraw& dm = *L.draws[i];
            for (int r = 0; r < 21; r++) for (int k = 0; k < 4; k++) dm.uvStep[r][k] = d.uf[64 + r][k] - p.uf[64 + r][k];
            dm.uvStepOk = true;
        }
        u8 isRot[96];
        bool violent = false;
        // (22/11) the 21/11 "pose step" (state 3: a draw with a violent bone stepped from the old pose to the new one in the
        // middle) is OFF: the other draws of the same model kept being mixed, so in the in-between pictures the parts no
        // longer matched - long black lines across the screen and a ghost outline of the player when turning (the user's
        // video; reproduced and measured: 5 pictures with lines in 120 -> 0). Violent bones snap again (as before 21/11).
        // (tests) PORTE_INTERP_VAR=0: the pose step back; 2: a violent draw is shown as it is
        static const int var = getenv("PORTE_INTERP_VAR") ? atoi(getenv("PORTE_INTERP_VAR")) : 1;
        // (22/11, beach) ...but a SMALL draw (<= 16 vertices: the blob shadows of the girl and Comfey - one quad whose "bones"
        // are the shadows) keeps the pose step: there a bone that changes at once is the game giving that shadow slot to
        // another one, and snapping only that bone made the shadow travel from the other one ("the shadow teleports";
        // tracker on the user's beach state: 0-4 per run -> 0). A small draw has no other draws of the same model to
        // fall out of step with (the cause of the lines on the big ones)
        static const u32 stepMax = getenv("PORTE_INTERP_PASSOMAX") ? (u32)atoi(getenv("PORTE_INTERP_PASSOMAX")) : 16;   // (test)
        const bool groupStep = !noGroup && grp[i] >= 0 && grpViolent[grp[i]];
        const bool step = var != 1 || d.regs.pipeline.num_vertices <= stepMax || groupStep;
        if (!RotGroups(p, d, L.pairRot[i], isRot, step ? &violent : nullptr)) { L.pairState[i] = 2; L.pairRot[i].clear(); sSalOsso++; continue; }
        // (22/11) a small draw that moves MANY bones is a piece of a bigger skinned model (Lillie's red strap: 12 vertices,
        // 20 bones), not a loose object like the beach shadows: stepping it whole in the middle made it pop in and out at
        // every game frame (the bag "at 30 FPS"). It is mixed like the rest of the body. PORTE_INTERP_PEQOSSOS=<n> (default 8)
        static const size_t smallBones = getenv("PORTE_INTERP_PEQOSSOS") ? (size_t)atoi(getenv("PORTE_INTERP_PEQOSSOS")) : 8;
        if (step && violent && var == 1 && !groupStep && L.pairRot[i].size() > smallBones)
        {
            violent = false;
            if (!RotGroups(p, d, L.pairRot[i], isRot, nullptr)) { L.pairState[i] = 2; L.pairRot[i].clear(); sSalOsso++; continue; }
        }
        // (11/12, Astra 11-12 "sombras que saltam") the contact shadows are drawn in batches (small quads, <= 16 vertices,
        // one group of rows per shadow - 4 to 20 groups measured) and the game hands a group to ANOTHER character now and
        // then: that group jumps in one game picture (Big Wave Beach 178-197 units, Hau'oli running 131+, Route 1 running
        // 97+; the normal walk / run with the camera following: at most 21, 22 and 49). The jump test above grows with
        // the camera's motion (40 + half the distance while it moves: ~465), so those jumps were mixed - the shadow slid
        // from one character to the other and stretched in the in-between pictures (ovals on the empty sand, characters
        // without a shadow, the player's shadow left / right of the feet: the user's video and the Astra's review, 11/12).
        // Here a jump over PORTE_INTERP_SALTOPEQ units (default 70; 0 = the old way) in any group of such a draw steps
        // it whole in the middle (state 3), whatever the camera does. PORTE_INTERP_DIAGSALTO=1 logs the jumps over 20
        {
            static const float saltoPeq = getenv("PORTE_INTERP_SALTOPEQ") ? (float)atof(getenv("PORTE_INTERP_SALTOPEQ")) : 70.0f;
            static const bool saltoDiag = getenv("PORTE_INTERP_DIAGSALTO") != nullptr;
            static const u32 saltoNv = getenv("PORTE_INTERP_SALTOPEQ_NV") ? (u32)atoi(getenv("PORTE_INTERP_SALTOPEQ_NV")) : 96;
            // a shadow batch is told by its texture, not by its size: the blob shadows read an alpha / intensity-only
            // texture (A8 / A4 / I4 - 201A5700 A8 32x64, 2019BA00 A8 64x64 [the NPCs' batch, 96 vertices = 16 shadows],
            // 202AB180 I4, the battle's 2074EF00 A8) and the soft shadow reads a buffer in VRAM (18300000: the depth
            // buffer). Pieces of characters and objects (colour ETC1 / RGB textures) also jump in some pictures and are
            // left as they were (measured in 7 scenes, 11/12)
            const auto& txs = d.regs.texturing;
            const u32 fmtS = (u32)txs.texture0_format.Value(), adrS = txs.texture0.GetPhysicalAddress();
            const bool shadowTex = txs.main_config.texture0_enable &&
                                   (fmtS == 8 || fmtS == 10 || fmtS == 11 || (adrS >= 0x18000000u && adrS < 0x18600000u));
            if (!violent && var == 1 && !groupStep && saltoPeq > 0 && Gfl2Layout(d) && !d.hud && shadowTex && d.regs.pipeline.num_vertices <= saltoNv)
            {
                float mx = 0;
                for (const RotGroup& g : L.pairRot[i])
                {
                    if (g.r >= 86) continue;   // (the camera's own rows)
                    const float dx = g.t1[0] - g.t0[0], dy = g.t1[1] - g.t0[1], dz = g.t1[2] - g.t0[2];
                    const float m = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (std::isfinite(m)) mx = std::max(mx, m);
                }
                if (saltoDiag && mx > 20)
                    fprintf(stderr, "SALTO g%u d%zu nv %u grupos %zu tex %08X fmt %u %ux%u: %.1f%s\n", (u32)L.gen, i, (u32)d.regs.pipeline.num_vertices,
                            L.pairRot[i].size(), d.regs.texturing.texture0.GetPhysicalAddress(), (u32)d.regs.texturing.texture0_format.Value(), (u32)d.regs.texturing.texture0.width.Value(), (u32)d.regs.texturing.texture0.height.Value(), mx, mx > saltoPeq ? " -> TROCA" : "");
                // (11/12, 2nd) only the groups that jumped change in the middle (bone step); the other shadows of the batch
                // keep mixing. Stepping the WHOLE batch froze every shadow of it for half a game picture at each hand-over
                // - and their positions carry the camera, so with the camera following the player all of them jolted
                // (the "trembling" the user still saw, several times a second in a crowd). PORTE_INTERP_SALTOPEQ_LOTE=1:
                // the whole batch again (test)
                static const bool wholeBatch = getenv("PORTE_INTERP_SALTOPEQ_LOTE") && atoi(getenv("PORTE_INTERP_SALTOPEQ_LOTE")) == 1;
                if (mx > saltoPeq)
                {
                    if (wholeBatch) { violent = true; sSmallOwner++; }
                    else
                        for (RotGroup& g : L.pairRot[i])
                        {
                            if (g.r >= 86) continue;
                            const float jx = g.t1[0] - g.t0[0], jy = g.t1[1] - g.t0[1], jz = g.t1[2] - g.t0[2];
                            if (!(std::sqrt(jx * jx + jy * jy + jz * jz) > saltoPeq)) continue;
                            // (11/12, 3rd) the shadow this group shows now was ANOTHER group of the batch in the last
                            // picture: when exactly one old group is right there (within a walk's step, PORTE_INTERP_REPAR
                            // _MAX=20 for a test - OFF by default, see below - and the next one at least twice as far), it is the same person - mixed
                            // from it, no jolt at all. Otherwise (unsure, or a shadow that just appeared) it changes in
                            // the middle. (Taking simply the nearest within 70 picked another person's shadow: worse.)
                            static const float reparMax = getenv("PORTE_INTERP_REPAR_MAX") ? (float)atof(getenv("PORTE_INTERP_REPAR_MAX")) : 0.0f;   // (off: only 11% found, slightly more loose shadows - 11/12)
                            int best = -1;
                            float b1 = 1e30f, b2 = 1e30f;
                            for (int r2 = 10 + (g.r - 10) % 3; r2 + 2 < 86; r2 += 3)
                            {
                                const float ex = p.uf[r2][3] - g.t1[0], ey = p.uf[r2 + 1][3] - g.t1[1], ez = p.uf[r2 + 2][3] - g.t1[2];
                                const float dd = std::sqrt(ex * ex + ey * ey + ez * ez);
                                if (!std::isfinite(dd)) continue;
                                if (dd < b1) { b2 = b1; b1 = dd; best = r2; }
                                else if (dd < b2) b2 = dd;
                            }
                            float q[4], sc;
                            if (reparMax > 0 && best >= 0 && b1 <= reparMax && b2 >= 2.0f * b1 + 10.0f && ToRot(&p.uf[best], q, sc))
                            {
                                if (q[0] * g.q1[0] + q[1] * g.q1[1] + q[2] * g.q1[2] + q[3] * g.q1[3] < 0)
                                    for (float& c : q) c = -c;
                                for (int k = 0; k < 4; k++) g.q0[k] = q[k];
                                g.s0 = sc;
                                for (int k = 0; k < 3; k++) g.t0[k] = p.uf[best + k][3];
                                sShadowRepaired++;
                                continue;
                            }
                            g.step = true;
                            sSmallOwner++;
                        }
                }
            }
        }
        // (diagnosis) PORTE_INTERP_DIAGVIOL=<from s>,<to s>: draws with a violent bone (what the pose step would act on)
        {
            static double vA = -1, vB = -1;
            if (vA < 0) { vA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGVIOL")) sscanf(e, "%lf,%lf", &vA, &vB); }
            if (vB > 0)
            {
                const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count();
                bool v2 = violent;
                if (!step && el >= vA && el <= vB) { std::vector<RotGroup> tmp; u8 tr[96]; RotGroups(p, d, tmp, tr, &v2); }
                if (v2 && el >= vA && el <= vB)
                    fprintf(stderr, "VIOL t=%.2f g%u d%zu mesh %08X nv %u prog %llX tex %08X passo %d\n", el, (u32)L.gen, i, d.mesh,
                            (u32)d.regs.pipeline.num_vertices, (unsigned long long)d.prog, d.regs.texturing.texture0.GetPhysicalAddress(), (int)step);
            }
        }
        if (violent && var == 2) { L.pairState[i] = 2; L.pairRot[i].clear(); continue; }
        L.pairState[i] = (violent || (groupStep && Gfl2Layout(d))) ? 3 : 1;
        static const bool soCam = getenv("PORTE_INTERP_SOCAM") != nullptr;   // (test) mix only the camera / projection
        if (soCam)
        {
            L.pairRot[i].erase(std::remove_if(L.pairRot[i].begin(), L.pairRot[i].end(), [](const RotGroup& g) { return g.r < 86; }), L.pairRot[i].end());
            for (int r = 0; r < 86; r++) isRot[r] = 1;   // (rows below 86: kept as they are now)
        }
        const bool gfl2 = Gfl2Layout(d);
        int dgFrozen = 0; std::string dgFrozenRows;
        for (int r = 0; r < 96; r++)
        {
            if (isRot[r]) continue;   // mixed as a rotation
            if (gfl2 && r >= 10 && r < 93 && RowJumped(p, d, r) && !(violent && r < 86)) { sCutRow++; dgFrozen++; dgFrozenRows += "c" + std::to_string(r) + " "; continue; }
            if (!gfl2 && RowJumped(p, d, r)) { sCutRow++; continue; }
            // texture matrices are never mixed: a swap (eyes, mouth, animated patterns) of any size would show
            // the texture between two cells; they keep the current value (scrolling then moves at 30 per second)
            static const bool mixTex = getenv("PORTE_INTERP_MIXTEX") != nullptr;   // (test)
            if (gfl2 && r >= 1 && r <= 9 && !mixTex)
            {
                if (memcmp(p.uf[r], d.uf[r], sizeof(d.uf[r])) == 0) continue;
                // (20/11 noite) a SCROLL (water, clouds, effects: only the offset moves, by a little) is mixed - it moved at
                // 30 per second while the rest ran at 200; a swap of cells (eyes, mouth: a jump of 1/8, 1/4..) is not
                const bool same3 = p.uf[r][0] == d.uf[r][0] && p.uf[r][1] == d.uf[r][1] && p.uf[r][2] == d.uf[r][2] &&
                                   std::isfinite(p.uf[r][3]) && std::isfinite(d.uf[r][3]);
                bool scroll = same3 && std::fabs(d.uf[r][3] - p.uf[r][3]) < 0.02f;
                // (16/12, estudo do quadro do meio: the Mantine foam runs 0.083 per picture, the Z move's aura up to 0.9;
                // the real middle picture had them EXACTLY in the middle in 120 of 120 and 40 of 44 tests) a step bigger
                // than 0.02 that is the SAME as this row's step one picture before (to 10%) is a steady scroll, not a
                // cell swap (a swap jumps once). (21/12) ON: the light column of the Festival Plaza's arrivals (0.033-0.1 per
                // picture) faded at 30 per second. PORTE_INTERP_ROLAGEM_CONSTANTE=0: the old way
                {
                    static const bool constOn = !(getenv("PORTE_INTERP_ROLAGEM_CONSTANTE") && atoi(getenv("PORTE_INTERP_ROLAGEM_CONSTANTE")) == 0);
                    const float stp = d.uf[r][3] - p.uf[r][3];
                    // (21/12) an animation that shows another cell of its picture EVERY game frame also has a steady step:
                    // told apart by the step being a whole cell - as big as the part of the texture the row shows (its
                    // scale), or exactly 1/2..1/8 with the offset on that grid. Mixed, it would show two halves
                    const auto cell = [&]() {
                        const float st = std::fabs(stp), sc = std::max(std::fabs(d.uf[r][0]), std::fabs(d.uf[r][1]));
                        if (sc > 1e-4f && sc < 0.9f && st > 0.9f * sc) return true;
                        if (st < 0.12f) return false;
                        const float k = std::round(1.0f / st), on = d.uf[r][3] / st;
                        return k >= 1.0f && std::fabs(st * k - 1.0f) < 0.004f && std::fabs(on - std::round(on)) < 0.02f;
                    };
                    OpDraw& dm = *L.draws[i];   // (the step is kept for the next picture's check)
                    if (same3 && std::isfinite(stp)) { dm.texStep[r] = stp; dm.texStepOk[r] = true; }
                    if (constOn && !scroll && same3 && std::isfinite(stp) && p.texStepOk[r] && std::fabs(stp) < 2.0f &&
                        std::fabs(stp - p.texStep[r]) <= 0.1f * std::fabs(stp) + 1e-4f && !cell())
                    {
                        scroll = true;
                        sTexConst++;
                    }
                }
                // (02/12, revisão do Astra) a scroll that wraps around (0.992 -> 0.008: a short step across the edge of a
                // repeating texture); both ends inside 0..1, mixed by the short way (MixUniforms). PORTE_INTERP_SEMVOLTA=1: off
                static const bool noWrap = getenv("PORTE_INTERP_SEMVOLTA") != nullptr;
                if (!scroll && same3 && !noWrap && ScrollWraps(p.uf[r][3], d.uf[r][3]) && AllRepeat(d.regs)) { scroll = true; sTexWrap++; }
                static const bool noScroll = getenv("PORTE_INTERP_SEMROLAGEM") != nullptr;   // (test) the old rule
                if (!scroll || noScroll)
                {
                    sTexSnaps++;
                    if (spOn)   // (16/12) with PORTE_INTERP_DIAGSEMPAR: the texture rows that jumped, with their values
                        fprintf(stderr, "TEXSALTO t=%.3f g%u d%zu mesh %08X nv %u c%d (%.4f %.4f %.4f %.4f) -> (%.4f %.4f %.4f %.4f) passo_ant %s %.4f\n", spEl,
                                (u32)L.gen, i, d.mesh, (u32)d.regs.pipeline.num_vertices, r, p.uf[r][0], p.uf[r][1], p.uf[r][2], p.uf[r][3],
                                d.uf[r][0], d.uf[r][1], d.uf[r][2], d.uf[r][3], p.texStepOk[r] ? "sim" : "não", p.texStep[r]);
                    continue;
                }
                sTexScroll++;
                L.pairDiff[i].push_back((u16)(r * 4 + 3));
                continue;
            }
            // (22/11) a value that is a whole number in both pictures and changes is an INDEX (which light table, which
            // entry): mixed, 5 -> 6 gave 5.999 and the shader took table 5 until the very end (the Charizard flight's
            // flash: the character black in every in-between picture). Not mixed: in a 3D draw it changes in the middle
            // ("valor antigo até o meio"). PORTE_INTERP_MISTURAINDICE=1: the old way
            static const bool mixIndex = getenv("PORTE_INTERP_MISTURAINDICE") != nullptr;
            for (int k = 0; k < 4; k++)
                if (p.uf[r][k] != d.uf[r][k] && std::isfinite(p.uf[r][k]) && std::isfinite(d.uf[r][k]))
                {
                    if (!mixIndex && gfl2 && p.uf[r][k] == std::floor(p.uf[r][k]) && d.uf[r][k] == std::floor(d.uf[r][k]) &&
                        std::fabs(p.uf[r][k]) <= 1024.0f && std::fabs(d.uf[r][k]) <= 1024.0f)
                    { sIndexStepped++; L.pairIdx[i].push_back((u16)(r * 4 + k)); continue; }
                    L.pairDiff[i].push_back((u16)(r * 4 + k));
                }
        }
        // (diagnosis) PORTE_INTERP_DIAGOSSO=<from s>,<to s>: per 3D draw - bones mixed as rotations, stepped, rows frozen
        {
            static double oA = -1, oB = -1;
            if (oA < 0) { oA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGOSSO")) sscanf(e, "%lf,%lf", &oA, &oB); }
            const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count();
            if (oB > 0 && el >= oA && el <= oB && gfl2)
            {
                int nst = 0; for (const RotGroup& g : L.pairRot[i]) nst += g.step;
                int lin = 0; for (const u16 c : L.pairDiff[i]) if ((c >> 2) >= 10 && (c >> 2) < 86 && (c & 3) != 3) lin++;
                fprintf(stderr, "OSSO t=%.3f g%u mesh %08X nv %u estado %d giram %zu passo %d linhas_lineares %d congeladas %d %s\n", el, (u32)L.gen, d.mesh,
                        (u32)d.regs.pipeline.num_vertices, (int)L.pairState[i], L.pairRot[i].size(), nst, lin, dgFrozen, dgFrozenRows.substr(0, 120).c_str());
            }
        }
        // (diagnosis, 11/12) PORTE_INTERP_DIAGPROG=<prog hex>,<from s>,<to s>: for the draws of that shader, every uniform
        // component that differs from its pair and what was done with it (m = mixed, i = index/current, - = not mixed)
        {
            static unsigned long long gP = 0; static double gA = -1, gB = -1;
            if (gA < 0) { gA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGPROG")) sscanf(e, "%llx,%lf,%lf", &gP, &gA, &gB); }
            const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count();
            if (gB > 0 && el >= gA && el <= gB && d.prog == gP)
            {
                std::string t;
                for (int r = 0; r < 96; r++)
                    for (int k = 0; k < 4; k++)
                        if (p.uf[r][k] != d.uf[r][k])
                        {
                            const u16 c = (u16)(r * 4 + k);
                            char how = '-';
                            for (const u16 x : L.pairDiff[i]) if (x == c) how = 'm';
                            for (const u16 x : L.pairIdx[i]) if (x == c) how = 'i';
                            for (const RotGroup& g : L.pairRot[i]) if (r >= g.r && r < g.r + 3) how = 'r';
                            char x[64]; snprintf(x, sizeof(x), " c%d.%d%c %.5g>%.5g", r, k, how, p.uf[r][k], d.uf[r][k]); t += x;
                        }
                fprintf(stderr, "DIAGPROG t=%.2f g%u d%zu st%d nv %u:%s\n", el, (u32)L.gen, i, (int)L.pairState[i], (u32)d.regs.pipeline.num_vertices, t.c_str());
            }
        }
        // (diagnosis) PORTE_INTERP_DIAGTXT=<from s>,<to s>: every mixed draw with rows below 86 that change
        {
            static double dA = -1, dB = -1;
            if (dA < 0) { dA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGTXT")) sscanf(e, "%lf,%lf", &dA, &dB); }
            const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count();
            if (dB > 0 && el >= dA && el <= dB && !L.pairRot[i].empty() && L.pairState[i] != 2)
            {
                std::string t;
                for (const RotGroup& g : L.pairRot[i])
                    if (g.r < 86) { char x[96]; snprintf(x, sizeof(x), " g%d t(%.3g %.3g %.3g)>(%.3g %.3g %.3g) s%.3g>%.3g", g.r, g.t0[0], g.t0[1], g.t0[2], g.t1[0], g.t1[1], g.t1[2], g.s0, g.s1); t += x; }
                if (!t.empty()) fprintf(stderr, "DIAGROT t=%.2f g%u d%zu st%d hud=%d gfl2=%d mesh %08X nv %u prog %llX tex %08X:%s\n", el, (u32)L.gen, i, (int)L.pairState[i], (int)d.hud, (int)gfl2,
                                         d.mesh, (u32)d.regs.pipeline.num_vertices, (unsigned long long)d.prog, d.regs.texturing.texture0.GetPhysicalAddress(), t.substr(0, 400).c_str());
            }
            if (dB > 0 && el >= dA && el <= dB && !L.pairDiff[i].empty() && L.pairState[i] == 1)
            {
                std::string t;
                int shown = 0;
                for (const u16 c : L.pairDiff[i])
                    if ((c >> 2) < 86 && shown++ < 10) { char x[64]; snprintf(x, sizeof(x), " c%d.%d %.4g>%.4g", c >> 2, c & 3, p.uf[c >> 2][c & 3], d.uf[c >> 2][c & 3]); t += x; }
                if (shown) fprintf(stderr, "DIAGTXT t=%.2f g%u d%zu hud=%d gfl2=%d mesh %08X nv %u prog %llX tex %08X diffs %zu rot %zu:%s\n", el, (u32)L.gen, i, (int)d.hud, (int)gfl2, d.mesh,
                                     (u32)d.regs.pipeline.num_vertices, (unsigned long long)d.prog, d.regs.texturing.texture0.GetPhysicalAddress(), L.pairDiff[i].size(), L.pairRot[i].size(), t.c_str());
            }
        }
        // (22/11) menus / text / 2D (not gfl2) are NOT mixed: the game's layout keeps tables in the uniforms (the letters of a
        // text: positions c32..c57, an index c9.3, texture coordinates of each letter in c9) - mixing them, even by 0.01,
        // drew pieces of the wrong letters and lines across (the save screen's numbers while it loads; measured with
        // lote/digitos.py: 2-4 garbled pictures every time, 0 with this). Only a 2D sprite whose position alone changed
        // (the translation column: the "A" over a door, which follows the 3D world) is still mixed.
        // PORTE_INTERP_2DANTIGO=1: the old rule (test)
        static const bool old2d = getenv("PORTE_INTERP_2DANTIGO") != nullptr;
        if (!gfl2 && !old2d && L.pairState[i] == 1)
        {
            bool onlyPos = d.hud;
            for (const u16 c : L.pairDiff[i])
                if ((c & 3) != 3) { onlyPos = false; break; }
            // (17/12, estudo dos menus 2D) PORTE_INTERP_DIAG2D=<from s>,<to s>: every 2D draw left unmixed, with the
            // uniform components that changed (c<row>.<xyzw>: old -> new), to learn which ones are safe to mix
            static double d2A = -1, d2B = 0;
            if (d2A < 0) { d2A = 0; if (const char* e = getenv("PORTE_INTERP_DIAG2D")) sscanf(e, "%lf,%lf", &d2A, &d2B); }
            if (!onlyPos && d2B > 0)
            {
                const double agora = SDL_GetTicks64() / 1000.0;
                if (agora >= d2A && agora <= d2B)
                {
                    std::string t;
                    int k = 0;
                    for (const u16 c : L.pairDiff[i])
                    {
                        if (k++ >= 16) { t += " ..."; break; }
                        char b[96];
                        snprintf(b, sizeof b, " c%d.%c:%g>%g", c >> 2, "xyzw"[c & 3], (double)p.uf[c >> 2][c & 3], (double)d.uf[c >> 2][c & 3]);
                        t += b;
                    }
                    fprintf(stderr, "diag2d: t=%.2f prog %016llx vert %u hud %d mudaram %zu:%s\n", agora, (unsigned long long)d.prog,
                            (unsigned)d.regs.pipeline.num_vertices, (int)d.hud, L.pairDiff[i].size(), t.c_str());
                }
            }
            // (17/12, estudo dos menus 2D) PORTE_INTERP_2DSEGURO=1 (test, OFF by default): a 2D draw is also mixed when
            // everything that changed is in the layout's position table (c32-c57) with small steps (<= 64 px: something
            // sliding / bouncing, not a jump), or when nothing changed at all. A letter that changes moves its texture
            // coordinates / index (c9), which is outside the table: still shown as it is (the 22/11 garbled digits)
            static const bool seguro2d = getenv("PORTE_INTERP_2DSEGURO") && atoi(getenv("PORTE_INTERP_2DSEGURO")) != 0;
            if (!onlyPos && seguro2d)
            {
                bool ok = true;
                for (const u16 c : L.pairDiff[i])
                {
                    const int r = c >> 2;
                    const float a = p.uf[r][c & 3], b = d.uf[r][c & 3];
                    if (r < 32 || r > 57 || !std::isfinite(a) || !std::isfinite(b) || std::fabs(b - a) > 64.0f) { ok = false; break; }
                }
                if (ok) { onlyPos = true; s2DSeguro++; }
            }
            // (23/12, the wave with the name of the place, at every change of map) a picture that SLIDES inside a 2D piece: its texture
            // places (c64-c84) go on with the step they had one picture before. A letter that changes jumps once and stops: it never
            // goes on with a step, so texts are still shown as they are. The rest that may change: the position table, by small steps.
            // PORTE_INTERP_2DDESLIZA=0: the old way
            static const bool desliza2d = !(getenv("PORTE_INTERP_2DDESLIZA") && atoi(getenv("PORTE_INTERP_2DDESLIZA")) == 0);
            if (!onlyPos && desliza2d && d.hud && p.uvStepOk)
            {
                bool ok = true, desliza = false;
                for (const u16 c : L.pairDiff[i])
                {
                    const int r = c >> 2, k = c & 3;
                    if (r == 85) continue;   // (the camera of the 3D models, left there)
                    const float m = d.uf[r][k] - p.uf[r][k];
                    if (r >= 32 && r <= 57 && std::fabs(m) <= 64.0f) continue;
                    if (r < 64 || r > 84) { ok = false; break; }
                    const float a = p.uvStep[r - 64][k];
                    // (a counter running down one digit a picture also keeps a steady step: but a digit is a whole figure away from the
                    // next, a slide is a small part of the figure. x and z, y and w: its two edges)
                    const float fig = std::min(std::fabs(d.uf[r][k] - d.uf[r][(k + 2) & 3]), std::fabs(p.uf[r][k] - p.uf[r][(k + 2) & 3]));
                    if (!(std::fabs(m) <= 0.4f) || !(std::fabs(m) <= 0.25f * fig) || !(std::fabs(m - a) <= 0.5f * std::max(std::fabs(m), std::fabs(a)) + 0.003f)) { ok = false; break; }
                    desliza = true;
                }
                if (ok && desliza)
                {
                    onlyPos = true;
                    s2DDesliza++;
                    auto& df = L.pairDiff[i];
                    df.erase(std::remove_if(df.begin(), df.end(), [](u16 c) { return (c >> 2) == 85; }), df.end());
                }
            }
            if (!onlyPos) { L.pairDiff[i].clear(); L.pairState[i] = 2; sHudKept++; sSal2D++; }
        }
    }
    // (23/12) panels that SLIDE over the 3D (the name / HP boxes coming into the battle, the arrow of a choice). A panel is made of
    // many pieces: mixing only some would shake its text inside the box, so the pieces that move by the same step are one group,
    // and the group is mixed whole or not at all. A piece slides when everything that moved in its position table (c32-c57) moved
    // by one same step; letters, numbers and pictures (every other register) are never mixed. The step has to go on from the picture
    // before (or be <= 3 px): a cursor that jumps to the next item is not a slide. PORTE_INTERP_2DJUNTO=0: the old way
    static const bool junto2d = !(getenv("PORTE_INTERP_2DJUNTO") && atoi(getenv("PORTE_INTERP_2DJUNTO")) == 0);
    static const bool diagJunto = getenv("PORTE_INTERP_DIAG2DJ") != nullptr;
    if (junto2d)
    {
        struct Peca { size_t i; const OpDraw* p; float passo; bool segue; std::vector<u16> df; };
        struct Torta { size_t i; const OpDraw* p; bool so; std::vector<float> passos; std::vector<u16> df; };   // moved by more than one step (so = only places moved)
        static std::vector<Peca> pecas;
        static std::vector<Torta> tortas;
        static std::unordered_map<u64, size_t> vez;
        pecas.clear(); tortas.clear(); vez.clear();
        size_t semPar = 0;
        for (size_t i = 0; i < n; i++)
        {
            OpDraw& d = *L.draws[i];
            if (!d.hud || Gfl2Layout(d)) continue;
            const u64 key = DrawKey(d);
            const size_t k = vez[key]++;
            auto it = byKey.find(key);
            if (it == byKey.end() || it->second.size() != (size_t)hudCount[key]) { semPar++; continue; }
            const OpDraw& p = *it->second[k].d;   // (repeated pieces: the same place in the order of the picture)
            if (p.progK != d.progK) { semPar++; continue; }
            Peca q{ i, &p, 0.0f, false, {} };
            Torta z{ i, &p, true, {}, {} };
            bool inteira = true;
            for (int r = 32; r <= 57; r++)
                for (int c = 0; c < 4; c++)
                {
                    const float a = p.uf[r][c], b = d.uf[r][c], m = b - a;
                    if (a == b) continue;
                    if (!std::isfinite(m)) { inteira = z.so = false; continue; }
                    if (std::fabs(m) < 1e-4f) continue;
                    if (a >= 0.0f && a <= 1.0f && b >= 0.0f && b <= 1.0f) { if (std::fabs(m) <= 0.25f) q.df.push_back((u16)(r * 4 + c)); continue; }   // (its opacity, the size of a bar)
                    z.passos.push_back(m);
                    if (c >= 2) z.so = false;
                    if (c >= 2 || (q.passo != 0.0f && std::fabs(m - q.passo) > 0.02f + 0.002f * std::fabs(m))) inteira = false;
                    if (q.passo == 0.0f) q.passo = m;
                    q.df.push_back((u16)(r * 4 + c));
                }
            if (z.passos.empty())   // (still)
            {
                if (diagJunto)
                {
                    std::string t;
                    for (int r = 0; r < 86; r++) for (int c = 0; c < 4; c++)
                        if (std::fabs(d.uf[r][c] - p.uf[r][c]) >= 1e-4f && t.size() < 300) { char x[64]; snprintf(x, sizeof x, " c%d.%c:%g>%g", r, "xyzw"[c], (double)p.uf[r][c], (double)d.uf[r][c]); t += x; }
                    if (!t.empty()) fprintf(stderr, "2DO g%llu d%zu prog %06llX nv %u:%s\n", (unsigned long long)L.gen, i, (unsigned long long)(d.prog & 0xFFFFFF), (u32)d.regs.pipeline.num_vertices, t.c_str());
                }
                // the HP bar going down: a piece that stays in its place and shrinks (a scale from 1 to 0, 0.025 a picture). The colour, which
                // changes at once at 50% and 25%, is a bigger step and stays as it is. PORTE_INTERP_2DBARRA=0: the old way
                static const bool barra = !(getenv("PORTE_INTERP_2DBARRA") && atoi(getenv("PORTE_INTERP_2DBARRA")) == 0);
                q.df.erase(std::remove_if(q.df.begin(), q.df.end(), [&](u16 c) { return !(std::fabs(d.uf[c >> 2][c & 3] - p.uf[c >> 2][c & 3]) <= 0.1f); }), q.df.end());
                if (barra && inteira && !q.df.empty() && L.pairState[i] != 1)
                {
                    L.pairP[i] = &p;
                    L.pairState[i] = 1;
                    L.pairRot[i].clear();
                    L.pairDiff[i] = std::move(q.df);
                    s2DBarra++;
                }
                continue;
            }
            if (!inteira)
            {
                if (diagJunto)
                {
                    std::string t;
                    for (int r = 0; r < 86; r++) for (int c = 0; c < 4; c++)
                        if (std::fabs(d.uf[r][c] - p.uf[r][c]) >= 1e-4f && t.size() < 400) { char x[64]; snprintf(x, sizeof x, " c%d.%c:%g>%g", r, "xyzw"[c], (double)p.uf[r][c], (double)d.uf[r][c]); t += x; }
                    fprintf(stderr, "2DT g%llu d%zu prog %06llX nv %u:%s\n", (unsigned long long)L.gen, i, (unsigned long long)(d.prog & 0xFFFFFF), (u32)d.regs.pipeline.num_vertices, t.c_str());
                }
                z.df = std::move(q.df);
                tortas.push_back(std::move(z));
                continue;
            }
            d.hudPasso = q.passo;
            const float m = std::fabs(q.passo), a = std::fabs(p.hudPasso);
            q.segue = m <= 3.0f || (m <= 64.0f && a > 0.0f && m <= 4.0f * a);   // (it was already moving; a panel goes past its place and comes back)
            pecas.push_back(std::move(q));
        }
        const auto igual = [](float a, float b) { return std::fabs(a - b) <= 0.05f + 0.005f * std::fabs(a); };
        // a piece also carries the places other pieces left in the registers it does not read (the other box's: the game does not clear
        // them): when every step in it is the step of some group, it goes with them; any other makes those groups stay as they are
        const auto tem = [&](float m) { for (const Peca& o : pecas) if (igual(o.passo, m)) return true; return false; };
        for (Torta& z : tortas)
            for (const float m : z.passos)
                if (z.so && !tem(m)) z.so = false;
        const auto pode = [&](float m) {   // the whole group of this step
            if (semPar) return false;
            size_t quantas = 0;
            bool segue = true;
            for (const Peca& o : pecas) if (igual(o.passo, m)) { quantas++; segue = segue && o.segue; }
            if (!quantas || !(segue || (quantas >= 6 && std::fabs(m) <= 64.0f))) return false;   // (many pieces by one step: a panel, not a cursor)
            for (const Torta& z : tortas) if (!z.so) for (const float x : z.passos) if (igual(x, m)) return false;
            return true;
        };
        const auto mistura = [&](size_t i, const OpDraw* p, std::vector<u16>& df) {
            if (L.pairState[i] == 1) return;   // (already mixed by the rules above)
            L.pairP[i] = p;
            L.pairState[i] = 1;
            L.pairRot[i].clear();
            L.pairDiff[i] = std::move(df);
            s2DJunto++;
        };
        for (Peca& q : pecas)
        {
            const bool ok = pode(q.passo);
            if (diagJunto)
                fprintf(stderr, "2DJ g%llu d%zu prog %06llX nv %u passo %.2f antes %.2f %s (sem par %zu, tortas %zu)\n", (unsigned long long)L.gen, q.i, (unsigned long long)(L.draws[q.i]->prog & 0xFFFFFF),
                        (u32)L.draws[q.i]->regs.pipeline.num_vertices, q.passo, q.p->hudPasso, ok ? "MISTURA" : q.segue ? "grupo" : "pulo", semPar, tortas.size());
            if (ok) mistura(q.i, q.p, q.df); else s2DJuntoVeto++;
        }
        for (Torta& z : tortas)
        {
            bool ok = z.so;
            for (const float m : z.passos) ok = ok && pode(m);
            if (diagJunto && z.so) fprintf(stderr, "2DJ g%llu d%zu prog mista nv 0 passo %.2f antes 0 %s\n", (unsigned long long)L.gen, z.i, z.passos[0], ok ? "MISTURA" : "grupo");
            if (ok) mistura(z.i, z.p, z.df);
        }
    }
    // (22/11) PARTICLES: many identical small draws (same mesh, texture and shader; 24-64 vertices) in one picture - the
    // Festival Plaza's teleport swirls, effect sparks. Each one keeps its place / texture cell in the uniforms and they all
    // look alike, so a particle was paired with ANOTHER one of the next picture and the mix drew streaks where there are
    // none. Not mixed: each changes in the middle (30 per second, always in a real place). The beach shadows (6-12
    // vertices) are not touched. PORTE_INTERP_PARTICULAS=0: the old way; PORTE_INTERP_PARTMIN=<n> copies (default 4)
    sPartMark.assign(L.drawsUsed, 0);   // (02/12) which draws are stepped because they are particles (they do not vote on cuts)
    {
        static const bool partOn = !(getenv("PORTE_INTERP_PARTICULAS") && atoi(getenv("PORTE_INTERP_PARTICULAS")) == 0);
        static const int partMin = getenv("PORTE_INTERP_PARTMIN") ? atoi(getenv("PORTE_INTERP_PARTMIN")) : 4;
        // (21/12, the Festival Plaza's arrival swirl at 30 FPS among everything else at 120: the user) the effects' particle
        // shaders have their own layout: up to 8 particles in one draw (6 vertices each), 10 registers for each one from c1
        // on: the colour, the size, the texture cell, -, the place in the world, the direction, -, the emitter's matrix (3
        // rows). New ones come in at the front every picture, so a particle changes slot and draw all the time: pairing draw
        // with draw mixed one particle with another one - that is why they were stepped. Here every PARTICLE is paired by
        // its real place, among those of the same emitter: the nearest one both ways, clearly nearer than the next (in the
        // swirl it moves ~10 units a picture, its neighbours are 40 away), and mixed from where it was. One without a clear
        // partner (just born) shows its current values. PORTE_INTERP_PARTFITA=0: the old way
        static const bool fitaOn = !(getenv("PORTE_INTERP_PARTFITA") && atoi(getenv("PORTE_INTERP_PARTFITA")) == 0);
        const auto followed = [&](size_t i) { return i < L.partFrom.size() && L.partFrom[i].on; };
        if (fitaOn)
        {
            const auto isPart = [](const OpDraw& d) {
                const u32 nv = d.regs.pipeline.num_vertices;
                return !d.hud && nv >= 6 && nv <= 48 && nv % 6 == 0 &&
                       (d.progId == 0x6C0A12A3D0E34F07ull || d.progId == 0x1E3E703296BB8978ull);
            };
            const auto kind = [](const OpDraw& d) {
                return (d.progId * 0x9E3779B97F4A7C15ull) ^ ((u64)d.regs.texturing.texture0.GetPhysicalAddress() << 20) ^
                       (u64)d.regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress();
            };
            struct Part { const OpDraw* d; size_t di; int slot; float x, y, z, s, m[12]; };
            const auto take = [](std::vector<Part>& v, const OpDraw& d, size_t di) {
                for (int k = 0; k < (int)d.regs.pipeline.num_vertices / 6; k++)
                {
                    const int b = 1 + 10 * k;
                    Part q { &d, di, k, d.uf[b + 4][0], d.uf[b + 4][1], d.uf[b + 4][2], d.uf[b + 1][0], {} };
                    for (int a = 0; a < 12; a++) q.m[a] = d.uf[b + 7 + a / 4][a & 3];
                    if (std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.s)) v.push_back(q);
                }
            };
            std::unordered_map<u64, std::pair<std::vector<Part>, std::vector<Part>>> groups;   // now, before
            for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
                if (isPart(*L.draws[i])) take(groups[kind(*L.draws[i])].first, *L.draws[i], i);
            if (!groups.empty())
                for (size_t i = 0; i < W.drawsUsed; i++)
                    if (isPart(*W.draws[i]))
                        if (const auto it = groups.find(kind(*W.draws[i])); it != groups.end()) take(it->second.second, *W.draws[i], i);
            const float inf = std::numeric_limits<float>::infinity();
            const auto cost = [&](const Part& a, const Part& b) -> float {
                float mv = 0;
                for (int k = 0; k < 12; k++)
                {
                    const float df = std::fabs(a.m[k] - b.m[k]);
                    if ((k & 3) == 3) mv += df;
                    else if (!(df < 0.05f)) return inf;   // another emitter (another ribbon)
                }
                if (!(mv < 30.0f)) return inf;
                return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)) + 2.0f * std::fabs(a.s - b.s);
            };
            for (auto& [key, g] : groups)
            {
                const auto& now = g.first;
                const auto& old = g.second;
                const size_t n = now.size(), m = old.size();
                if (n == 0 || m == 0 || n > 400 || m > 400) continue;
                static std::vector<float> n1, n2, o1, o2;   // the best and the second best cost of each one, both ways
                static std::vector<int> nb, ob;
                n1.assign(n, inf); n2.assign(n, inf); nb.assign(n, -1);
                o1.assign(m, inf); o2.assign(m, inf); ob.assign(m, -1);
                // (one that only goes up or down - the light pillars - keeps its spot on the ground: that says which one it is,
                // even when it climbs farther than its neighbour is)
                static std::vector<int> ng, og, ngN, ogN;
                ng.assign(n, -1); ngN.assign(n, 0); og.assign(m, -1); ogN.assign(m, 0);
                for (size_t a = 0; a < n; a++)
                    for (size_t b = 0; b < m; b++)
                    {
                        const float c = cost(now[a], old[b]);
                        if (c == inf) continue;
                        if (std::fabs(now[a].x - old[b].x) < 0.5f && std::fabs(now[a].z - old[b].z) < 0.5f) { ng[a] = (int)b; ngN[a]++; og[b] = (int)a; ogN[b]++; }
                        if (c < n1[a]) { n2[a] = n1[a]; n1[a] = c; nb[a] = (int)b; } else if (c < n2[a]) n2[a] = c;
                        if (c < o1[b]) { o2[b] = o1[b]; o1[b] = c; ob[b] = (int)a; } else if (c < o2[b]) o2[b] = c;
                    }
                // who each one was (-1 = no clear partner)
                static std::vector<int> was;
                was.assign(n, -1);
                size_t sure = 0;
                bool cells = false;   // some of them show another cell of their picture (animated flames)
                for (size_t a = 0; a < n; a++)
                {
                    if (ng[a] >= 0 && ngN[a] == 1 && ogN[ng[a]] == 1 && std::fabs(now[a].y - old[ng[a]].y) < 200.0f) was[a] = ng[a];
                    else if (nb[a] >= 0 && ob[nb[a]] == (int)a)
                    {
                        // (a tie of two on the same spot - the glow and its twin - is no doubt: either one is right)
                        const float next = std::min(n2[a], o2[nb[a]]);
                        if ((n1[a] < 0.6f * next || next < 1.0f) && n1[a] <= 200.0f) was[a] = nb[a];
                    }
                    sure += was[a] >= 0;
                    if (was[a] >= 0) cells |= memcmp(now[a].d->uf[3 + 10 * now[a].slot], old[was[a]].d->uf[3 + 10 * old[was[a]].slot], sizeof(float) * 4) != 0;
                }
                // (the attacks' flames and splashes looked worse this way: measured, the swirl's groups are 95-97% recognised and
                // never change their texture cell; Flamethrower / Fire Blast change it nearly every picture and Hydro Pump's
                // splashes are 15-50% recognised: those keep the old way. So do one or two big ones - Dragon Pulse's sphere, Hydro
                // Pump's jets: not a swarm, the pairing of draws already gets them right)
                static const float minSure = getenv("PORTE_INTERP_PARTFITA_MIN") ? (float)atof(getenv("PORTE_INTERP_PARTFITA_MIN")) : 0.9f;
                if (cells || std::min(n, m) < 4 || (float)sure < minSure * (float)std::min(n, m)) { sPartCrowd++; continue; }
                for (size_t a = 0; a < n; a++)
                {
                    const size_t di = now[a].di;
                    auto& pf = L.partFrom[di];
                    if (!pf.on)   // (the whole draw goes by this rule from here on; its camera from any draw of the kind)
                    {
                        pf.on = true;
                        pf.cam = old[0].d;
                        L.pairP[di] = old[0].d;
                        L.pairState[di] = 1;
                        L.pairRot[di].clear();
                        L.pairDiff[di].assign(1, (u16)(5 << 2));   // (something moves: see MixUniforms)
                        sPartMark[di] = 1;   // (says nothing about the camera: no vote on cuts)
                    }
                    if (was[a] < 0) { sPartBorn++; continue; }
                    pf.d[now[a].slot] = old[was[a]].d;
                    pf.slot[now[a].slot] = (u8)old[was[a]].slot;
                    sPartFollowed++;
                }
            }
        }
        // (21/12, Spirit Shackle: the lit floor went black in the in-between pictures) the effects draw one shared quad with
        // many textures, like the letters of a menu, so MarkLayout takes them for a layout and they are shown as they are -
        // also their camera: the floor (mixed) stayed behind and hid the light lying on it. A piece that uses the very same
        // camera as the 3D models of its picture is in the world: its own values stay as they are, its camera is mixed like
        // everything else's. The menus have a camera of their own. PORTE_INTERP_CAMEFEITO=0: the old way
        static const bool fxCam = !(getenv("PORTE_INTERP_CAMEFEITO") && atoi(getenv("PORTE_INTERP_CAMEFEITO")) == 0);
        if (fxCam)
        {
            const auto cam3d = [](const OpDraw& d) { return !d.hud && d.uf[89][2] == -1.0f && d.uf[89][3] == 0.0f; };
            const auto worldCam = [&](const FrameList& F) -> const OpDraw* {   // the camera most of the picture's models use
                const OpDraw* best = nullptr;
                int most = 2;
                for (size_t i = 0; i < F.drawsUsed; i++)
                {
                    const OpDraw& d = *F.draws[i];
                    if (d.lyt || d.regs.pipeline.num_vertices <= 96 || !cam3d(d) || (best && memcmp(best->uf[86], d.uf[86], sizeof(float) * 28) == 0)) continue;
                    int n = 0;
                    for (size_t k = i; k < F.drawsUsed; k++)
                        n += !F.draws[k]->lyt && F.draws[k]->regs.pipeline.num_vertices > 96 && memcmp(F.draws[k]->uf[86], d.uf[86], sizeof(float) * 28) == 0;
                    if (n > most) { most = n; best = &d; }
                }
                return best;
            };
            const OpDraw *cn = nullptr, *co = nullptr;
            bool looked = false;
            for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size() && i < L.partFrom.size(); i++)
            {
                const OpDraw& d = *L.draws[i];
                if (!d.lyt || !cam3d(d) || followed(i) || !L.pairP[i] || !cam3d(*L.pairP[i])) continue;
                if (!looked) { looked = true; cn = worldCam(L); co = worldCam(W); }
                if (!cn || !co) break;
                if (memcmp(cn->uf[86], d.uf[86], sizeof(float) * 28) != 0 || memcmp(co->uf[86], L.pairP[i]->uf[86], sizeof(float) * 28) != 0) continue;
                // only what lies still ON THE GROUND of the battle arena (height 0; the place of each piece: c5, c15, c25...):
                // the lights and shadows of the floor are at 0-2. The flames and splashes are at the height of the Pokémon
                // (20-120), nothing hides them, and Hydro Pump and Fire Blast looked worse this way
                static const float ground = getenv("PORTE_INTERP_CAMEFEITO_CHAO") ? (float)atof(getenv("PORTE_INTERP_CAMEFEITO_CHAO")) : 5.0f;
                static const float still = getenv("PORTE_INTERP_CAMEFEITO_MOV") ? (float)atof(getenv("PORTE_INTERP_CAMEFEITO_MOV")) : 3.0f;
                bool moved = d.regs.pipeline.num_vertices != L.pairP[i]->regs.pipeline.num_vertices;
                for (u32 k = 0; k < std::min<u32>(8, std::max<u32>(1, d.regs.pipeline.num_vertices / 6)) && !moved; k++)
                    for (int a = 0; a < 3; a++) moved |= !(std::fabs(d.uf[5 + 10 * k][a] - L.pairP[i]->uf[5 + 10 * k][a]) <= still);
                for (u32 k = 0; k < std::min<u32>(8, std::max<u32>(1, d.regs.pipeline.num_vertices / 6)) && !moved; k++)
                    moved |= !(std::fabs(d.uf[5 + 10 * k][1]) <= ground);
                if (moved) continue;
                L.partFrom[i].on = true;
                L.partFrom[i].cam = L.pairP[i];
                L.pairState[i] = 1;
                L.pairRot[i].clear();
                L.pairDiff[i].assign(1, (u16)(5 << 2));   // (as the particles above)
                sPartMark[i] = 1;
                sFxCam++;
            }
        }
        // (22/12, the Z move's burst: white splashes cut by a straight edge) the effects' pieces play an animation drawn on a
        // sheet of cells (8 in a row): the 3rd register of each piece says which cell. Mixed like a place, the picture in
        // the middle showed half of a cell and half of the next one. It changes at once; the place, the size and the fade of
        // the piece are still mixed. Only a jump from cell to cell (both on the same 1/2..1/16 grid): a texture that slides
        // is mixed as before. PORTE_INTERP_CELULA=0: the old way
        static const bool celOn = !(getenv("PORTE_INTERP_CELULA") && atoi(getenv("PORTE_INTERP_CELULA")) == 0);
        if (celOn)
            for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
            {
                const OpDraw& d = *L.draws[i];
                const u32 nv = d.regs.pipeline.num_vertices;
                if (L.pairState[i] != 1 || !L.pairP[i] || followed(i) || d.hud || nv < 6 || nv > 48 || nv % 6 != 0 ||
                    (d.progId != 0x6C0A12A3D0E34F07ull && d.progId != 0x1E3E703296BB8978ull && d.progId != 0xEC4BAF05CD1FD810ull)) continue;
                const OpDraw& p = *L.pairP[i];
                for (u32 k = 0; k < nv / 6; k++)
                {
                    const int r = 3 + 10 * (int)k;
                    const float *a = p.uf[r], *c = d.uf[r];
                    if (a[0] == c[0] && a[1] == c[1]) continue;
                    if (std::max(std::fabs(a[0] - c[0]), std::fabs(a[1] - c[1])) < 0.0624f) continue;
                    bool cell = false;
                    for (int n = 2; n <= 16 && !cell; n++)
                    {
                        cell = true;
                        for (const float v : { a[0], a[1], c[0], c[1] }) cell &= std::fabs(v * n - std::round(v * n)) < 0.004f * n;
                    }
                    if (!cell) continue;
                    auto& df = L.pairDiff[i];
                    df.erase(std::remove_if(df.begin(), df.end(), [&](u16 x) { return (x >> 2) == r; }), df.end());
                    sCells++;
                }
            }
        if (partOn)
        {
            std::unordered_map<u64, int> cnt;
            for (size_t i = 0; i < L.drawsUsed; i++)
            {
                const OpDraw& d = *L.draws[i];
                const u32 nv = d.regs.pipeline.num_vertices;
                if (nv >= 24 && nv <= 64 && !d.hud) cnt[DrawKey(d)]++;
            }
            for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
            {
                const OpDraw& d = *L.draws[i];
                const u32 nv = d.regs.pipeline.num_vertices;
                if (followed(i)) continue;
                if (nv < 24 || nv > 64 || d.hud || (L.pairState[i] != 1 && L.pairState[i] != 3)) continue;
                const auto it = cnt.find(DrawKey(d));
                if (it == cnt.end() || it->second < partMin) continue;
                // (16/12, teste do quadro do meio: as partículas dos golpes e das montarias andavam a 30 por segundo)
                // PORTE_INTERP_PARTMIX=1: a particle whose pair is CLEAR keeps being mixed - its partner is much closer
                // than any other particle of its kind in N-1 (d1 < d2 * PORTE_INTERP_PARTRAZAO, 0.5); a doubtful one
                // still steps (the streaks of 22/11 came from particles paired with another one)
                static const bool partMix = getenv("PORTE_INTERP_PARTMIX") && atoi(getenv("PORTE_INTERP_PARTMIX")) != 0;
                static const float partRazao = getenv("PORTE_INTERP_PARTRAZAO") ? (float)atof(getenv("PORTE_INTERP_PARTRAZAO")) : 0.5f;
                if (partMix && L.pairP[i])
                {
                    const float d1 = Distance(*L.pairP[i], d);
                    float d2 = std::numeric_limits<float>::infinity();
                    const auto ck = byKey.find(DrawKey(d));
                    if (ck != byKey.end())
                        for (const Cand& c : ck->second)
                            if (c.d != L.pairP[i]) d2 = std::min(d2, Distance(*c.d, d));
                    if (std::isfinite(d1) && d1 < d2 * partRazao) { sPartMixed++; continue; }
                }
                L.pairState[i] = 2; L.pairRot[i].clear(); L.pairDiff[i].clear();
                sPartMark[i] = 1;
                sParticles++;
                sSalPart++;
                // (diagnosis, 11/12) PORTE_INTERP_DIAGPART=<from s>,<to s>: the draws taken as particles
                {
                    static double pA = -1, pB = -1;
                    if (pA < 0) { pA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGPART")) sscanf(e, "%lf,%lf", &pA, &pB); }
                    const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count();
                    if (pB > 0 && el >= pA && el <= pB)
                        fprintf(stderr, "PART t=%.2f d%zu mesh %08X nv %u copias %d prog %llX tex %08X\n", el, i, d.mesh, nv, it->second,
                                (unsigned long long)d.prog, d.regs.texturing.texture0.GetPhysicalAddress());
                }
            }
        }
    }
    // (16/12, teste dos culpados) PORTE_INTERP_PASSOPROG="D75FC7F66C744A9D,A5B4C5ECB09D621C": draws of these vertex
    // shader programs are not mixed (they step in the middle) - to check whether an effect shader's mix is the fault
    {
        static std::vector<u64> passo;
        static bool lido = false;
        if (!lido)
        {
            lido = true;
            if (const char* e = getenv("PORTE_INTERP_PASSOPROG"))
                for (const char* q = e; *q;)
                {
                    char* f = nullptr;
                    const u64 v = strtoull(q, &f, 16);
                    if (f == q) break;
                    passo.push_back(v);
                    q = f;
                    while (*q == ',' || *q == ' ') q++;
                }
        }
        if (!passo.empty())
            for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
                if ((L.pairState[i] == 1 || L.pairState[i] == 3) && std::find(passo.begin(), passo.end(), L.draws[i]->prog) != passo.end())
                {
                    L.pairState[i] = 2; L.pairRot[i].clear(); L.pairDiff[i].clear();
                }
    }
    for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
    {
        const OpDraw& d = *L.draws[i];
        if (!L.pairP[i] || !PecaSo(d)) continue;
        const OpDraw& p = *L.pairP[i];
        L.pairRot[i].erase(std::remove_if(L.pairRot[i].begin(), L.pairRot[i].end(), [](const RotGroup& g) { return g.r < 86; }), L.pairRot[i].end());
        if (!PecaSo(p) || PecaDist(p, d) >= 1000.0f)   // (it has just appeared: shown as it is, never with another one's values)
        {
            L.pairP[i] = nullptr; L.pairState[i] = 0; L.pairRot[i].clear(); L.pairDiff[i].clear();
            sPecaNova++;
            continue;
        }
        auto& df = L.pairDiff[i];
        df.erase(std::remove_if(df.begin(), df.end(), [](u16 x) { return (x >> 2) < 86; }), df.end());
        for (const int r : { 1, 2, 5 })
            for (int k = 0; k < 4; k++)
                if (p.uf[r][k] != d.uf[r][k] && std::isfinite(p.uf[r][k]) && std::isfinite(d.uf[r][k])) df.push_back((u16)(r * 4 + k));
        L.pairState[i] = 1;
        sPecaMix++;
    }
    // (23/12, Shadow Ball) effect pieces in a BATCH: up to 8 in one draw, 10 registers each from c1 on (colour, size, cell of the
    // sheet, turn, place, -, -, the emitter's matrix). The general rules read them wrong: the first piece fell in the rule of the
    // texture matrices (c1-c9) and was never mixed, a round size (160) was taken for an index, and the cell of the others was
    // mixed like a place - half of one picture and half of the next, with a straight cut. Here each piece that is still the same
    // one (its place and its size say so) has its colour, size, place and emitter mixed; the cell and the turn change at once, in
    // the middle; a slot taken by another piece changes whole, in the middle. PORTE_INTERP_LOTE=0: the old way
    LeRegras();
    AplicaRegras(L);
    static const bool loteOn = !(getenv("PORTE_INTERP_LOTE") && atoi(getenv("PORTE_INTERP_LOTE")) == 0);
    // (23/12, the ball of light every Pokémon comes out of) with 3 or more textures at once the effects were all taken for a menu and
    // stayed at 30 FPS until few were left. These two shaders only draw effects: a camera that is not the identity = in the world.
    // PORTE_INTERP_LOTE_MUNDO=0: the old way; 2 (study): also the ones drawn straight in view space (the flashes of a wild one)
    static const int loteMundo = getenv("PORTE_INTERP_LOTE_MUNDO") ? atoi(getenv("PORTE_INTERP_LOTE_MUNDO")) : 2;
    const auto noMundo = [&](const OpDraw& d) {
        return d.uf[89][2] == -1.0f && d.uf[89][3] == 0.0f &&
               (loteMundo > 1 || std::fabs(d.uf[90][3]) + std::fabs(d.uf[91][3]) + std::fabs(d.uf[92][3]) > 1.0f);
    };
    // (23/12) a piece changes slot (and draw) when another one of the effect is born or dies: slot with slot mixed it with its
    // neighbour (Shadow Ball: 260 of 891). Here each one is looked for by its PLACE among all the pieces of the same effect in the
    // picture before: the nearest one both ways, clearly nearer than the next; in doubt it changes whole, in the middle. A draw that
    // lost its pair only because the number of pieces changed is mixed too. PORTE_INTERP_LOTE_LUGAR=0: slot with slot
    static const bool loteLugar = !(getenv("PORTE_INTERP_LOTE_LUGAR") && atoi(getenv("PORTE_INTERP_LOTE_LUGAR")) == 0);
    static const bool loteIrmao = !(getenv("PORTE_INTERP_LOTE_IRMAO") && atoi(getenv("PORTE_INTERP_LOTE_IRMAO")) == 0);
    if (loteOn && loteLugar)
    {
        struct Peca { const OpDraw* d; size_t di; int k; };
        static std::unordered_map<u64, std::pair<std::vector<Peca>, std::vector<Peca>>> efeitos;   // now, before
        efeitos.clear();
        const auto serve = [&](const OpDraw& d) {
            const u32 nv = d.regs.pipeline.num_vertices;
            if (d.hud || nv < 6 || nv > 48 || nv % 6 != 0) return false;
            if (!(LoteGeral() && loteMundo > 0 && d.peca) && d.progId != 0x73148629C68ED9D1ull && !(loteMundo > 0 && loteIrmao && d.progId == 0x1E3E703296BB8978ull) && !(!sRegras.empty() && RegraLote(d))) return false;
            // (test) PORTE_INTERP_LOTE_SEM=<shader>:<texture>: this effect is left out of the rule
            static const char* sem = getenv("PORTE_INTERP_LOTE_SEM");
            if (sem) { char n[40]; snprintf(n, sizeof n, "%016llX:%08X", (unsigned long long)d.progId, d.regs.texturing.texture0.GetPhysicalAddress()); if (strstr(sem, n)) return false; }
            return d.lyt ? loteMundo > 0 && noMundo(d) : Gfl2Layout(d);
        };
        const auto tipo = [](const OpDraw& d) {
            return (d.progId * 0x9E3779B97F4A7C15ull) ^ ((u64)d.regs.texturing.texture0.GetPhysicalAddress() << 20) ^
                   (u64)d.regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress() ^ ((u64)d.regs.reg_array[0x101] << 13);
        };
        for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size() && i < L.partFrom.size(); i++)
            // (one that got only its camera - the lights lying on the floor - is taken too: the camera comes with the pieces)
            if (const OpDraw& d = *L.draws[i]; serve(d) && (!L.partFrom[i].on || (LoteGeral() && std::none_of(std::begin(L.partFrom[i].d), std::end(L.partFrom[i].d), [](const OpDraw* q) { return q != nullptr; }))))
                for (u32 k = 0; k < d.regs.pipeline.num_vertices / 6; k++) efeitos[tipo(d)].first.push_back({ &d, i, (int)k });
        if (!efeitos.empty())
            for (size_t i = 0; i < W.drawsUsed; i++)
                // (the picture before may have been taken for a menu or not: only its camera matters)
                if (const OpDraw& d = *W.draws[i]; !d.hud && d.regs.pipeline.num_vertices % 6 == 0 && d.regs.pipeline.num_vertices <= 48 && noMundo(d))
                    if (const auto it = efeitos.find(tipo(d)); it != efeitos.end())
                        for (u32 k = 0; k < d.regs.pipeline.num_vertices / 6; k++) it->second.second.push_back({ &d, i, (int)k });
        const float inf = std::numeric_limits<float>::infinity();
        const auto custo = [&](const Peca& a, const Peca& b) -> float {
            const int x = 1 + 10 * a.k, y = 1 + 10 * b.k;
            float anda = 0;
            const bool matriz = !LoteGeral() || (a.d->peca & 0x700) == 0x700;   // (the others do not read c8-c10: leftovers)
            for (int c = 0; c < 3; c++) anda += std::fabs(a.d->uf[x + 4][c] - b.d->uf[y + 4][c]) + (matriz ? std::fabs(a.d->uf[x + 7 + c][3] - b.d->uf[y + 7 + c][3]) : 0.0f);
            const float s1 = std::fabs(a.d->uf[x + 1][0]), s0 = std::fabs(b.d->uf[y + 1][0]), maior = std::max(s0, s1);
            if (!(anda <= 40.0f + 0.5f * maior) || !(std::fabs(s1 - s0) <= 0.5f * maior + 4.0f)) return inf;
            // (the same one fades little by little: a faint mist paired with a thick one on the same spot drew mist that was never there)
            const float alfa = std::fabs(a.d->uf[x][3] - b.d->uf[y][3]);
            float cor = 0;
            for (int c = 0; c < 3; c++) cor += std::fabs(a.d->uf[x][c] - b.d->uf[y][c]);
            if (!(alfa <= 0.5f)) return inf;
            float gira = 0;
            if (LoteGeral() && a.d->peca)
            {
                if (a.d->uf[x + 4][3] != b.d->uf[y + 4][3]) return inf;   // (flipped another way: another piece)
                if (a.d->peca & 0x80)
                    for (int c = 0; c < 3; c++)
                        if (const float g = std::fabs(std::remainder(a.d->uf[x + 6][c] - b.d->uf[y + 6][c], 6.2831853f)); std::isfinite(g)) gira += g;
            }
            // (23/12, the Flamethrower's white flashes) a flame that stays on its spot grows and turns yellow in one picture, and the next one, just
            // born beside it, has the look it had: by the look the old one was taken by the newborn, and both were drawn one over the other. On
            // the very same spot the look counts little. PORTE_INTERP_LOTE_PARADA=0: the old way
            static const bool paradaOn = !(getenv("PORTE_INTERP_LOTE_PARADA") && atoi(getenv("PORTE_INTERP_LOTE_PARADA")) == 0);
            const float peso = paradaOn && anda <= 0.3f + 0.02f * maior ? 0.2f : 1.0f;
            return anda + peso * (2.0f * std::fabs(s1 - s0) + 40.0f * alfa + 10.0f * std::min(cor, 3.0f) + 10.0f * gira);
        };
        for (auto& [chave, g] : efeitos)
        {
            const auto& now = g.first;
            const auto& old = g.second;
            if (now.empty() || old.empty() || now.size() > 400 || old.size() > 400) continue;
            static std::vector<float> n1, n2, o1, o2;
            static std::vector<int> nb, ob;
            n1.assign(now.size(), inf); n2.assign(now.size(), inf); nb.assign(now.size(), -1);
            o1.assign(old.size(), inf); o2.assign(old.size(), inf); ob.assign(old.size(), -1);
            for (size_t a = 0; a < now.size(); a++)
                for (size_t b = 0; b < old.size(); b++)
                {
                    float c = custo(now[a], old[b]);
                    if (c == inf) continue;
                    if (now[a].k != old[b].k || L.pairP[now[a].di] != old[b].d) c += 0.05f;   // (a tie on the same spot: the same slot)
                    if (c < n1[a]) { n2[a] = n1[a]; n1[a] = c; nb[a] = (int)b; } else if (c < n2[a]) n2[a] = c;
                    if (c < o1[b]) { o2[b] = o1[b]; o1[b] = c; ob[b] = (int)a; } else if (c < o2[b]) o2[b] = c;
                }
            // the pieces of an effect are a list: a birth or a death at its ends only slides it. The slide that fits nearly all of them
            // says who is who even where they lie one over the other (the ball of light bursting: all come out of the same point).
            // Only without it (several emitters, a death in the middle) each one is looked for alone. PORTE_INTERP_LOTE_ORDEM=0: off
            static const bool ordemOn = !(getenv("PORTE_INTERP_LOTE_ORDEM") && atoi(getenv("PORTE_INTERP_LOTE_ORDEM")) == 0);
            const int nn = (int)now.size(), mm = (int)old.size();
            int desl = 0;
            float melhor = inf;
            for (int q = 0; ordemOn && q <= 32; q++)   // 0, 1, -1, 2, -2...: the smallest slide wins a tie
            {
                const int k = q & 1 ? (q + 1) / 2 : -(q / 2);
                const int de = std::max(0, -k), ate = std::min(nn, mm - k), juntas = ate - de;
                if (juntas < 1 || juntas * 2 < std::min(nn, mm)) continue;
                float soma = 0;
                int bons = 0;
                for (int a = de; a < ate; a++) if (const float c = custo(now[a], old[a + k]); c != inf) { soma += c; bons++; }
                if (bons * 10 < juntas * 9 && !(juntas >= 3 && bons == juntas - 1)) continue;   // (one that changed too much in a short list is no reason)
                soma = soma / (float)bons + 0.05f;
                if (soma < 0.9f * melhor) { melhor = soma; desl = k; }
            }
            const bool ordem = melhor != inf;
            if (ordem) sLoteOrdem++;
            // (diagnosis) PORTE_INTERP_DIAGLOTE=<from picture>,<to>: each effect: shader, texture, how it is blended, pieces now / before
            {
                static int lA = -1, lB = -1;
                if (lA < 0) { lA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGLOTE")) sscanf(e, "%d,%d", &lA, &lB); }
                if (lA > 0 && (int)L.gen >= lA && (int)L.gen <= lB)
                {
                    const OpDraw& d = *now[0].d;
                    int semPar = 0; for (int a = 0; a < nn; a++) semPar += ordem ? (a + desl < 0 || a + desl >= mm || custo(now[a], old[a + desl]) == inf) : nb[a] < 0;
                    std::string t;
                    for (int a = 0; a < std::min(nn, 3); a++)
                    {
                        const auto w = [&](const Peca& q) { const int x = 1 + 10 * q.k; char b[200]; const auto& u = q.d->uf; snprintf(b, sizeof b, "cor(%.2g %.2g %.2g %.2g) tam %.3g em(%.3g %.3g %.3g) folha(%.3g %.3g)", u[x][0], u[x][1], u[x][2], u[x][3], u[x + 1][0], u[x + 4][0], u[x + 4][1], u[x + 4][2], u[x + 2][0], u[x + 2][1]); return std::string(b); };
                        const int o = ordem ? a + desl : nb[a];
                        t += "\n      agora " + w(now[a]) + (o >= 0 && o < mm ? "\n      antes " + w(old[o]) : "\n      (nova)");
                    }
                    fprintf(stderr, "LOTE g%u prog %016llX tex %08X mistura %08X peca %X menu %d camera(%.0f %.0f %.0f) agora %d antes %d ordem %d desl %d novas %d%s\n", (u32)L.gen, (unsigned long long)d.progId, d.regs.texturing.texture0.GetPhysicalAddress(),
                            d.regs.reg_array[0x101], (unsigned)d.peca, (int)d.lyt, d.uf[90][3], d.uf[91][3], d.uf[92][3], nn, mm, (int)ordem, desl, semPar, t.c_str());
                }
            }
            for (size_t a = 0; a < now.size(); a++)
            {
                const size_t di = now[a].di;
                auto& pf = L.partFrom[di];
                if (!pf.on)
                {
                    pf.on = true;
                    if (!L.pairP[di] || !noMundo(*L.pairP[di])) L.pairP[di] = old[0].d;   // (the camera is the same for all of them)
                    pf.cam = L.pairP[di];
                    if (now[a].d->lyt) sLoteMundo++;
                    L.pairState[di] = 1;
                    L.pairRot[di].clear(); L.pairIdx[di].clear();
                    L.pairDiff[di].assign(1, (u16)(5 << 2));
                    if (di < sPartMark.size()) sPartMark[di] = 1;
                }
                if (ordem)
                {
                    const int o = (int)a + desl;
                    if (o < 0 || o >= mm) pf.nasce |= (u8)(1u << now[a].k);
                    if (o < 0 || o >= mm || custo(now[a], old[o]) == inf) { sLoteOutra++; continue; }
                    pf.d[now[a].k] = old[o].d;
                    pf.slot[now[a].k] = (u8)old[o].k;
                    sLoteMix++;
                    continue;
                }
                const int b = nb[a];
                if (b < 0) pf.nasce |= (u8)(1u << now[a].k);
                if (b < 0 || ob[b] != (int)a) { sLoteOutra++; continue; }
                const float outra = std::min(n2[a], o2[b]);
                // (the nearest one and in the same slot of the same draw: two signs that agree, no doubt left)
                const bool mesmaVaga = now[a].k == old[b].k && L.pairP[di] == old[b].d;
                if (!mesmaVaga && !(n1[a] < 0.6f * outra || outra < 1.0f)) { sLoteOutra++; continue; }
                pf.d[now[a].k] = old[b].d;
                pf.slot[now[a].k] = (u8)old[b].k;
                sLoteMix++;
            }
        }
    }
    for (size_t i = 0; loteOn && !loteLugar && i < L.drawsUsed && i < L.pairState.size(); i++)
    {
        const OpDraw& d = *L.draws[i];
        const u32 nv = d.regs.pipeline.num_vertices;
        const bool irmao = loteMundo > 0 && loteIrmao && d.progId == 0x1E3E703296BB8978ull;   // (the same registers; the swarms of it are followed above)
        if ((d.progId != 0x73148629C68ED9D1ull && !irmao && !(!sRegras.empty() && RegraLote(d))) || !L.pairP[i] || d.hud || nv < 6 || nv > 48 || nv % 6 != 0) continue;
        const OpDraw& p = *L.pairP[i];
        if (p.progId != d.progId || i >= L.partFrom.size()) continue;
        // (a batch of many textures passes for the letters of a menu: only with the world's camera, see fxCam above)
        auto& pf = L.partFrom[i];
        if (!pf.on && !Gfl2Layout(d) && !(loteMundo > 0 && d.lyt && noMundo(d) && noMundo(p))) continue;
        if (!pf.on && d.lyt) sLoteMundo++;
        if (irmao && pf.on) continue;   // (already followed piece by piece)
        // from here on by the way of the followed particles: each slot from where it was, and the camera like everything else's
        if (!pf.on) { pf.on = true; pf.cam = &p; }
        L.pairState[i] = 1;
        L.pairRot[i].clear(); L.pairIdx[i].clear();
        L.pairDiff[i].assign(1, (u16)(5 << 2));
        if (i < sPartMark.size()) sPartMark[i] = 1;
        for (u32 k = 0; k < nv / 6; k++)
        {
            const int b = 1 + 10 * (int)k;
            float anda = 0;
            for (int a = 0; a < 3; a++) anda += std::fabs(p.uf[b + 4][a] - d.uf[b + 4][a]) + std::fabs(p.uf[b + 7 + a][3] - d.uf[b + 7 + a][3]);
            const float s0 = std::fabs(p.uf[b + 1][0]), s1 = std::fabs(d.uf[b + 1][0]), maior = std::max(s0, s1);
            if (!(anda <= 40.0f + 0.5f * maior) || !(std::fabs(s1 - s0) <= 0.5f * maior + 4.0f)) { sLoteOutra++; continue; }
            pf.d[k] = &p;
            pf.slot[k] = (u8)k;
            sLoteMix++;
        }
    }
    // (23/12) the ribbons (arrows of Spirit Shackle, the Z moves): every picture a point is born at the tip and the others stay where they
    // are in the world, one place further down the list - so the number of corners changes and the draw had no pair (30 per second). Here
    // each point is the old one that lies on the very same spot, and the tip grows out of the old tip: at t = 0 the ribbon is exactly the
    // old one, at t = 1 the new one. PORTE_INTERP_FITA=0: the old way
    static const bool fitaRastro = !(getenv("PORTE_INTERP_FITA") && atoi(getenv("PORTE_INTERP_FITA")) == 0);
    if (fitaRastro)
    {
        const auto pontos = [](const OpDraw& d) { return (int)std::min<u32>(9, d.regs.pipeline.num_vertices / 2); };
        const auto irma = [](const OpDraw& a, const OpDraw& b) {
            return b.fita && !b.hud && a.progId == b.progId && a.regs.texturing.texture0.GetPhysicalAddress() == b.regs.texturing.texture0.GetPhysicalAddress() &&
                   a.regs.reg_array[0x101] == b.regs.reg_array[0x101] &&
                   a.regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress() == b.regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress();
        };
        for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size() && i < L.partFrom.size(); i++)
        {
            const OpDraw& d = *L.draws[i];
            const int n = pontos(d);
            if (!d.fita || d.hud || n < 2 || d.regs.pipeline.num_vertices > 18) continue;
            auto& pf = L.partFrom[i];
            FrameList::PartFrom q {};
            int achados = 0;
            const OpDraw* dono = nullptr;
            for (int j = 0; j < n; j++)
            {
                const float* a = d.uf[1 + 8 * j];
                float melhor = 0.05f;
                for (size_t w = 0; w < W.drawsUsed; w++)
                {
                    const OpDraw& o = *W.draws[w];
                    if (!irma(d, o)) continue;
                    for (int k = 0; k < pontos(o); k++)
                    {
                        const float* v = o.uf[1 + 8 * k];
                        // (two ribbons may cross the same spot: the half width too)
                        const float c = std::fabs(a[0] - v[0]) + std::fabs(a[1] - v[1]) + std::fabs(a[2] - v[2]) + 0.001f * std::fabs(d.uf[3 + 8 * j][3] - o.uf[3 + 8 * k][3]) +
                                        (&o == dono ? 0.0f : 0.001f);
                        if (c < melhor) { melhor = c; q.fd[j] = &o; q.fs[j] = (u8)k; }
                    }
                }
                if (q.fd[j]) { achados++; if (!dono) dono = q.fd[j]; }
            }
            if (achados == 0 || achados < n - 1) { sFitaNova++; continue; }   // (all new, or a ribbon that moves as a whole: as it is)
            for (int j = n - 2; j >= 0; j--) if (!q.fd[j] && q.fd[j + 1]) { q.fd[j] = q.fd[j + 1]; q.fs[j] = q.fs[j + 1]; }   // the tip: out of the old tip
            if (!q.fd[n - 1]) { q.fd[n - 1] = q.fd[n - 2]; q.fs[n - 1] = q.fs[n - 2]; }
            pf = q;
            pf.on = pf.fita = true;
            pf.cam = dono;
            L.pairP[i] = dono;
            L.pairState[i] = 1;
            L.pairRot[i].clear(); L.pairIdx[i].clear();
            L.pairDiff[i].assign(1, (u16)(1 << 2));
            if (i < sPartMark.size()) sPartMark[i] = 1;
            sFitaMix++;
        }
    }
    // (diagnosis, 23/12, coop test) PORTE_COOP_DIAG=<from picture>,<to>: the 3D draws whose first bone moved in the world since the picture
    // before: where it is in the world and as the camera sees it, how many bones moved
    {
        static int cA = -1, cB = -1;
        if (cA < 0) { cA = 0; if (const char* e = getenv("PORTE_COOP_DIAG")) sscanf(e, "%d,%d", &cA, &cB); }
        if (cA > 0 && (int)L.gen >= cA && (int)L.gen <= cB)
            for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
            {
                const OpDraw& d = *L.draws[i];
                if (d.hud || !Gfl2Layout(d) || !L.pairP[i]) continue;
                const OpDraw& p = *L.pairP[i];
                int nb = 0;
                for (int r = 10; r <= 82; r += 3)
                    nb += std::fabs(d.uf[r][3] - p.uf[r][3]) + std::fabs(d.uf[r + 1][3] - p.uf[r + 1][3]) + std::fabs(d.uf[r + 2][3] - p.uf[r + 2][3]) > 0.01f;
                if (!nb) continue;
                float v[3];
                for (int k = 0; k < 3; k++) v[k] = d.uf[90 + k][0] * d.uf[10][3] + d.uf[90 + k][1] * d.uf[11][3] + d.uf[90 + k][2] * d.uf[12][3] + d.uf[90 + k][3];
                fprintf(stderr, "COOP g%u d%zu mesh %08X nv %u prog %016llX tex %08X alvo %08X ossos %d mundo (%.1f %.1f %.1f) <- (%.1f %.1f %.1f) tela (%.1f %.1f %.1f)\n", (u32)L.gen, i, d.mesh, (u32)d.regs.pipeline.num_vertices, (unsigned long long)d.progId,
                        d.regs.texturing.texture0.GetPhysicalAddress(), d.regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(), nb, d.uf[10][3], d.uf[11][3], d.uf[12][3], p.uf[10][3], p.uf[11][3], p.uf[12][3], v[0], v[1], v[2]);
            }
    }
    // (diagnosis, 23/12) PORTE_INTERP_DIAGMALHA=<mesh, hex>,<from picture>,<to>: for the draws of this mesh, the registers outside the bones
    // (c0-c9, c86-c95) that change, * = mixed; the bones only counted; the hardware registers that differ
    {
        static unsigned mm = 0; static int mA = -1, mB = -1;
        if (mA < 0) { mA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGMALHA")) sscanf(e, "%x,%d,%d", &mm, &mA, &mB); }
        if (mm && (int)L.gen >= mA && (int)L.gen <= mB)
            for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
            {
                const OpDraw& d = *L.draws[i];
                if (d.mesh != mm) continue;
                const OpDraw* p = L.pairP[i];
                std::string t;
                char x[96];
                if (p)
                {
                    for (int r = 0; r < 96; r++) for (int k = 0; k < 4; k++)
                    {
                        if ((r >= 16 && r < 86) || p->uf[r][k] == d.uf[r][k]) continue;
                        const bool mi = std::find(L.pairDiff[i].begin(), L.pairDiff[i].end(), (u16)(r * 4 + k)) != L.pairDiff[i].end();
                        snprintf(x, sizeof x, " %sc%d.%c:%.4g>%.4g", mi ? "*" : "", r, "xyzw"[k], p->uf[r][k], d.uf[r][k]);
                        t += x;
                    }
                    for (u32 r = 0; r < 0x300; r++) if (p->regs.reg_array[r] != d.regs.reg_array[r]) { snprintf(x, sizeof x, " r%X:%08X>%08X", r, p->regs.reg_array[r], d.regs.reg_array[r]); t += x; }
                }
                fprintf(stderr, "MALHA g%u com g%u d%zu nv %u st%d prog %llX tex %08X rot %zu dif %zu:%s\n", (u32)L.gen, (u32)W.gen, i, (u32)d.regs.pipeline.num_vertices, (int)L.pairState[i], (unsigned long long)d.prog,
                        d.regs.texturing.texture0.GetPhysicalAddress(), L.pairRot[i].size(), L.pairDiff[i].size(), t.c_str());
            }
    }
    // (diagnosis, 22/12) PORTE_INTERP_DIAGPAR=<from s>,<to s>: every effect draw (the quads mesh) with its partner's number in the
    // picture before, the texture, and the values that differ (row.component old>new)
    {
        static double lA = -1, lB = -1;
        if (lA < 0) { lA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGPAR")) sscanf(e, "%lf,%lf", &lA, &lB); }
        const double el = lB > 0 ? std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count() : 0;
        if (lB > 0 && el >= lA && el <= lB)
            for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
            {
                const OpDraw& d = *L.draws[i];
                const u32 nv = d.regs.pipeline.num_vertices;
                if (nv > 600 || i < 90) continue;
                int j = -1;
                for (size_t k = 0; k < W.drawsUsed; k++) if (W.draws[k].get() == L.pairP[i]) j = (int)k;
                std::string s;
                if (L.pairP[i])
                    for (int r = 0; r < 86 && s.size() < 420; r++)
                        for (int k = 0; k < 4; k++)
                            if (d.uf[r][k] != L.pairP[i]->uf[r][k]) { char b[64]; snprintf(b, sizeof(b), " %d.%c %.3f>%.3f", r, "xyzw"[k], L.pairP[i]->uf[r][k], d.uf[r][k]); s += b; }
                fprintf(stderr, "PAR t=%.3f g%llu d%zu<-%d st%d part%d hud%d gfl%d prog %llX mesh %08X nv%u tex %08X blend %08X |%s\n", el, (unsigned long long)L.gen, i, j, (int)L.pairState[i],
                        i < sPartMark.size() ? (int)sPartMark[i] : 0, (int)d.hud, (int)Gfl2Layout(d), (unsigned long long)d.progId, d.mesh, nv, d.regs.texturing.texture0.GetPhysicalAddress(),
                        (unsigned)d.regs.reg_array[0x101], s.c_str());
            }
    }
    // (diagnosis, 23/12) PORTE_INTERP_DIAGTEXTO=<from s>,<to s>: every draw of the game's layout shader (texts, menus) that is MIXED:
    // which rule let it (3D = taken for a model), what is mixed, and what changed but was left out
    {
        static double xA = -1, xB = -1;
        if (xA < 0) { xA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGTEXTO")) sscanf(e, "%lf,%lf", &xA, &xB); }
        const double el = xB > 0 ? std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count() : 0;
        if (xB > 0 && el >= xA && el <= xB)
            for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
            {
                const OpDraw& d = *L.draws[i];
                if (d.progId != 0xD58F8760B84B96C8ull || !L.pairP[i] || (L.pairState[i] != 1 && L.pairState[i] != 3)) continue;
                const OpDraw& q = *L.pairP[i];
                std::string m, f;
                char t[80];
                bool uv = false, idx = false, fuv = false;
                for (int r = 0; r < 85; r++)
                    for (int k = 0; k < 4; k++)
                    {
                        if (q.uf[r][k] == d.uf[r][k]) continue;
                        bool mist = std::find(L.pairDiff[i].begin(), L.pairDiff[i].end(), (u16)(r * 4 + k)) != L.pairDiff[i].end();
                        for (const RotGroup& g : L.pairRot[i]) mist |= r >= g.r && r < g.r + 3;
                        snprintf(t, sizeof(t), " c%d.%c %.4g>%.4g", r, "xyzw"[k], q.uf[r][k], d.uf[r][k]);
                        if (mist) { m += t; uv |= r >= 58; idx |= r < 32; } else { f += t; fuv |= r >= 58 || r < 32; }
                    }
                if (m.empty()) continue;
                fprintf(stderr, "TEXTO t=%.3f g%llu d%zu %s hud%d nv%u tex %08X%s%s%s | mistura%s | fora%s\n", el, (unsigned long long)L.gen, i, Gfl2Layout(d) ? "3D" : "2D", (int)d.hud,
                        (u32)d.regs.pipeline.num_vertices, d.regs.texturing.texture0.GetPhysicalAddress(), uv ? " UV" : "", idx ? " INDICE" : "", fuv ? " LETRA_NOVA" : "",
                        m.substr(0, 260).c_str(), f.substr(0, 160).c_str());
            }
    }
    // (diagnosis, 23/12) PORTE_INTERP_DIAGCOR=<from s>,<to s>: for the 2D / fading draws, what changes from the picture before: registers
    // (number old>new), uniforms, fixed attributes - where a fade lives
    {
        static double cA = -1, cB = -1;
        if (cA < 0) { cA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGCOR")) sscanf(e, "%lf,%lf", &cA, &cB); }
        const double el = cB > 0 ? std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count() : 0;
        if (cB > 0 && el >= cA && el <= cB)
            for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
            {
                const OpDraw& d = *L.draws[i];
                const OpDraw* q = L.pairP[i];
                int n = 0;
                if (!q) for (size_t k = 0; k < W.drawsUsed; k++) if (DrawKey(*W.draws[k]) == DrawKey(d)) { q = W.draws[k].get(); n++; }
                std::string s;
                char t[96];
                if (q)
                {
                    for (u32 r = 0; r < 0x200 && s.size() < 500; r++)
                        if (q->regs.reg_array[r] != d.regs.reg_array[r]) { snprintf(t, sizeof(t), " r%X %08X>%08X", r, q->regs.reg_array[r], d.regs.reg_array[r]); s += t; }
                    for (int r = 0; r < 96 && s.size() < 700 && (d.hud || d.regs.pipeline.num_vertices <= 96); r++)
                        for (int k = 0; k < 4; k++) if (q->uf[r][k] != d.uf[r][k]) { snprintf(t, sizeof(t), " c%d.%c %.3f>%.3f", r, "xyzw"[k], q->uf[r][k], d.uf[r][k]); s += t; }
                }
                if (q)
                {
                    for (int r = 0; r < 16; r++)
                        for (int k = 0; k < 4; k++)
                            if (const float x = q->fixedAttr[r][k].ToFloat32(), y = d.fixedAttr[r][k].ToFloat32(); x != y && d.hud) { snprintf(t, sizeof(t), " a%d.%c %.3f>%.3f", r, "xyzw"[k], x, y); s = t + s; }
                    if (q->memHash != d.memHash) s = " MEM" + s;
                }
                if (s.empty() && q) continue;
                fprintf(stderr, "COR t=%.3f g%llu d%zu/%zu hud%d st%d%s nv%u prog %08X tex %08X blend %08X%s\n", el, (unsigned long long)L.gen, i, L.drawsUsed, (int)d.hud, (int)L.pairState[i],
                        q ? n > 1 ? " varios" : n ? " semPar" : "" : " NOVO", (u32)d.regs.pipeline.num_vertices, (u32)(d.progId >> 32), d.regs.texturing.texture0.GetPhysicalAddress(),
                        (u32)d.regs.reg_array[0x101], s.c_str());
            }
    }
    CheckCut(L);
    // (diagnosis) PORTE_INTERP_DIAGNAOMIX=a,b: in the pictures a..b, every draw of the top picture that is NOT mixed (st 0 =
    // no partner, 2 = shown as it is) and, for a mixed one, how many of its values change
    {
        static int nA = -1, nB = -1;
        if (nA < 0) { nA = 0; if (const char* e = getenv("PORTE_INTERP_DIAGNAOMIX")) sscanf(e, "%d,%d", &nA, &nB); }
        if (nA > 0 && (int)L.gen >= nA && (int)L.gen <= nB)
            for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
            {
                const OpDraw& d = *L.draws[i];
                fprintf(stderr, "NM g%u d%zu st%d mesh %08X nv %u prog %llX tex %08X hud %d gfl2 %d part %d par %d dif %zu rot %zu c5 (%.0f %.0f %.0f)\n", (u32)L.gen, i, (int)L.pairState[i],
                        d.mesh, (u32)d.regs.pipeline.num_vertices, (unsigned long long)d.prog, d.regs.texturing.texture0.GetPhysicalAddress(), (int)d.hud, (int)Gfl2Layout(d),
                        i < sPartMark.size() ? (int)sPartMark[i] : 0, (int)(L.pairP[i] != nullptr), L.pairDiff[i].size(), L.pairRot[i].size(), d.uf[5][0], d.uf[5][1], d.uf[5][2]);
            }
    }
    Caixa(L, W);
    // (diagnosis) PORTE_INTERP_DUMPU=a,b: for the pictures a..b, the first 3D draws and their pairs
    static int dumpA = -1, dumpB = -1;
    if (dumpA < 0)
    {
        dumpA = 0;
        if (const char* e = getenv("PORTE_INTERP_DUMPU")) { dumpA = atoi(e); if (const char* c = strchr(e, ',')) dumpB = atoi(c + 1); }
    }
    if (dumpA > 0 && (int)L.gen >= dumpA && (int)L.gen <= dumpB)
    {
        int shown = 0;
        for (size_t i = 0; i < L.drawsUsed; i++)
        {
            const OpDraw& d = *L.draws[i];
            if (d.hud) continue;
            // summary of every 3D draw: rotation groups, the biggest turn (smallest quaternion dot), biggest move
            float minDot = 1.0f, maxMove = 0.0f;
            for (const RotGroup& g : L.pairRot[i])
            {
                minDot = std::min(minDot, std::fabs(g.q0[0] * g.q1[0] + g.q0[1] * g.q1[1] + g.q0[2] * g.q1[2] + g.q0[3] * g.q1[3]));
                for (int k = 0; k < 3; k++) maxMove = std::max(maxMove, std::fabs(g.t1[k] - g.t0[k]));
            }
            fprintf(stderr, "RESUMO g%u d%zu mesh %08X v%u est %d grupos %zu diffs %zu menor_dot %.3f maior_mov %.1f sig %.1f %.1f %.1f\n", (u32)L.gen, i, d.mesh,
                    (u32)d.regs.pipeline.num_vertices, (int)L.pairState[i], L.pairRot[i].size(), L.pairDiff[i].size(), minDot, maxMove, d.sig[0], d.sig[1], d.sig[2]);
            if (shown >= 3) continue;
            shown++;
            const OpDraw* q = L.pairP[i];
            fprintf(stderr, "DUMP g%u d%zu prog %llX mesh %08X v%u gfl2 %d par %s estado %d\n", L.gen, i, (unsigned long long)d.prog, d.mesh,
                    (u32)d.regs.pipeline.num_vertices, (int)Gfl2Layout(d), q ? "sim" : "não", (int)L.pairState[i]);
            for (int r : { 86, 87, 88, 89, 90, 91, 92, 10, 11, 12 })
                fprintf(stderr, "   c%d %9.4f %9.4f %9.4f %9.4f | ant %9.4f %9.4f %9.4f %9.4f\n", r, d.uf[r][0], d.uf[r][1], d.uf[r][2], d.uf[r][3],
                        q ? q->uf[r][0] : 0.f, q ? q->uf[r][1] : 0.f, q ? q->uf[r][2] : 0.f, q ? q->uf[r][3] : 0.f);
        }
    }
}

// a camera cut: the typical (median) turn of the placing matrix (c10-c12) of all the 3D draws is over 30 degrees
// in one game frame -> nothing is mixed (the in-between pictures would sweep through the cut)
static void MarkLayout(FrameList& L)
{
    static const bool off = getenv("PORTE_INTERP_SEMLYT") != nullptr;   // (test) the old classification
    // many small draws of one mesh with at least 3 different textures (each letter / panel its own): layout. Grass or
    // trees drawn many times repeat the SAME texture and stay 3D
    // (02/12, revisão do Astra) the count and up to 3 different textures over ALL the draws of the mesh: the old list kept
    // only the first 64, so the same picture drawn in another order could be classified differently
    struct TexSeen { int n = 0, nd = 0; u32 t[3] = {}; };
    static std::unordered_map<u32, TexSeen> texOf;
    texOf.clear();
    for (size_t i = 0; i < L.drawsUsed; i++)
    {
        const OpDraw& d = *L.draws[i];
        if (d.regs.pipeline.num_vertices > 96) continue;
        TexSeen& v = texOf[d.mesh];
        const u32 tex = d.regs.texturing.texture0.GetPhysicalAddress();
        v.n++;
        if (v.nd < 3 && std::find(v.t, v.t + v.nd, tex) == v.t + v.nd) v.t[v.nd++] = tex;
    }
    static std::unordered_map<u32, bool> isLyt;
    isLyt.clear();
    for (auto& [m, v] : texOf)
    {
        if (v.n < 6) continue;
        isLyt[m] = v.nd >= 3;
    }
    for (size_t i = 0; i < L.drawsUsed; i++)
    {
        OpDraw& d = *L.draws[i];
        auto it = isLyt.find(d.mesh);
        d.lyt = !off && d.regs.pipeline.num_vertices <= 96 && it != isLyt.end() && it->second;
    }
}

static void CheckCut(FrameList& L)
{
    // (02/12, revisão do Astra) PORTE_INTERP_CORTE_ANTIGO=1: the old rules (particles vote as a 90-degree turn; under 4
    // draws the camera itself is not checked)
    static const bool oldCut = getenv("PORTE_INTERP_CORTE_ANTIGO") != nullptr;
    static std::vector<float> dots;
    dots.clear();
    for (size_t i = 0; i < L.drawsUsed; i++)
    {
        if (L.pairState[i] == 0) continue;
        // (02/12) a particle is stepped by choice, not because it turned: it says nothing about the camera
        if (!oldCut && i < sPartMark.size() && sPartMark[i]) continue;
        const OpDraw& d = *L.draws[i];
        if (!Gfl2Layout(d)) continue;
        float dot = 1.0f;
        if (L.pairState[i] == 2) dot = 0.0f;
        else
            for (const RotGroup& g : L.pairRot[i])
                if (g.r == 10)
                    dot = g.q0[0] * g.q1[0] + g.q0[1] * g.q1[1] + g.q0[2] * g.q1[2] + g.q0[3] * g.q1[3];
        dots.push_back(dot);
    }
    if (oldCut && dots.size() < 4) return;
    bool cut = false;
    // (02/12) the vote needs 4 draws; with fewer, the camera itself (c90-c92, below) is still checked
    if (dots.size() >= 4)
    {
        std::nth_element(dots.begin(), dots.begin() + dots.size() / 2, dots.end());
        cut = dots[dots.size() / 2] < 0.966f;   // cos(15): the half-angle of 30 degrees
    }
    // (20/11 noite) cutscene cuts that keep the direction: the camera jumps to another place or another zoom (the
    // opening: wide shot of the corridor -> close-up of Lillie). Turning alone did not see them, and the in-between
    // pictures zoomed and slid from one shot to the other ("tremedeira" in the opening and the 3D cutscenes).
    // Also a cut: the projection's scale (c86 x, c87 y) changing more than 8% in one game frame, or the placing
    // translation (c10-c12, view space) jumping more than 35% of its distance - medians over the 3D draws
    if (!cut)
    {
        static std::vector<float> zooms, moves;
        zooms.clear();
        moves.clear();
        for (size_t i = 0; i < L.drawsUsed; i++)
        {
            if (L.pairState[i] == 0 || !L.pairP[i]) continue;
            const OpDraw& d = *L.draws[i];
            const OpDraw& p = *L.pairP[i];
            if (!Gfl2Layout(d) || !Gfl2Layout(p)) continue;
            // (the projection may come turned - the 3DS screen is sideways: c86 = (0, sy, ..), c87 = (sx, 0, ..) -
            // the length of each row is the scale either way)
            const float zx0 = std::hypot(p.uf[86][0], p.uf[86][1]), zx1 = std::hypot(d.uf[86][0], d.uf[86][1]);
            const float zy0 = std::hypot(p.uf[87][0], p.uf[87][1]), zy1 = std::hypot(d.uf[87][0], d.uf[87][1]);
            if (zx0 > 1e-6f && zx1 > 1e-6f && zy0 > 1e-6f && zy1 > 1e-6f)
                zooms.push_back(std::max(std::fabs(std::log(zx1 / zx0)), std::fabs(std::log(zy1 / zy0))));
            float d0 = 0, dd = 0;
            for (int k = 0; k < 3; k++)
            {
                const float a0 = p.uf[10 + k][3], a1 = d.uf[10 + k][3];
                if (!std::isfinite(a0) || !std::isfinite(a1)) { d0 = -1; break; }
                d0 += a0 * a0;
                dd += (a1 - a0) * (a1 - a0);
            }
            if (d0 >= 0) moves.push_back(std::sqrt(dd) / std::max(std::sqrt(d0), 1.0f));
        }
        auto median = [](std::vector<float>& v) { std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; };
        if (zooms.size() >= 4 && median(zooms) > 0.077f) { cut = true; sCutZoom++; }   // ln(1.08)
        else if (moves.size() >= 4 && median(moves) > 0.35f) { cut = true; sCutJump++; }
    }
    // the camera itself (gfl2: c90-c92 = rotation | translation, the same for every draw): a cut turns it more
    // than ~30 degrees, or moves it far more than it has been moving (the opening: 16 units a frame, the cuts
    // 670 / 6174 / 11667 - the scene's own matrices are identity, the old checks could not see them)
    {
        static float camSpeed = 0;   // typical movement of the camera per game frame (smoothed)
        static float lastJump = 0;   // the camera movement of the frame before
        // (23/12) the same picture may be paired more than once (the A/B/C test): each time with the memory from BEFORE it - else the
        // second time its own jump was "the camera already moving fast" and the cut went through. In the game: once each, no change
        static u64 genVisto = 0;
        static float velAntes = 0, saltoAntes = 0;
        if (L.gen == genVisto) { camSpeed = velAntes; lastJump = saltoAntes; }
        else { genVisto = L.gen; velAntes = camSpeed; saltoAntes = lastJump; }
        const bool vizinhas = L.gen == L.pairedWithGen + 1;   // (two steps apart: the step before holds this same jump)
        const OpDraw* cd = nullptr;
        const OpDraw* cp = nullptr;
        for (size_t i = 0; i < L.drawsUsed && !cd; i++)
            if (L.pairState[i] != 0 && L.pairP[i] && Gfl2Layout(*L.draws[i]) && Gfl2Layout(*L.pairP[i])) { cd = L.draws[i].get(); cp = L.pairP[i]; }
        if (cd)
        {
            float tr = 0, jump2 = 0;
            bool ok = true;
            for (int r = 90; r <= 92; r++)
            {
                for (int k = 0; k < 4; k++) if (!std::isfinite(cd->uf[r][k]) || !std::isfinite(cp->uf[r][k])) ok = false;
                tr += cd->uf[r][0] * cp->uf[r][0] + cd->uf[r][1] * cp->uf[r][1] + cd->uf[r][2] * cp->uf[r][2];
                jump2 += (cd->uf[r][3] - cp->uf[r][3]) * (cd->uf[r][3] - cp->uf[r][3]);
            }
            if (ok)
            {
                const float jump = std::sqrt(jump2);
                if (!cut && tr < 2.73f) { cut = true; sCutCamRot++; }                                   // 1 + 2 cos(30)
                // (a jump like the one of the frame before is the camera moving fast, not a cut)
                else if (!cut && jump > 100.0f && jump > 8.0f * std::max(camSpeed, 2.0f) && !(vizinhas && lastJump > 0.4f * jump && lastJump < 2.5f * jump))
                { cut = true; sCutCamJump++; }
                if (!cut) camSpeed = camSpeed * 0.8f + jump * 0.2f;
                lastJump = jump;
            }
        }
    }
    // (23/12, the healing at every Pokémon Center: the nurse stretched between two cameras) a SMALL cut, from a camera standing still: a
    // real one speeds up little by little, it never goes from nothing to 8 degrees, or to 12% of the distance, in one picture. How much
    // the view turned / moved to get to each picture is kept, and asked for the picture this one is paired with. The view is in the
    // models' own matrices (c10-c12, medians) or in the camera's (c90-c92). PORTE_INTERP_CORTE_PARADO=0: off
    {
        static const bool paradoOn = !(getenv("PORTE_INTERP_CORTE_PARADO") && atoi(getenv("PORTE_INTERP_CORTE_PARADO")) == 0);
        struct Vista { u64 gen = 0; float gira = 0, anda = 0; };
        static Vista hist[8];
        static std::vector<float> giros, passos;
        giros.clear();
        passos.clear();
        float camGira = 0, camAnda = 0;
        bool cam = false;
        const auto graus = [](const float (*a)[4], const float (*b)[4], float& g) {   // the turn between two rotations (any scale)
            float tr = 0, na = 0, nb = 0;
            for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) { tr += a[r][k] * b[r][k]; na += a[r][k] * a[r][k]; nb += b[r][k] * b[r][k]; }
            if (!(na > 1e-9f) || !(nb > 1e-9f) || !std::isfinite(tr)) return false;
            g = std::acos(std::clamp((3.0f * tr / std::sqrt(na * nb) - 1.0f) / 2.0f, -1.0f, 1.0f)) * 57.29578f;
            return true;
        };
        for (size_t i = 0; paradoOn && i < L.drawsUsed; i++)
        {
            if (L.pairState[i] == 0 || !L.pairP[i]) continue;
            const OpDraw& d = *L.draws[i];
            const OpDraw& p = *L.pairP[i];
            if (d.peca || d.fita || d.regs.pipeline.num_vertices <= 96 || !Gfl2Layout(d) || !Gfl2Layout(p)) continue;
            float g = 0, dd = 0, d0 = 0;
            if (!cam && graus(&p.uf[90], &d.uf[90], g))
            {
                cam = true;
                camGira = g;
                for (int k = 0; k < 3; k++) camAnda += (d.uf[90 + k][3] - p.uf[90 + k][3]) * (d.uf[90 + k][3] - p.uf[90 + k][3]);
                camAnda = std::sqrt(camAnda);
            }
            if (!graus(&p.uf[10], &d.uf[10], g)) continue;
            for (int k = 0; k < 3; k++) { const float a0 = p.uf[10 + k][3], a1 = d.uf[10 + k][3]; d0 += a0 * a0; dd += (a1 - a0) * (a1 - a0); }
            if (!std::isfinite(dd) || !std::isfinite(d0)) continue;
            giros.push_back(g);
            passos.push_back(std::sqrt(dd) / std::max(std::sqrt(d0), 1.0f));
        }
        if (giros.size() >= 6)
        {
            const auto meio = [](std::vector<float>& v) { std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; };
            const float gira = std::max(meio(giros), camGira), passo = meio(passos), anda = std::max(passo, camAnda / 300.0f);
            for (const Vista& v : hist)
                if (!cut && v.gen == L.pairedWithGen && v.gen && v.gira < 0.5f && v.anda < 0.01f && (gira > 8.0f || passo > 0.12f)) {
                    cut = true;
                    sCutParado++;
                    if (getenv("PORTE_DIAGCORTE")) fprintf(stderr, "CORTEPARADO g%llu girou %.1f passo %.0f%% antes %.2f %.3f objetos %zu\n", (unsigned long long)L.gen, gira, passo * 100, v.gira, v.anda, giros.size());
                }
            hist[L.gen & 7] = { L.gen, gira, anda };
        }
    }
    if (!cut) return;
    sCamCuts++;
    for (size_t i = 0; i < L.drawsUsed; i++)
        if (L.pairState[i] == 1 || L.pairState[i] == 3) { L.pairState[i] = 2; L.pairRot[i].clear(); L.pairDiff[i].clear(); sSalCorte++; }
}

// the uniforms draw i of L gets at t (mixed with its previous version in "with"; with == nullptr: as recorded)
static long sAbcForce = -1;   // (16/12, B1 culpados) this draw of the picture keeps its own values (not mixed) - test only
static void MixUniforms(const FrameList& L, const FrameList* with, float t, size_t i, Pica::Uniforms& out, bool count)
{
    const OpDraw& d = *L.draws[i];
    out = d.uni;
    if ((long)i == sAbcForce) return;
    if (!with || i >= L.pairState.size()) return;
    const u8 st = L.pairState[i];
    if (st == 1 && i < L.partFrom.size() && L.partFrom[i].on)   // (21/12) effect particles: each one from where IT was
    {
        const auto& pf = L.partFrom[i];
        const auto mix = [&](int r, const OpDraw& p, int pr) {
            for (int k = 0; k < 4; k++)
            {
                const float a = p.uf[pr][k], b = d.uf[r][k];
                if (a != b && std::isfinite(a) && std::isfinite(b)) out.f[r][k] = Pica::f24::FromFloat32(a + (b - a) * t);
            }
        };
        if (pf.fita)
        {
            for (int j = 0; j < 9; j++)
                if (pf.fd[j]) for (int o = 0; o < 8; o++) mix(1 + 8 * j + o, *pf.fd[j], 1 + 8 * pf.fs[j] + o);
            mix(80, *pf.cam, 80);   // the colour of the whole ribbon
            for (int k = 0; k < 4; k++)   // the slide of its two textures
            {
                const float a = pf.cam->uf[77][k], b = d.uf[77][k];
                float m = b - a;
                if (!std::isfinite(m)) continue;
                if (std::fabs(m) > 0.5f) m -= std::round(m);
                if (m != 0 && std::fabs(m) <= 0.25f) out.f[77][k] = Pica::f24::FromFloat32(b - m * (1.0f - t));
            }
        }
        const bool geral = LoteGeral() && d.peca;
        // (23/12) a piece just born was drawn whole from the start, over the ones it comes to replace: more light than in either real picture.
        // Its transparency comes up with the time (only where the transparency is what draws it). PORTE_INTERP_LOTE_NASCE=0: the old way
        static const bool nasceOn = !(getenv("PORTE_INTERP_LOTE_NASCE") && atoi(getenv("PORTE_INTERP_LOTE_NASCE")) == 0);
        if (nasceOn && pf.nasce && (d.regs.reg_array[0x101] >> 16 & 15) == 6)
            for (int s = 0; s < 8; s++)
                if (pf.nasce >> s & 1) if (const float a = d.uf[1 + 10 * s][3]; std::isfinite(a)) out.f[1 + 10 * s][3] = Pica::f24::FromFloat32(a * t);
        for (int s = 0; s < 8 && geral; s++)
            if (pf.d[s])
            {
                const OpDraw& p = *pf.d[s];
                const int x = 1 + 10 * s, y = 1 + 10 * pf.slot[s];
                const auto poe = [&](int o, int k, float v) { if (std::isfinite(v)) out.f[x + o][k] = Pica::f24::FromFloat32(v); };
                const auto reta = [&](int o, int k) { const float a = p.uf[y + o][k], b = d.uf[x + o][k]; if (a != b) poe(o, k, a + (b - a) * t); };
                for (int k = 0; k < 4; k++) reta(0, k);
                reta(1, 0); reta(1, 1);
                const float volta = d.uf[81][1] > 6.0f && d.uf[81][1] < 6.6f ? d.uf[81][1] : 6.2831853f;
                const auto angulo = [&](int o, int k) {   // the short way round
                    const float a = p.uf[y + o][k], b = d.uf[x + o][k];
                    if (a == b || !std::isfinite(a) || !std::isfinite(b) || std::fabs(b - a) > 1000.0f) return;
                    const float g = std::remainder(b - a, volta);
                    if (std::fabs(g) < 0.45f * volta) poe(o, k, a + g * t);
                    else if (t < 0.5f) poe(o, k, a);
                };
                angulo(1, 2); angulo(1, 3);
                if (d.peca & 0x80) for (int k = 0; k < 3; k++) angulo(6, k);
                for (const int o : { 2, 3 })   // the place in the textures: a slide is mixed, another cell of the sheet changes in the middle
                {
                    const float *a = p.uf[y + o], *b = d.uf[x + o];
                    float m[2] = { b[0] - a[0], b[1] - a[1] };
                    bool desliza = true;
                    for (int k = 0; k < 2 && desliza; k++)
                    {
                        const float zoom = std::min(std::fabs(a[2 + k]), std::fabs(b[2 + k])), tam = zoom * std::fabs(d.uf[83][(o - 2) * 2 + k]);
                        if (std::fabs(m[k]) > 0.5f) m[k] -= std::round(m[k]);   // (round the edge of the texture: the same place)
                        desliza = std::fabs(m[k]) <= 0.25f * tam && std::fabs(b[2 + k] - a[2 + k]) <= 0.25f * zoom;   // (not finite = false)
                    }
                    if (desliza)
                        for (int k = 0; k < 2; k++) { if (m[k] != 0) poe(o, k, b[k] - m[k] * (1.0f - t)); reta(o, 2 + k); }
                    else if (t < 0.5f)
                        for (int k = 0; k < 4; k++) out.f[x + o][k] = p.uni.f[y + o][k];
                }
                for (int k = 0; k < 3; k++) reta(4, k);
                if (d.peca & 0x40) for (int k = 0; k < 3; k++) reta(5, k);
                for (const int o : { 7, 8, 9 })
                    if (d.peca >> (1 + o) & 1) for (int k = 0; k < 4; k++) reta(o, k);
            }
        for (int s = 0; s < 8 && !geral; s++)
            if (pf.d[s])
            {
                for (const int o : { 0, 1, 4, 5, 7, 8, 9 })   // (the texture cell changes at once; +3 and +6 are not used)
                    mix(1 + 10 * s + o, *pf.d[s], 1 + 10 * pf.slot[s] + o);
                if (t < 0.5f)   // (23/12) ...in the middle, not at the start: until then the cell and the turn it had
                    for (const int o : { 2, 3 })
                        for (int k = 0; k < 4; k++) out.f[1 + 10 * s + o][k] = pf.d[s]->uni.f[1 + 10 * pf.slot[s] + o][k];
            }
        if (pf.cam)   // the camera, as the other draws get it
        {
            for (int r = 85; r <= 89; r++) mix(r, *pf.cam, r);
            RotGroup g {};
            if (memcmp(pf.cam->uf[90], d.uf[90], sizeof(float) * 12) != 0)
            {
                if (ToRot(&pf.cam->uf[90], g.q0, g.s0) && ToRot(&d.uf[90], g.q1, g.s1))
                {
                    if (g.q0[0] * g.q1[0] + g.q0[1] * g.q1[1] + g.q0[2] * g.q1[2] + g.q0[3] * g.q1[3] < 0) for (float& c : g.q1) c = -c;
                    for (int a = 0; a < 3; a++) { g.t0[a] = pf.cam->uf[90 + a][3]; g.t1[a] = d.uf[90 + a][3]; }
                    float m[3][4];
                    MixRot(g, t, m);
                    for (int a = 0; a < 3; a++)
                        for (int k = 0; k < 4; k++) out.f[90 + a][k] = Pica::f24::FromFloat32(m[a][k]);
                }
                else for (int r = 90; r <= 92; r++) mix(r, *pf.cam, r);
            }
        }
        if (count) sMixed++;
        return;
    }
    // (22/11) paired with a draw of ANOTHER shader program (the Charizard flight's flash: the character's light effect
    // switches program): the same uniform registers mean other things there - never mix / step with it, current values only.
    // PORTE_INTERP_OUTROPROG=1: the old way
    static const bool otherProgOk = getenv("PORTE_INTERP_OUTROPROG") != nullptr;
    if (!otherProgOk && L.pairP[i] && L.pairP[i]->progK != d.progK && L.pairP[i]->progId != d.progId) { if (count) sOtherProg++; return; }
    // (22/11) the self-check's ladder (AutoCheck): 1 = this draw changes at once in the middle
    const u8 av = (&L == sCur && i < sAvMask.size()) ? sAvMask[i] : 0;
    // (22/11) what is NOT mixed in a paired 3D draw (a bone that jumped, a frozen row, a draw shown as it is, a cut) keeps
    // the OLD value until the middle and then the new one - before it jumped to the new value at once, so t = 0 never
    // matched the real N-1 there and the self-check dropped the whole picture to 30 (the explosion, Z moves). It changes
    // just as abruptly (half a period later), and next to bones that are mixed the tear is half as big. Menus / 2D keep
    // the new value (their pair may be another letter). PORTE_INTERP_PASSOBASE=0: the old way
    static const bool stepBase = !(getenv("PORTE_INTERP_PASSOBASE") && atoi(getenv("PORTE_INTERP_PASSOBASE")) == 0);
    if (stepBase && t < 0.5f && (st == 1 || st == 2 || st == 3) && L.pairP[i] && Gfl2Layout(d) && Gfl2Layout(*L.pairP[i]))
    {
        out = L.pairP[i]->uni;
        // indices go with the tables / registers, which are the current picture's: always the current value (an old
        // index with the new light tables made the character black in the first half of the flash)
        if (i < L.pairIdx.size())
            for (const u16 c : L.pairIdx[i]) out.f[c >> 2][c & 3] = d.uni.f[c >> 2][c & 3];
        if (st == 2) return;
    }
    if (av == 1 && st == 2 && L.pairP[i]) { if (t < 0.5f) out = L.pairP[i]->uni; return; }
    if (st == 1 || st == 3)
    {
        const OpDraw& p = *L.pairP[i];
        const float step = t < 0.5f ? 0.0f : 1.0f;   // (state 3: the pose changes at once, in the middle)
        const bool stp = st == 3 || av == 1;
        for (const u16 c : L.pairDiff[i])
        {
            const int r = c >> 2, k = c & 3;
            const float tt = stp && r < 86 ? step : t;
            // (02/12) a texture scroll across the edge (see ScrollWraps): the short way, kept inside 0..1
            if (k == 3 && r >= 1 && r <= 9 && ScrollWraps(p.uf[r][k], d.uf[r][k]) && Gfl2Layout(d) && AllRepeat(d.regs))
            {
                const float dv = d.uf[r][k] - p.uf[r][k];
                float v = p.uf[r][k] + (dv - std::round(dv)) * tt;
                v -= std::floor(v);
                out.f[r][k] = Pica::f24::FromFloat32(v);
                continue;
            }
            out.f[r][k] = Pica::f24::FromFloat32(p.uf[r][k] + (d.uf[r][k] - p.uf[r][k]) * tt);
        }
        for (const RotGroup& g : L.pairRot[i])
        {
            float m[3][4];
            MixRot(g, (stp && g.r < 86) || g.step ? step : t, m);
            for (int a = 0; a < 3; a++)
                for (int k = 0; k < 4; k++) out.f[g.r + a][k] = Pica::f24::FromFloat32(m[a][k]);
        }
        if (count) { sRotMixed += L.pairRot[i].size(); sMixed++; }
    }
    else if (count && st == 2) sJumps++;
    else if (count && !d.hud) sUnpaired++;
}

// marks dirty only the registers that differ (the rasterizer re-syncs just those): much cheaper than all
static void MarkChanged(Pica::PicaCore& pica, const Pica::RegsInternal& from, const Pica::RegsInternal& to)
{
    for (u32 i = 0; i < Pica::RegsInternal::NUM_REGS; i++)
        if (from.reg_array[i] != to.reg_array[i]) pica.dirty_regs.Set(i);
}

// redraws L; with "with", the uniforms of each paired draw are mixed: with + (L - with) * t
// memo: 0 = normal, 1 = first redraw of this picture (notes the texture lookups), 2 = reuses them
// Modo foto (Jogo > Modo foto): the last picture is redrawn with a free camera - the game's camera (c90-c92) of every
// gfl2 draw is multiplied by sPhoto.view, the projection's x / y rows (c86 / c87) by sPhoto.zoom, and the interface draws
// can be left out
static Photo sPhoto;
static void PhotoUniforms(const OpDraw& d, Pica::Uniforms& u)
{
    if (!Gfl2Layout(d)) return;
    float V[3][4], N[3][4];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) V[i][j] = u.f[90 + i][j].ToFloat32();
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++)
        {
            float v = 0;
            for (int k = 0; k < 3; k++) v += sPhoto.view[i][k] * V[k][j];
            N[i][j] = v + (j == 3 ? sPhoto.view[i][3] : 0.0f);
        }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) u.f[90 + i][j] = Pica::f24::FromFloat32(N[i][j]);
    if (sPhoto.zoom != 1.0f)
        for (int r = 86; r <= 87; r++)
            for (int k = 0; k < 4; k++) u.f[r][k] = Pica::f24::FromFloat32(u.f[r][k].ToFloat32() * sPhoto.zoom);
}

static void Replay(VideoCore::RasterizerInterface* inner, FrameList& L, const FrameList* with, float t, int memo = 0)
{
    const unsigned long long porteSkips0 = Common::g_porte_async_skips;   // (22/11) skips made by OUR redraws (not the game's)
    sReplayBad = false;
    const auto t0 = std::chrono::steady_clock::now();
    const u64 porteMixed0 = sMixed, porteJumps0 = sJumps;
    auto& pica = Core::System::GetInstance().GPU().PicaCore();
    auto& vs = pica.vs_setup;
    // estado atual (o do jogo): volta no fim
    static Pica::RegsInternal saveRegs;
    static Pica::Uniforms saveUni;
    static Pica::ProgramCode saveProg;
    static Pica::SwizzleData saveSwz;
    static TableSnap saveTables;
    saveRegs = pica.regs.internal;
    saveUni = vs.uniforms;
    saveProg = vs.GetProgramCode();
    saveSwz = vs.GetSwizzleData();
    const u32 saveProgSize = vs.GetBiggestProgramSize(), saveSwzSize = vs.GetBiggestSwizzleSize();
    const u64 saveProgHash = vs.GetProgramCodeHash(), saveSwzHash = vs.GetSwizzleDataHash();
    const u32 saveEntry = vs.entry_point;
    const Pica::AttributeBuffer saveFixed = pica.input_default_attributes;
    TakeTables(saveTables, pica);
    size_t applied = (size_t)-1;

    if (with) EnsurePairs(L, *with);

    const Pica::RegsInternal* last = &saveRegs;   // what the rasterizer last saw
    sReplaying = true; Common::g_porte_repetindo = true;
    Vulkan::g_porte_memo_mode = sNoMemo ? 0 : memo;
    for (const Op& op : L.ops)
    {
        switch (op.type)
        {
        case OP_FILL:
            if (&L == sCur && !sFrozen.empty() && FrozenFill(op.fill.GetStartAddress(), op.fill.GetEndAddress())) break;   // (02/12) frozen pass
            // (02/12, Astra 5ª nº 1) refused: the game's own path would have used the CPU blitter - this redraw is not faithful
            if (!inner->AccelerateFill(op.fill)) sReplayBad = true;
            break;
        case OP_TEXCOPY: if (!inner->AccelerateTextureCopy(op.copy)) sReplayBad = true; break;
        case OP_DT: if (!inner->AccelerateDisplayTransfer(op.copy)) sReplayBad = true; break;   // intermediate copy (effects)
        case OP_SWDRAW:   // (22/11) a CPU draw: its registers and finished triangles, as they were
        {
            const SwDraw& w = *L.sws[op.draw];
            pica.regs.internal = w.regs;
            if (w.tables != applied) { PutTables(*L.snaps[w.tables], pica); applied = w.tables; }
            MarkChanged(pica, *last, w.regs);
            last = &w.regs;
            for (size_t k = 0; k + 2 < w.verts.size(); k += 3) inner->AddTriangle(w.verts[k], w.verts[k + 1], w.verts[k + 2]);
            inner->DrawTriangles();
            sSwReplayed++;
            break;
        }
        case OP_DRAW:
        {
            const OpDraw& d = *L.draws[op.draw];
            if (sPhoto.on && sPhoto.hideHud && d.hud) break;   // (modo foto: no interface)
            // (test, 11/12) PORTE_INTERP_PULAR_TEX=<hex>: the mixed redraws leave out the draws reading that texture (which
            // draw is a sliding shadow?)
            {
                static const u32 skipTex = getenv("PORTE_INTERP_PULAR_TEX") ? (u32)strtoul(getenv("PORTE_INTERP_PULAR_TEX"), nullptr, 16) : 0;
                if (skipTex && with && d.regs.texturing.texture0.GetPhysicalAddress() == skipTex) break;
            }
            if (with && t < 0.5f && &L == sCur && op.draw < sAvMask.size() && sAvMask[op.draw] == 2) break;   // (lista automática: a new draw appears in the middle)
            if (&L == sCur && !sFrozen.empty() && FrozenTarget(d.regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress())) break;   // (02/12) frozen pass
            pica.regs.internal = d.regs;
            MixUniforms(L, with, t, op.draw, vs.uniforms, true);
            if (sPhoto.on) PhotoUniforms(d, vs.uniforms);
            if (sTest == 2 && !d.hud)
                for (int r = 86; r <= 87; r++)   // afasta a câmera: encolhe x/y da projeção
                    for (int k = 0; k < 4; k++)
                        vs.uniforms.f[r][k] = Pica::f24::FromFloat32(d.uni.f[r][k].ToFloat32() * 0.6f);
            if (d.tables != applied) { PutTables(*L.snaps[d.tables], pica); applied = d.tables; }
            pica.input_default_attributes = d.fixedAttr;
            if (vs.GetProgramCodeHash() != d.prog)
            {
                const ProgCopy& pc = *sProgs[d.prog];
                vs.UpdateProgramCode(pc.code, pc.size);
            }
            if (vs.GetSwizzleDataHash() != d.swz)
            {
                const SwzCopy& sc = *sSwzs[d.swz];
                vs.UpdateSwizzleData(sc.data, sc.size);
            }
            vs.entry_point = d.entry;
            vs.uniforms_dirty = true;
            MarkChanged(pica, *last, d.regs);   // only what differs from the previous draw is synced again
            last = &d.regs;
            {
                const auto ti = std::chrono::steady_clock::now();
                Vulkan::g_porte_memo_idx = (u32)op.draw;
                Vulkan::PorteSetDrawIdx((int)op.draw);
                if (!inner->AccelerateDrawBatch(d.indexed)) sRefused++;
                sInnerMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ti).count();
            }
            sReplayedDraws++;
            break;
        }
        }
    }
    sReplaying = false; Common::g_porte_repetindo = false;
    sReplaySkips += Common::g_porte_async_skips - porteSkips0;
    Vulkan::g_porte_memo_mode = 0;
    Vulkan::PorteSetDrawIdx(-1);

    pica.regs.internal = saveRegs;
    vs.uniforms = saveUni;
    if (vs.GetProgramCodeHash() != saveProgHash) vs.UpdateProgramCode(saveProg, saveProgSize);
    if (vs.GetSwizzleDataHash() != saveSwzHash) vs.UpdateSwizzleData(saveSwz, saveSwzSize);
    vs.entry_point = saveEntry;
    vs.uniforms_dirty = true;
    if (applied != (size_t)-1) PutTables(saveTables, pica);
    pica.input_default_attributes = saveFixed;
    MarkChanged(pica, *last, saveRegs);
    sReplays++;
    const double porteMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    sReplayMs += porteMs;
    PorteLog::ReplayHook(t, porteMs, (int)(sMixed - porteMixed0), (int)(sJumps - porteJumps0));
}

#include "coop_fantasma.h"   // (23/12, test: a friend's character in the map; off unless PORTE_COOP is set)

class Recorder : public VideoCore::RasterizerInterface
{
public:
    VideoCore::RasterizerInterface* innerPtr = nullptr;
    bool inTriangles = false;

    // the renderer is recreated when a state is loaded: always forward to the current one
    VideoCore::RasterizerInterface* Inner()
    {
        VideoCore::RasterizerInterface* real = Core::System::GetInstance().GPU().Renderer().Rasterizer();
        static unsigned long long lastGen = Core::g_porte_load_gen;   // (a state load: a new renderer, maybe at the old address)
        if (real != innerPtr || Core::g_porte_load_gen != lastGen)
        {
            lastGen = Core::g_porte_load_gen;
            innerPtr = real;
            for (auto& L : sLists) L.Clear();
            sNewPicture = false;
            sRestore = nullptr;
            sDraws.clear();
            sIndex = 0;
        }
        return innerPtr;
    }

    void AddTriangle(const Pica::OutputVertex& v0, const Pica::OutputVertex& v1, const Pica::OutputVertex& v2) override
    {
        inTriangles = true;
        if (!sReplaying && (sTest || sInterp))
        {
            if (swPending.size() < 3 * 65536) { swPending.push_back(v0); swPending.push_back(v1); swPending.push_back(v2); }
            else swOverflow = true;   // (02/12) more than the recording holds: a redraw would miss some
        }
        Inner()->AddTriangle(v0, v1, v2);
    }
    void DrawTriangles() override
    {
        if (inTriangles && !sReplaying)
        {
            if (sStartAt >= 0) RecordForFile(false);
            sSkippedSw++;   // desenho pela CPU
            static const bool swOff = getenv("PORTE_INTERP_SEMCPU") != nullptr;   // (test) the old way: the picture is unsafe
            if (swOverflow) sSwOverflow++;
            if ((sTest || sInterp) && !swOff && !swPending.empty() && !swOverflow)
            {
                // kept as finished triangles, redrawn as they are (see SwDraw)
                auto& pica = Core::System::GetInstance().GPU().PicaCore();
                FrameList& L = *sBuild;
                if (L.swsUsed == L.sws.size()) L.sws.push_back(std::make_unique<SwDraw>());
                SwDraw& w = *L.sws[L.swsUsed];
                w.regs = pica.regs.internal;
                w.verts.swap(swPending);
                if (L.snapsUsed == 0 || !SameTables(*L.snaps[L.snapsUsed - 1], pica))
                {
                    if (L.snapsUsed == L.snaps.size()) L.snaps.push_back(std::make_unique<TableSnap>());
                    TakeTables(*L.snaps[L.snapsUsed++], pica);
                }
                w.tables = L.snapsUsed - 1;
                Op op{ OP_SWDRAW };
                op.draw = L.swsUsed++;
                L.ops.push_back(op);
            }
            else sBuild->unsafe = true;   // the in-between picture would miss it (flicker): not mixed
        }
        swPending.clear();
        swOverflow = false;
        inTriangles = false;
        Inner()->DrawTriangles();
    }
    std::vector<Pica::OutputVertex> swPending;   // (22/11) triangles of the CPU draw being made
    bool swOverflow = false;                      // (02/12) the CPU draw had more triangles than recorded: the picture is unsafe
    bool AccelerateDrawBatch(bool is_indexed) override
    {
        VideoCore::RasterizerInterface* in = Inner();
        const bool keep = !sReplaying && (sTest || sInterp);
        if (!sReplaying)
        {
            if (sStartAt >= 0) RecordForFile(true);
            if (keep) RecordDraw(is_indexed);
        }
        const bool ok = in->AccelerateDrawBatch(is_indexed);
        static const bool swOff = getenv("PORTE_INTERP_SEMCPU") != nullptr;
        if (!ok && keep && !sBuild->ops.empty() && sBuild->ops.back().type == OP_DRAW)
        {
            sBuild->ops.pop_back();   // o Azahar recusou (vai pela CPU): fora da lista - its triangles come as OP_SWDRAW
            sBuild->drawsUsed--;
            if (swOff) sBuild->unsafe = true;
        }
        // a geometry shader draw the GPU took: its state (the geometry shader) is not recorded
        if (ok && keep && Core::System::GetInstance().GPU().PicaCore().regs.internal.pipeline.use_gs == Pica::PipelineRegs::UseGS::Yes) sBuild->unsafe = true;
        if (ok && keep && sInterp && Coop::Ligado()) Coop::Depois(in);
        return ok;
    }
    bool AccelerateFill(const Pica::MemoryFillConfig& c) override
    {
        VideoCore::RasterizerInterface* in = Inner();
        if ((sTest || sInterp) && !sReplaying) { Op op{ OP_FILL }; op.fill = c; sBuild->ops.push_back(op); }
        return in->AccelerateFill(c);
    }
    bool AccelerateTextureCopy(const Pica::DisplayTransferConfig& c) override
    {
        VideoCore::RasterizerInterface* in = Inner();
        if (sInterp && !sReplaying && Coop::Ligado() && Coop::HoraDaCopia(c)) Coop::Aprende();
        if ((sTest || sInterp) && !sReplaying) { Op op{ OP_TEXCOPY }; op.copy = c; sBuild->ops.push_back(op); }
        return in->AccelerateTextureCopy(c);
    }
    bool AccelerateDisplayTransfer(const Pica::DisplayTransferConfig& c) override
    {
        VideoCore::RasterizerInterface* in = Inner();
        if (sInterp && !sReplaying && Coop::Ligado() && Coop::HoraDaCopia(c)) Coop::Aprende();
        static int logLeft = getenv("PORTE_INTERP_LOGDT") ? atoi(getenv("PORTE_INTERP_LOGDT")) : 0;
        if (logLeft > 0 && !sReplaying)
        {
            logLeft--;
            int nd = 0, n3 = 0, nf = 0, nc = 0;
            u32 color = 0;
            for (const Op& op : sBuild->ops)
            {
                if (op.type == OP_DRAW) { nd++; if (!sBuild->draws[op.draw]->hud) n3++; color = sBuild->draws[op.draw]->regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(); }
                else if (op.type == OP_FILL) nf++;
                else nc++;
            }
            const auto& fb = Core::System::GetInstance().GPU().PicaCore().regs.framebuffer_config;
            fprintf(stderr, "DT %08X(%ux%u) -> %08X(%ux%u) | trecho: %d desenhos (%d 3D), %d limpezas, %d cópias, alvo %08X | tela cima %08X/%08X ativo %u, baixo %08X/%08X ativo %u\n",
                    c.GetPhysicalInputAddress(), (u32)c.input_width, (u32)c.input_height, c.GetPhysicalOutputAddress(),
                    (u32)c.output_width, (u32)c.output_height, nd, n3, nf, nc, color, (u32)fb[0].address_left1, (u32)fb[0].address_left2,
                    (u32)fb[0].active_fb, (u32)fb[1].address_left1, (u32)fb[1].address_left2, (u32)fb[1].active_fb);
        }
        if ((sTest || sInterp) && !sReplaying)
        {
            // a picture ends when it is copied to a screen (LCD framebuffer); copies to anywhere else are
            // steps inside it (effect textures) and are redone with it
            const u32 out = c.GetPhysicalOutputAddress();
            const auto& fbc = Core::System::GetInstance().GPU().PicaCore().regs.framebuffer_config;
            const bool topLcd = out == fbc[0].address_left1 || out == fbc[0].address_left2;
            const bool botLcd = out == fbc[1].address_left1 || out == fbc[1].address_left2;
            if (!topLcd && !botLcd)
            {
                Op op{ OP_DT };
                op.copy = c;
                sBuild->ops.push_back(op);
                return in->AccelerateDisplayTransfer(c);
            }
            if (topLcd && WholePicture(*sBuild))
            {
                if (sTest) Replay(in, *sBuild, nullptr, 1.0f);   // etapa C: o render target sai da reexecução
                if (sInterp)
                {
                    // keep it: N-1 <- N <- this one
                    sBuild->dt = c;
                    sBuild->valid = true;
                    sBuild->gen = ++sGenCounter;
                    MarkLayout(*sBuild);
                    if (AbcOn())
                    {
                        FrameList* old = sPrev2;   // (02/12) A/B/C test: N-2 is kept too
                        sPrev2 = sPrev;
                        sPrev = sCur;
                        sCur = sBuild;
                        sBuild = old;
                    }
                    else
                    {
                        FrameList* old = sPrev;
                        sPrev = sCur;
                        sCur = sBuild;
                        sBuild = old;
                    }
                    sNewPicture = true;
                }
            }
            else sSkippedSeg++;
            sBuild->Clear();
        }
        return in->AccelerateDisplayTransfer(c);
    }
    void FlushAll() override { Inner()->FlushAll(); }
    void FlushRegion(PAddr a, u32 s) override { Inner()->FlushRegion(a, s); }
    void InvalidateRegion(PAddr a, u32 s) override { Inner()->InvalidateRegion(a, s); }
    void FlushAndInvalidateRegion(PAddr a, u32 s) override { Inner()->FlushAndInvalidateRegion(a, s); }
    void ClearAll(bool flush) override { Inner()->ClearAll(flush); }
    void LoadDefaultDiskResources(const std::atomic_bool& stop, const VideoCore::DiskResourceLoadCallback& cb) override
    {
        Inner()->LoadDefaultDiskResources(stop, cb);
    }
    void SwitchDiskResources(u64 title_id) override { Inner()->SwitchDiskResources(title_id); }
};

static Recorder sRecorder;

// ---------------------------------------------------------------- etapa D: o quadro do meio no VBlank
static u32 TopScreenAddress()
{
    const auto& fb = Core::System::GetInstance().GPU().PicaCore().regs.framebuffer_config[0];
    return fb.active_fb == 0 ? fb.address_left1 : fb.address_left2;
}

// PORTE_INTERP_FOTOS=<s>,<n>: from <s> seconds on, a picture of each of the next <n> VBlanks
// (<dados>/vb_<k>.raw: w, h, RGBA) - to check the in-between pictures one by one
static std::vector<u8> sShotBuf;
static int sShotsLeft = -1, sShotK = 0;
static bool sShotAsked = false, sShotDone = false;
static double sShotAt = 0;
static void ShotBefore()
{
    if (sShotsLeft < 0)
    {
        sShotsLeft = 0;
        if (const char* f = getenv("PORTE_INTERP_FOTOS"))
        {
            sShotAt = atof(f);
            if (const char* c = strchr(f, ',')) sShotsLeft = atoi(c + 1);
        }
    }
    if (sShotsLeft <= 0) return;
    if (std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count() < sShotAt) return;
    const auto layout = Layout::DefaultFrameLayout(400, 480, false, false);
    sShotBuf.assign(400 * 480 * 4, 0);
    sShotDone = false;
    sShotAsked = true;
    Core::System::GetInstance().GPU().Renderer().RequestScreenshot(sShotBuf.data(), [](bool) { sShotDone = true; }, layout);
}
static void ShotAfter()
{
    if (!sShotAsked) return;
    sShotAsked = false;
    sShotsLeft--;
    const std::string p = PorteDataDir() + "vb_" + std::to_string(++sShotK) + (sExtraShownThis ? "_meio" : "_real") + ".raw";
    if (FILE* f = fopen(p.c_str(), "wb"))
    {
        const u32 wh[2] = { 400, 480 };
        fwrite(wh, 4, 2, f);
        fwrite(sShotBuf.data(), 1, sShotBuf.size(), f);
        fclose(f);
    }
    if (!sShotDone) fprintf(stderr, "interp: foto %d sem resposta do renderizador na hora\n", sShotK);
}

// PORTE_INTERP_SEQ=<s>,<n>: from <s> seconds on, every timed picture (above 60) is saved as it is sent to the
// presenter: <dados>/seq_<k>.raw = header (w, h, format, stride, gen, kind) + t + showAt + the LCD framebuffer
// bytes (downloaded the normal way: FlushRegion, like a CPU read of VRAM). kind: 1 = mixed, 2 = real
static int sSeqLeft = -1, sSeqK = 0;
static u32 sLastGap = 0;   // VBlanks between the last two game pictures
static double sSeqAt = 0;
static void SeqShot(VideoCore::RasterizerInterface* in, u32 addr, float t, double showAt, u32 kind)
{
    if (sSeqLeft < 0)
    {
        sSeqLeft = 0;
        if (const char* f = getenv("PORTE_INTERP_SEQ"))
        {
            sSeqAt = atof(f);
            if (const char* c = strchr(f, ',')) sSeqLeft = atoi(c + 1);
        }
    }
    if (sSeqLeft <= 0) return;
    if (std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count() < sSeqAt) return;
    sSeqLeft--;
    const auto& fb = Core::System::GetInstance().GPU().PicaCore().regs.framebuffer_config[0];
    const u32 w = fb.width, h = fb.height, stride = fb.stride, size = stride * h;
    in->FlushRegion(addr, size);
    const u8* p = Core::System::GetInstance().Memory().GetPhysicalPointer(addr);
    if (!p) return;
    const std::string path = PorteDataDir() + "seq_" + std::to_string(++sSeqK) + ".raw";
    if (FILE* f = fopen(path.c_str(), "wb"))
    {
        const u32 hd[6] = { w, h, (u32)fb.color_format.Value(), stride, (u32)sCur->gen, kind | (sLastGap << 8) };
        fwrite(hd, 4, 6, f);
        fwrite(&t, 4, 1, f);
        fwrite(&showAt, 8, 1, f);
        fwrite(p, 1, size, f);
        fclose(f);
    }
}

// (20/11 noite) the game's real speed, measured like the "%" (emulated VBlanks per second of real time, every 0.5 s).
// The budget used the time between game pictures WITHOUT the single hitches - and at 3x resolution the speed was
// lost exactly in those hitches (the game waiting for the GPU behind the extra pictures): it never saw them, the
// game ran at ~96%. Now: below 98% the FPS is cut (20%, down to 90); still slow for 1.5 s at 90 -> the light 60 FPS
// mode (the in-between picture at the VBlank: 99.9% at 3x) for 20 s, doubling at each failed try (up to 2 min);
// with room (above 99.3%) it climbs back, +30 FPS a second
static double sSpeed = 1.0;
static bool sLow60 = false;
static double sHoldUntil = 0, sLowUntil = 0, sLowBack = 8;
static VideoCore::RasterizerInterface* sGraceFor = nullptr;
static double sGraceUntil = 0;   // after a new renderer (start, restart, state load): shaders and loading, not us
static void SpeedWatch()
{
    if (sTargetFps <= 60 || !sInterp) return;
    static double t0 = 0;
    static long long sys0 = 0;
    static int bad = 0, lowBad = 0;
    const double now = NowS();
    // (20/11 noite) the speed from the core's own clock - the same number the "%" on screen shows. Counting VBlank
    // callbacks said ~100% while the core's time (and the screen) said ~87% at 3x with the PC busy: the budget
    // never reacted
    const long long sys = (long long)Core::System::GetInstance().CoreTiming().GetGlobalTimeUs().count();
    if (t0 == 0 || now - t0 > 2.0 || sys < sys0) { t0 = now; sys0 = sys; return; }   // (after a pause / a state load: start again)
    if (now - t0 < 0.5) return;
    sSpeed = (double)(sys - sys0) / 1e6 / (now - t0);
    t0 = now;
    sys0 = sys;
    if (sBudget <= 0) sBudget = sTargetFps;
    if (!sAutoBudget) { sBudget = sTargetFps; sLow60 = false; bad = 0; return; }   // (Gráficos > Ajuste automático do FPS: off)
    if (now < sGraceUntil) { bad = 0; return; }
    // far below (loading an area, a scene change, a stall): slow with or without the extra pictures - not a reason
    // to cut (it put the light mode on for 20-40 s after loadings)
    // (only the first 2 s: a slowness that lasts longer counts like any other)
    static int veryLow = 0;
    if (sSpeed < 0.85 && ++veryLow <= 4) { bad = 0; return; }
    if (sSpeed >= 0.85) veryLow = 0;
    if (sSpeed < 0.98)
    {
        bad++;
        // only a LASTING lag (1.5 s) is acted on: single dips happen with or without the extra pictures, and
        // cutting for them only lowered the FPS (2x: 183 -> 114 FPS for the same speed)
        if (bad < 3) return;
        sHoldUntil = now + 3.0;
        if (sLow60)
        {
            // light mode and still slow: it is not the extra pictures (loading an area, compiling shaders) -
            // no reason to stay at 60: back to 90 and forget this try
            if (++lowBad >= 2) { sLow60 = false; sBudget = 90; sLowBack = 8; lowBad = 0; bad = 0; }
            return;
        }
        if (sBudget > 90.5)
        {
            // (12/12, Astra) baixar até a cadência de fato cair: com a grade do monitor, 200 -> 170 seguia pedindo 200 imagens
            const double antes = CadenceFps(sBudget);
            do sBudget = std::max(90.0, sBudget * 0.85);
            while (sBudget > 90.5 && CadenceFps(sBudget) > antes * 0.97);
            bad = 0;
        }
        else if (bad >= 6)
        {
            sLow60 = true;
            sLowUntil = now + sLowBack;
            sLowBack = std::min(60.0, sLowBack * 2);
            fprintf(stderr, "interp: velocidade %.0f%% mesmo a 90 FPS: modo leve (60) por %.0f s\n", sSpeed * 100, sLowUntil - now);
        }
        return;
    }
    bad = 0;
    lowBad = 0;
    if (sSpeed > 0.993 && now >= sHoldUntil)
    {
        if (sLow60)
        {
            if (now >= sLowUntil) { sLow60 = false; sBudget = 90; sHoldUntil = now + 3.0; }
        }
        else
        {
            // (12/12, Astra: histerese) uma subida que aumenta a cadência de fato em mais de 15% (ex.: livre 144 -> monitor
            // 200) só depois de 10 s sem corte - senão 144 <-> 200 a cada poucos segundos
            const double nb = std::min((double)sTargetFps, sBudget + 30.0);
            if (!(CadenceFps(nb) > CadenceFps(sBudget) * 1.15 && now - sHoldUntil < 10.0)) sBudget = nb;
            if (sBudget >= sTargetFps && now - sHoldUntil > 30) sLowBack = 8;   // (steady at the target: forget the failures)
        }
    }
}

static u64 sAt60 = 0;
static u64 sAsyncDropped = 0;
static u64 sOffscreenDropped = 0;
static u64 sFxDropped = 0;   // (22/11) pairs not mixed: a new model drawn into an off-screen effect buffer   // (22/11) pairs not mixed: a draw into an off-screen buffer the picture never clears   // (22/11) pairs / pictures dropped: a draw skipped while its shader compiled
static void BeforeSwap()
{
    sExtraShownThis = false;
    sVbCount++;
    SpeedWatch();
    // the game already draws one picture per VBlank (battle, opening): nothing to put in between
    static bool lastHadPicture = false;
    const bool hasPicture = sNewPicture;
    if (hasPicture && lastHadPicture)
    {
        sNewPicture = false;
        sAt60++;
    }
    lastHadPicture = hasPicture;
    BeforeSwapMix();
    ShotBefore();
}

// (22/11) AUTOVERIFICAÇÃO (estudo/plano_interpolacao_geral.md, Princípio 1): the in-between picture at t = 0 must be the
// real picture N-1. Every <n> pairs (PORTE_INTERP_AUTOVERIF=<n>, 0 = off; default 1 = every pair) N's list is redrawn with the
// uniforms at t = 0 into the OTHER framebuffer (the one with N-1, that the game overwrites with N+1 anyway) and
// compared, at the native size (240x400, the same at 2x or 5x), with what was there. Too different -> this pair shows
// only the real picture (30 FPS, never a wrong picture) and every pair is checked until two in a row are fine again.
// Each fall goes to the log (stderr -> log avançado): when, how much, where on the screen, the game picture.
static int sAvEvery = -1, sAvCount = 0, sAvGood = 0, sAvBlock = 16;
static double sAvLimit = 0.02;
static bool sAvFalling = false;
static double sAvFallAt = 0;
static u64 sAvNoSample = 0;   // (02/12) checks whose picture could not be read
static u64 sAvChecks = 0, sAvFails = 0, sAvNoOther = 0, sAvPairs30 = 0, sAvFallPairs = 0;
static double sAvMs = 0, sAvWorst = 0;
static std::vector<u8> sAvRef, sAvMix;
static bool AvRead(VideoCore::RasterizerInterface* in, u32 addr, u32 size, std::vector<u8>& out)
{
    in->FlushRegion(addr, size);
    const u8* p = Core::System::GetInstance().Memory().GetPhysicalPointer(addr);
    if (!p) return false;
    out.assign(p, p + size);
    return true;
}
static inline void AvPixel(const u8* p, u32 fmt, int& r, int& g, int& b)
{
    switch (fmt)
    {
    case 0: r = p[3]; g = p[2]; b = p[1]; break;   // RGBA8 (stored ABGR)
    case 1: r = p[2]; g = p[1]; b = p[0]; break;   // RGB8 (stored BGR)
    case 2: { const u32 v = p[0] | (p[1] << 8); r = ((v >> 11) & 31) << 3; g = ((v >> 5) & 63) << 2; b = (v & 31) << 3; break; }
    case 3: { const u32 v = p[0] | (p[1] << 8); r = ((v >> 11) & 31) << 3; g = ((v >> 6) & 31) << 3; b = ((v >> 1) & 31) << 3; break; }
    default: { const u32 v = p[0] | (p[1] << 8); r = ((v >> 12) & 15) << 4; g = ((v >> 8) & 15) << 4; b = ((v >> 4) & 15) << 4; break; }
    }
}
// fraction of the 8x8 blocks whose mean difference (per channel) is above sAvBlock; the box of those blocks
static double AvCompare(const u8* a, const u8* b, u32 w, u32 h, u32 stride, u32 fmt, int box[4])
{
    const u32 bpp = fmt == 0 ? 4 : fmt == 1 ? 3 : 2;
    const u32 bw = w / 8, bh = h / 8;
    int bad = 0;
    box[0] = box[1] = 1 << 30; box[2] = box[3] = -1;
    for (u32 by = 0; by < bh; by++)
        for (u32 bx = 0; bx < bw; bx++)
        {
            int sum = 0;
            for (u32 y = by * 8; y < by * 8 + 8; y++)
            {
                const u8* pa = a + y * stride + bx * 8 * bpp;
                const u8* pb = b + y * stride + bx * 8 * bpp;
                for (u32 x = 0; x < 8; x++, pa += bpp, pb += bpp)
                {
                    int r1, g1, b1, r2, g2, b2;
                    AvPixel(pa, fmt, r1, g1, b1);
                    AvPixel(pb, fmt, r2, g2, b2);
                    sum += std::abs(r1 - r2) + std::abs(g1 - g2) + std::abs(b1 - b2);
                }
            }
            if (sum > sAvBlock * 64 * 3)
            {
                bad++;
                box[0] = std::min(box[0], (int)bx * 8); box[1] = std::min(box[1], (int)by * 8);
                box[2] = std::max(box[2], (int)bx * 8 + 8); box[3] = std::max(box[3], (int)by * 8 + 8);
            }
        }
    return bw && bh ? (double)bad / (bw * bh) : 0.0;
}
// true: the in-between pictures of this pair may be made; false: show only the real picture
// (22/11, tarde) ESCADA DE MODOS: a failed check no longer drops the whole picture to 30 at once. Each pair is checked in
// the mode it will be drawn with, trying the gentlest first:
//   0 = everything as usual
//   1 = draws that are NEW in N (no partner in N-1: an effect, particles appearing - the explosion) appear in the middle
//   2 = also every draw that changes steps in the middle (old values, then new); the camera still mixes (the screen still
//       turns smoothly)
//   (none matches) = the real picture only (30 FPS), as before
// A pair starts at the mode of the last one and always tries one step gentler first, so it comes back by itself. A draw
// that is "new" only because it was not paired (it would blink if hidden) fails the check in mode 1 - never used then.
// PORTE_INTERP_ESCADA=0: off (straight to 30 as before)
static int sAvMode = 0, sAvLadder = -1;
static u64 sAvModePairs[3] = { 0, 0, 0 };
static bool AvCandidate(const FrameList& L, size_t i, u8& kind)
{
    if (i >= L.pairState.size()) return false;
    const OpDraw& d = *L.draws[i];
    const u8 st = L.pairState[i];
    if (st == 1 && (!L.pairDiff[i].empty() || !L.pairRot[i].empty())) { kind = 1; return true; }
    if (st == 2 && L.pairP[i]) { kind = 1; return true; }
    if (st == 0 && !d.hud && !L.pairP[i]) { kind = 2; return true; }
    return false;
}
static void AvBuildMode(int mode)
{
    const FrameList& L = *sCur;
    sAvMask.assign(L.drawsUsed, 0);
    sAvAnySkip = false;
    if (mode <= 0) return;
    for (size_t i = 0; i < L.drawsUsed; i++)
    {
        u8 k = 0;
        if (!AvCandidate(L, i, k)) continue;
        if (k == 2) { sAvMask[i] = 2; sAvAnySkip = true; }
        else if (mode >= 2) sAvMask[i] = 1;
    }
}
// (02/12, Astra 5ª nº 1) a copy into a framebuffer that tells whether it was done (a refused copy writes nothing).
// test = an in-between picture: PORTE_TESTE_RECUSA=<n> makes every n-th one act as refused (test)
static bool XferOk(VideoCore::RasterizerInterface* in, const Pica::DisplayTransferConfig& c, bool test = false)
{
    static const int sim = getenv("PORTE_TESTE_RECUSA") ? std::max(0, atoi(getenv("PORTE_TESTE_RECUSA"))) : 0;
    static int k = 0;
    if (test && sim > 0 && ++k % sim == 0) return false;
    sReplaying = true;
    const bool ok = in->AccelerateDisplayTransfer(c);
    sReplaying = false;
    return ok;
}
// one check: N's list at t = 0 (with the current mask) into N-1's framebuffer, compared with the reference
static double AvTest(VideoCore::RasterizerInterface* in, u32 other, u32 w, u32 h, u32 stride, u32 fmt, u32 size, int box[4])
{
    Replay(in, *sCur, sPrev, 0.0f, 0);
    const bool bad = sReplayBad;
    Pica::DisplayTransferConfig dt = sCur->dt;
    dt.output_address = sPrev->dt.output_address;
    const bool xok = !bad && XferOk(in, dt);
    sAvChecks++;
    box[0] = box[1] = box[2] = box[3] = 0;
    if (!xok) { sCopyRefused++; return -1.0; }   // (02/12, Astra 5ª nº 1) refused: no sample
    if (!AvRead(in, other, size, sAvMix)) return -1.0;   // (02/12) no sample: not "perfect" - the caller ignores this check
    return AvCompare(sAvRef.data(), sAvMix.data(), w, h, stride, fmt, box);
}
// true: the in-between pictures of this pair may be made; false: show only the real picture
// (02/12) see the call: N redrawn (t = 1) with the frozen buffers, into N-1's framebuffer, compared with the game's N
static u64 sFzRefused = 0, sFzChecks = 0, sFzPutBacks = 0;
static bool sFzDirty = false;   // (02/12, Astra 4ª nº 2) a passed check left N redrawn in N-1's framebuffer, on the screen
static std::vector<u8> sFzRef, sFzMix;
static bool FreezeCheck(VideoCore::RasterizerInterface* in, FrameList* real)
{
    const auto& fb = Core::System::GetInstance().GPU().PicaCore().regs.framebuffer_config[0];
    const u32 w = fb.width, h = fb.height, stride = fb.stride, fmt = (u32)fb.color_format.Value(), size = stride * h;
    const u32 bpp = fmt == 0 ? 4 : fmt == 1 ? 3 : 2;
    const u32 nAddr = sCur->dt.GetPhysicalOutputAddress(), other = sPrev->dt.GetPhysicalOutputAddress();
    sFzDirty = false;
    if (!w || !h || stride < w * bpp || size > (4u << 20) || nAddr == other) return false;   // (when unsure: not used)
    sFzChecks++;
    Pica::DisplayTransferConfig dt = sCur->dt;
    dt.output_address = sPrev->dt.output_address;
    int box[4];
    // mean difference per channel (0..255) between two pictures
    const auto mean = [&](const std::vector<u8>& a, const std::vector<u8>& b) {
        double sum = 0;
        for (u32 y = 0; y < h; y += 2)
            for (u32 x = 0; x < w; x += 2)
            {
                int r1, g1, b1, r2, g2, b2;
                AvPixel(a.data() + y * stride + x * bpp, fmt, r1, g1, b1);
                AvPixel(b.data() + y * stride + x * bpp, fmt, r2, g2, b2);
                sum += std::abs(r1 - r2) + std::abs(g1 - g2) + std::abs(b1 - b2);
            }
        return sum / (3.0 * ((w + 1) / 2) * ((h + 1) / 2));
    };
    // 1) the start of the pair: N's list at t = 0 (mixed with N-1, frozen buffers kept) must not be farther from the
    //    game's N-1 than the game's own N is (the frozen effect is N's: up to that much is expected). The Charizard
    //    flash: N-1 and N nearly equal (1.7) but the redraw 42.7 away - a white flash neither real picture has
    static std::vector<u8> nReal;
    bool ok = AvRead(in, other, size, sFzRef) && AvRead(in, nAddr, size, nReal);
    if (ok)
    {
        AvBuildMode(0);
        Replay(in, *sCur, sPrev, 0.0f, 0);
        const bool xok = !sReplayBad && XferOk(in, dt);   // (02/12, Astra 5ª nº 1) refused: not checked = not used
        if (!xok) sCopyRefused++;
        ok = xok && AvRead(in, other, size, sFzMix);
        if (ok)
        {
            const double d0 = mean(sFzMix, sFzRef), dReal = mean(nReal, sFzRef);
            ok = d0 <= 1.1 * dReal + 2.0;
            static const bool fxDiag = getenv("PORTE_INTERP_FXDIAG") != nullptr;
            if (fxDiag) fprintf(stderr, "FZDIAG imagem %llu: t=0 x N-1 %.2f, N x N-1 %.2f -> %s\n", (unsigned long long)sCur->gen, d0, dReal, ok ? "ok" : "recusado");
        }
    }
    // 2) the end: N redrawn as it is must be the game's N
    if (ok)
    {
        Replay(in, *sCur, nullptr, 1.0f, 0);
        const bool xok = !sReplayBad && XferOk(in, dt);
        if (!xok) sCopyRefused++;
        ok = xok && AvRead(in, other, size, sFzMix) && AvCompare(nReal.data(), sFzMix.data(), w, h, stride, fmt, box) <= sAvLimit;
    }
    if (!ok && real == sPrev)
    {
        // the screen shows N-1's framebuffer: put N-1 back exactly (the frozen buffers are not used for that list)
        Replay(in, *sPrev, nullptr, 1.0f, 0);
        sReplaying = true;
        in->AccelerateDisplayTransfer(sPrev->dt);
        sReplaying = false;
    }
    // (02/12, Astra 4ª nº 2) passed: N-1's framebuffer now holds N redrawn. When the screen shows it, a pair that then
    // ends with no in-between picture must put N-1 back (FzPutBack) - not here: the next pictures overwrite it anyway
    if (ok && real == sPrev) sFzDirty = true;
    return ok;
}
// (02/12, Astra 4ª nº 2) N-1 exactly back into the framebuffer on the screen after a passed FreezeCheck, when the pair
// shows no in-between picture after all. A redraw, not the bytes read before: those are at the 3DS resolution (blurred
// at 2x-5x). sPrev is not sCur: no frozen pass is skipped, and the effect buffer is not needed any more for this pair
static void FzPutBack(VideoCore::RasterizerInterface* in)
{
    if (!sFzDirty) return;
    sFzDirty = false;
    Replay(in, *sPrev, nullptr, 1.0f, 0);
    sReplaying = true;
    in->AccelerateDisplayTransfer(sPrev->dt);
    sReplaying = false;
    sFzPutBacks++;
    // (test) PORTE_INTERP_FXDIAG=1: is the screen N-1 again? (compared with N-1 read before the check, 3DS resolution)
    static const bool fxDiag = getenv("PORTE_INTERP_FXDIAG") != nullptr;
    if (fxDiag)
    {
        const auto& fb = Core::System::GetInstance().GPU().PicaCore().regs.framebuffer_config[0];
        const u32 w = fb.width, h = fb.height, stride = fb.stride, fmt = (u32)fb.color_format.Value();
        static std::vector<u8> back;
        int box[4];
        if (AvRead(in, sPrev->dt.GetPhysicalOutputAddress(), stride * h, back) && back.size() == sFzRef.size())
            fprintf(stderr, "FZDIAG imagem %llu: tela devolvida, blocos diferentes de N-1: %.4f\n", (unsigned long long)sCur->gen,
                    AvCompare(sFzRef.data(), back.data(), w, h, stride, fmt, box));
    }
}

static bool AutoCheck(VideoCore::RasterizerInterface* in, FrameList* real)
{
    if (sAvEvery < 0)
    {
        // (22/11) OFF by default at the user's request: it dropped effect scenes (explosion, Z moves) to 30 too often;
        // PORTE_INTERP_AUTOVERIF=1 turns it back on (with the ladder of modes)
        sAvEvery = getenv("PORTE_INTERP_AUTOVERIF") ? std::max(0, atoi(getenv("PORTE_INTERP_AUTOVERIF"))) : 0;
        if (const char* v = getenv("PORTE_INTERP_AUTOVERIF_LIMITE")) sAvLimit = atof(v);
        if (const char* v = getenv("PORTE_INTERP_AUTOVERIF_BLOCO")) sAvBlock = std::max(1, atoi(v));
        sAvLadder = !(getenv("PORTE_INTERP_ESCADA") && atoi(getenv("PORTE_INTERP_ESCADA")) == 0);
        fprintf(stderr, "interp: autoverificação %s (1 par em %d, limite %.1f%% dos blocos, bloco %d), escada de modos %s\n", sAvEvery ? "ligada" : "desligada",
                sAvEvery, sAvLimit * 100, sAvBlock, sAvLadder ? "ligada" : "desligada");
    }
    AvBuildMode(sAvLadder ? sAvMode : 0);
    if (!sAvEvery) return true;
    // (every pair by default: 1 in 4 still let 1 bad pair through in the Charizard flight; the game falling behind
    // (budget under the target, light 60 mode) -> at most 1 in 2, the extra pictures come first)
    const int every = (sBudget > 0 && sBudget < sTargetFps - 0.5) || sLow60 ? std::max(sAvEvery, 2) : sAvEvery;
    if (!sAvFalling && sAvMode == 0 && ++sAvCount < every) return true;
    sAvCount = 0;
    // the test picture goes into N-1's framebuffer (what is there is the reference): when the screen shows N it is the
    // hidden one (the game overwrites it with N+1); when the screen still shows N-1 the in-between pictures go there
    // anyway, and if this pair is refused N-1 is redrawn there exactly (below)
    const u32 other = sPrev->dt.GetPhysicalOutputAddress();
    if (other == sCur->dt.GetPhysicalOutputAddress()) { sAvNoOther++; return !sAvFalling; }
    const auto t0 = std::chrono::steady_clock::now();
    const auto& fb = Core::System::GetInstance().GPU().PicaCore().regs.framebuffer_config[0];
    const u32 w = fb.width, h = fb.height, stride = fb.stride, fmt = (u32)fb.color_format.Value(), size = stride * h;
    const u32 avBpp = fmt == 0 ? 4 : fmt == 1 ? 3 : 2;   // (02/12) the real bytes per pixel of the format (was always 2)
    if (!w || !h || stride < w * avBpp || size > 4u << 20) return true;
    if (!AvRead(in, other, size, sAvRef)) return true;
    // the modes to try: one gentler than the last one first, then up the ladder
    int order[4], no = 0;
    const int maxMode = sAvLadder ? 2 : 0;
    const int start = std::min(sAvMode, maxMode);
    if (start > 0) order[no++] = start - 1;
    for (int m = start; m <= maxMode; m++) order[no++] = m;
    int box[4] = { 0, 0, 0, 0 };
    double diff = 1.0, first = -1;
    bool good = false, noSample = false;
    for (int k = 0; k < no && !good; k++)
    {
        AvBuildMode(order[k]);
        int b[4];
        const double dk = AvTest(in, other, w, h, stride, fmt, size, b);
        if (dk < 0) { noSample = true; break; }   // (02/12) the picture could not be read: this pair says nothing either way
        if (first < 0) { first = dk; memcpy(box, b, sizeof(box)); }
        diff = dk;
        if (dk <= sAvLimit)
        {
            good = true;
            if (order[k] != sAvMode)
            {
                static int said = 0;
                if (said++ < 200) fprintf(stderr, "interp: autoverificação: modo %d -> %d (imagem %llu, %.1f%%)\n", sAvMode, order[k], (unsigned long long)sCur->gen, dk * 100);
            }
            sAvMode = order[k];
        }
    }
    // (diagnosis) PORTE_INTERP_AVDIAG=1: on a failure, which draws must not be mixed for t = 0 to match (search inside
    // this pair, many checks: a hitch - tests only); each culprit is printed with what changes in it
    static const bool avDiag = getenv("PORTE_INTERP_AVDIAG") != nullptr;
    if (!good && !noSample && avDiag)
    {
        std::vector<size_t> S;
        for (size_t i = 0; i < sCur->drawsUsed; i++) { u8 k = 0; if (AvCandidate(*sCur, i, k)) S.push_back(i); }
        auto testSet = [&](const std::vector<size_t>& set) {
            sAvMask.assign(sCur->drawsUsed, 0);
            sAvAnySkip = false;
            for (size_t i : set) { u8 k = 0; AvCandidate(*sCur, i, k); sAvMask[i] = k; }
            int b[4];
            return AvTest(in, other, w, h, stride, fmt, size, b);
        };
        const double dAll = testSet(S);
        fprintf(stderr, "AVDIAG imagem %llu: %.1f%% normal, %.1f%% com os %zu candidatos sem mistura\n", (unsigned long long)sCur->gen, first * 100, dAll * 100, S.size());
        if (dAll <= sAvLimit)
        {
            int tests = 0;
            for (size_t chunk = std::max<size_t>(1, S.size() / 2); chunk >= 1 && tests < 80; chunk /= 2)
            {
                for (size_t pos = 0; pos < S.size() && tests < 80;)
                {
                    std::vector<size_t> T;
                    for (size_t k = 0; k < S.size(); k++) if (k < pos || k >= pos + chunk) T.push_back(S[k]);
                    tests++;
                    if (!T.empty() && testSet(T) <= sAvLimit) S = T; else pos += chunk;
                }
                if (chunk == 1) break;
            }
            for (size_t i : S)
            {
                const OpDraw& d = *sCur->draws[i];
                std::string rows;
                int shown = 0;
                for (const u16 c : sCur->pairDiff[i])
                    if (shown++ < 24) { char x[48]; snprintf(x, sizeof(x), " c%d.%d %.3g>%.3g", c >> 2, c & 3, sCur->pairP[i] ? sCur->pairP[i]->uf[c >> 2][c & 3] : 0.f, d.uf[c >> 2][c & 3]); rows += x; }
                std::string rot;
                for (const RotGroup& g : sCur->pairRot[i]) { char x[24]; snprintf(x, sizeof(x), " r%d%s", g.r, g.step ? "*" : ""); rot += x; }
                fprintf(stderr, "AVDIAG   culpado d%zu mesh %08X nv %u estado %d gfl2 %d lyt %d hud %d prog %llX tex %08X par %s | linhas:%s | giros:%s\n", i, d.mesh,
                        (u32)d.regs.pipeline.num_vertices, (int)sCur->pairState[i], (int)Gfl2Layout(d), (int)d.lyt, (int)d.hud, (unsigned long long)d.prog,
                        d.regs.texturing.texture0.GetPhysicalAddress(), sCur->pairP[i] ? "sim" : "não", rows.substr(0, 600).c_str(), rot.substr(0, 200).c_str());
                // who draws INTO the texture it reads (an earlier pass of the same picture)?
                const u32 tex = d.regs.texturing.texture0.GetPhysicalAddress();
                for (size_t j = 0; j < sCur->drawsUsed; j++)
                {
                    const OpDraw& e = *sCur->draws[j];
                    const u32 cb = e.regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress();
                    if (cb == tex || (cb <= tex && tex < cb + 0x80000))
                        fprintf(stderr, "AVDIAG     escreve na textura dele: d%zu mesh %08X nv %u estado %d gfl2 %d prog %llX cor %08X\n", j, e.mesh,
                                (u32)e.regs.pipeline.num_vertices, (int)sCur->pairState[j], (int)Gfl2Layout(e), (unsigned long long)e.prog, cb);
                }
                fprintf(stderr, "AVDIAG     ele desenha em %08X (tela: %08X)\n", d.regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(),
                        sCur->dt.GetPhysicalInputAddress());
            }
        }
    }
    if (noSample) { AvBuildMode(sAvMode); sAvNoSample++; }   // (02/12) nothing changes: the mode and the 30 FPS state stay
    else {
    if (!good) { sAvMode = 0; AvBuildMode(0); diff = first; }
    else sAvModePairs[sAvMode]++;
    sAvMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    sAvWorst = std::max(sAvWorst, first);
    if (!good)
    {
        sAvFails++;
        if (!sAvFalling)
        {
            sAvFalling = true;
            sAvFallAt = NowS();
            sAvFallPairs = 0;
            // (the LCD framebuffer is stored turned: x = 0..239 is the screen's height, y = 0..399 its width)
            fprintf(stderr, "interp: AUTOVERIFICAÇÃO: imagem do meio em t=0 difere da real (%.1f%% dos blocos, área tela x %d-%d y %d-%d, "
                            "imagem %llu, %zu desenhos) -> 30 FPS até bater de novo\n",
                    diff * 100, box[1], box[3], (int)w - box[2], (int)w - box[0], (unsigned long long)sCur->gen, sCur->drawsUsed);
        }
        sAvGood = 0;
    }
    else if (sAvFalling)
    {
        sAvFalling = false;
        fprintf(stderr, "interp: autoverificação: voltou a bater depois de %llu pares a 30 (%.1f s)\n", (unsigned long long)sAvFallPairs, NowS() - sAvFallAt);
    }
    }   // (02/12: end of "a sample was read")
    if (sAvFalling)
    {
        sAvPairs30++;
        sAvFallPairs++;
        if (real == sPrev)
        {
            Replay(in, *sPrev, nullptr, 1.0f, 0);   // (the screen shows this framebuffer: N-1 exactly again)
            sReplaying = true;
            in->AccelerateDisplayTransfer(sPrev->dt);
            sReplaying = false;
        }
        return false;
    }
    return true;
}
// (02/12) FROZEN effect passes: for this pair, the buffers below are left as the game's picture N left them - none of
// the redraws writes into them (draws, fills, copies), and the draws that read them (the glow laid over the scene) read
// the game's own result. The rest of the picture is mixed as usual; the effect itself changes at 30 per second.
// can the off-screen buffer draw i of L drew into be frozen? Only when it is read back as a texture by draws, nothing
// writes into it after the first of those reads (the buffer then holds exactly what they read), no CPU draw and no copy
// touches it, and its depth / stencil buffer is not shared with the screen
// (02/12, Astra 4ª nº 3) the bytes a draw's color / depth buffer, its textures and a transfer really cover
static Rng ColorRng(const Pica::RegsInternal& r)
{
    const auto& fb = r.framebuffer.framebuffer;
    const u64 lo = fb.GetColorBufferPhysicalAddress();
    return { lo, lo + (u64)fb.GetWidth() * fb.GetHeight() * Pica::FramebufferRegs::BytesPerColorPixel(fb.color_format.Value()) };
}
static bool DepthUsed(const Pica::RegsInternal& r)
{
    const auto& om = r.framebuffer.output_merger;
    return r.framebuffer.framebuffer.GetDepthBufferPhysicalAddress() &&
           (om.depth_test_enable || om.depth_write_enable || om.stencil_test.enable);
}
static Rng DepthRng(const Pica::RegsInternal& r)
{
    const auto& fb = r.framebuffer.framebuffer;
    const u64 lo = fb.GetDepthBufferPhysicalAddress();
    return { lo, lo + (u64)fb.GetWidth() * fb.GetHeight() * Pica::FramebufferRegs::BytesPerDepthPixel(fb.depth_format.Value()) };
}
// (02/12, Astra 5ª nº 5) up to 8 ranges: textures 0-2 and the 5 other faces of a cube map on texture 0
static int TexRngs(const Pica::RegsInternal& r, Rng out[8], bool mips = true)
{
    const auto& tx = r.texturing;
    int n = 0;
    const auto bytes = [&](const Pica::TexturingRegs::TextureConfig& c, Pica::TexturingRegs::TextureFormat f) -> u64 {
        // (02/12) our own table: Azahar's NibblesPerPixel has no ETC1 / ETC1A4 (the game's compressed textures) and
        // logged "Unimplemented code!" (Critical) for each of them - thousands of log writes while playing
        const u32 k = (u32)f;
        const u64 nib = k == 0 ? 8 : k == 1 ? 6 : k <= 6 ? 4 : k <= 9 ? 2 : k <= 11 ? 1 : k == 12 ? 1 : k == 13 ? 2 : 8;
        u64 len = (u64)c.width * c.height * nib / 2;   // (ETC1 = 4 bits, ETC1A4 = 8 bits per pixel; unknown: the largest)
        if (mips) len += len / 3 + 1;   // its smaller mip levels (at most a third more)
        return len;
    };
    const auto add = [&](bool on, const Pica::TexturingRegs::TextureConfig& c, Pica::TexturingRegs::TextureFormat f) {
        if (!on) return;
        const u64 lo = c.GetPhysicalAddress();
        if (lo) out[n++] = { lo, lo + bytes(c, f) };
    };
    add(tx.main_config.texture0_enable, tx.texture0, tx.texture0_format.Value());
    const auto ty = tx.texture0.type.Value();
    if (tx.main_config.texture0_enable &&
        (ty == Pica::TexturingRegs::TextureConfig::TextureCube || ty == Pica::TexturingRegs::TextureConfig::ShadowCube))
        for (u32 f = 1; f <= 5; f++)
        {
            const u64 lo = tx.GetCubePhysicalAddress(static_cast<Pica::TexturingRegs::CubeFace>(f));
            if (lo) out[n++] = { lo, lo + bytes(tx.texture0, tx.texture0_format.Value()) };
        }
    add(tx.main_config.texture1_enable, tx.texture1, tx.texture1_format.Value());
    add(tx.main_config.texture2_enable, tx.texture2, tx.texture2_format.Value());
    return n;
}
static bool ReadsRng(const Pica::RegsInternal& r, const Rng& R)
{
    Rng t[8];
    const int n = TexRngs(r, t);
    for (int k = 0; k < n; k++)
        if (Meets(t[k], R)) return true;
    return false;
}
// (02/12, Astra 5ª nº 4) the extents the rasterizer cache uses (rasterizer_cache.h): a texture copy's line becomes the
// copy size when it is wider or has no gap, and there is no gap after the last line; a display transfer reads
// input_width (its stride) x output_height and writes the output halved by its scaling
static void CopyRngs(const Pica::DisplayTransferConfig& c, Rng& in, Rng& out)
{
    const u64 il = c.GetPhysicalInputAddress(), ol = c.GetPhysicalOutputAddress();
    if (c.is_texture_copy)
    {
        const u64 size = c.texture_copy.size & ~15u;
        if (!size) { in = { il, il }; out = { ol, ol }; return; }   // (nothing is copied)
        const auto span = [&](u64 w, u64 g) -> u64 {
            if (w == 0 && g != 0) return 4u << 20;   // (a copy the cache refuses: unsure = large)
            if (g == 0 || w >= size) return size;
            const u64 full = size / w, rest = size % w;
            return full * (w + g) + rest - (rest ? 0 : g);
        };
        in = { il, il + span(c.texture_copy.input_width * 16ull, c.texture_copy.input_gap * 16ull) };
        out = { ol, ol + span(c.texture_copy.output_width * 16ull, c.texture_copy.output_gap * 16ull) };
        return;
    }
    const auto bpp = [](u32 f) -> u64 { return f == 0 ? 4 : f == 1 ? 3 : 2; };
    const u64 iw = c.input_width.Value(), oh0 = c.output_height.Value(), ow0 = c.output_width.Value();
    in = { il, il + iw * oh0 * bpp((u32)c.input_format.Value()) };
    const u64 ow = c.scaling != c.NoScale ? ow0 / 2 : ow0, oh = c.scaling == c.ScaleXY ? oh0 / 2 : oh0;
    // (04/12, Astra 6ª #15) flip + crop together: the rasterizer cache moves the destination (rasterizer_cache.h, "skewed
    // output on hardware") - the same arithmetic here (32 bit, as there), else the check looked at another range
    u64 dl = ol;
    static const bool faixaAntiga = getenv("PORTE_INTERP_FAIXA_ANTIGA") != nullptr;
    if (!faixaAntiga && c.flip_vertically && c.crop_input_lines)
        dl = (u32)(ol + (u32)((c.input_width.Value() - c.output_width.Value()) * (c.output_height.Value() - 1) * (u32)bpp((u32)c.output_format.Value())));
    out = { dl, dl + ow * oh * bpp((u32)c.output_format.Value()) };
}
static bool FreezeOk(const FrameList& L, size_t i, u32 screen)
{
    const OpDraw& d = *L.draws[i];
    const Rng R = ColorRng(d.regs);
    if (R.hi <= R.lo) return false;
    const u32 db = d.regs.framebuffer.framebuffer.GetDepthBufferPhysicalAddress();
    bool read = false;
    for (const Op& op : L.ops)
    {
        if (op.type == OP_DRAW)
        {
            const OpDraw& e = *L.draws[op.draw];
            const auto& fb = e.regs.framebuffer.framebuffer;
            const Rng E = ColorRng(e.regs);
            if (Meets(E, R) && E.lo != R.lo) return false;   // (Astra 4ª nº 3) another surface over part of it
            const bool writes = E.lo == R.lo;
            // (02/12, Astra 5ª nº 3) the same base with another size or format is another surface: refused
            const auto& dfb = d.regs.framebuffer.framebuffer;
            if (writes && (E.hi != R.hi || fb.GetWidth() != dfb.GetWidth() || fb.GetHeight() != dfb.GetHeight() ||
                           fb.color_format.Value() != dfb.color_format.Value())) return false;
            if (writes && read) return false;   // written again after it was read
            if (fb.GetColorBufferPhysicalAddress() == screen && db && fb.GetDepthBufferPhysicalAddress() == db) return false;
            if (DepthUsed(e.regs) && Meets(DepthRng(e.regs), R)) return false;   // part of it used as depth / stencil
            if (ReadsRng(e.regs, R)) { if (writes) return false; read = true; }
        }
        else if (op.type == OP_SWDRAW)
        {
            if (op.draw >= L.swsUsed) return false;
            const auto& r = L.sws[op.draw]->regs;
            if (Meets(ColorRng(r), R) || ReadsRng(r, R) || (DepthUsed(r) && Meets(DepthRng(r), R))) return false;
        }
        else if (op.type == OP_FILL)
        {
            const Rng F{ op.fill.GetStartAddress(), op.fill.GetEndAddress() };
            if (Meets(F, R) && (read || !Within(F, R))) return false;   // (a fill crossing its border: refused)
        }
        else if (op.type == OP_TEXCOPY || op.type == OP_DT)
        {
            Rng a, b;
            CopyRngs(op.copy, a, b);
            if (Meets(a, R) || Meets(b, R)) return false;
        }
    }
    return read;
}
// (02/12) is what draw i of L drew off the screen used later in the same picture? Read as a texture by a draw or a CPU
// draw, copied by a transfer, or its depth / stencil buffer shared with the draws on the screen. A new effect model that
// nothing uses (the battle's extra passes) can be redrawn safely; one that is used (the Charizard flight's glow, read
// back to light the character) cannot. When unsure: used.
static bool FxUsed(const FrameList& L, size_t i, u32 screen)
{
    const OpDraw& d = *L.draws[i];
    const Rng R = ColorRng(d.regs);
    if (R.hi <= R.lo) return true;   // (unsure: used)
    const auto& om = d.regs.framebuffer.output_merger;
    const u32 db = d.regs.framebuffer.framebuffer.GetDepthBufferPhysicalAddress();
    const bool writesDepth = db && (om.depth_write_enable || om.stencil_test.enable);
    bool after = false;
    for (const Op& op : L.ops)
    {
        if (!after)
        {
            if (op.type == OP_DRAW && op.draw == i) after = true;
            continue;
        }
        if (op.type == OP_DRAW)
        {
            const OpDraw& e = *L.draws[op.draw];
            if (ReadsRng(e.regs, R)) return true;
            const auto& fb = e.regs.framebuffer.framebuffer;
            if (writesDepth && fb.GetColorBufferPhysicalAddress() == screen && fb.GetDepthBufferPhysicalAddress() == db) return true;
        }
        else if (op.type == OP_SWDRAW)
        {
            if (op.draw >= L.swsUsed || ReadsRng(L.sws[op.draw]->regs, R)) return true;
        }
        else if (op.type == OP_TEXCOPY || op.type == OP_DT)
        {
            Rng a, b;
            CopyRngs(op.copy, a, b);
            if (Meets(a, R)) return true;
        }
    }
    return !after;   // (the draw's own op not found: unsure)
}

// (22/11) a MODEL (hundreds of vertices) with no partner in N-1, drawn into a buffer off the screen: an effect pass that
// just started (the Charizard flight's flash: the character drawn again into a glow buffer, with another shader). Its
// redraws do not come out like the game's (the glow lost, the character black in every in-between picture).
// (02/12) only when what it drew is used (FxUsed); a used buffer is frozen when that is safe (FreezeOk), else the pair
// shows the real pictures. (02/12, Astra 4ª nº 1) ONE decision for every path: above 60, at 60, the light mode and the
// A/B/C test. L must be paired already. Returns 1: show only the real pictures; 0: mix (sFrozen = buffers kept).
// PORTE_INTERP_PASSEFX=1: mixes it anyway (test); PORTE_INTERP_FXVETO_ANTIGO=1: always drops (old);
// PORTE_INTERP_FXCONGELA=0: never freezes
// (02/12) a draw that reads, as a texture, a buffer the redraw writes - before this picture writes it: it reads what
// the LAST picture left there. A feedback effect: the wild encounter's radial blur laid over the picture before. In a
// redraw that buffer holds our in-between pictures instead, and each one piled the flash up again: the whole transition
// (~1 s) flashed washed out. Such a pair shows the real pictures. The buffers the redraw writes: everything this picture
// writes, and both framebuffers of the screen (the in-between pictures go there). Exact texture sizes (no mip slack).
// PORTE_INTERP_RETRO_ANTIGO=1: not checked (as before)
static u64 sFeedbackDropped = 0;
// (02/12, Astra 5ª nº 2) is ALL of t covered by the ranges in ws?
static bool Covered(const Rng& t, const std::vector<Rng>& ws)
{
    std::vector<Rng> v;
    for (const Rng& w : ws)
        if (Meets(t, w)) v.push_back({ std::max(t.lo, w.lo), std::min(t.hi, w.hi) });
    std::sort(v.begin(), v.end(), [](const Rng& a, const Rng& b) { return a.lo < b.lo; });
    u64 at = t.lo;
    for (const Rng& w : v)
    {
        if (w.lo > at) return false;
        at = std::max(at, w.hi);
        if (at >= t.hi) return true;
    }
    return at >= t.hi;
}
static bool FeedbackRead(const FrameList& L)
{
    std::vector<Rng> all, done;
    Rng a, b;
    const auto out = [&](const Op& op, Rng& w) {
        const Pica::RegsInternal* r = op.type == OP_DRAW ? &L.draws[op.draw]->regs
                                    : (op.type == OP_SWDRAW && op.draw < L.swsUsed) ? &L.sws[op.draw]->regs : nullptr;
        if (r) { w = ColorRng(*r); return true; }
        if (op.type == OP_FILL) { w = { op.fill.GetStartAddress(), op.fill.GetEndAddress() }; return true; }
        if (op.type == OP_TEXCOPY || op.type == OP_DT) { CopyRngs(op.copy, a, w); return true; }
        return false;
    };
    for (const Op& op : L.ops)
    {
        Rng w;
        if (out(op, w)) all.push_back(w);
    }
    CopyRngs(L.dt, a, b); all.push_back(b);
    if (sPrev) { CopyRngs(sPrev->dt, a, b); all.push_back(b); }
    for (const Op& op : L.ops)
    {
        const Pica::RegsInternal* r = op.type == OP_DRAW ? &L.draws[op.draw]->regs
                                    : (op.type == OP_SWDRAW && op.draw < L.swsUsed) ? &L.sws[op.draw]->regs : nullptr;
        if (r)
        {
            Rng t[8];
            const int n = TexRngs(*r, t, false);
            for (int k = 0; k < n; k++)
            {
                // (02/12, Astra 5ª nº 2) every part of the texture the redraw writes must have been written before by this
                // picture - a write over only part of it (a partial fill) leaves the rest from the last picture. The bytes
                // the redraw never writes (a texture larger than its target) stay the game's and do not count
                for (const Rng& w : all)
                {
                    if (!Meets(t[k], w)) continue;
                    const Rng part{ std::max(t[k].lo, w.lo), std::min(t[k].hi, w.hi) };
                    if (!Covered(part, done)) return true;
                }
            }
        }
        Rng w;
        if (out(op, w)) done.push_back(w);
    }
    return false;
}
static int FxDecide(const FrameList& L)
{
    sFrozen.clear();
    static const bool fxOk = getenv("PORTE_INTERP_PASSEFX") != nullptr;
    if (fxOk) return 0;
    static const bool retroOld = getenv("PORTE_INTERP_RETRO_ANTIGO") != nullptr;
    if (!retroOld && FeedbackRead(L)) { sFeedbackDropped++; return 1; }
    static const bool fxOld = getenv("PORTE_INTERP_FXVETO_ANTIGO") != nullptr;
    static const bool freezeOff = getenv("PORTE_INTERP_FXCONGELA") && atoi(getenv("PORTE_INTERP_FXCONGELA")) == 0;
    static const bool fxDiag = getenv("PORTE_INTERP_FXDIAG") != nullptr;
    const u32 screen = L.dt.GetPhysicalInputAddress();
    for (size_t i = 0; i < L.drawsUsed && i < L.pairState.size(); i++)
    {
        const OpDraw& d = *L.draws[i];
        if (L.pairP[i] || d.hud || d.regs.pipeline.num_vertices < 300 || !Gfl2Layout(d)) continue;
        const u32 cb = d.regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress();
        if (cb == screen) continue;
        if (!fxOld && !FxUsed(L, i, screen)) { sFxFreed++; continue; }   // nothing uses it: mixed as usual
        if (!fxOld && !freezeOff && FreezeOk(L, i, screen))
        {
            if (!FrozenTarget(cb))
            {
                const Rng R = ColorRng(d.regs);
                sFrozen.push_back({ cb, (u32)std::min<u64>(R.hi, 0xFFFFFFFFull) });
                sFxFrozen++;
            }
            continue;
        }
        if (fxDiag)
        {
            const Rng R = ColorRng(d.regs);
            int readers = 0, toScreen = 0;
            size_t first = 0;
            for (size_t j = i + 1; j < L.drawsUsed; j++)
            {
                const OpDraw& e = *L.draws[j];
                if (!ReadsRng(e.regs, R)) continue;
                if (!readers) first = j;
                readers++;
                if (e.regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress() == screen) toScreen++;
            }
            int unpaired = 0, paired = 0;
            for (size_t j = 0; j < L.drawsUsed && j < L.pairState.size(); j++) (L.pairP[j] ? paired : unpaired)++;
            fprintf(stderr, "FXDIAG imagem %llu: d%zu nv %u prog %llX cor %08X (tela %08X) | lido por %d desenhos (%d na tela)%s | "
                            "desenhos %zu: %d com par, %d sem\n",
                    (unsigned long long)L.gen, i, (u32)d.regs.pipeline.num_vertices, (unsigned long long)d.prog, cb, screen,
                    readers, toScreen, readers ? (" 1o d" + std::to_string(first)).c_str() : "", L.drawsUsed, paired, unpaired);
        }
        sFxDropped++;
        sFrozen.clear();
        return 1;
    }
    return 0;
}
// ---- (02/12) A/B/C test (see AbcOn) ----
static std::vector<u8> sAbcA, sAbcB, sAbcC, sAbcM;   // A = N-2 (kept from the last test), B = N-1 real, C = N real, M = rebuilt B
static u64 sAbcN = 0, sAbcStill = 0, sAbcVeto = 0, sAbcSkip = 0, sAbcWorse = 0, sAbcLost = 0, sAbcFrozen = 0, sAbcFzRefused = 0;
// (02/12, Astra 4ª nº 4) where A came from: a stale or foreign A is never compared
static bool sAbcAOk = false;
static u64 sAbcAGen = 0;
static u32 sAbcAAddr = 0, sAbcAFmt = 0, sAbcAW = 0, sAbcAH = 0, sAbcAStride = 0;
static double sAbcErrI = 0, sAbcErrHold = 0, sAbcWorst = 0;
static u64 sAbcWorstGen = 0;
// mean difference per channel (0..255) between two pictures of the same format
static double AbcMean(const u8* a, const u8* b, u32 w, u32 h, u32 stride, u32 fmt)
{
    const u32 bpp = fmt == 0 ? 4 : fmt == 1 ? 3 : 2;
    double sum = 0;
    for (u32 y = 0; y < h; y += 2)
        for (u32 x = 0; x < w; x += 2)
        {
            int r1, g1, b1, r2, g2, b2;
            AvPixel(a + y * stride + x * bpp, fmt, r1, g1, b1);
            AvPixel(b + y * stride + x * bpp, fmt, r2, g2, b2);
            sum += std::abs(r1 - r2) + std::abs(g1 - g2) + std::abs(b1 - b2);
        }
    return sum / (3.0 * ((w + 1) / 2) * ((h + 1) / 2));
}
// (16/12, B1 "teste do quadro do meio") a pixel is "bad" when |rebuilt - real| summed over r, g, b passes this
static constexpr int kAbcBad = 48;
// the share of bad pixels (0..1) between two pictures, and the box where they are (screen coordinates: x = 0..h-1
// across, y = 0..w-1 down - the LCD framebuffer is stored turned); box[0] < 0 = none
static double AbcBadShare(const u8* a, const u8* b, u32 w, u32 h, u32 stride, u32 fmt, int box[4])
{
    const u32 bpp = fmt == 0 ? 4 : fmt == 1 ? 3 : 2;
    u64 bad = 0, all = 0;
    box[0] = box[1] = 1 << 30; box[2] = box[3] = -1;
    for (u32 fy = 0; fy < h; fy += 2)
        for (u32 fx = 0; fx < w; fx += 2)
        {
            int r1, g1, b1, r2, g2, b2;
            AvPixel(a + fy * stride + fx * bpp, fmt, r1, g1, b1);
            AvPixel(b + fy * stride + fx * bpp, fmt, r2, g2, b2);
            all++;
            if (std::abs(r1 - r2) + std::abs(g1 - g2) + std::abs(b1 - b2) <= kAbcBad) continue;
            bad++;
            const int sx = (int)fy, sy = (int)(w - 1 - fx);
            box[0] = std::min(box[0], sx); box[1] = std::min(box[1], sy);
            box[2] = std::max(box[2], sx); box[3] = std::max(box[3], sy);
        }
    if (!bad) box[0] = box[1] = box[2] = box[3] = -1;
    return all ? (double)bad / all : 0.0;
}
// (16/12) "impossible" pixels: the rebuilt colour is outside the range between A and C (in some channel, by more than
// kAbcBad/3) AND far from the real B - something in neither real picture (a black character, a missing shadow, a
// ghost). A particle or water shown as in C is not counted: it was there. This is what a player can notice.
// one framebuffer pixel (fx, fy): impossible or not
// (23/12) PORTE_INTERP_ABC_30=1: the test counts (and paints) something else - what still runs at 30: the pixel changes from A to C, the
// game had a middle of its own (B like neither), and the rebuilt one is just C, there and all around
static bool Abc30() { static const bool on = getenv("PORTE_INTERP_ABC_30") && atoi(getenv("PORTE_INTERP_ABC_30")) != 0; return on; }
static bool AbcPix30(const u8* a, const u8* bReal, const u8* c, const u8* m, u32 w, u32 h, u32 stride, u32 fmt, u32 fx, u32 fy)
{
    const u32 bpp = fmt == 0 ? 4 : fmt == 1 ? 3 : 2;
    const auto dif = [&](const u8* x, const u8* y, u32 px, u32 py) {
        int p[3], q[3];
        AvPixel(x + py * stride + px * bpp, fmt, p[0], p[1], p[2]);
        AvPixel(y + py * stride + px * bpp, fmt, q[0], q[1], q[2]);
        return std::abs(p[0] - q[0]) + std::abs(p[1] - q[1]) + std::abs(p[2] - q[2]);
    };
    if (dif(a, c, fx, fy) <= 40 || dif(m, c, fx, fy) > 6 || dif(bReal, c, fx, fy) <= 24 || dif(bReal, a, fx, fy) <= 16) return false;
    for (int dy = -2; dy <= 2; dy += 2)
        for (int dx = -2; dx <= 2; dx += 2)
        {
            const int px = (int)fx + dx, py = (int)fy + dy;
            if (px >= 0 && py >= 0 && px < (int)w && py < (int)h && dif(m, c, (u32)px, (u32)py) > 6) return false;
        }
    return true;
}
static bool AbcPixImpossible(const u8* a, const u8* bReal, const u8* c, const u8* m, u32 w, u32 h, u32 stride, u32 fmt, u32 fx, u32 fy)
{
    if (Abc30()) return AbcPix30(a, bReal, c, m, w, h, stride, fmt, fx, fy);
    const u32 bpp = fmt == 0 ? 4 : fmt == 1 ? 3 : 2;
    const int tol = kAbcBad / 3;
    const u32 o = fy * stride + fx * bpp;
    int pb[3], pm[3];
    AvPixel(bReal + o, fmt, pb[0], pb[1], pb[2]);
    AvPixel(m + o, fmt, pm[0], pm[1], pm[2]);
    int dB = 0;
    for (int k = 0; k < 3; k++) dB += std::abs(pm[k] - pb[k]);
    if (dB <= kAbcBad) return false;
    // (16/12) the range of A and C in a small neighbourhood (+-2 pixels): an edge 1-2 pixels away (the real camera
    // eases, the rebuilt one moves in a line) is not a fault anybody sees
    int lo[3] = { 255, 255, 255 }, hi[3] = { 0, 0, 0 };
    for (int dy = -2; dy <= 2; dy += 2)
        for (int dx = -2; dx <= 2; dx += 2)
        {
            const int yy = (int)fy + dy, xx = (int)fx + dx;
            if (yy < 0 || xx < 0 || yy >= (int)h || xx >= (int)w) continue;
            const u32 o2 = yy * stride + xx * bpp;
            int q[3];
            for (const u8* src : { a, c })
            {
                AvPixel(src + o2, fmt, q[0], q[1], q[2]);
                for (int k = 0; k < 3; k++) { lo[k] = std::min(lo[k], q[k]); hi[k] = std::max(hi[k], q[k]); }
            }
        }
    for (int k = 0; k < 3; k++)
        if (pm[k] < lo[k] - tol || pm[k] > hi[k] + tol) return true;
    return false;
}
static double AbcImpossible(const u8* a, const u8* bReal, const u8* c, const u8* m, u32 w, u32 h, u32 stride, u32 fmt, int box[4])
{
    u64 bad = 0, all = 0;
    box[0] = box[1] = 1 << 30; box[2] = box[3] = -1;
    for (u32 fy = 0; fy < h; fy += 2)
        for (u32 fx = 0; fx < w; fx += 2)
        {
            all++;
            if (!AbcPixImpossible(a, bReal, c, m, w, h, stride, fmt, fx, fy)) continue;
            bad++;
            const int sx = (int)fy, sy = (int)(w - 1 - fx);
            box[0] = std::min(box[0], sx); box[1] = std::min(box[1], sy);
            box[2] = std::max(box[2], sx); box[3] = std::max(box[3], sy);
        }
    if (!bad) box[0] = box[1] = box[2] = box[3] = -1;
    return all ? (double)bad / all : 0.0;
}
// PORTE_INTERP_ABC_SALVAR=<folder>: the worst tests as pictures (A | B real | rebuilt B | C | where they differ, red =
// rebuilt B far from the real B), turned like the LCD; abc_<picture>.ppm, only the PORTE_INTERP_ABC_PIORES worst (5)
static void AbcSave(u32 w, u32 h, u32 stride, u32 fmt, const std::string& path)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    const u32 bpp = fmt == 0 ? 4 : fmt == 1 ? 3 : 2;
    // the LCD framebuffer is stored turned: x = 0..w-1 is the screen's height, y = 0..h-1 its width
    const std::vector<u8>* pics[4] = { &sAbcA, &sAbcB, &sAbcM, &sAbcC };
    fprintf(f, "P6\n%u %u\n255\n", h * 5, w);
    std::vector<u8> row(h * 5 * 3);
    for (u32 sy = 0; sy < w; sy++)
    {
        for (int k = 0; k < 4; k++)
            for (u32 sx = 0; sx < h; sx++)
            {
                int r, g, b;
                AvPixel(pics[k]->data() + sx * stride + (w - 1 - sy) * bpp, fmt, r, g, b);
                u8* o = &row[(k * h + sx) * 3];
                o[0] = (u8)r; o[1] = (u8)g; o[2] = (u8)b;
            }
        for (u32 sx = 0; sx < h; sx++)   // the 5th: the real B in grey, the IMPOSSIBLE pixels (what counts) in red
        {
            int r1, g1, b1;
            AvPixel(sAbcB.data() + sx * stride + (w - 1 - sy) * bpp, fmt, r1, g1, b1);
            const int grey = (r1 + g1 + b1) / 9;
            const bool imp = AbcPixImpossible(sAbcA.data(), sAbcB.data(), sAbcC.data(), sAbcM.data(), w, h, stride, fmt, w - 1 - sy, sx);
            u8* o = &row[(4 * h + sx) * 3];
            o[0] = imp ? 255 : (u8)grey; o[1] = imp ? 40 : (u8)grey; o[2] = imp ? 40 : (u8)grey;
        }
        fwrite(row.data(), 1, row.size(), f);
    }
    fclose(f);
}
// the worst ones kept on disk: (score, file)
static std::vector<std::pair<double, std::string>> sAbcKept;
static void AbcKeepWorst(double score, u64 gen, u32 w, u32 h, u32 stride, u32 fmt)
{
    const char* dir = getenv("PORTE_INTERP_ABC_SALVAR");
    if (!dir) return;
    static const size_t keep = getenv("PORTE_INTERP_ABC_PIORES") ? (size_t)std::max(1, atoi(getenv("PORTE_INTERP_ABC_PIORES"))) : 5;
    if (sAbcKept.size() >= keep)
    {
        auto lo = std::min_element(sAbcKept.begin(), sAbcKept.end());
        if (score <= lo->first) return;
        remove(lo->second.c_str());
        sAbcKept.erase(lo);
    }
    const std::string path = std::string(dir) + "/abc_" + std::to_string(gen) + ".ppm";
    AbcSave(w, h, stride, fmt, path);
    sAbcKept.push_back({ score, path });
}
// one line per test in <folder>/abc.tsv (the battery script reads it)
// eMC = rebuilt B against C: with B ~ A (erro_segurar small) and the rebuilt ~ C, the scene cut between A and C and the
// rebuilt one just showed the cut early (not a visible fault: the script counts those apart)
static void AbcLine(u64 gen, double eI, double eHold, double eMC, double badI, double badHold, double imp, int veto, const int box[4])
{
    const char* dir = getenv("PORTE_INTERP_ABC_SALVAR");
    if (!dir) return;
    static FILE* f = nullptr;
    if (!f)
    {
        f = fopen((std::string(dir) + "/abc.tsv").c_str(), "w");
        if (!f) return;
        fprintf(f, "imagem\tt\terro_interp\terro_segurar\terro_refeito_c\truins_interp\truins_segurar\timpossiveis\tvetado\tx0\ty0\tx1\ty1\n");
    }
    fprintf(f, "%llu\t%.3f\t%.3f\t%.3f\t%.3f\t%.5f\t%.5f\t%.5f\t%d\t%d\t%d\t%d\t%d\n", (unsigned long long)gen, NowS(), eI, eHold, eMC, badI, badHold, imp, veto,
            box[0], box[1], box[2], box[3]);
    fflush(f);
}
static void AbcTest(VideoCore::RasterizerInterface* in, FrameList* real)
{
    const auto& fb = Core::System::GetInstance().GPU().PicaCore().regs.framebuffer_config[0];
    const u32 w = fb.width, h = fb.height, stride = fb.stride, fmt = (u32)fb.color_format.Value(), size = stride * h;
    const u32 bpp = fmt == 0 ? 4 : fmt == 1 ? 3 : 2;
    const u32 bAddr = sPrev->dt.GetPhysicalOutputAddress(), cAddr = sCur->dt.GetPhysicalOutputAddress();
    const bool shapeOk = w && h && stride >= w * bpp && size <= (4u << 20) && bAddr != cAddr;
    if (!shapeOk || !AvRead(in, bAddr, size, sAbcB) || !AvRead(in, cAddr, size, sAbcC))
    {
        if (shapeOk) sAbcLost++;
        sAbcAOk = false;   // (Astra 4ª nº 4) a lost read: A is not known any more
        return;
    }
    const auto keepB = [&] {
        sAbcA = sAbcB;
        sAbcAOk = true; sAbcAGen = sPrev->gen; sAbcAAddr = bAddr; sAbcAFmt = fmt; sAbcAW = w; sAbcAH = h; sAbcAStride = stride;
    };
    const bool chain = sPrev2->valid && sPrev->valid && sPrev2->gen + 1 == sPrev->gen && sPrev->gen + 1 == sCur->gen &&
                       sAbcAOk && sAbcAGen == sPrev2->gen && sAbcAAddr == sPrev2->dt.GetPhysicalOutputAddress() && sAbcAFmt == fmt &&
                       sAbcAW == w && sAbcAH == h && sAbcAStride == stride && sAbcA.size() == size && !sPrev2->unsafe && !sCur->unsafe;
    if (!chain) { sAbcSkip++; keepB(); return; }
    const double eA = AbcMean(sAbcA.data(), sAbcB.data(), w, h, stride, fmt), eC = AbcMean(sAbcC.data(), sAbcB.data(), w, h, stride, fmt);
    // what the screen shows at the middle without the in-between picture: A until C comes (the real pictures hold)
    const double eHold = eA;
    if (eA < 0.05 && eC < 0.05) { sAbcStill++; keepB(); return; }   // nothing moved
    EnsurePairs(*sCur, *sPrev2);
    // (02/12, Astra 4ª nº 1) the same decision as the game's pictures (FxDecide): dropped = hold A, frozen = the effect
    // kept from C (the buffer still holds C's), mixed = as usual
    bool veto = FxDecide(*sCur) != 0;
    if (!sFrozen.empty()) sAbcFrozen++;
    // (04/12, Astra 6ª #16) the game shows a frozen effect only after FreezeCheck: the same rule here, counted apart
    // (a sample the game would not show is not scored as a mixed picture)
    if (!veto && !sFrozen.empty() && !FreezeCheck(in, real)) { veto = true; sAbcFzRefused++; }
    double eI = eHold;
    if (veto) sAbcVeto++;
    else
    {
        AvBuildMode(0);
        Replay(in, *sCur, sPrev2, 0.5f, 0);
        Pica::DisplayTransferConfig dt = sCur->dt;
        dt.output_address = sPrev->dt.output_address;
        const bool xok = !sReplayBad && XferOk(in, dt);   // (02/12, Astra 5ª nº 1) refused = a lost sample, not a tie
        if (!xok) sCopyRefused++;
        const bool read = xok && AvRead(in, bAddr, size, sAbcM);
        if (read) eI = AbcMean(sAbcM.data(), sAbcB.data(), w, h, stride, fmt);
        // B put back exactly (the screen may be showing it)
        Replay(in, *sPrev, nullptr, 1.0f, 0);
        sReplaying = true;
        in->AccelerateDisplayTransfer(sPrev->dt);
        sReplaying = false;
        if (!read) { sAbcLost++; sFrozen.clear(); keepB(); return; }   // (Astra 4ª nº 4) no sample - not a tie
    }
    sFrozen.clear();
    sAbcN++;
    sAbcErrI += eI;
    sAbcErrHold += eHold;
    if (eI > eHold + 0.5) sAbcWorse++;
    if (!veto && eI - eHold > sAbcWorst)
    {
        sAbcWorst = eI - eHold;
        sAbcWorstGen = sPrev->gen;
    }
    // (16/12, B1) per test: the share of bad pixels and where they are; the worst rebuilt pictures as files
    {
        int box[4], boxHold[4];
        const double badI = veto ? AbcBadShare(sAbcA.data(), sAbcB.data(), w, h, stride, fmt, box)
                                 : AbcBadShare(sAbcM.data(), sAbcB.data(), w, h, stride, fmt, box);
        const double badHold = AbcBadShare(sAbcA.data(), sAbcB.data(), w, h, stride, fmt, boxHold);
        const double eMC = veto ? -1.0 : AbcMean(sAbcM.data(), sAbcC.data(), w, h, stride, fmt);
        int boxImp[4];
        const double imp = veto ? 0.0 : AbcImpossible(sAbcA.data(), sAbcB.data(), sAbcC.data(), sAbcM.data(), w, h, stride, fmt, boxImp);
        AbcLine(sPrev->gen, eI, eHold, eMC, badI, badHold, imp, veto ? 1 : 0, veto ? box : boxImp);
        const bool earlyCut = !veto && eHold < 1.0 && eMC < 1.0 && eI > 3.0;   // (the script's rule too)
        if (!veto && !earlyCut) AbcKeepWorst(imp, sPrev->gen, w, h, stride, fmt);
        // (16/12, ESTUDO) PORTE_INTERP_ESTUDO="3BA6C770,38E527F0": for draws of these meshes, every uniform that changes
        // between A and C, with the REAL middle value (B) and what the mix gives (the straight middle), and how the porte
        // treats that row (L = mixed in a line, R = mixed as a rotation, - = not mixed). Shows what the game really does
        // with an effect instead of guessing. -> <folder>/estudo.txt (up to PORTE_INTERP_ESTUDO_N pictures, 60)
        {
            static std::vector<u32> meshes;
            static bool lido = false;
            static int left = getenv("PORTE_INTERP_ESTUDO_N") ? atoi(getenv("PORTE_INTERP_ESTUDO_N")) : 60;
            if (!lido)
            {
                lido = true;
                if (const char* e = getenv("PORTE_INTERP_ESTUDO"); e && e[0] == '*') meshes.push_back(0xFFFFFFFFu);   // "*" = every 3D draw
                else if (e)
                    for (const char* q = e; *q;)
                    {
                        char* f = nullptr;
                        const u32 v = (u32)strtoul(q, &f, 16);
                        if (f == q) break;
                        meshes.push_back(v);
                        q = f;
                        while (*q == ',' || *q == ' ') q++;
                    }
            }
            static FILE* ef = nullptr;
            const char* dir = getenv("PORTE_INTERP_ABC_SALVAR");
            // (16/12) only pictures that went wrong: PORTE_INTERP_ESTUDO_MIN = share of impossible pixels (0.005)
            static const double estMin = getenv("PORTE_INTERP_ESTUDO_MIN") ? atof(getenv("PORTE_INTERP_ESTUDO_MIN")) : 0.005;
            if (!meshes.empty() && dir && left > 0 && !veto && imp >= estMin)
            {
                if (!ef) ef = fopen((std::string(dir) + "/estudo.txt").c_str(), "w");
                bool any = false;
                for (size_t i = 0; ef && i < sCur->drawsUsed && i < sCur->pairState.size(); i++)
                {
                    const OpDraw& c = *sCur->draws[i];
                    const bool all3d = meshes[0] == 0xFFFFFFFFu;
                    if (all3d ? c.hud : std::find(meshes.begin(), meshes.end(), c.mesh) == meshes.end()) continue;
                    const OpDraw* a = sCur->pairP[i];
                    // B: the draw of the real middle picture with the same key, closest to C
                    const OpDraw* b = nullptr;
                    float best = std::numeric_limits<float>::infinity();
                    for (size_t j = 0; j < sPrev->drawsUsed; j++)
                    {
                        const OpDraw& q = *sPrev->draws[j];
                        if (DrawKey(q) != DrawKey(c)) continue;
                        const float dd = Distance(q, c);
                        if (dd < best) { best = dd; b = &q; }
                    }
                    any = true;
                    fprintf(ef, "== imagem %llu (impossíveis %.4f) desenho %zu malha %08X vértices %u programa %llX estado %d partícula %d  A:%s B:%s\n",
                            (unsigned long long)sPrev->gen, imp, i, c.mesh, (u32)c.regs.pipeline.num_vertices, (unsigned long long)c.prog,
                            (int)sCur->pairState[i], i < sPartMark.size() ? (int)sPartMark[i] : 0, a ? "sim" : "NÃO", b ? "sim" : "NÃO");
                    if (!a || !b) continue;
                    std::vector<char> how(96 * 4, '-');
                    for (const u16 x : sCur->pairDiff[i]) how[x] = 'L';
                    for (const RotGroup& g : sCur->pairRot[i])
                        for (int rr = 0; rr < 3; rr++)
                            for (int k = 0; k < 4; k++) how[(g.r + rr) * 4 + k] = 'R';
                    for (int r = 0; r < 96; r++)
                        for (int k = 0; k < 4; k++)
                        {
                            const float va = a->uf[r][k], vb = b->uf[r][k], vc = c.uf[r][k], mid = (va + vc) * 0.5f;
                            if (!std::isfinite(va) || !std::isfinite(vb) || !std::isfinite(vc)) continue;
                            if (std::fabs(va - vc) < 1e-4f && std::fabs(vb - va) < 1e-4f) continue;
                            fprintf(ef, "  c%02d.%c %c  A %12.5f  B(real) %12.5f  C %12.5f  meio %12.5f  erro %10.5f\n", r, "xyzw"[k],
                                    how[r * 4 + k], va, vb, vc, mid, vb - mid);
                        }
                }
                if (any) { left--; fflush(ef); }
            }
        }
        // (16/12, B1 culpados) in the worst tests (>= 1% of the screen impossible; PORTE_INTERP_ABC_CULPADOS tests per
        // run, default 3): the middle picture again once per MIXED draw, that draw keeping its own values; how many
        // impossible pixels go away = how much of the fault is that draw's mix. Top 5 -> <folder>/abc_culpados.tsv.
        // Nothing explains it = the fault is a draw that is not drawn / not redrawn right (an effect layer), not a mix.
        static int culpLeft = getenv("PORTE_INTERP_ABC_CULPADOS") ? atoi(getenv("PORTE_INTERP_ABC_CULPADOS")) : 3;
        const char* dir = getenv("PORTE_INTERP_ABC_SALVAR");
        static const double culpMin = getenv("PORTE_INTERP_ABC_CULPMIN") ? atof(getenv("PORTE_INTERP_ABC_CULPMIN")) : 0.01;   // (21/12) lower = small faults too
        static const unsigned long long culpDe = getenv("PORTE_INTERP_ABC_CULPDE") ? strtoull(getenv("PORTE_INTERP_ABC_CULPDE"), nullptr, 10) : 0;   // (from this picture on)
        if (dir && !veto && !earlyCut && sPrev->gen >= culpDe && imp >= culpMin && culpLeft > 0)
        {
            culpLeft--;
            static std::vector<u8> mm;
            int bx[4];
            auto redo = [&](long force) -> double {
                sAbcForce = force;
                AvBuildMode(0);
                Replay(in, *sCur, sPrev2, 0.5f, 0);
                sAbcForce = -1;
                Pica::DisplayTransferConfig dt2 = sCur->dt;
                dt2.output_address = sPrev->dt.output_address;
                if (sReplayBad || !XferOk(in, dt2) || !AvRead(in, bAddr, size, mm)) return -1.0;
                return AbcImpossible(sAbcA.data(), sAbcB.data(), sAbcC.data(), mm.data(), w, h, stride, fmt, bx);
            };
            const double base = redo(-1);
            struct Culp { double gain; size_t i; };
            std::vector<Culp> cs;
            if (base > 0)
                for (size_t i = 0; i < sCur->drawsUsed && i < sCur->pairState.size(); i++)
                {
                    const u8 st = sCur->pairState[i];
                    if (sCur->draws[i]->hud || !sCur->pairP[i] || (st != 1 && st != 3)) continue;   // only what is mixed
                    const double v = redo((long)i);
                    if (v >= 0 && base - v > 0) cs.push_back({ base - v, i });
                }
            std::sort(cs.begin(), cs.end(), [](const Culp& x, const Culp& y) { return x.gain > y.gain; });
            static FILE* cf = nullptr;
            if (!cf && (cf = fopen((std::string(dir) + "/abc_culpados.tsv").c_str(), "w")))
                fprintf(cf, "imagem\timpossiveis\tdesenho\texplica\tmalha\tvertices\tprograma\ttextura\testado\tparticula\n");
            if (cf)
            {
                if (cs.empty()) fprintf(cf, "%llu\t%.5f\t-\t0\tnenhum desenho misturado explica\t\t\t\t\t\n", (unsigned long long)sPrev->gen, base);
                for (size_t k = 0; k < cs.size() && k < 5; k++)
                {
                    const OpDraw& d = *sCur->draws[cs[k].i];
                    fprintf(cf, "%llu\t%.5f\t%zu\t%.2f\t%08X\t%u\t%llX\t%08X\t%d\t%d\n", (unsigned long long)sPrev->gen, base, cs[k].i,
                            base > 0 ? cs[k].gain / base : 0.0, d.mesh, (u32)d.regs.pipeline.num_vertices, (unsigned long long)d.prog,
                            d.regs.texturing.texture0.GetPhysicalAddress(), (int)sCur->pairState[cs[k].i],
                            cs[k].i < sPartMark.size() ? (int)sPartMark[cs[k].i] : 0);
                    // (21/12) its bones: register, stepped or mixed, how far it moved / the limit, from -> to
                    if (k < 3 && cs[k].i < sCur->pairRot.size())
                    {
                        const OpDraw* pp = sCur->pairP[cs[k].i];
                        int iguais = 0, antes = 0;
                        for (size_t q = 0; q < sCur->drawsUsed; q++) iguais += sCur->draws[q]->mesh == d.mesh && DrawKey(*sCur->draws[q]) == DrawKey(d);
                        for (size_t q = 0; q < sPrev2->drawsUsed; q++) antes += sPrev2->draws[q]->mesh == d.mesh && DrawKey(*sPrev2->draws[q]) == DrawKey(d);
                        fprintf(cf, "#\tosso\tmalha igual: %d antes, %d agora; prog antes %llX", antes, iguais, pp ? (unsigned long long)pp->prog : 0ull);
                        for (const RotGroup& g : sCur->pairRot[cs[k].i])
                            fprintf(cf, " | c%d %s %.2f (%.0f %.0f %.0f)>(%.0f %.0f %.0f)", g.r, g.step ? "PASSO" : "mistura", g.moveRatio, g.t0[0], g.t0[1], g.t0[2], g.t1[0], g.t1[1], g.t1[2]);
                        fprintf(cf, "\n");
                        // (22/12) an effect quad (10 registers for each piece from c1 on): what each piece had before -> has now
                        if (pp && d.regs.pipeline.num_vertices <= 48 && d.regs.pipeline.num_vertices % 6 == 0)
                            for (u32 s = 0; s < d.regs.pipeline.num_vertices / 6; s++)
                            {
                                fprintf(cf, "#\tpeça %u progId %llX", s, (unsigned long long)d.progId);
                                for (int o = 0; o < 10; o++)
                                {
                                    const float *x = pp->uf[1 + 10 * s + o], *y = d.uf[1 + 10 * s + o];
                                    fprintf(cf, " | +%d (%.3g %.3g %.3g %.3g)", o, x[0], x[1], x[2], x[3]);
                                    if (memcmp(x, y, sizeof(float) * 4) != 0) fprintf(cf, ">(%.3g %.3g %.3g %.3g)", y[0], y[1], y[2], y[3]);
                                }
                                fprintf(cf, "\n");
                            }
                    }
                }
                fflush(cf);
            }
            // B put back exactly (as after the normal test)
            Replay(in, *sPrev, nullptr, 1.0f, 0);
            sReplaying = true;
            in->AccelerateDisplayTransfer(sPrev->dt);
            sReplaying = false;
        }
    }
    keepB();
}
static void AbcReport()
{
    if (!AbcOn()) return;
    if (sAbcN || sAbcLost)
        fprintf(stderr, "abc: %llu testes (%llu parados, %llu pulados, %llu vetados (%llu pelo FreezeCheck), %llu congelados, %llu amostras perdidas): "
                        "erro médio reconstruído %.2f x segurando o anterior %.2f; %llu piores que segurar; pior caso +%.2f (imagem %llu)\n",
                (unsigned long long)sAbcN, (unsigned long long)sAbcStill, (unsigned long long)sAbcSkip, (unsigned long long)sAbcVeto, (unsigned long long)sAbcFzRefused,
                (unsigned long long)sAbcFrozen, (unsigned long long)sAbcLost,
                sAbcN ? sAbcErrI / sAbcN : 0.0, sAbcN ? sAbcErrHold / sAbcN : 0.0, (unsigned long long)sAbcWorse, sAbcWorst, (unsigned long long)sAbcWorstGen);
    sAbcN = sAbcStill = sAbcSkip = sAbcVeto = sAbcWorse = sAbcLost = sAbcFrozen = sAbcFzRefused = 0;
    sAbcErrI = sAbcErrHold = 0;
    if (sFxCam) fprintf(stderr, "abc: peças de efeito que só acompanham a câmera %llu\n", (unsigned long long)sFxCam);
    sFxCam = 0;
    if (sPartFollowed || sPartBorn || sPartCrowd)
        fprintf(stderr, "abc: peças de efeito %llu seguidas uma a uma, %llu sem par claro; %llu grupos confusos (como antes)\n", (unsigned long long)sPartFollowed, (unsigned long long)sPartBorn, (unsigned long long)sPartCrowd);
    sPartFollowed = sPartBorn = sPartCrowd = 0;
    if (sParticles || sPartMixed)
        fprintf(stderr, "abc: partículas %llu puladas (30 por segundo), %llu misturadas (par claro)\n", (unsigned long long)sParticles,
                (unsigned long long)sPartMixed);
    if (sTexConst) fprintf(stderr, "abc: rolagens de textura constantes misturadas %llu\n", (unsigned long long)sTexConst);
    if (sVelJump || sVelMove)
        fprintf(stderr, "abc: ossos pelo passo anterior: %llu teletransportes, %llu movimentos grandes e constantes\n", (unsigned long long)sVelJump,
                (unsigned long long)sVelMove);
    sTexConst = sVelJump = sVelMove = 0;
    sParticles = sPartMixed = 0;
}
// (22/11) a draw into a buffer OFF the screen that the picture never clears / fills / copies into before (the Charizard
// flight's flash: the character drawn into a separate buffer for its glow, then laid over the scene): every redraw adds
// to what the last one left there instead of starting from what the game had - the glow saturated and the character came
// out black in every in-between picture. Such a picture cannot be redrawn faithfully: its pairs show the real pictures
static bool OffscreenUncleared(const FrameList& L)
{
    const u32 screen = L.dt.GetPhysicalInputAddress();
    u32 lo[64], hi[64];
    int n = 0;
    for (const Op& op : L.ops)
    {
        if (op.type == OP_FILL && n < 64) { lo[n] = op.fill.GetStartAddress(); hi[n] = op.fill.GetEndAddress(); n++; }
        else if ((op.type == OP_TEXCOPY || op.type == OP_DT) && n < 64) { lo[n] = op.copy.GetPhysicalOutputAddress(); hi[n] = lo[n] + 1; n++; }
        else if (op.type == OP_DRAW)
        {
            const OpDraw& d = *L.draws[op.draw];
            const u32 cb = d.regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress();
            auto isCleared = [&](u32 addr) {
                for (int k = 0; k < n; k++) if (addr >= lo[k] && addr < std::max(hi[k], lo[k] + 1)) return true;
                return false;
            };
            // the stencil / depth it writes must start clean too: an effect that counts in the stencil (the flash's glow)
            // added up at every redraw - the 1st redraw right, the 2nd lost the glow, the next ones a black character
            const auto& om = d.regs.framebuffer.output_merger;
            const u32 db = d.regs.framebuffer.framebuffer.GetDepthBufferPhysicalAddress();
            if (db && (om.stencil_test.enable || om.depth_write_enable) && !isCleared(db)) return true;
            if (cb == screen || d.hud) continue;
            if (!isCleared(cb)) return true;
        }
    }
    return false;
}

static void BeforeSwapMix()
{
    if (!sNewPicture) return;   // only the first VBlank after a new picture (the second shows the real one)
    sNewPicture = false;
    sFrozen.clear();   // (02/12) nothing frozen / dirty left from the pair before (the 60 path did not clear it)
    sFzDirty = false;
    // how often the game delivers pictures (normally 1/30 s)
    const double now = NowS();
    // emulated time between the two pictures (VBlanks / 60) and the real time it took
    u64 gap = 0;
    if (sLastPicVb > 0)
    {
        gap = sVbCount - sLastPicVb;
        sLastGap = (u32)gap;
        if (gap >= 1 && gap <= 6) sPeriodEmu = sPeriodEmu * 0.8 + (gap / 60.0) * 0.2;
    }
    sLastPicVb = sVbCount;
    if (sLastPicTime > 0)
    {
        const double p = now - sLastPicTime;
        // a single hitch (loading an area, compiling a shader) is not the speed of the game: it does not enter the
        // average (it kept the budget low for seconds); three in a row are (the game really is slow)
        static int hitches = 0;
        // (0.8.1, Astra 13-12-ultrasun-199729) fast-forward: above ~234% the pictures come faster than 1/70 s and the
        // fixed floor threw EVERY one away (the period stayed at the old value: the in-between pictures were timed for
        // a picture that had already come). Above 105% the expected time, the floor and the hitch follow the game's
        // real speed (sSpeed, the core's clock); at normal speed nothing changes
        const double vel = sSpeed > 1.05 ? std::min(sSpeed, 8.0) : 1.0;
        const double expect = (gap >= 1 && gap <= 6 ? gap / 60.0 : sPeriodEmu) / vel;
        const bool hitch = p > expect * 1.5;
        hitches = hitch ? hitches + 1 : 0;
        const double piso = vel > 1.0 ? std::min(1.0 / 70, expect * 0.5) : 1.0 / 70;
        if (p > piso && p < 0.2 && (!hitch || hitches >= 3)) sPeriod = sPeriod * 0.8 + p * 0.2;
    }
    sLastPicTime = now;
    sTimedUntil = 0;   // (if nothing is generated below, the normal pictures show)
    sFrozen.clear();   // (02/12) no frozen buffer left from the pair before
    // (22/11) the GAME's own picture skipped draws (their shader was still compiling: the first time a scene / effect shows
    // up, Azahar draws it without them - the Charizard flight's first pictures came out black / grey). The redraws, a moment
    // later, already have the shader and drew the whole scene: the screen alternated black and scene at 200 FPS. The pairs
    // with such a picture (this one and the next) show only the real pictures
    {
        static unsigned long long lastGame = 0;
        static int hold = 0;
        const unsigned long long game = Common::g_porte_async_skips - sReplaySkips;
        if (game != lastGame) { lastGame = game; hold = 2; }
        if (hold > 0) { hold--; sAsyncDropped++; return; }
    }
    // (22/11) OFF by default: battles draw into buffers they never clear and EVERY battle pair was dropped (30 FPS);
    // the flight was fixed by the new-effect-pass rule. PORTE_INTERP_FORADATELA=1 turns this check on (test)
    static const bool offOk = !(getenv("PORTE_INTERP_FORADATELA") && atoi(getenv("PORTE_INTERP_FORADATELA")) == 1);
    if (!offOk && sCur->valid && sPrev->valid && (OffscreenUncleared(*sCur) || OffscreenUncleared(*sPrev))) { sOffscreenDropped++; return; }
    // (diagnosis, 11/12) PORTE_INTERP_DIAGALVO=<s>: once, at that time, every op of the last picture: draws with the
    // target they draw into and the texture they read (which pass makes the shadows)
    {
        static double aT = getenv("PORTE_INTERP_DIAGALVO") ? atof(getenv("PORTE_INTERP_DIAGALVO")) : -1;
        if (aT > 0 && sCur->valid && std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count() >= aT)
        {
            aT = -1;
            const FrameList& L = *sCur;
            fprintf(stderr, "ALVO tela %08X ops %zu\n", L.dt.GetPhysicalInputAddress(), L.ops.size());
            for (size_t k = 0; k < L.ops.size(); k++)
            {
                const Op& op = L.ops[k];
                if (op.type == OP_DRAW)
                {
                    const OpDraw& d = *L.draws[op.draw];
                    fprintf(stderr, "ALVO %zu draw d%u cb %08X db %08X nv %u tex %08X prog %llX hud %d\n", k, (u32)op.draw,
                            d.regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(), d.regs.framebuffer.framebuffer.GetDepthBufferPhysicalAddress(),
                            (u32)d.regs.pipeline.num_vertices, d.regs.texturing.texture0.GetPhysicalAddress(), (unsigned long long)d.prog, (int)d.hud);
                }
                else if (op.type == OP_FILL) fprintf(stderr, "ALVO %zu fill %08X-%08X\n", k, op.fill.GetStartAddress(), op.fill.GetEndAddress());
                else if (op.type == OP_TEXCOPY || op.type == OP_DT) fprintf(stderr, "ALVO %zu copia %08X -> %08X\n", k, op.copy.GetPhysicalInputAddress(), op.copy.GetPhysicalOutputAddress());
            }
        }
    }
    if (!sCur->valid || !sPrev->valid) return;
    // pictures that cannot be redrawn faithfully, and stereoscopic 3D (only the left eye would be mixed)
    if (sCur->unsafe || sPrev->unsafe) { sUnsafe++; return; }
    // (22/11) the game already rewrote what a draw of N reads: no in-between pictures for this pair (the real picture
    // shows) - only with PORTE_INTERP_MEMCHECK=1 (diagnosis)
    if (sMemCheck)
    {
        u64 changed = 0;
        for (size_t i = 0; i < sCur->drawsUsed; i++)
        {
            const OpDraw& d = *sCur->draws[i];
            if (d.nmr && HashRanges(d.mr, d.nmr) != d.memHash) changed++;
            else if (d.ntr && HashRanges(d.tr, d.ntr) != d.texHash) { changed++; sTexChangedDraws++; }
        }
        if (changed) { sMemChangedPairs++; sMemChangedDraws += changed; return; }
    }
    if (Settings::values.render_3d.GetValue() != Settings::StereoRenderOption::Off) return;
    // the game must be idle (waiting for the VBlank): nothing of the next picture drawn yet
    bool idle = true;
    for (const Op& op : sBuild->ops)
        if (op.type == OP_DRAW) { idle = false; break; }
    // (04/12, Astra 6ª #07) a clear, a copy or a software draw of the next picture may come before its first 3D draw:
    // when it already wrote into something the redraw uses (the color / depth buffers of the pictures' draws, their
    // display transfers), the redraw would overwrite it - not idle then. One into another target keeps it idle (no
    // needless veto). PORTE_INTERP_OCIOSO_ANTIGO=1: as before (only a 3D draw counted)
    static const bool ociosoAntigo = getenv("PORTE_INTERP_OCIOSO_ANTIGO") != nullptr;
    if (idle && !ociosoAntigo && !sBuild->ops.empty() && sCur && sPrev)
    {
        std::vector<Rng> usa;
        Rng a, b;
        for (const FrameList* F : { sCur, sPrev })
        {
            for (size_t i = 0; i < F->drawsUsed; i++) { usa.push_back(ColorRng(F->draws[i]->regs)); usa.push_back(DepthRng(F->draws[i]->regs)); }
            CopyRngs(F->dt, a, b);
            usa.push_back(b);
        }
        for (const Op& op : sBuild->ops)
        {
            Rng w { 0, 0 };
            if (op.type == OP_FILL) w = { op.fill.GetStartAddress(), op.fill.GetEndAddress() };
            else if (op.type == OP_TEXCOPY || op.type == OP_DT) CopyRngs(op.copy, a, w);
            else if (op.type == OP_SWDRAW && op.draw < sBuild->swsUsed) w = ColorRng(sBuild->sws[op.draw]->regs);
            if (w.hi <= w.lo) continue;
            for (const Rng& u : usa)
                if (u.hi > u.lo && w.lo < u.hi && u.lo < w.hi) { idle = false; break; }
            if (!idle) break;
        }
        if (!idle) sNotIdleEscrita++;
    }
    if (!idle) { sNotIdle++; return; }
    // which picture is on the screen now: the framebuffer the LCD reads is where N or N-1 was copied
    const u32 shown = TopScreenAddress();
    FrameList* real = nullptr;
    if (sCur->dt.GetPhysicalOutputAddress() == shown) real = sCur;
    else if (sPrev->dt.GetPhysicalOutputAddress() == shown) real = sPrev;
    if (!real) { sNoAddr++; return; }
    VideoCore::RasterizerInterface* in = sRecorder.Inner();
    if (AbcOn()) { AbcTest(in, real); return; }   // (02/12) test only: A/B/C, no in-between pictures
    SeqShot(in, shown, 1.0f, 0, 3);   // (test: the real picture N, before anything is redrawn; 02/12: also at 60)

    // above 60: K pictures per game picture, each with its time (the presenter holds them until then):
    // t = 1/K .. (K-1)/K mixed between N-1 and N, then N itself at the end of the period
    // (12/12, revisão do Astra) o modo 60 e o modo leve agora também com horário: o atalho antigo mostrava t = 0,5 na hora e
    // a real no VBlank seguinte - na Rota 2 todos os 32 pares saíram 10 / 23 ms (o predefinido "Desempenho" é 60).
    // PORTE_INTERP_60_ANTIGO=1 = o atalho antigo (teste)
    static const bool old60 = getenv("PORTE_INTERP_60_ANTIGO") != nullptr;
    VideoCore::RendererBase* rv = (sTargetFps > 60 && !sLow60) || !old60 ? &Core::System::GetInstance().GPU().Renderer() : nullptr;
    if (rv)
    {
        // a fixed grid of 1/fps: each picture at a grid instant, with the t of that instant; the periods of
        // consecutive game pictures follow each other (N-1 -> N during (T0, T0 + P]): exactly fps on average
        // nothing moves between N-1 and N (standing still, camera still): the in-between pictures would all be
        // the real one - nothing is redrawn, the normal pictures show (saves the whole cost)
        {
            const auto tpr = std::chrono::steady_clock::now();   // (02/12) the cost of pairing (many equal particles: Astra nº 5)
            EnsurePairs(*sCur, *sPrev);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tpr).count();
            sPairMs += ms; sPairMax = std::max(sPairMax, ms); sPairN++;
        }
        // (22/11 + 02/12) a new effect model drawn off the screen: mixed, frozen or the pair dropped (FxDecide)
        if (FxDecide(*sCur)) { sSeqEnd = 0; return; }
        // (02/12) a pair with a frozen effect is checked before it is used: N redrawn with the frozen buffers must come out
        // as the game's own picture N (the first picture of the Charizard flash does not: its glow is laid over by a
        // draw the redraw cannot reproduce) - else the pair shows the real pictures, as before
        bool moves = false;
        for (size_t i = 0; i < sCur->drawsUsed && !moves; i++)
            if ((sCur->pairState[i] == 1 || sCur->pairState[i] == 3) && (!sCur->pairDiff[i].empty() || !sCur->pairRot[i].empty())) moves = true;   // (a jumped draw is shown as it is)
        if (!moves) { sStill++; sSeqEnd = 0; return; }   // (02/12, Astra 4ª nº 2: before the check - nothing will be redrawn)
        if (!sFrozen.empty() && !FreezeCheck(in, real)) { sFxDropped++; sFzRefused++; sSeqEnd = 0; sFrozen.clear(); return; }
        if (!AutoCheck(in, real)) { FzPutBack(in); sSeqEnd = 0; return; }   // (22/11: t = 0 is not N-1 -> only the real picture)
        // (test) PORTE_INTERP_FIEL=1: N redrawn as it is (no mixing) and saved (seq kind 6) - is the redraw itself faithful?
        static const bool fiel = getenv("PORTE_INTERP_FIEL") != nullptr;
        if (fiel)
        {
            Replay(in, *sCur, nullptr, 1.0f, 0);
            sReplaying = true;
            in->AccelerateDisplayTransfer(real->dt);
            sReplaying = false;
            SeqShot(in, real->dt.GetPhysicalOutputAddress(), 1.0f, 0, 6);
            // which uniform of which draw is far from the current value at t = 0.999 (should be ~0)?
            for (size_t i = 0; i < sCur->drawsUsed; i++)
            {
                Pica::Uniforms um;
                MixUniforms(*sCur, sPrev, 0.999f, i, um, false);
                const OpDraw& d = *sCur->draws[i];
                for (int r = 0; r < 96; r++)
                    for (int k = 0; k < 4; k++)
                    {
                        const float a = um.f[r][k].ToFloat32(), b = d.uni.f[r][k].ToFloat32();
                        if (std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) > 0.05f * std::max(1.0f, std::fabs(b)))
                            fprintf(stderr, "FIEL g%llu d%zu mesh %08X nv %u st %d prog %llX c%d.%d misturado %.4g atual %.4g antigo %.4g\n", (unsigned long long)sCur->gen, i, d.mesh,
                                    (u32)d.regs.pipeline.num_vertices, (int)sCur->pairState[i], (unsigned long long)d.prog, r, k, a, b,
                                    sCur->pairP[i] ? sCur->pairP[i]->uf[r][k] : 0.0f);
                    }
            }
            // and t = 0.001 mixed: the in-between machinery with (almost) nothing mixed yet (kind 7)
            Replay(in, *sCur, sPrev, 0.999f, 0);
            sReplaying = true;
            in->AccelerateDisplayTransfer(real->dt);
            sReplaying = false;
            SeqShot(in, real->dt.GetPhysicalOutputAddress(), 0.999f, 0, 7);
        }
        // budget: the emulation must stay at full speed; when the game falls behind real time the number of
        // pictures goes down, and back up to the target when there is room again
        const double lag = sPeriodEmu > 0 ? sPeriod / sPeriodEmu : 1.0;
        if (sBudget <= 0) sBudget = sTargetFps;
        // down only when the game stays behind (3 pictures in a row), by 10%; back up fast (a quarter of what is
        // missing per game picture: 60 -> 200 in ~0,3 s) - the pictures are cheap now (gravar e repetir)
        (void)lag;   // (the budget follows the game's real speed: SpeedWatch, every VBlank)
        const double P = sPeriod;
        double T0 = now + 0.004;   // (a little room: the first ones are drawn right now)
        if (sSeqEnd > 0 && std::fabs(T0 - sSeqEnd) < P * 0.5) T0 = sSeqEnd;   // continue where the last one ended
        // (16/12, cadência a 60: medido na Rota 2) the timeline drifts slowly against the game's pictures (its period is an
        // estimate) and could keep going up to half a game picture IN THE PAST: the first picture of every sequence was
        // then already due - out late, the next on time = 26 / 7 ms at 60 (16 of 30 sequences late in the bad seconds,
        // 0-1 in the good ones). It continues, but never starts before now + 2 ms. LIGADO por padrão (16/12, usuário): monitor
        // de 60 Hz 0,71 -> 0,38 intervalos > 20 ms por segundo, 4 -> 0 segundos ruins, 183 -> 0 imagens atrasadas; 200 Hz igual;
        // custo ~3 ms de atraso médio. PORTE_INTERP_LINHA_MIN=0: o jeito antigo
        static const bool linhaMin = !(getenv("PORTE_INTERP_LINHA_MIN") && atoi(getenv("PORTE_INTERP_LINHA_MIN")) == 0);
        if (linhaMin && T0 < now + 0.002) T0 = now + 0.002;
        // (medido a 60 Hz: só empurrar deixava a linha 11 ms à frente em média - ela ficava no pico da variação de chegada
        // dos quadros do jogo = +9 ms de atraso) passing 6 ms ahead it comes back slowly, 0.3 ms per game picture
        else if (linhaMin && T0 > now + 0.006) T0 -= std::min(0.0003, T0 - (now + 0.006));
        sSeqEnd = T0 + P;
        // (test) PORTE_INTERP_VARRER=<s>: once, after <s> seconds, this pair is redrawn at t = 0, 0.05 .. 1 and
        // each one saved (seq_*.raw, kind 4) - to see if the mixing itself moves things back and forth
        static double sweepAt = getenv("PORTE_INTERP_VARRER") ? atof(getenv("PORTE_INTERP_VARRER")) : -1;
        if (sweepAt >= 0 && std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count() >= sweepAt)
        {
            sweepAt = -1;
            if (sSeqLeft < 0) { sSeqLeft = 0; }
            const bool rep = getenv("PORTE_INTERP_REPETIR") != nullptr;
            const bool two = !sNoMemo || rep;
            sSeqLeft += two ? 42 : 21;
            sSeqAt = 0;
            // (2nd pass, same t: with the reuse on, the reuse; with PORTE_INTERP_REPETIR, record + repeat -> kind 5)
            for (int pass = 0; pass < (two ? 2 : 1); pass++)
                for (int j = 0; j <= 20; j++)
                {
                    const float tt = j / 20.0f;
                    bool done = false;
                    if (rep && pass == 1 && j > 0)
                    {
                        const size_t n = sCur->drawsUsed;
                        if (sRepUni.size() < n) sRepUni.resize(n);
                        sRepPtr.assign(n, nullptr);
                        for (size_t i = 0; i < n; i++) { MixUniforms(*sCur, sPrev, tt, i, sRepUni[i], false); sRepPtr[i] = &sRepUni[i]; }
                        done = Vulkan::PorteRepeat(in, sRepPtr.data(), n);
                        if (!done) fprintf(stderr, "varredura: repetição recusada em t=%.2f\n", tt);
                    }
                    if (!done && rep && pass == 1 && j == 0)
                    {
                        Vulkan::PorteCaptureBegin(in);
                        Replay(in, *sCur, sPrev, tt, 0);
                        fprintf(stderr, "varredura: gravação %s\n", Vulkan::PorteCaptureEnd(in) ? "boa" : "recusada");
                        done = true;
                    }
                    if (!done) Replay(in, *sCur, sPrev, tt, pass == 0 ? 0 : (j == 0 ? 1 : 2));
                    sReplaying = true;
                    in->AccelerateDisplayTransfer(real->dt);
                    sReplaying = false;
                    SeqShot(in, real->dt.GetPhysicalOutputAddress(), tt, 0, pass == 0 ? 4 : 5);
                }
        }
        // (12/12, Astra) o modo 60 e o modo leve também passam por aqui (antes: atalho sem horário = 10/23 ms alternados)
        const double bud = sLow60 ? 60.0 : sBudget;
        double step = 1.0 / bud;
        double g0 = std::floor(T0 / step + 1.0) * step;
        // (12/12) avaliações "laggy / stutters" em PCs melhores que o do dono (200 Hz): a grade de 1/200 s, solta do monitor,
        // num de 60/144/165/240 Hz dava 1 ou 2 passos (ou repetia) por atualização = tranco constante. Com VSync (o padrão)
        // a grade é a do monitor QUANDO UM DIVISOR CABE no pedido (Cadence): um quadro a cada n atualizações, cada um no
        // MEIO do intervalo (o atraso do timer nunca o empurra para a seguinte). Senão, a grade livre do pedido, com
        // horários iguais. PORTE_INTERP_VBLANK=0 = sempre livre
        double vbBase = 0, vbPer = 0;
        const int n = Cadence(bud, vbBase, vbPer);
        if (n > 0)
        {
            step = n * vbPer;
            const double base = vbBase + 0.5 * vbPer;
            g0 = base + (std::floor((T0 - base) / step) + 1.0) * step;
        }
        // (emenda entre dois quadros do jogo: o último instante da sequência anterior podia sair de novo aqui, por
        // arredondamento - duas imagens no mesmo instante, uma jogada fora)
        {
            static double sLastG = 0;
            if (sLastG > 0 && g0 < sLastG + 0.5 * step && sLastG - g0 < 4 * step) g0 = sLastG + step;
            sLastG = g0;
            for (double g = g0; g <= T0 + P + 1e-6; g += step) sLastG = g;
        }
        // (16/12, cadência a 60: só medida) the first picture of this sequence already due (its time before "now" plus a
        // little room to draw it): it goes out late, the next one on time -> 26 / 7 ms at 60
        if (g0 < now + 0.002) { sSeqLate++; sSeqLateMs += (now + 0.002 - g0) * 1000.0; }
        sSeqLeadMs += (T0 - now) * 1000.0; sSeqLeadN++;
        int made = 0, drawn = 0;
        for (double g = g0; g <= T0 + P + 1e-6 && made < 16; g += step, made++)
        {
            const float t = (float)((g - T0) / P);
            // never make the game wait for a frame: with fewer than 3 free (one stays for the real picture) the
            // in-between picture is skipped; the last one (the game's own picture N) is always shown
            // (02/12, test) PORTE_TESTE_FILA=<n>: every n-th sequence acts as if the presenter never had a free frame
            static const int simFila = getenv("PORTE_TESTE_FILA") ? std::max(0, atoi(getenv("PORTE_TESTE_FILA"))) : 0;
            const bool forceFull = simFila > 0 && (sSeqN + 1) % simFila == 0;
            if (t < 0.999f && (forceFull || Vulkan::PorteFreeFrames() < 3)) { sSkippedFree++; continue; }
            const int memo = drawn == 0 ? 1 : 2;   // the first one notes the texture lookups, the others reuse them
            // "gravar e repetir" (on; PORTE_INTERP_REPETIR=0 turns it off): the 1st picture of the sequence is recorded; the others
            // send the same commands again with their own uniforms (no work of the Azahar per draw)
            static const bool repeatOn = !(getenv("PORTE_INTERP_REPETIR") && atoi(getenv("PORTE_INTERP_REPETIR")) == 0);   // (on by default; =0 turns it off)
            bool repeated = false;
            if (repeatOn && drawn > 0 && sCapOk && !sAvAnySkip && sCur->swsUsed == 0)
            {
                const auto tr = std::chrono::steady_clock::now();
                const size_t n = sCur->drawsUsed;
                if (sRepUni.size() < n) sRepUni.resize(n);
                sRepPtr.assign(n, nullptr);
                for (size_t i = 0; i < n; i++)
                {
                    MixUniforms(*sCur, t >= 0.999f ? nullptr : sPrev, t, i, sRepUni[i], false);
                    sRepPtr[i] = &sRepUni[i];
                }
                repeated = Vulkan::PorteRepeat(in, sRepPtr.data(), n);
                if (repeated)
                {
                    sRepeats++;
                    sRepeatMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tr).count();
                }
                else { sRepeatStopped++; sCapOk = false; }
            }
            const unsigned long long asyncSkips0 = Common::g_porte_async_skips;
            if (!repeated)
            {
                const bool capture = repeatOn && drawn == 0 && !sAvAnySkip && sCur->swsUsed == 0;
                if (capture) Vulkan::PorteCaptureBegin(in);
                if (t >= 0.999f) Replay(in, *sCur, nullptr, 1.0f, memo);
                else Replay(in, *sCur, sPrev, t, memo);
                if (capture)
                {
                    sCapOk = Vulkan::PorteCaptureEnd(in) && !sReplayBad;   // (02/12) a refused copy: nothing to repeat
                    if (sCapOk) sCaptures++; else sCaptureBad++;
                }
            }
            // (22/11) a draw of this redraw was skipped because its shader was still compiling (a new effect: the sky, the
            // fade, the flash of the Charizard flight) - the picture would lack it. The first one of the pair: no in-between
            // pictures for this pair (the screen keeps the real one: nothing was copied there yet); a later one: stop here
            if (Common::g_porte_async_skips != asyncSkips0)
            {
                sAsyncDropped++;
                sCapOk = false;
                if (drawn == 0) { FzPutBack(in); sSeqEnd = 0; sTimedUntil = 0; return; }
                break;
            }
            // (02/12, Astra 5ª nº 1) a fill / copy of this redraw or the copy to the screen refused by the rasterizer (the
            // game's own path would have used the CPU blitter): this picture is neither shown nor counted. The screen keeps
            // what it had (a refused copy writes nothing). The first one: back to the normal path; a later one: stop here
            if ((!repeated && sReplayBad) || !XferOk(in, real->dt, true))
            {
                sCopyRefused++;
                sCapOk = false;
                if (drawn == 0) { FzPutBack(in); sSeqEnd = 0; sTimedUntil = 0; return; }
                break;
            }
            SeqShot(in, real->dt.GetPhysicalOutputAddress(), t, g, t >= 0.999f ? 2 : 1);
            sShowAtPending = g;
            sShowTPending = t;
            const auto tp = std::chrono::steady_clock::now();
            Vulkan::PorteExtraPresent(rv);
            sPresentMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tp).count();
            sPresents++;   // -> presenter, held until its time (OnSwap: TakeShowAt)
            sShowAtPending = 0;
            drawn++;
            if (t < 0.999f) sExtraShown++;
        }
        // (02/12, revisão do Astra) NOT ONE picture went out (the presenter had no free frame for any of them): the
        // normal pictures must not stay hidden - else the screen keeps the picture before for up to 2.5 game frames.
        // Back to the normal path, as when a shader is still compiling (above). PORTE_INTERP_FILA_ANTIGA=1: the old way (test)
        static const bool filaAntiga = getenv("PORTE_INTERP_FILA_ANTIGA") != nullptr;
        sSeqN++;
        if (drawn == 0)
        {
            sSeqEmpty++;
            if (!filaAntiga) { FzPutBack(in); sSeqEnd = 0; sTimedUntil = 0; sLastK = 0; return; }
        }
        // (no putting back of the real picture: while this runs the normal VBlank pictures are not shown, and
        // the game draws its next picture in the other framebuffer)
        sTimedUntil = now + 2.5 * P;
        sLastK = drawn;
        return;
    }

    EnsurePairs(*sCur, *sPrev);
    // (02/12, Astra 4ª nº 1) the same effect rule as above 60 - the 60 FPS mode and the light mode redrew new effect
    // passes without it. PORTE_INTERP_FX60_ANTIGO=1: as before (test)
    static const bool fx60Old = getenv("PORTE_INTERP_FX60_ANTIGO") != nullptr;
    if (!fx60Old)
    {
        if (FxDecide(*sCur)) return;
        if (!sFrozen.empty() && !FreezeCheck(in, real)) { sFxDropped++; sFzRefused++; sFrozen.clear(); return; }
    }
    if (!AutoCheck(in, real)) { FzPutBack(in); return; }   // (22/11: t = 0 is not N-1 -> only the real picture)
    const unsigned long long asyncSkips0 = Common::g_porte_async_skips;
    Replay(in, *sCur, sPrev, 0.5f, 1);   // halfway between N-1 and N
    if (Common::g_porte_async_skips != asyncSkips0) { sAsyncDropped++; FzPutBack(in); return; }   // (22/11: a shader still compiling - see above)
    // into the framebuffer on the screen; (02/12, Astra 5ª nº 1) refused: nothing copied, the real picture stays
    if (sReplayBad || !XferOk(in, real->dt, true)) { sCopyRefused++; FzPutBack(in); return; }
    sFzDirty = false;   // (the in-between picture is there now; AfterSwap puts the real one back)
    SeqShot(in, real->dt.GetPhysicalOutputAddress(), 0.5f, 0, 1);   // (02/12, test: also at 60)
    sRestore = real;
    sExtraFlag = true;
    sExtraShownThis = true;
    sExtraShown++;
}

static void AfterSwap()
{
    ShotAfter();
    if (!sRestore) return;
    // put back what the game left there, exactly (the next VBlank shows the real picture). (04/12, Astra 6ª #14) the
    // renderer is resolved FIRST: Inner() forgets sRestore when it sees a new renderer (a state load), and the pointer
    // checked above was then used after being cleared
    VideoCore::RasterizerInterface* in = sRecorder.Inner();
    if (!sRestore) return;
    Replay(in, *sRestore, nullptr, 1.0f, sRestore == sCur ? 2 : 0);
    sReplaying = true;
    in->AccelerateDisplayTransfer(sRestore->dt);
    sReplaying = false;
    sRestore = nullptr;
}

float TakeShowT()
{
    const float v = sShowTPending;
    sShowTPending = 1.0f;
    return v;
}

double TakeShowAt()
{
    const double v = sShowAtPending;
    sShowAtPending = 0;
    return v;
}

bool SuppressNormal() { return sTimedUntil > NowS(); }
unsigned long long VblankCount() { return sVbCount; }
bool VblankActive() { return VideoCore::g_porte_before_swap == BeforeSwap; }
double EffectiveFps() { return sEffFps; }

bool TakeExtraFlag()
{
    const bool f = sExtraFlag;
    sExtraFlag = false;
    return f;
}

// the menu's choice (Gráficos > Fluidez): 0 = off, 60..400 = interpolate to that many FPS, -1 = not chosen
// (then only the PORTE_INTERP* variables count). Applied when the renderer is (re)created: game start,
// restart, state load -- never in the middle of a running renderer (no Vulkan objects change under it)
static int sCfgFps = -1;
void Configure(int fps) { sCfgFps = fps; }

void SetPhoto(const Photo& p) { sPhoto = p; }

// Modo foto: the picture on the screen is redrawn with the photo camera and shown (the game is paused meanwhile)
bool PhotoFrame()
{
    if (!sRecorder.innerPtr || !sCur->valid) return false;
    VideoCore::RasterizerInterface* in = sRecorder.Inner();
    if (!sCur->valid) return false;   // (a new renderer: nothing recorded yet)
    const u32 shown = TopScreenAddress();
    FrameList* real = sCur;
    if (sCur->dt.GetPhysicalOutputAddress() != shown && sPrev->valid && sPrev->dt.GetPhysicalOutputAddress() == shown) real = sPrev;
    Replay(in, *real, nullptr, 1.0f, 0);
    sReplaying = true;
    in->AccelerateDisplayTransfer(real->dt);
    sReplaying = false;
    sShowAtPending = 0;
    sExtraFlag = true;   // (the presenter shows only "new" pictures: with the game paused nothing else says so)
    Vulkan::PorteExtraPresent(&Core::System::GetInstance().GPU().Renderer());
    return true;
}
bool PhotoAvailable() { return sRecorder.innerPtr && sCur->valid; }
void SetAutoBudget(bool on) { sAutoBudget = on; }
int CoopNovidade() { return Coop::sNovidade.exchange(0); }   // (coop_fantasma.h, test)

void Install()
{
    static const bool envOn = getenv("PORTE_INTERP_GRAVAR") != nullptr || getenv("PORTE_INTERP_TESTE") != nullptr ||
                              (getenv("PORTE_INTERP") != nullptr && atoi(getenv("PORTE_INTERP")) != 0);   // (=0: off, nothing hooked)
    static const bool envInterp = getenv("PORTE_INTERP") != nullptr;   // (the variables win over the menu)
    auto& gpu = Core::System::GetInstance().GPU();
    VideoCore::RasterizerInterface* const ras = gpu.Renderer().Rasterizer();
    static VideoCore::RasterizerInterface* sAppliedFor = nullptr;
    if (ras && ras != sAppliedFor)
    {
        sAppliedFor = ras;
        if (!envInterp && sCfgFps >= 0)
        {
            sInterp = sCfgFps > 0 ? 1 : 0;
            sTargetFps = std::clamp(sCfgFps > 0 ? sCfgFps : 60, 60, 400);
        }
        if (!sInterp && !sTest)
        {
            // turned off (by the menu) for this new renderer: nothing of ours stays hooked
            if (VideoCore::g_porte_rasterizer_override == &sRecorder) VideoCore::g_porte_rasterizer_override = nullptr;
            if (VideoCore::g_porte_before_swap == BeforeSwap) VideoCore::g_porte_before_swap = nullptr;
            if (VideoCore::g_porte_after_swap == AfterSwap) VideoCore::g_porte_after_swap = nullptr;
        }
    }
    if (!envOn && !sInterp) return;
    if (sStartAt < 0 && getenv("PORTE_INTERP_GRAVAR")) sStartAt = atof(getenv("PORTE_INTERP_GRAVAR"));
    if (getenv("PORTE_INTERP_TESTE")) sTest = atoi(getenv("PORTE_INTERP_TESTE"));
    if (envInterp) sInterp = atoi(getenv("PORTE_INTERP"));
    sProf = getenv("PORTE_INTERP_PERFIL") != nullptr;
    // reuse of texture lookups: OFF (it made the GPU driver reset on the user's PC); only for tests
    sNoMemo = getenv("PORTE_INTERP_MEMO_TESTE") == nullptr;
    if (getenv("PORTE_INTERP_FPS")) sTargetFps = std::clamp(atoi(getenv("PORTE_INTERP_FPS")), 60, 400);
    if (!ras) return;
    sRecorder.Inner();   // renderizador novo (estado carregado, reinício): esquece o gravado
    if (ras != sGraceFor) { sGraceFor = ras; sGraceUntil = NowS() + 6.0; sLow60 = false; sBudget = 0; }
    gpu.PicaCore().BindRasterizer(&sRecorder);
    if (sTest || sInterp) VideoCore::g_porte_rasterizer_override = &sRecorder;   // limpezas e transferências também
    if (sInterp)
    {
        VideoCore::g_porte_before_swap = BeforeSwap;
        VideoCore::g_porte_after_swap = AfterSwap;
    }
}

void OnFrameEnd(bool newImage)
{
    if (!sRecorder.innerPtr) return;
    static auto last = std::chrono::steady_clock::now();
    if ((sTest || sInterp) && std::chrono::steady_clock::now() - last > std::chrono::seconds(1))
    {
        last = std::chrono::steady_clock::now();
        fprintf(stderr,
                "interp: %llu quadros do meio mostrados (jogo ocupado %llu [%llu por escrita], framebuffer desconhecido %llu); %llu reexecuções "
                "(%.2f ms cada), %llu desenhos misturados, %llu sem par, %llu com salto (não misturados), %llu texturas com salto, "
                "%llu recusados, %llu pela CPU, %llu trechos 2D, %llu VBlanks com o jogo já a 60, %llu quadros inseguros; imagens por quadro=%d (período %.1f ms), %.2f ms por reexecução dentro do Azahar, orçamento %.0f FPS, %llu quadros parados, %llu matrizes giradas (slerp)\n",
                (unsigned long long)sExtraShown, (unsigned long long)sNotIdle, (unsigned long long)sNotIdleEscrita, (unsigned long long)sNoAddr,
                (unsigned long long)sReplays, sReplays ? sReplayMs / sReplays : 0.0, (unsigned long long)sMixed,
                (unsigned long long)sUnpaired, (unsigned long long)sJumps, (unsigned long long)sTexSnaps, (unsigned long long)sRefused, (unsigned long long)sSkippedSw,
                (unsigned long long)sSkippedSeg, (unsigned long long)sAt60, (unsigned long long)sUnsafe, sLastK, sPeriod * 1000, sReplays ? sInnerMs / sReplays : 0.0, sBudget, (unsigned long long)sStill, (unsigned long long)sRotMixed);
        sRotMixed = 0;
        if (sTargetFps > 60) fprintf(stderr, "interp: velocidade %.1f%%, orçamento %.0f FPS, cadência de fato %.0f FPS%s\n", sSpeed * 100, sBudget, sEffFps, sLow60 ? " (modo leve 60)" : "");
        if (sSeqLeadN)
            fprintf(stderr, "interp: linha do tempo: início médio %+.1f ms do agora; %llu de %llu sequências com a 1ª imagem vencida (atraso médio %.1f ms)\n",
                    sSeqLeadMs / sSeqLeadN, (unsigned long long)sSeqLate, (unsigned long long)sSeqLeadN, sSeqLate ? sSeqLateMs / sSeqLate : 0.0);
        sSeqLate = sSeqLeadN = 0; sSeqLateMs = sSeqLeadMs = 0;
        if (sMemChangedPairs) fprintf(stderr, "interp: memória dos vértices mudou antes de redesenhar: %llu pares sem imagens do meio (%llu desenhos, %llu por textura)\n",
                                      (unsigned long long)sMemChangedPairs, (unsigned long long)sMemChangedDraws, (unsigned long long)sTexChangedDraws);
        sMemChangedPairs = sMemChangedDraws = sTexChangedDraws = 0;
        if (!sNoMemo)
        {
            fprintf(stderr, "interp: buscas de textura reaproveitadas %llu, refeitas %llu (sem anotação %llu, superfície mudou %llu)%s", (unsigned long long)Vulkan::g_porte_memo_hit,
                    (unsigned long long)(Vulkan::g_porte_memo_miss + Vulkan::g_porte_memo_stale), (unsigned long long)Vulkan::g_porte_memo_miss, (unsigned long long)Vulkan::g_porte_memo_stale, "\n");
            Vulkan::g_porte_memo_hit = Vulkan::g_porte_memo_miss = Vulkan::g_porte_memo_stale = 0;
        }
        if (sRepeats || sCaptures || sCaptureBad)
            fprintf(stderr, "interp: gravar e repetir: %llu gravações boas, %llu recusadas; %llu repetições (%.3f ms cada), %llu paradas%s",
                    (unsigned long long)sCaptures, (unsigned long long)sCaptureBad, (unsigned long long)sRepeats,
                    sRepeats ? sRepeatMs / sRepeats : 0.0, (unsigned long long)sRepeatStopped, "\n");
        sRepeats = sRepeatStopped = sCaptures = sCaptureBad = 0;
        sRepeatMs = 0;
        if (sPresents) fprintf(stderr, "interp: %.3f ms por apresentação extra (%llu), %llu puladas sem imagem livre\n", sPresentMs / sPresents, (unsigned long long)sPresents, (unsigned long long)sSkippedFree);
        sSkippedFree = 0;
        sPresentMs = 0;
        sPresents = 0;
        {
            // (02/12) the presenter's wait for its own fences (3 at each new picture, 1 otherwise) and refused presents
            const int pw = Porte::gPresWaitUs.exchange(0), pwm = Porte::gPresWaitMaxUs.exchange(0), pf = Porte::gPresentFailed.exchange(0);
            fprintf(stderr, "interp: apresentador esperando a GPU: %.2f ms no total, maior %.2f ms; presents recusados %d\n", pw / 1000.0, pwm / 1000.0, pf);
        }
        {
            // (02/12) a picture held on the screen: sequences with no picture out, and the biggest gap between two new pictures
            const int gapMax = Porte::gGapMaxUs.exchange(0), gapOver = Porte::gGapOver.exchange(0), gapN = Porte::gGapN.exchange(0);
            fprintf(stderr, "interp: fila: %llu sequências, %llu sem nenhuma imagem (fila cheia); maior intervalo entre imagens novas %.1f ms, %d acima de 45 ms (de %d)\n",
                    (unsigned long long)sSeqN, (unsigned long long)sSeqEmpty, gapMax / 1000.0, gapOver, gapN);
            sSeqN = sSeqEmpty = 0;
            const int waitUs = Porte::gCoreWaitUs.exchange(0), waitMax = Porte::gCoreWaitMaxUs.exchange(0);
            fprintf(stderr, "interp: espera do jogo pela GPU (quadro livre): %.2f ms no total, maior %.2f ms\n", waitUs / 1000.0, waitMax / 1000.0);
        }
        if (sCutRot || sCutMove || sCutScale || sCutRow || sCamCuts || sTurnArounds) fprintf(stderr, "interp: motivos de salto: giro %llu, translação %llu, escala %llu, linhas que ficam no valor novo %llu, cortes de câmera %llu (%llu por zoom, %llu por salto, câmera: %llu giro, %llu salto), viradas bruscas %llu\n", (unsigned long long)sCutRot, (unsigned long long)sCutMove, (unsigned long long)sCutScale, (unsigned long long)sCutRow, (unsigned long long)sCamCuts, (unsigned long long)sCutZoom, (unsigned long long)sCutJump, (unsigned long long)sCutCamRot, (unsigned long long)sCutCamJump, (unsigned long long)sTurnArounds);
        sCutZoom = sCutJump = sCutCamRot = sCutCamJump = 0;
        if (sSalOsso || sSal2D || sSalPart || sSalCorte)
            fprintf(stderr, "interp: com salto por causa: osso que saltou/girou %llu, 2D %llu, partículas %llu, corte de câmera %llu\n",
                    (unsigned long long)sSalOsso, (unsigned long long)sSal2D, (unsigned long long)sSalPart, (unsigned long long)sSalCorte);
        if (s2DSeguro) fprintf(stderr, "interp: 2D seguro misturados %llu (PORTE_INTERP_2DSEGURO)\n", (unsigned long long)s2DSeguro);
        if (sMesmoShader) fprintf(stderr, "interp: objetos que trocaram de número de shader, pareados pelo código %llu (PORTE_INTERP_MESMOSHADER)\n", (unsigned long long)sMesmoShader);
        sMesmoShader = 0;
        if (s2DJunto || s2DJuntoVeto || s2DBarra) fprintf(stderr, "interp: peças 2D deslizando misturadas %llu, recusadas %llu, barras / transparência %llu (PORTE_INTERP_2DJUNTO)\n", (unsigned long long)s2DJunto, (unsigned long long)s2DJuntoVeto, (unsigned long long)s2DBarra);
        s2DSeguro = s2DJunto = s2DJuntoVeto = s2DBarra = 0;
        sSalOsso = sSal2D = sSalPart = sSalCorte = 0;
        if (sAsyncDropped) fprintf(stderr, "interp: %llu imagens do meio não feitas: shader de um efeito novo ainda compilando\n", (unsigned long long)sAsyncDropped);
        sAsyncDropped = 0;
        if (sOffscreenDropped) fprintf(stderr, "interp: %llu pares sem imagens do meio: desenho em buffer fora da tela sem limpeza (efeito de brilho)\n", (unsigned long long)sOffscreenDropped);
        sOffscreenDropped = 0;
        if (sSmallOwner) fprintf(stderr, "interp: %llu sombras trocaram de dono (só elas trocam no meio)\n", (unsigned long long)sSmallOwner);
        sSmallOwner = 0;
        if (sShadowRepaired) fprintf(stderr, "interp: %llu sombras pareadas de novo com o mesmo personagem\n", (unsigned long long)sShadowRepaired);
        sShadowRepaired = 0;
        if (sFxDropped) fprintf(stderr, "interp: %llu pares sem imagens do meio: passe de efeito novo fora da tela\n", (unsigned long long)sFxDropped);
        if (sFeedbackDropped) fprintf(stderr, "interp: %llu pares sem imagens do meio: efeito que lê a imagem anterior (retroalimentação)\n", (unsigned long long)sFeedbackDropped);
        sFeedbackDropped = 0;
        if (sCopyRefused) fprintf(stderr, "interp: %llu imagens do meio / conferências descartadas: cópia recusada pelo rasterizador\n", (unsigned long long)sCopyRefused);
        sCopyRefused = 0;
        if (sFxFrozen) fprintf(stderr, "interp: %llu passes de efeito congelados (par misturado, efeito a 30); conferidos %llu, recusados %llu, tela devolvida %llu\n",
                               (unsigned long long)sFxFrozen, (unsigned long long)sFzChecks, (unsigned long long)sFzRefused, (unsigned long long)sFzPutBacks);
        sFxFrozen = sFzChecks = sFzRefused = sFzPutBacks = 0;
        if (sFxFreed) fprintf(stderr, "interp: %llu modelos de efeito novos fora da tela sem uso: par misturado normalmente\n", (unsigned long long)sFxFreed);
        sFxDropped = sFxFreed = 0;
        if (sTexScroll) fprintf(stderr, "interp: %llu linhas de textura rolando misturadas (%llu atravessando a borda)\n", (unsigned long long)sTexScroll, (unsigned long long)sTexWrap);
        if (sSwOverflow) fprintf(stderr, "interp: %llu desenhos pela CPU grandes demais para gravar (quadro inseguro)\n", (unsigned long long)sSwOverflow);
        sTexWrap = sSwOverflow = 0;
        AbcReport();   // (02/12)
        if (sPairN) fprintf(stderr, "interp: pareamento: %.3f ms em média, maior %.3f ms (%llu pares)\n", sPairMs / sPairN, sPairMax, (unsigned long long)sPairN);
        sPairMs = sPairMax = 0; sPairN = 0;
        sTexScroll = 0;
        if (sCutWild) fprintf(stderr, "interp: %llu desenhos com movimento violento mostrados como estao\n", (unsigned long long)sCutWild);
        sCutWild = 0;
        sCutRot = sCutMove = sCutScale = sCutRow = sCamCuts = sTurnArounds = 0;
        sStill = 0;
        sInnerMs = 0;
        if (sAvChecks || sAvNoOther)
            fprintf(stderr, "interp: autoverificação: %llu conferências (%.2f ms cada), %llu falharam, pior %.1f%%, %llu pares a 30, %llu sem N-1 à mão, pares por modo 0/1/2: %llu/%llu/%llu%s\n",
                    (unsigned long long)sAvChecks, sAvChecks ? sAvMs / sAvChecks : 0.0, (unsigned long long)sAvFails, sAvWorst * 100,
                    (unsigned long long)sAvPairs30, (unsigned long long)sAvNoOther, (unsigned long long)sAvModePairs[0], (unsigned long long)sAvModePairs[1], (unsigned long long)sAvModePairs[2], sAvFalling ? " (em queda)" : "");
        sAvChecks = sAvFails = sAvPairs30 = sAvNoOther = sAvModePairs[0] = sAvModePairs[1] = sAvModePairs[2] = 0;
        sAvMs = sAvWorst = 0;
        sAt60 = 0;
        sUnsafe = 0;
        sReplays = sReplayedDraws = sSkippedSw = sRefused = sSkippedSeg = sMixed = sUnpaired = sJumps = sTexSnaps = 0;
        sExtraShown = sNotIdle = sNoAddr = sNotIdleEscrita = 0;
        sReplayMs = 0;
    }
    if (!newImage) return;   // os desenhos se somam até o jogo entregar imagem nova
    const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - sT0).count();
    if (sStartAt >= 0 && el >= sStartAt && sSaved < 3)
    {
        sSaved++;
        const std::string p = PorteDataDir() + "interp_quadro_" + std::to_string(sSaved) + ".bin";
        if (FILE* f = fopen(p.c_str(), "wb"))
        {
            fwrite(sDraws.data(), sizeof(DrawRec), sDraws.size(), f);
            fclose(f);
        }
        fprintf(stderr, "interp: quadro %d gravado (%zu desenhos)\n", sSaved, sDraws.size());
    }
    sDraws.clear();
    sIndex = 0;
}

}
