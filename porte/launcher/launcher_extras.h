// (0.9) three pages of the launcher: Mods (several at once, in order), Capturas (the screenshots) and Novidades (the
// notes of this version + the posts of GitHub Discussions > Announcements). Included by launcher.cpp after the helpers.
//
// Hit ids: 110-113 game (Mods), 120-159 turn a mod on / off, 160-199 up, 200-239 down, 240 mods folder, 241 read again;
// 300-329 a screenshot, 330 screenshots folder, 331 / 332 page; 400-419 an announcement, 420 Discussions, 421 the release,
// 422 look again
#pragma once
// (<wincodec.h> and <thread> are included at the top of launcher.cpp: outside its namespaces)

#define WM_NOVIDADES (WM_APP + 40)
#include "json_texto.h"

namespace Extras {
namespace fs = std::filesystem;

// ---------------------------------------------------------------------------------------------------------------- Mods
// the same library and list as the game (frontend/mods_multi.h): <data>\mods\<game>\<ModName>\romfs\...,
// <data>\mods\<game>\ativos.txt (one name per line, the first one wins); the game builds what the emulator reads
struct ModInfo { std::wstring nome; bool ligado = false; int pos = 0; bool romfs = false, codigo = false; int arquivos = 0, cobertos = 0; };
inline std::vector<ModInfo> gMods;
inline int gModsTopo = 0, gModsVisiveis = 6;

inline std::wstring LibDir() { return AppData() + L"mods\\" + Wide(gCards[gSel].jogo->nome) + L"\\"; }

inline std::vector<std::wstring> LeAtivos(const std::wstring& lib)
{
    std::vector<std::wstring> v;
    std::ifstream f((lib + L"ativos.txt").c_str());
    for (std::string l; std::getline(f, l);)
    {
        if (l.rfind("\xEF\xBB\xBF", 0) == 0) l.erase(0, 3);   // (24/12: Notepad's mark, it hid the first mod)
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (l.empty() || l[0] == '#') continue;
        const std::wstring n = Wide(l);
        if (n.find_first_of(L"<>:\"/\\|?*") != std::wstring::npos || n == L"." || n == L"..") continue;
        if (std::find(v.begin(), v.end(), n) == v.end()) v.push_back(n);
    }
    return v;
}
inline bool GravaAtivos(const std::wstring& lib, const std::vector<std::wstring>& v)
{
    SHCreateDirectoryExW(nullptr, lib.substr(0, lib.size() - 1).c_str(), nullptr);
    const std::wstring tmp = lib + L"ativos.txt.tmp";
    {
        std::ofstream f(tmp.c_str(), std::ios::binary);
        f << "# mods ligados, um por linha; o primeiro ganha quando dois mudam o mesmo arquivo (Alola PC)\n";
        for (const auto& n : v) f << Utf8(n) << "\n";
        if (!f.good()) return false;
    }
    return MoveFileExW(tmp.c_str(), (lib + L"ativos.txt").c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}
inline std::vector<std::wstring> ArquivosDe(const fs::path& mod)
{
    std::vector<std::wstring> v;
    for (const wchar_t* sub : { L"romfs", L"romfs_ext" })
    {
        std::error_code ec;
        const fs::path base = mod / sub;
        if (!fs::is_directory(base, ec)) continue;
        for (fs::recursive_directory_iterator it(base, ec), fim; !ec && it != fim; it.increment(ec))
        {
            std::error_code e2;
            if (it->is_regular_file(e2)) v.push_back(fs::relative(it->path(), mod, e2).wstring());
        }
    }
    return v;
}
inline void CarregaMods()
{
    gMods.clear();
    const std::wstring lib = LibDir();
    const auto ativos = LeAtivos(lib);
    std::vector<std::wstring> nomes = ativos;   // (the ones on first, in their order, then the rest of the library)
    std::vector<std::wstring> resto;
    std::error_code ec;
    for (fs::directory_iterator it(fs::path(lib), ec), fim; !ec && it != fim; it.increment(ec))
    {
        std::error_code e2;
        if (!it->is_directory(e2)) continue;
        const std::wstring n = it->path().filename().wstring();
        if (std::find(nomes.begin(), nomes.end(), n) == nomes.end()) resto.push_back(n);
    }
    std::sort(resto.begin(), resto.end());
    nomes.insert(nomes.end(), resto.begin(), resto.end());
    std::vector<std::wstring> dados;   // (the files of the mods above: what covers the ones below)
    for (const auto& n : nomes)
    {
        const fs::path d = fs::path(lib) / n;
        if (!fs::is_directory(d, ec)) continue;   // (on the list but gone from the library)
        ModInfo m;
        m.nome = n;
        const auto p = std::find(ativos.begin(), ativos.end(), n);
        m.ligado = p != ativos.end();
        m.pos = m.ligado ? (int)(p - ativos.begin()) + 1 : 0;
        m.romfs = fs::is_directory(d / L"romfs", ec) || fs::is_directory(d / L"romfs_ext", ec);
        m.codigo = fs::exists(d / L"exefs", ec) || fs::exists(d / L"code.ips", ec) || fs::exists(d / L"code.bin", ec);
        if (m.romfs)
        {
            const auto a = ArquivosDe(d);
            m.arquivos = (int)a.size();
            if (m.ligado)
            {
                for (const auto& x : a) if (std::find(dados.begin(), dados.end(), x) != dados.end()) m.cobertos++;
                dados.insert(dados.end(), a.begin(), a.end());
            }
        }
        gMods.push_back(m);
    }
    gModsTopo = std::clamp(gModsTopo, 0, std::max(0, (int)gMods.size() - 1));
}
inline void AlternaMod(HWND w, int i)
{
    if (i < 0 || i >= (int)gMods.size()) return;
    const ModInfo& m = gMods[i];
    auto v = LeAtivos(LibDir());
    if (m.ligado) v.erase(std::remove(v.begin(), v.end(), m.nome), v.end());
    else
    {
        if (!m.romfs) { Status(w, T(L"Este mod não tem a pasta romfs dentro (NomeDoMod\\romfs\\...): o jogo não leria.", L"This mod has no romfs folder inside (ModName\\romfs\\...): the game would not read it.")); return; }
        v.push_back(m.nome);
    }
    if (!GravaAtivos(LibDir(), v)) Status(w, T(L"Não consegui salvar a lista de mods.", L"Could not save the mods list."));
    else Status(w, T(L"Mods mudaram: valem na próxima vez que o jogo abrir.", L"Mods changed: they take effect the next time the game opens."));
    CarregaMods();
}
inline void MoveMod(int i, int d)
{
    if (i < 0 || i >= (int)gMods.size() || !gMods[i].ligado) return;
    auto v = LeAtivos(LibDir());
    const auto it = std::find(v.begin(), v.end(), gMods[i].nome);
    if (it == v.end()) return;
    const int a = (int)(it - v.begin());
    int b = a + d;   // (24/12: a mod on the list whose folder is gone is not on the screen: jumped over, or the button seemed dead)
    std::error_code ec;
    while (b >= 0 && b < (int)v.size() && !fs::is_directory(fs::path(LibDir()) / v[b], ec)) b += d;
    if (b < 0 || b >= (int)v.size()) return;
    std::swap(v[a], v[b]);
    GravaAtivos(LibDir(), v);
    CarregaMods();
}

inline void PaginaMods(float px, float pw, float y, float H)
{
    Txt(T(L"Ligue quantos mods quiser. Quando dois mudam o mesmo arquivo, ganha o que está mais acima. Nada é copiado: o jogo junta "
          L"os mods ao abrir, e as mudanças valem na próxima vez que ele abrir.",
          L"Turn on as many mods as you like. When two change the same file, the one higher up wins. Nothing is copied: the game "
          L"joins the mods when it opens, and changes take effect the next time it opens."),
        px, y, pw, 44, 13, Fluent::NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
    y += 52;
    float bx = px;
    for (int i = 0; i < 4; i++)
    {
        const std::wstring n = gCards[i].nome;
        const float bw = Fluent::Largura(n, 14) + 32;
        const bool s = i == gSel, hv = Fluent::gHover == 110 + i;
        Ret(bx, y, bw, 32, 16, s ? Fluent::gAcc : hv ? Fluent::ControleHv() : Fluent::Controle(), s ? Cor { 0, 0, 0, 0 } : Fluent::BordaClara());
        Txt(n, bx, y, bw, 32, 14, Fluent::NORMAL, s ? Fluent::gAccTexto : TxPri(), DWRITE_TEXT_ALIGNMENT_CENTER);
        Regiao(bx, y, bw, 32, 110 + i);
        bx += bw + 8;
    }
    y += 44;   // (the buttons on their own row: the long game names reached them)
    Botao(px, y, 160, 32, T(L"Pasta de mods", L"Mods folder"), false, 240, 0xE838);
    Botao(px + 168, y, 142, 32, T(L"Ler de novo", L"Read again"), false, 241, 0xE72C);
    // (23/12, the owner) texture mods are heavier: said here, before one is put in
    Icone(0xE946, px + 324, y, 14, TxSec(), 20, 34);
    Txt(T(L"Mods de textura HD deixam o jogo um pouco mais pesado: usam mais memória RAM e mais da placa de vídeo.",
          L"HD texture mods make the game a little heavier: they use more RAM and more of the graphics card."),
        px + 350, y - 2, pw - 350, 38, 12, Fluent::NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
    y += 46;
    if (gMods.empty())
    {
        Ret(px, y, pw, 100, 8, Fluent::Cartao(), Fluent::Borda());
        Icone(0xE74C, px + 20, y, 20, TxSec(), 40, 100);
        Txt(std::wstring(T(L"Nenhum mod do ", L"No mods for ")) + gCards[gSel].nome +
                T(L" ainda. Ponha cada mod numa pasta dentro da pasta de mods, com a pasta romfs do mod dentro (NomeDoMod\\romfs\\...).",
                  L" yet. Put each mod in a folder inside the mods folder, with the mod's romfs folder in it (ModName\\romfs\\...)."),
            px + 72, y + 14, pw - 92, 72, 13, Fluent::NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
        return;
    }
    int mostrados = 0;
    for (int k = 0; gModsTopo + k < (int)gMods.size() && k < 40 && y + 64 <= H - 70; k++, mostrados++)
    {
        const int i = gModsTopo + k;
        const ModInfo& m = gMods[i];
        const bool hv = Fluent::gHover == 120 + k;
        Ret(px, y, pw, 60, 4, hv ? Fluent::CartaoHv() : Fluent::Cartao(), Fluent::Borda());
        Regiao(px, y, pw - 200, 60, 120 + k);
        Fluent::Chave(px + 18, y + 18, m.ligado, 120 + k);
        Txt(m.nome, px + 76, y + 8, pw - 300, 24, 14, Fluent::SEMI, TxPri());
        std::wstring sub;
        if (m.codigo && !m.romfs) sub = T(L"Mod de código: não funciona aqui (o código do jogo é recompilado)", L"Code mod: does not work here (the game's code is recompiled)");
        else if (!m.romfs) sub = T(L"Falta a pasta romfs dentro do mod", L"The romfs folder is missing inside the mod");
        else
        {
            wchar_t b[160];
            if (m.ligado)
                swprintf(b, 160, T(L"%dº na lista  ·  %d arquivos%ls", L"#%d on the list  ·  %d files%ls"), m.pos, m.arquivos,
                         m.cobertos ? (std::wstring(L"  ·  ") + std::to_wstring(m.cobertos) + (m.cobertos == 1 ? T(L" coberto por um mod acima", L" covered by a mod above") : T(L" cobertos por um mod acima", L" covered by a mod above"))).c_str() : L"");
            else swprintf(b, 160, T(L"Desligado  ·  %d arquivos", L"Off  ·  %d files"), m.arquivos);
            sub = b;
        }
        Txt(sub, px + 76, y + 30, pw - 300, 22, 12, Fluent::NORMAL, m.romfs ? TxSec() : Fluent::AvisoIc());
        if (m.ligado)
        {
            Botao(px + pw - 104, y + 14, 40, 32, L"", false, 160 + k, 0xE70E, m.pos > 1);   // up
            Botao(px + pw - 56, y + 14, 40, 32, L"", false, 200 + k, 0xE70D, m.pos < (int)LeAtivos(LibDir()).size());   // down
        }
        y += 64;
    }
    gModsVisiveis = std::max(1, mostrados);
    if (mostrados < (int)gMods.size())
    {
        wchar_t b[160];
        swprintf(b, 160, T(L"%d a %d de %d mods · role com a roda do mouse", L"%d to %d of %d mods · scroll with the mouse wheel"),
                 gModsTopo + 1, gModsTopo + mostrados, (int)gMods.size());
        Txt(b, px, y, pw, 24, 12, Fluent::NORMAL, TxTer());
    }
}

// ------------------------------------------------------------------------------------------------------------ Capturas
struct Foto { std::wstring arq; FILETIME t {}; ID2D1Bitmap* bmp = nullptr; ID2D1RenderTarget* de = nullptr; bool falhou = false; float w = 0, h = 0; };
inline std::vector<Foto> gFotos;
inline int gFotosPag = 0, gFotosPorPag = 9;
inline IWICImagingFactory* gWic = nullptr;

inline std::wstring PastaFotos() { return AppData() + L"capturas\\"; }
inline void EsqueceMiniaturas() { for (auto& f : gFotos) { if (f.bmp) f.bmp->Release(); f.bmp = nullptr; f.de = nullptr; f.falhou = false; } }
inline void SoltaFotos() { for (auto& f : gFotos) if (f.bmp) f.bmp->Release(); gFotos.clear(); }
inline void CarregaFotos()
{
    SoltaFotos();
    for (const wchar_t* padrao : { L"*.bmp", L"*.png", L"*.jpg" })
    {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((PastaFotos() + padrao).c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do { Foto f; f.arq = fd.cFileName; f.t = fd.ftLastWriteTime; gFotos.push_back(f); } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(gFotos.begin(), gFotos.end(), [](const Foto& a, const Foto& b) { return CompareFileTime(&a.t, &b.t) > 0; });   // newest first
    gFotosPag = std::clamp(gFotosPag, 0, std::max(0, ((int)gFotos.size() - 1) / std::max(1, gFotosPorPag)));
}
// a screenshot as a small picture for the grid (decoded by Windows: WIC), made once per drawing target
inline ID2D1Bitmap* Miniatura(Foto& f)
{
    if (f.bmp && f.de == Fluent::RT) return f.bmp;
    if (f.bmp) { f.bmp->Release(); f.bmp = nullptr; }
    if (f.falhou || !Fluent::RT) return nullptr;
    if (!gWic)
    {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&gWic)))) { f.falhou = true; return nullptr; }
    }
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICBitmapScaler* esc = nullptr;
    IWICFormatConverter* conv = nullptr;
    bool ok = SUCCEEDED(gWic->CreateDecoderFromFilename((PastaFotos() + f.arq).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
              SUCCEEDED(dec->GetFrame(0, &fr));
    UINT w = 0, h = 0;
    if (ok) ok = SUCCEEDED(fr->GetSize(&w, &h)) && w && h;
    if (ok)
    {
        const UINT tw = std::min<UINT>(w, 360), th = std::max<UINT>(1, (UINT)((double)h * tw / w));
        ok = SUCCEEDED(gWic->CreateBitmapScaler(&esc)) && SUCCEEDED(esc->Initialize(fr, tw, th, WICBitmapInterpolationModeFant)) &&
             SUCCEEDED(gWic->CreateFormatConverter(&conv)) &&
             SUCCEEDED(conv->Initialize(esc, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
             SUCCEEDED(Fluent::RT->CreateBitmapFromWicBitmap(conv, nullptr, &f.bmp));
        f.w = (float)tw; f.h = (float)th;
    }
    if (conv) conv->Release();
    if (esc) esc->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    if (!ok) { f.falhou = true; if (f.bmp) { f.bmp->Release(); f.bmp = nullptr; } return nullptr; }
    f.de = Fluent::RT;
    return f.bmp;
}
inline std::wstring DataDaFoto(const Foto& f)
{
    FILETIME l;
    SYSTEMTIME s;
    FileTimeToLocalFileTime(&f.t, &l);
    FileTimeToSystemTime(&l, &s);
    wchar_t b[48];
    if (EN()) swprintf(b, 48, L"%04u-%02u-%02u %02u:%02u", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute);
    else swprintf(b, 48, L"%02u/%02u/%04u %02u:%02u", s.wDay, s.wMonth, s.wYear, s.wHour, s.wMinute);
    return b;
}
inline void PaginaCapturas(float px, float pw, float y, float H)
{
    const std::wstring oque = T(L"As capturas de tela do jogo (F12) e do modo foto (F9). Clique numa para abrir.", L"The game's screenshots (F12) and photo mode pictures (F9). Click one to open it.");
    if (Fluent::Largura(oque, 13) > pw - 330) Txt(oque, px, y - 1, pw - 330, 36, 12, Fluent::NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
    else Txt(oque, px, y, pw - 330, 32, 13, Fluent::NORMAL, TxSec());
    Botao(px + pw - 172, y, 172, 32, T(L"Pasta das capturas", L"Screenshots folder"), false, 330, 0xE838);
    y += 48;
    if (gFotos.empty())
    {
        Ret(px, y, pw, 84, 8, Fluent::Cartao(), Fluent::Borda());
        Icone(0xE722, px + 20, y, 20, TxSec(), 40, 84);
        Txt(T(L"Ainda não há capturas. No jogo, aperte F12 (ou Esc > Jogo > Captura de tela).", L"No screenshots yet. In the game, press F12 (or Esc > Game > Screenshot)."),
            px + 72, y, pw - 92, 84, 14, Fluent::NORMAL, TxSec());
        return;
    }
    const int cols = pw >= 760 ? 3 : 2;
    const float gap = 12, cw = (pw - gap * (cols - 1)) / cols, ch = cw * 0.62f + 30;
    const int linhas = std::max(1, (int)((H - 70 - y - 40) / (ch + gap)));
    gFotosPorPag = cols * linhas;
    const int paginas = std::max(1, ((int)gFotos.size() + gFotosPorPag - 1) / gFotosPorPag);
    gFotosPag = std::clamp(gFotosPag, 0, paginas - 1);
    for (int k = 0; k < gFotosPorPag && k < 30; k++)
    {
        const int i = gFotosPag * gFotosPorPag + k;
        if (i >= (int)gFotos.size()) break;
        const float x = px + (k % cols) * (cw + gap), yy = y + (k / cols) * (ch + gap);
        const bool hv = Fluent::gHover == 300 + k;
        Ret(x, yy, cw, ch, 6, hv ? Fluent::CartaoHv() : Fluent::Cartao(), Fluent::Borda());
        const float iw = cw - 12, ih = ch - 36;
        if (ID2D1Bitmap* b = Miniatura(gFotos[i]))
        {
            const float esc = std::min(iw / gFotos[i].w, ih / gFotos[i].h), dw = gFotos[i].w * esc, dh = gFotos[i].h * esc;
            const D2D1_RECT_F r = D2D1::RectF(x + 6 + (iw - dw) / 2, yy + 6 + (ih - dh) / 2, x + 6 + (iw + dw) / 2, yy + 6 + (ih + dh) / 2);
            Fluent::RT->DrawBitmap(b, r, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        else Icone(0xE722, x, yy, 22, TxTer(), cw, ih + 12);
        Txt(DataDaFoto(gFotos[i]), x + 8, yy + ch - 28, cw - 16, 24, 12, Fluent::NORMAL, TxSec());
        Regiao(x, yy, cw, ch, 300 + k);
    }
    const float by = y + linhas * (ch + gap) + 4;
    if (paginas > 1)
    {
        Botao(px, by, 40, 32, L"", false, 331, 0xE76B, gFotosPag > 0);
        Botao(px + 48, by, 40, 32, L"", false, 332, 0xE76C, gFotosPag < paginas - 1);
    }
    wchar_t b[96];
    swprintf(b, 96, T(L"%d capturas  ·  página %d de %d", L"%d screenshots  ·  page %d of %d"), (int)gFotos.size(), gFotosPag + 1, paginas);
    Txt(b, px + (paginas > 1 ? 100 : 0), by, pw - 100, 32, 12, Fluent::NORMAL, TxTer());
}

// ----------------------------------------------------------------------------------------------------------- Novidades
// GitHub's public API, no account: the Discussions (only the Announcements category) and the release of this version.
// Kept in <data>\novidades_*.json and looked at again after 3 hours (the API allows 60 requests an hour per connection)
struct Anuncio { std::wstring titulo, data, trecho, url; };
inline std::vector<Anuncio> gAnuncios;
inline std::wstring gNotas, gNotasUrl;
inline bool gNovBuscando = false, gNovFalhou = false;

inline std::wstring CacheNov(const wchar_t* nome) { return AppData() + L"novidades_" + nome + L".json"; }
inline std::string LeTudo(const std::wstring& p)
{
    std::ifstream f(p.c_str(), std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), {});
}
// markdown -> plain text for the window: titles, bold and links lose their marks, list items get a dot
inline std::wstring Limpa(const std::string& md, size_t max = 0)
{
    std::string o;
    std::istringstream in(md);
    for (std::string l; std::getline(in, l);)
    {
        while (!l.empty() && l.back() == '\r') l.pop_back();
        size_t i = 0;
        while (i < l.size() && (l[i] == '#' || l[i] == ' ' || l[i] == '>')) i++;
        std::string s = l.substr(i);
        if (s.rfind("- ", 0) == 0 || s.rfind("* ", 0) == 0) s = "\xE2\x80\xA2 " + s.substr(2);
        std::string t;
        for (size_t k = 0; k < s.size(); k++)
        {
            if (s.compare(k, 2, "**") == 0 || s.compare(k, 2, "__") == 0) { k++; continue; }
            if (s[k] == '`') continue;
            if (s[k] == '[')   // [text](link) -> text
            {
                const size_t fe = s.find("](", k), fp = fe == std::string::npos ? std::string::npos : s.find(')', fe);
                if (fe != std::string::npos && fp != std::string::npos) { t += s.substr(k + 1, fe - k - 1); k = fp; continue; }
            }
            t += s[k];
        }
        if (t.find("<img") != std::string::npos || t.find("<!--") != std::string::npos) continue;
        o += t + "\n";
        if (max && o.size() > max)
        {
            size_t q = max;
            while (q && ((unsigned char)o[q] & 0xC0) == 0x80) q--;   // (24/12: never in the middle of a letter)
            o.resize(q);
            o += "\xE2\x80\xA6";
            break;
        }
    }
    while (!o.empty() && (o.back() == '\n' || o.back() == ' ')) o.pop_back();
    return Wide(o);
}
inline void LeCacheNov()
{
    gAnuncios.clear();
    const std::string dj = LeTudo(CacheNov(L"discussoes"));
    Atualiza::Membros(dj, 0, [&](const std::string&, size_t a, size_t) {
        Anuncio an;
        std::string cat, corpo;
        Atualiza::Membros(dj, a, [&](const std::string& k, size_t va, size_t vb) {
            const std::string v = dj.substr(va, vb - va);
            if (k == "title") an.titulo = Wide(TextoJson(v));
            else if (k == "html_url") an.url = Wide(TextoJson(v));
            else if (k == "created_at") { const std::string d = TextoJson(v); if (d.size() >= 10) an.data = Wide(EN() ? d.substr(0, 10) : d.substr(8, 2) + "/" + d.substr(5, 2) + "/" + d.substr(0, 4)); }
            else if (k == "body") corpo = TextoJson(v);
            else if (k == "category") Atualiza::Membros(dj, va, [&](const std::string& k2, size_t xa, size_t xb) { if (k2 == "name") cat = Atualiza::Texto(dj.substr(xa, xb - xa)); });
        });
        if (cat != "Announcements" || an.titulo.empty() || gAnuncios.size() >= 6) return;
        an.trecho = Limpa(corpo, 260);
        gAnuncios.push_back(an);
    });
    gNotas.clear();
    const std::string rj = LeTudo(CacheNov(L"releases"));
    const std::string alvo = std::string("v") + PORTE_VERSAO;
    Atualiza::Membros(rj, 0, [&](const std::string&, size_t a, size_t) {
        std::string tag, corpo, url;
        Atualiza::Membros(rj, a, [&](const std::string& k, size_t va, size_t vb) {
            const std::string v = rj.substr(va, vb - va);
            if (k == "tag_name") tag = Atualiza::Texto(v);
            else if (k == "body") corpo = TextoJson(v);
            else if (k == "html_url") url = Atualiza::Texto(v);
        });
        if (gNotas.empty() && tag.rfind(alvo, 0) == 0 && (tag.size() == alvo.size() || tag[alvo.size()] == '-')) { gNotas = Limpa(corpo, 1800); gNotasUrl = Wide(url); }
    });
}
inline bool CacheVelho(const std::wstring& p)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a)) return true;
    FILETIME agora;
    GetSystemTimeAsFileTime(&agora);
    const ULONGLONG t = ((ULONGLONG)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime,
                    n = ((ULONGLONG)agora.dwHighDateTime << 32) | agora.dwLowDateTime;
    return n - t > 3ull * 3600 * 10000000;
}
// looks again in the background when the files are older than 3 hours (forcar: now); WM_NOVIDADES when done
inline void BuscaNovidades(HWND w, bool forcar)
{
    LeCacheNov();
    if (gNovBuscando || getenv("LAUNCHER_SEM_NOVIDADES")) return;
    if (!forcar && !CacheVelho(CacheNov(L"discussoes")) && !CacheVelho(CacheNov(L"releases"))) return;
    gNovBuscando = true;
    std::thread([w] {
        std::string d, r;
        const bool okD = HttpGet(L"https://api.github.com/repos/1iokjamfdjoiasd/AlolaHawaiCpp/discussions?per_page=20", &d, L"", nullptr) && !d.empty() && d[0] == '[';
        const bool okR = HttpGet(Atualiza::kApi, &r, L"", nullptr) && !r.empty() && r[0] == '[';
        if (okD) { std::ofstream f(CacheNov(L"discussoes").c_str(), std::ios::binary); f << d; }
        if (okR) { std::ofstream f(CacheNov(L"releases").c_str(), std::ios::binary); f << r; }
        PostMessageW(w, WM_NOVIDADES, (okD && okR) ? 1 : 0, 0);
    }).detach();
}

inline void PaginaNovidades(float px, float pw, float y, float H)
{
    // the notes of this version
    Txt(std::wstring(T(L"O que mudou na versão ", L"What changed in version ")) + Wide(PORTE_VERSAO), px, y, pw - 330, 28, 16, Fluent::SEMI, TxPri());
    Botao(px + pw - 322, y - 2, 170, 32, T(L"Ver no GitHub", L"See on GitHub"), false, 421, 0xE8A7, !gNotasUrl.empty());
    Botao(px + pw - 144, y - 2, 144, 32, gNovBuscando ? T(L"Buscando…", L"Looking…") : T(L"Buscar de novo", L"Look again"), false, 422, 0xE72C, !gNovBuscando);
    y += 38;
    const float hn = std::min(260.f, (H - y) * 0.42f);
    Ret(px, y, pw, hn, 8, Fluent::Cartao(), Fluent::Borda());
    const std::wstring notas = !gNotas.empty() ? gNotas
                             : gNovBuscando ? std::wstring(T(L"Buscando as notas desta versão no GitHub…", L"Looking for this version's notes on GitHub…"))
                             : std::wstring(T(L"As notas desta versão ainda não chegaram (sem internet, ou a versão ainda não foi publicada).",
                                              L"This version's notes have not arrived yet (no internet, or the version is not published yet)."));
    Txt(notas, px + 18, y + 14, pw - 36, hn - 28, 13, Fluent::NORMAL, gNotas.empty() ? TxSec() : TxPri(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
    y += hn + 22;
    // the announcements
    Txt(T(L"Anúncios", L"Announcements"), px, y, pw - 200, 28, 16, Fluent::SEMI, TxPri());
    Botao(px + pw - 190, y - 2, 190, 32, T(L"Todas as discussões", L"All discussions"), false, 420, 0xE8F2);
    y += 38;
    if (gAnuncios.empty())
    {
        Ret(px, y, pw, 70, 8, Fluent::Cartao(), Fluent::Borda());
        Txt(gNovBuscando ? T(L"Buscando os anúncios…", L"Looking for the announcements…") : T(L"Nenhum anúncio por enquanto.", L"No announcements for now."),
            px + 20, y, pw - 40, 70, 14, Fluent::NORMAL, TxSec());
        return;
    }
    for (size_t i = 0; i < gAnuncios.size() && y + 96 <= H - 60; i++)
    {
        const Anuncio& a = gAnuncios[i];
        const bool hv = Fluent::gHover == 400 + (int)i;
        Ret(px, y, pw, 92, 6, hv ? Fluent::CartaoHv() : Fluent::Cartao(), Fluent::Borda());
        Icone(0xE789, px + 14, y + 6, 16, Fluent::gAcc, 32, 32);
        Txt(a.titulo, px + 52, y + 8, pw - 180, 26, 14, Fluent::SEMI, TxPri());
        Txt(a.data, px + pw - 130, y + 8, 112, 26, 12, Fluent::NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_TRAILING);
        Txt(a.trecho, px + 52, y + 36, pw - 70, 50, 12, Fluent::NORMAL, TxSec(), DWRITE_TEXT_ALIGNMENT_LEADING, nullptr, true);
        Regiao(px, y, pw, 92, 400 + (int)i);
        y += 98;
    }
}

} // namespace Extras
