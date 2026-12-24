#pragma once
// camera_qr.h: (23/12/2026) the 3DS camera, for the game's QR Scanner. The game reads the code by itself: here it only gets a picture to look
// at, chosen by the player while the scanner is open: a file dropped on the window, Ctrl+V (a picture or a file copied) or the menu.
// Included by main.cpp. Test aid: PORTE_QR=<picture> (as if it had been dropped as soon as the camera opens).
#include <wincodec.h>
#include <shellapi.h>
#include "core/frontend/camera/factory.h"
#include "core/hle/service/cam/cam.h"
namespace CameraQr
{
struct Foto { int w = 0, h = 0; std::vector<u8> bgra; u8 fundo[3] = { 255, 255, 255 }; };
static std::mutex trava;
static std::shared_ptr<const Foto> foto;   // what the camera sees (none: grey)
static std::atomic<unsigned> versao{ 1 };  // changes with it
static std::atomic<int> ligadas{ 0 };      // cameras filming now
static bool Ativa() { return ligadas > 0; }

// the empty border around what matters (one colour, as in the corner): cut, so the code gets as big as it can
static void Apara(Foto& f)
{
    const u8* c = f.bgra.data();
    auto linha = [&](int y) { for (int x = 0; x < f.w; x++) for (int q = 0; q < 3; q++) if (std::abs(f.bgra[((size_t)y * f.w + x) * 4 + q] - c[q]) > 48) return false; return true; };
    int t = 0, b = f.h;
    while (t < f.h && linha(t)) t++;
    if (t == f.h) return;   // (all of one colour)
    while (b > t + 1 && linha(b - 1)) b--;
    auto coluna = [&](int x) { for (int y = t; y < b; y++) for (int q = 0; q < 3; q++) if (std::abs(f.bgra[((size_t)y * f.w + x) * 4 + q] - c[q]) > 48) return false; return true; };
    int l = 0, r = f.w;
    while (l < f.w - 1 && coluna(l)) l++;
    while (r > l + 1 && coluna(r - 1)) r--;
    Foto n;
    n.w = r - l; n.h = b - t;
    n.bgra.resize((size_t)n.w * n.h * 4);
    for (int y = 0; y < n.h; y++) memcpy(&n.bgra[(size_t)y * n.w * 4], &f.bgra[((size_t)(y + t) * f.w + l) * 4], (size_t)n.w * 4);
    for (int q = 0; q < 3; q++) n.fundo[q] = c[q];
    f = std::move(n);
}
// the whole picture in the part of the frame the scanner shows (about 78% of its height), with a margin around (a QR code needs it),
// as the camera's own format
static std::vector<u16> Quadro(const Foto* f, int W, int H, bool rgb, bool fh, bool fv)
{
    std::vector<u8> c((size_t)W * H * 3, 96);   // b, g, r
    if (f && f->w > 0 && f->h > 0)
    {
        for (size_t i = 0; i < c.size(); i++) c[i] = f->fundo[i % 3];
        const double k = std::min(W * 0.86 / f->w, H * 0.70 / f->h);
        const int dw = std::max(1, (int)(f->w * k)), dh = std::max(1, (int)(f->h * k)), x0 = (W - dw) / 2, y0 = (H - dh) / 2;
        for (int y = 0; y < dh; y++)
        {
            const int sy0 = (int)((long long)y * f->h / dh), sy1 = std::max(sy0 + 1, (int)((long long)(y + 1) * f->h / dh));
            for (int x = 0; x < dw; x++)
            {
                const int sx0 = (int)((long long)x * f->w / dw), sx1 = std::max(sx0 + 1, (int)((long long)(x + 1) * f->w / dw));
                unsigned s[3] = {}, n = 0;   // (the mean of what falls on this point)
                for (int j = sy0; j < sy1 && j < f->h; j++)
                    for (int i = sx0; i < sx1 && i < f->w; i++, n++)
                        for (int q = 0; q < 3; q++) s[q] += f->bgra[((size_t)j * f->w + i) * 4 + q];
                u8* d = &c[((size_t)(y0 + y) * W + x0 + x) * 3];
                for (int q = 0; q < 3; q++) d[q] = (u8)(s[q] / std::max(1u, n));
            }
        }
    }
    std::vector<u16> r((size_t)W * H);
    auto px = [&](int x, int y) { return &c[((size_t)(fv ? H - 1 - y : y) * W + (fh ? W - 1 - x : x)) * 3]; };
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
        {
            const u8* p = px(x, y);
            if (rgb) { r[(size_t)y * W + x] = (u16)((p[2] >> 3) << 11 | (p[1] >> 2) << 5 | p[0] >> 3); continue; }
            const u8* a = px(x & ~1, y);   // (YUV 4:2:2: two points share the colour)
            const int Y = (299 * p[2] + 587 * p[1] + 114 * p[0]) / 1000;
            const int uv = x & 1 ? 128 + (500 * a[2] - 419 * a[1] - 81 * a[0]) / 1000 : 128 + (-169 * a[2] - 331 * a[1] + 500 * a[0]) / 1000;
            r[(size_t)y * W + x] = (u16)(std::clamp(Y, 0, 255) | std::clamp(uv, 0, 255) << 8);
        }
    return r;
}
class Camera3ds final : public Camera::CameraInterface
{
public:
    explicit Camera3ds(Service::CAM::Flip f) { Vira(f, bh, bv); fh = bh; fv = bv; }
    ~Camera3ds() override { StopCapture(); }
    void StartCapture() override { if (!on) { on = true; ligadas++; } }
    void StopCapture() override { if (on) { on = false; ligadas--; } }
    void SetResolution(const Service::CAM::Resolution& r) override { W = r.width; H = r.height; pronto = 0; }
    void SetFlip(Service::CAM::Flip f) override { bool h, v; Vira(f, h, v); fh = bh ^ h; fv = bv ^ v; pronto = 0; }
    void SetEffect(Service::CAM::Effect) override {}
    void SetFormat(Service::CAM::OutputFormat f) override { rgb = f == Service::CAM::OutputFormat::RGB565; pronto = 0; }
    void SetFrameRate(Service::CAM::FrameRate) override {}
    std::vector<u16> ReceiveFrame() override
    {
        if (const unsigned v = versao; v != pronto)
        {
            std::shared_ptr<const Foto> f;
            { std::lock_guard l(trava); f = foto; }
            quadro = Quadro(f.get(), W, H, rgb, fh, fv);
            pronto = v;
            fprintf(stderr, "câmera: %dx%d %s, %s\n", W, H, rgb ? "RGB565" : "YUV422", f ? "com imagem" : "sem imagem");
        }
        if (quadro.size() != (size_t)W * H) { pronto = 0; return std::vector<u16>((size_t)W * H, rgb ? 0 : 0x8000); }   // (the size changed meanwhile)
        return quadro;
    }
    bool IsPreviewAvailable() override { return true; }
private:
    static void Vira(Service::CAM::Flip f, bool& h, bool& v)
    {
        h = f == Service::CAM::Flip::Horizontal || f == Service::CAM::Flip::Reverse;
        v = f == Service::CAM::Flip::Vertical || f == Service::CAM::Flip::Reverse;
    }
    bool on = false, rgb = false, bh = false, bv = false, fh = false, fv = false;
    int W = 0, H = 0;
    unsigned pronto = 0;
    std::vector<u16> quadro;
};
class Fabrica final : public Camera::CameraFactory
{
public:
    std::unique_ptr<Camera::CameraInterface> Create(const std::string&, const Service::CAM::Flip& f) override { return std::make_unique<Camera3ds>(f); }
};
static void Prepara()   // before the game's system starts
{
    Camera::RegisterFactory("porte_qr", std::make_unique<Fabrica>());
    for (auto& n : Settings::values.camera_name) n = "porte_qr";
}

// ---- the picture
static bool Mostra(std::shared_ptr<Foto> f)
{
    const bool ok = f && f->w > 0 && f->h > 0;
    if (ok)
    {
        for (size_t i = 0; i < f->bgra.size(); i += 4)   // (see-through = white)
            for (int q = 0; q < 3; q++) f->bgra[i + q] = (u8)((f->bgra[i + q] * f->bgra[i + 3] + 255u * (255u - f->bgra[i + 3])) / 255u);
        Apara(*f);
    }
    if (ok) { { std::lock_guard l(trava); foto = std::move(f); } versao++; }
    Toast(ok ? T("Imagem na câmera", "Picture on the camera") : T("Não consegui abrir essa imagem", "Could not open that picture"));
    return ok;
}
// any picture Windows can open (png, jpg, bmp, gif, webp...)
static std::shared_ptr<Foto> Decodifica(const std::wstring& arq, HBITMAP bmp = nullptr)
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::shared_ptr<Foto> r;
    IWICImagingFactory* w = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICBitmap* bm = nullptr;
    IWICFormatConverter* cv = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&w))))
    {
        IWICBitmapSource* src = nullptr;
        if (bmp) { if (SUCCEEDED(w->CreateBitmapFromHBITMAP(bmp, nullptr, WICBitmapIgnoreAlpha, &bm))) src = bm; }
        else if (SUCCEEDED(w->CreateDecoderFromFilename(arq.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) && SUCCEEDED(dec->GetFrame(0, &fr))) src = fr;
        UINT W = 0, H = 0;
        if (src && SUCCEEDED(src->GetSize(&W, &H)) && W && H && W <= 16384 && H <= 16384 && (u64)W * H <= 64u << 20 &&
            SUCCEEDED(w->CreateFormatConverter(&cv)) &&
            SUCCEEDED(cv->Initialize(src, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        {
            r = std::make_shared<Foto>();
            r->w = (int)W; r->h = (int)H;
            r->bgra.resize((size_t)W * H * 4);
            if (FAILED(cv->CopyPixels(nullptr, W * 4, (UINT)r->bgra.size(), r->bgra.data()))) r.reset();
        }
    }
    if (cv) cv->Release();
    if (bm) bm->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    if (w) w->Release();
    if (SUCCEEDED(com)) CoUninitialize();
    return r;
}
static bool Arquivo(const std::wstring& arq) { return Mostra(Decodifica(arq)); }
static void Cola()   // Ctrl+V: a file copied, or the picture itself
{
    std::wstring arq;
    std::shared_ptr<Foto> f;
    if (!OpenClipboard(nullptr)) return;
    if (HANDLE h = GetClipboardData(CF_HDROP))
    {
        wchar_t b[MAX_PATH * 4] = L"";
        if (DragQueryFileW((HDROP)h, 0, b, MAX_PATH * 4)) arq = b;
    }
    else if (HANDLE hb = GetClipboardData(CF_BITMAP)) f = Decodifica({}, (HBITMAP)hb);
    CloseClipboard();
    if (!arq.empty()) Arquivo(arq);
    else if (f) Mostra(f);
    else Toast(T("Não há uma imagem copiada", "There is no picture copied"));
}
static void Escolhe()   // (the menu, for who plays with a controller)
{
    if (getenv("PORTE_HIDDEN")) return;   // (background tests never open windows)
    wchar_t b[MAX_PATH * 4] = L"";
    OPENFILENAMEW o { sizeof(o) };
    o.lpstrFilter = L"PNG, JPG, BMP, WEBP, GIF\0*.png;*.jpg;*.jpeg;*.bmp;*.webp;*.gif\0";
    o.lpstrFile = b;
    o.nMaxFile = MAX_PATH * 4;
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&o)) Arquivo(b);
}
static void Tick()   // every turn of the main loop: says what to do when the camera opens
{
    static double fechou = -1;
    static bool antes = false;
    const bool a = Ativa();
    const double t = SDL_GetTicks64() / 1000.0;
    if (a && !antes && (fechou < 0 || t - fechou > 2))   // (the game closes and opens it again by itself)
    {
        if (const wchar_t* q = _wgetenv(L"PORTE_QR")) Arquivo(q);
        else Toast(T("Câmera: arraste a imagem do QR para a janela, ou copie e aperte Ctrl+V", "Camera: drop the QR picture on the window, or copy it and press Ctrl+V"), 9000);
    }
    if (!a && antes) fechou = t;
    if (!a && fechou >= 0 && t - fechou > 5) { fechou = -1; { std::lock_guard l(trava); foto.reset(); } versao++; }   // (scanner closed: the next one starts empty)
    antes = a;
}
}   // namespace CameraQr
