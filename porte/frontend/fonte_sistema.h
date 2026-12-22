// (21/12, the owner's idea) letters the menu fonts do not have (Japanese, Korean, Chinese, œ, names from mods and trainers) come
// from the fonts of Windows itself (Yu Gothic, Malgun Gothic, Microsoft YaHei): nothing new in the zip. Each letter is drawn once,
// on demand, by a thread of its own, into the free part of the menu's distance-field atlas (as gerar_fontes.py does)
// Included by main.cpp after FontGlyph / gFontBase.
#pragma once
#include <deque>
#include <thread>
#include <unordered_set>
namespace FonteSistema
{
static u8* gMem = nullptr;                 // the atlas (Porte::gAtlas), writable
static int gW = 0, gH = 0, gX = 2, gY = 2;   // where the next letter goes (shelves of the same height)
static std::mutex& gM = *new std::mutex;                  // (never destroyed: the thread may still wait on them at the exit)
static std::condition_variable& gCv = *new std::condition_variable;
static std::deque<u32> gFila;
static std::unordered_set<u32> gPedidos;
static std::unordered_map<u32, FontGlyph> gGlifos;   // (nodes never move: the pointers stay good)
static std::atomic<int> gLang { 1 };
static bool gLigado = false;
static constexpr int SS = 4;               // drawn at 4x, as gerar_fontes.py
static constexpr float kAlcance = 6.f;     // px of distance kept around the edge

// squared distance to the nearest "on" pixel, in one line (Felzenszwalb)
static void Linha(const float* f, float* d, int n, int passo, int* v, float* z, float* tmp)
{
    int k = 0;
    v[0] = 0; z[0] = -1e20f; z[1] = 1e20f;
    for (int q = 1; q < n; q++)
    {
        float s;
        for (;;)
        {
            const int p = v[k];
            s = ((f[q * passo] + (float)q * q) - (f[p * passo] + (float)p * p)) / (2.f * q - 2.f * p);
            if (s > z[k] || k == 0) break;
            k--;
        }
        if (s <= z[k]) { v[0] = q; z[0] = -1e20f; z[1] = 1e20f; k = 0; continue; }
        k++;
        v[k] = q; z[k] = s; z[k + 1] = 1e20f;
    }
    k = 0;
    for (int q = 0; q < n; q++)
    {
        while (z[k + 1] < q) k++;
        tmp[q] = (float)(q - v[k]) * (q - v[k]) + f[v[k] * passo];
    }
    for (int q = 0; q < n; q++) d[q * passo] = tmp[q];
}
static void Distancia(std::vector<float>& a, int w, int h)
{
    const int m = std::max(w, h) + 1;
    std::vector<int> v(m);
    std::vector<float> z(m + 1), t(m);
    for (int x = 0; x < w; x++) Linha(&a[x], &a[x], h, w, v.data(), z.data(), t.data());
    for (int y = 0; y < h; y++) Linha(&a[(size_t)y * w], &a[(size_t)y * w], w, 1, v.data(), z.data(), t.data());
    for (float& x : a) x = std::sqrt(x);
}
static HFONT Fonte(const wchar_t* nome)
{
    return CreateFontW(-(int)(gFontBase * SS), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, nome);
}
// draws one letter; false = no font of this Windows has it
static bool Desenha(HDC dc, const std::vector<HFONT>& fontes, u32 cp, FontGlyph& g)
{
    const wchar_t ch = (wchar_t)cp;
    WORD gi = 0xFFFF;
    for (HFONT f : fontes)
    {
        SelectObject(dc, f);
        if (GetGlyphIndicesW(dc, &ch, 1, &gi, GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR && gi != 0xFFFF) break;
        gi = 0xFFFF;
    }
    if (gi == 0xFFFF) return false;
    GLYPHMETRICS gm {};
    const MAT2 id = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
    const DWORD n = GetGlyphOutlineW(dc, gi, GGO_GLYPH_INDEX | GGO_BITMAP, &gm, 0, nullptr, &id);
    if (n == GDI_ERROR) return false;
    g = {};
    g.cp = cp;
    g.adv = gm.gmCellIncX / (float)SS;
    if (n == 0) return true;   // a space
    std::vector<BYTE> bits(n);
    if (GetGlyphOutlineW(dc, gi, GGO_GLYPH_INDEX | GGO_BITMAP, &gm, n, bits.data(), &id) == GDI_ERROR) return false;
    const int bw = (int)gm.gmBlackBoxX, bh = (int)gm.gmBlackBoxY, linha = ((bw + 31) / 32) * 4, pad = (int)(kAlcance * SS) + SS;
    int w = bw + 2 * pad, h = bh + 2 * pad;
    w += (SS - w % SS) % SS;
    h += (SS - h % SS) % SS;
    std::vector<float> fora((size_t)w * h, 1e12f), dentro((size_t)w * h, 0.f);
    for (int y = 0; y < bh; y++)
        for (int x = 0; x < bw; x++)
            if (bits[(size_t)y * linha + x / 8] >> (7 - x % 8) & 1) { const size_t i = (size_t)(y + pad) * w + x + pad; fora[i] = 0; dentro[i] = 1e12f; }
    Distancia(fora, w, h);
    Distancia(dentro, w, h);
    const int gw = w / SS, gh = h / SS;
    if (gX + gw + 2 > gW) { gX = 2; gY += (int)(gFontBase * 1.35f) + 2 * (int)kAlcance; }
    const int alto = (int)(gFontBase * 1.35f) + 2 * (int)kAlcance - 2;
    if (gh > alto || gY + alto + 2 > gH) return false;   // (the atlas is full: '?')
    {
        std::lock_guard lk(Porte::gFontMutex);
        for (int y = 0; y < gh; y++)
            for (int x = 0; x < gw; x++)
            {
                float d = 0;
                for (int b = 0; b < SS; b++)
                    for (int a = 0; a < SS; a++) { const size_t i = (size_t)(y * SS + b) * w + x * SS + a; d += fora[i] - dentro[i]; }
                d /= SS * SS * SS;
                gMem[(size_t)(gY + y) * gW + gX + x] = (u8)(std::clamp(0.5f - d / (2 * kAlcance), 0.f, 1.f) * 255.f + 0.5f);
            }
        Porte::gFontY0 = std::min(Porte::gFontY0, gY);
        Porte::gFontY1 = std::max(Porte::gFontY1, gY + gh);
        Porte::gFontVer++;
    }
    g.x = (u16)gX; g.y = (u16)gY; g.w = (u16)gw; g.h = (u16)gh;
    g.ox = (gm.gmptGlyphOrigin.x - pad) / (float)SS;
    g.oy = (-gm.gmptGlyphOrigin.y - pad) / (float)SS + 0.95f * gFontBase;   // (the top of the text, as in the other styles)
    gX += gw + 2;
    return true;
}
static void Trabalha()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT ja = Fonte(L"Yu Gothic UI"), ja2 = Fonte(L"Meiryo"), zh = Fonte(L"Microsoft YaHei UI"), zh2 = Fonte(L"Microsoft YaHei"), ko = Fonte(L"Malgun Gothic"), lat = Fonte(L"Segoe UI"), sim = Fonte(L"Segoe UI Symbol");
    for (;;)
    {
        u32 cp;
        {
            std::unique_lock lk(gM);
            gCv.wait(lk, [] { return !gFila.empty(); });
            cp = gFila.front();
            gFila.pop_front();
        }
        // (the same character is drawn differently in Japan and in China: the font of the chosen language first)
        std::vector<HFONT> ordem;
        if (cp < 0x2E80) ordem = { lat, sim, ja, zh, ko };
        else if (gLang == Idiomas::ZH) ordem = { zh, zh2, ja, ja2, ko, sim };
        else if (gLang == Idiomas::KO) ordem = { ko, ja, ja2, zh, zh2, sim };
        else ordem = { ja, ja2, zh, zh2, ko, sim };
        FontGlyph g {};
        const bool ok = Desenha(dc, ordem, cp, g);
        std::lock_guard lk(gM);
        if (!ok) g.cp = 0;   // (none: shown as '?')
        gGlifos[cp] = g;
    }
}
// the letter: ready, or a blank of about its width while it is being drawn; null = no font has it
static const FontGlyph* Acha(u32 cp)
{
    static FontGlyph vazio;   // (only the presenter's thread asks, under gUiMutex)
    if (!gMem || cp < 0xA0 || cp > 0xFFFF) return nullptr;
    std::lock_guard lk(gM);
    if (const auto it = gGlifos.find(cp); it != gGlifos.end()) return it->second.cp ? &it->second : nullptr;
    if (gPedidos.insert(cp).second)
    {
        gFila.push_back(cp);
        if (!gLigado) { gLigado = true; std::thread(Trabalha).detach(); }
        gCv.notify_one();
    }
    vazio = {};
    vazio.cp = cp;
    vazio.adv = gFontBase * (cp >= 0x1100 ? 1.f : 0.55f);
    return &vazio;
}
// another language: Japanese and Chinese share characters with different drawings - they are drawn again
static void Idioma(int l)
{
    std::lock_guard lk(gM);
    if (gLang == l) return;
    const bool troca = Idiomas::Asiatico(l) && !gGlifos.empty();
    gLang = l;
    if (troca)
    {
        for (auto it = gGlifos.begin(); it != gGlifos.end();)
            if (it->first >= 0x2E80 && !(it->first >= 0xAC00 && it->first < 0xD7B0)) { gPedidos.erase(it->first); it = gGlifos.erase(it); } else ++it;
    }
}
}   // namespace FonteSistema
