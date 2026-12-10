#pragma once
// (10/12, v0.6) the "Windows 11" look shared by the launcher and the installer window: Mica behind the window (DWM),
// Direct2D + DirectWrite (Segoe UI Variable, Segoe Fluent Icons), the WinUI 3 colour tokens for light and dark, the
// system's accent colour. Everything is drawn in DIPs (1/96 inch); Fluent::Desenhar() is given a render target: the
// window's (HWND) or a memory one (test pictures).
// link: -ld2d1 -ldwrite -ldwmapi -lole32
#include <windows.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <string>
#include <vector>
#include <algorithm>

namespace Fluent {

inline ID2D1Factory* gD2 = nullptr;
inline IDWriteFactory* gDW = nullptr;
inline ID2D1RenderTarget* RT = nullptr;    // the target being drawn now
inline bool gEscuro = true, gMica = true;
inline int gHover = -1, gPress = -1;
inline std::wstring gFonte = L"Segoe UI Variable Text", gFonteD = L"Segoe UI Variable Display", gIcones = L"Segoe Fluent Icons";

struct Cor { float r, g, b, a; };
inline Cor C(unsigned rgb, float a = 1) { return { ((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, a }; }
inline Cor CRef(COLORREF c, float a = 1) { return { GetRValue(c) / 255.f, GetGValue(c) / 255.f, GetBValue(c) / 255.f, a }; }
inline D2D1_COLOR_F F(Cor c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }
inline Cor gAcc, gAccHover, gAccTexto;

// the WinUI 3 tokens (dark / light)
inline Cor TxPri() { return gEscuro ? C(0xFFFFFF) : C(0x000000, 0.894f); }
inline Cor TxSec() { return gEscuro ? C(0xFFFFFF, 0.786f) : C(0x000000, 0.62f); }
inline Cor TxTer() { return gEscuro ? C(0xFFFFFF, 0.544f) : C(0x000000, 0.45f); }
inline Cor Camada() { return gEscuro ? C(0x3A3A3A, 0.30f) : C(0xFFFFFF, 0.50f); }
inline Cor Cartao() { return gEscuro ? C(0xFFFFFF, 0.0512f) : C(0xFFFFFF, 0.70f); }
inline Cor CartaoHv() { return gEscuro ? C(0xFFFFFF, 0.0837f) : C(0xF9F9F9, 0.50f); }
inline Cor Borda() { return gEscuro ? C(0x000000, 0.30f) : C(0x000000, 0.0578f); }
inline Cor BordaClara() { return gEscuro ? C(0xFFFFFF, 0.07f) : C(0x000000, 0.08f); }
inline Cor Sutil() { return gEscuro ? C(0xFFFFFF, 0.0605f) : C(0x000000, 0.0373f); }
inline Cor SutilHv() { return gEscuro ? C(0xFFFFFF, 0.04f) : C(0x000000, 0.03f); }
inline Cor Controle() { return gEscuro ? C(0xFFFFFF, 0.0605f) : C(0xFFFFFF, 0.70f); }
inline Cor ControleHv() { return gEscuro ? C(0xFFFFFF, 0.0837f) : C(0xF9F9F9, 0.50f); }
inline Cor LinhaForte() { return gEscuro ? C(0xFFFFFF, 0.54f) : C(0x000000, 0.45f); }
inline Cor Fundo() { return gEscuro ? C(0x202020) : C(0xF3F3F3); }
inline Cor Aviso() { return gEscuro ? C(0x433519) : C(0xFFF4CE); }
inline Cor AvisoIc() { return gEscuro ? C(0xFCE100) : C(0x9D5D00); }
inline Cor Erro() { return gEscuro ? C(0x442726) : C(0xFDE7E9); }
inline Cor ErroIc() { return gEscuro ? C(0xFF99A4) : C(0xC42B1C); }
inline Cor Ok() { return gEscuro ? C(0x6CCB5F) : C(0x0F7B0F); }
inline Cor InfoFundo() { return gEscuro ? C(0x2B2B2B, 0.6f) : C(0xF6F6F6, 0.9f); }

inline DWORD LeReg(const wchar_t* chave, const wchar_t* nome, DWORD padrao)
{
    DWORD v = padrao, n = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, chave, nome, RRF_RT_REG_DWORD, nullptr, &v, &n);
    return v;
}
inline void LeTema()
{
    gEscuro = LeReg(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", 0) == 0;
    if (const char* t = getenv("FLUENT_TEMA")) gEscuro = std::string(t) != "claro";   // (test aid)
}
inline void LeDestaque()
{
    // AccentPalette: Light3, Light2, Light1, Base, Dark1, Dark2, Dark3 (4 bytes each)
    BYTE pal[32] = {};
    DWORD n = sizeof(pal);
    unsigned claro1 = 0x4CC2FF, escuro1 = 0x005FB8;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"AccentPalette",
                     RRF_RT_REG_BINARY, nullptr, pal, &n) == ERROR_SUCCESS && n >= 28)
    {
        auto rgb = [&](int i) { return (unsigned)(pal[i * 4] << 16 | pal[i * 4 + 1] << 8 | pal[i * 4 + 2]); };
        claro1 = rgb(2);
        escuro1 = rgb(4);
    }
    if (gEscuro) { gAcc = C(claro1); gAccHover = C(claro1, 0.9f); gAccTexto = C(0x000000); }
    else { gAcc = C(escuro1); gAccHover = C(escuro1, 0.9f); gAccTexto = C(0xFFFFFF); }
}

inline bool TemFonte(const wchar_t* nome)
{
    IDWriteFontCollection* col = nullptr;
    gDW->GetSystemFontCollection(&col);
    UINT32 i = 0;
    BOOL existe = FALSE;
    if (col) { col->FindFamilyName(nome, &i, &existe); col->Release(); }
    return existe;
}
inline bool Iniciar()
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &gD2))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&gDW))) return false;
    if (!TemFonte(L"Segoe UI Variable Text")) { gFonte = L"Segoe UI"; gFonteD = L"Segoe UI Semibold"; }
    if (!TemFonte(L"Segoe Fluent Icons")) gIcones = L"Segoe MDL2 Assets";   // (Windows 10)
    LeTema();
    LeDestaque();
    return true;
}
// Mica behind the whole window and the title bar in the theme (Windows 11); Windows 10 = a solid background
inline void AplicaJanela(HWND w)
{
    BOOL esc = gEscuro;
    DwmSetWindowAttribute(w, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &esc, sizeof(esc));
    int fundo = 2;   // DWMSBT_MAINWINDOW
    gMica = !getenv("FLUENT_SEM_MICA") && SUCCEEDED(DwmSetWindowAttribute(w, 38 /* DWMWA_SYSTEMBACKDROP_TYPE */, &fundo, sizeof(fundo)));
    MARGINS m = { gMica ? -1 : 0, gMica ? -1 : 0, gMica ? -1 : 0, gMica ? -1 : 0 };
    DwmExtendFrameIntoClientArea(w, &m);
    LeDestaque();
}

// ---- text
inline IDWriteTextFormat* Fmt(const std::wstring& fam, float pt, DWRITE_FONT_WEIGHT w,
                              DWRITE_TEXT_ALIGNMENT al = DWRITE_TEXT_ALIGNMENT_LEADING,
                              DWRITE_PARAGRAPH_ALIGNMENT pa = DWRITE_PARAGRAPH_ALIGNMENT_CENTER, bool quebra = false)
{
    IDWriteTextFormat* f = nullptr;
    gDW->CreateTextFormat(fam.c_str(), nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, pt, L"", &f);
    if (!f) return nullptr;
    f->SetTextAlignment(al);
    f->SetParagraphAlignment(pa);
    f->SetWordWrapping(quebra ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (!quebra)   // one line: "…" when it does not fit
    {
        DWRITE_TRIMMING tr { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        IDWriteInlineObject* el = nullptr;
        gDW->CreateEllipsisTrimmingSign(f, &el);
        f->SetTrimming(&tr, el);
        if (el) el->Release();
    }
    return f;
}
enum Peso { NORMAL = DWRITE_FONT_WEIGHT_NORMAL, SEMI = DWRITE_FONT_WEIGHT_SEMI_BOLD };
// one line (vertically centred in h) or, with quebra, a paragraph from the top
inline void Txt(const std::wstring& s, float x, float y, float w, float h, float pt, int peso, Cor cor,
                DWRITE_TEXT_ALIGNMENT al = DWRITE_TEXT_ALIGNMENT_LEADING, const std::wstring* fam = nullptr, bool quebra = false)
{
    if (s.empty() || w <= 0) return;
    IDWriteTextFormat* f = Fmt(fam ? *fam : gFonte, pt, (DWRITE_FONT_WEIGHT)peso, al,
                               quebra ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER, quebra);
    if (!f) return;
    ID2D1SolidColorBrush* b = nullptr;
    RT->CreateSolidColorBrush(F(cor), &b);
    RT->DrawText(s.c_str(), (UINT32)s.size(), f, D2D1::RectF(x, y, x + w, y + h), b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    b->Release();
    f->Release();
}
inline float Largura(const std::wstring& t, float pt, int peso = NORMAL, const std::wstring* fam = nullptr)
{
    float lt = 0;
    if (IDWriteTextFormat* f = Fmt(fam ? *fam : gFonte, pt, (DWRITE_FONT_WEIGHT)peso))
    {
        IDWriteTextLayout* l = nullptr;
        gDW->CreateTextLayout(t.c_str(), (UINT32)t.size(), f, 4000, 200, &l);
        DWRITE_TEXT_METRICS m {};
        if (l) { l->GetMetrics(&m); lt = m.widthIncludingTrailingWhitespace; l->Release(); }
        f->Release();
    }
    return lt;
}
// the height a paragraph takes in width w
inline float Altura(const std::wstring& t, float w, float pt)
{
    float h = 0;
    if (IDWriteTextFormat* f = Fmt(gFonte, pt, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true))
    {
        IDWriteTextLayout* l = nullptr;
        gDW->CreateTextLayout(t.c_str(), (UINT32)t.size(), f, w, 4000, &l);
        DWRITE_TEXT_METRICS m {};
        if (l) { l->GetMetrics(&m); h = m.height; l->Release(); }
        f->Release();
    }
    return h;
}
inline void Icone(wchar_t g, float x, float y, float tam, Cor cor, float caixaW, float caixaH = 0)
{
    Txt(std::wstring(1, g), x, y, caixaW, caixaH > 0 ? caixaH : caixaW, tam, NORMAL, cor, DWRITE_TEXT_ALIGNMENT_CENTER, &gIcones);
}

// ---- shapes
inline void Ret(float x, float y, float w, float h, float raio, Cor fill, Cor borda = { 0, 0, 0, 0 })
{
    ID2D1SolidColorBrush* b = nullptr;
    if (fill.a > 0)
    {
        RT->CreateSolidColorBrush(F(fill), &b);
        if (raio > 0) RT->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), raio, raio), b);
        else RT->FillRectangle(D2D1::RectF(x, y, x + w, y + h), b);
        b->Release();
    }
    if (borda.a > 0)
    {
        RT->CreateSolidColorBrush(F(borda), &b);
        RT->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 0.5f, y + 0.5f, x + w - 0.5f, y + h - 0.5f), raio, raio), b, 1.f);
        b->Release();
    }
}
inline void Grad(float x, float y, float w, float h, float raio, Cor a, Cor b2)
{
    ID2D1GradientStopCollection* st = nullptr;
    D2D1_GRADIENT_STOP s[2] = { { 0.f, F(a) }, { 1.f, F(b2) } };
    RT->CreateGradientStopCollection(s, 2, &st);
    ID2D1LinearGradientBrush* g = nullptr;
    RT->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, y), D2D1::Point2F(x + w, y + h)), st, &g);
    RT->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), raio, raio), g);
    g->Release();
    st->Release();
}

// ---- hit regions (registered while drawing; the last one drawn wins)
struct Alvo { D2D1_RECT_F r; int id; };
inline std::vector<Alvo> gAlvos;
inline void Regiao(float x, float y, float w, float h, int id) { gAlvos.push_back({ D2D1::RectF(x, y, x + w, y + h), id }); }
inline int Acerta(float x, float y)
{
    for (auto it = gAlvos.rbegin(); it != gAlvos.rend(); ++it)
        if (x >= it->r.left && x < it->r.right && y >= it->r.top && y < it->r.bottom) return it->id;
    return -1;
}

// ---- controls
// a button: primary = filled with the accent; ic = a Fluent icon before the text
inline void Botao(float x, float y, float w, float h, const std::wstring& t, bool primario, int id, wchar_t ic = 0, bool ativo = true)
{
    const bool hv = ativo && gHover == id, pr = ativo && gPress == id;
    Cor tc;
    if (primario)
    {
        Cor f = ativo ? (hv ? gAccHover : gAcc) : (gEscuro ? C(0xFFFFFF, 0.16f) : C(0x000000, 0.22f));
        if (pr) f.a *= 0.8f;
        Ret(x, y, w, h, 4, f, C(0xFFFFFF, gEscuro && ativo ? 0.08f : 0.0f));
        if (ativo) Ret(x + 1, y + h - 1, w - 2, 1, 0, C(0x000000, 0.14f));
        tc = ativo ? gAccTexto : (gEscuro ? C(0xFFFFFF, 0.53f) : C(0xFFFFFF));
    }
    else
    {
        Ret(x, y, w, h, 4, pr ? Sutil() : hv ? ControleHv() : Controle(), BordaClara());
        tc = ativo ? TxPri() : TxTer();
    }
    if (ic && !t.empty())
    {
        const float lt = Largura(t, 14);
        const float x0 = x + (w - (16 + 8 + lt)) / 2;
        Icone(ic, x0, y, 12, tc, 16, h);
        Txt(t, x0 + 24, y, lt + 4, h, 14, NORMAL, tc);
    }
    else if (ic) Icone(ic, x, y, 14, tc, w, h);
    else Txt(t, x, y, w, h, 14, NORMAL, tc, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (ativo) Regiao(x, y, w, h, id);
}
// a toggle switch (Windows 11)
inline void Chave(float x, float y, bool liga, int id)
{
    const bool hv = gHover == id;
    if (liga) Ret(x, y, 40, 20, 10, hv ? gAccHover : gAcc);
    else Ret(x, y, 40, 20, 10, hv ? SutilHv() : C(0, 0), LinhaForte());
    const float r = hv ? 7 : 6;
    const float cx = liga ? x + 30 : x + 10;
    Ret(cx - r, y + 10 - r, 2 * r, 2 * r, r, liga ? gAccTexto : TxSec());
    Regiao(x, y, 40, 20, id);
}
// an InfoBar: sev 0 information (accent), 1 warning, 2 error, 3 success
inline void BarraAviso(float x, float y, float w, float h, int sev, const std::wstring& titulo, const std::wstring& texto,
                       float reservaDir = 0)   // (room kept on the right for its buttons)
{
    const Cor fundo = sev == 1 ? Aviso() : sev == 2 ? Erro() : InfoFundo();
    const Cor ic = sev == 1 ? AvisoIc() : sev == 2 ? ErroIc() : sev == 3 ? Ok() : gAcc;
    Ret(x, y, w, h, 4, fundo, BordaClara());
    Ret(x + 16, y + (h - 20) / 2, 20, 20, 10, ic);
    const wchar_t g = sev == 0 ? 0xE946 : sev == 3 ? 0xE73E : sev == 2 ? 0xE711 : 0xE814;
    Icone(g, x + 16, y + (h - 20) / 2, 10, gEscuro ? C(0x000000) : C(0xFFFFFF), 20);
    const float tw = titulo.empty() ? 0 : Largura(titulo, 14, SEMI) + 12;
    Txt(titulo, x + 48, y, tw, h, 14, SEMI, TxPri());
    Txt(texto, x + 48 + tw, y, w - 48 - tw - 16 - reservaDir, h, 14, NORMAL, TxPri());
}

}   // namespace Fluent
