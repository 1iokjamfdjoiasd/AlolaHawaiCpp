// (0.9) the achievement sounds, one per difficulty: Normal, Avançado, Lendário, Mestre de Alola.
// A .wav of your own replaces each one (16-bit PCM is followed by the game's volume; other formats play as they are):
//   <data folder>\sons\conquista_normal.wav, conquista_avancado.wav, conquista_lendario.wav, conquista_mestre.wav
//   (the player's own), then <game folder>\sons\ (the ones shipped with the package). Without a file: the built-in
//   sound, synthesized here (the same recipe as estudo/sons_conquistas/gerar_sons.py: bell = partials 1 / 2 / 3 / 4.2
//   with exponential decay; brass = harmonics with a 25 ms attack; sparkle = a high, quiet bell). Nothing from the game.
// Played with PlaySound (winmm) from memory, asynchronously. Included by main.cpp after the achievements.
#pragma once
#include <mmsystem.h>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>

namespace AchSom {

constexpr int kSR = 44100;
inline const char* kNome[4] = { "normal", "avancado", "lendario", "mestre" };

inline double Nota(int n) { return 440.0 * std::pow(2.0, (n - 69) / 12.0); }

inline void Sino(std::vector<float>& out, double ini, double f, double dur, double vol, double queda = 6.0)
{
    const size_t a = (size_t)(ini * kSR), n = (size_t)(dur * kSR);
    if (out.size() < a + n) out.resize(a + n);
    static const double parc[4][3] = { { 1.0, 1.0, 1.0 }, { 2.0, 0.45, 1.6 }, { 3.0, 0.22, 2.4 }, { 4.2, 0.12, 3.5 } };
    for (size_t i = 0; i < n; i++)
    {
        const double t = (double)i / kSR;
        double s = 0;
        for (const auto& p : parc) s += p[1] * std::sin(2 * M_PI * f * p[0] * t) * std::exp(-queda * p[2] * t);
        out[a + i] += (float)(vol * s * std::min(1.0, t / 0.004));
    }
}

inline void Metal(std::vector<float>& out, double ini, double f, double dur, double vol)
{
    const size_t a = (size_t)(ini * kSR), n = (size_t)(dur * kSR);
    if (out.size() < a + n) out.resize(a + n);
    for (size_t i = 0; i < n; i++)
    {
        const double t = (double)i / kSR;
        double s = 0;
        for (int h = 1; h <= 8; h++) s += (1.0 / std::pow(h, 1.25)) * std::sin(2 * M_PI * f * h * t + 0.3 * h);
        const double env = std::min(1.0, t / 0.025) * std::exp(-1.6 * t), vib = 1 + 0.004 * std::sin(2 * M_PI * 5.5 * t);
        out[a + i] += (float)(vol * s * env * vib);
    }
}

// the built-in sound of a difficulty, mono 16-bit at 44.1 kHz (peak at -6 dB, no click at the end)
inline std::vector<int16_t> Sintetiza(int tier)
{
    std::vector<float> s;
    switch (tier)
    {
    case 0:   // Normal: two notes
        Sino(s, 0.00, Nota(88), 0.60, 0.9); Sino(s, 0.09, Nota(95), 0.65, 1.0); s.resize((size_t)(0.75 * kSR)); break;
    case 1:   // Avançado: three notes up and a sparkle
        Sino(s, 0.00, Nota(84), 0.9, 0.85); Sino(s, 0.10, Nota(88), 0.9, 0.9); Sino(s, 0.20, Nota(91), 1.0, 1.0);
        Sino(s, 0.30, Nota(103), 0.6, 0.18, 9); s.resize((size_t)(1.15 * kSR)); break;
    case 2:   // Lendário: four notes up, then a major chord (bell + soft brass) with sparkles
        Sino(s, 0.00, Nota(79), 0.5, 0.8); Sino(s, 0.09, Nota(84), 0.5, 0.85); Sino(s, 0.18, Nota(88), 0.5, 0.9); Sino(s, 0.27, Nota(91), 0.6, 0.95);
        for (int n : { 72, 76, 79, 84 }) { Metal(s, 0.40, Nota(n), 1.5, 0.28); Sino(s, 0.40, Nota(n + 12), 1.4, 0.35, 2.5); }
        Sino(s, 0.48, Nota(108), 0.8, 0.12, 6); Sino(s, 0.62, Nota(103), 0.8, 0.10, 6); s.resize((size_t)(2.0 * kSR)); break;
    default:   // Mestre de Alola: the whole fanfare
    {
        Metal(s, 0.00, Nota(67), 0.30, 0.5); Metal(s, 0.14, Nota(72), 0.30, 0.5); Metal(s, 0.28, Nota(76), 0.40, 0.55);
        const struct { double ini, dur; std::vector<int> notas; } ac[] = {
            { 0.48, 0.55, { 65, 69, 72, 77 } }, { 0.98, 0.55, { 67, 71, 74, 79 } }, { 1.50, 2.2, { 60, 64, 67, 72, 76, 84 } } };
        for (const auto& c : ac)
            for (int n : c.notas) { Metal(s, c.ini, Nota(n), c.dur, 0.30); Sino(s, c.ini, Nota(n + 12), c.dur, 0.22, 2.0); }
        const int brilho[] = { 96, 100, 103, 108, 103, 108, 112 };
        for (int k = 0; k < 7; k++) Sino(s, 1.55 + k * 0.11, Nota(brilho[k]), 0.7, 0.14, 5);
        s.resize((size_t)(3.9 * kSR));
        break;
    }
    }
    float pico = 1e-9f;
    for (float v : s) pico = std::max(pico, std::fabs(v));
    const size_t fim = std::min(s.size(), (size_t)(0.08 * kSR));
    std::vector<int16_t> pcm(s.size());
    for (size_t i = 0; i < s.size(); i++)
    {
        float v = s[i] / pico * 0.5f;
        if (i >= s.size() - fim) v *= (float)(s.size() - i) / fim;
        pcm[i] = (int16_t)std::lround(v * 32767);
    }
    return pcm;
}

struct Som
{
    bool pronto = false;
    std::vector<int16_t> pcm;      // 16-bit PCM (built-in or a 16-bit file): the volume is applied
    int canais = 1, taxa = kSR;
    std::vector<uint8_t> bruto;    // a file in another format: played as it is
    std::vector<uint8_t> tocando;  // the buffer PlaySound is reading (kept alive until the next one)
};
inline Som gSom[4];
inline std::mutex gMutex;

inline std::vector<uint8_t> LeArquivo(const std::wstring& p)
{
    std::vector<uint8_t> d;
    if (FILE* f = _wfopen(p.c_str(), L"rb"))
    {
        fseek(f, 0, SEEK_END);
        const long n = ftell(f);
        if (n > 44 && n < (16 << 20)) { d.resize((size_t)n); fseek(f, 0, SEEK_SET); if (fread(d.data(), 1, d.size(), f) != d.size()) d.clear(); }
        fclose(f);
    }
    return d;
}

// a .wav of the player / the package: 16-bit PCM -> pcm (volume follows the game), another valid WAV -> as it is
inline bool CarregaWav(const std::vector<uint8_t>& d, Som& s)
{
    if (d.size() < 44 || memcmp(d.data(), "RIFF", 4) != 0 || memcmp(d.data() + 8, "WAVE", 4) != 0) return false;
    u16 fmt = 0, ch = 0, bits = 0;
    u32 taxa = 0;
    size_t p = 12;
    while (p + 8 <= d.size())
    {
        u32 n;
        memcpy(&n, d.data() + p + 4, 4);
        if (memcmp(d.data() + p, "fmt ", 4) == 0 && n >= 16 && p + 8 + 16 <= d.size())
        {
            memcpy(&fmt, d.data() + p + 8, 2); memcpy(&ch, d.data() + p + 10, 2);
            memcpy(&taxa, d.data() + p + 12, 4); memcpy(&bits, d.data() + p + 22, 2);
        }
        else if (memcmp(d.data() + p, "data", 4) == 0 && fmt == 1 && bits == 16 && ch >= 1 && ch <= 2 && taxa >= 8000)
        {
            const size_t len = std::min<size_t>(n, d.size() - (p + 8)) / 2 * 2;
            s.pcm.resize(len / 2);
            memcpy(s.pcm.data(), d.data() + p + 8, len);
            s.canais = ch;
            s.taxa = (int)taxa;
            return !s.pcm.empty();
        }
        p += 8 + n + (n & 1);
    }
    s.bruto = d;   // (a real WAV in another format: Windows plays it as it is)
    return true;
}

inline void Prepara(int tier, const std::string& dados, const std::wstring& pastaExe)
{
    Som& s = gSom[tier];
    if (s.pronto) return;
    s.pronto = true;
    const std::wstring nome = L"conquista_" + Widen(kNome[tier]) + L".wav";
    for (const std::wstring& dir : { Widen(dados) + L"sons\\", pastaExe + L"sons\\" })
        if (CarregaWav(LeArquivo(dir + nome), s)) { fprintf(stderr, "conquistas: som %s de %s\n", kNome[tier], Narrow(dir + nome).c_str()); return; }
    s.pcm = Sintetiza(tier);
    s.canais = 1;
    s.taxa = kSR;
}

inline std::wstring PastaExe()
{
    wchar_t exe[MAX_PATH * 2] = L"";
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    std::wstring pasta = exe;
    return pasta.substr(0, pasta.find_last_of(L"/" + std::wstring(1, (wchar_t)92)) + 1);
}

// the four sounds made ready in the background when the achievements load (the Mestre's takes tens of ms: never on the
// frame that shows the notice)
inline void PreparaTodos(const std::string& dados)
{
    std::thread([dados] {
        std::lock_guard<std::mutex> lk(gMutex);
        const std::wstring pasta = PastaExe();
        for (int t = 0; t < 4; t++) Prepara(t, dados, pasta);
    }).detach();
}

// plays the sound of a difficulty (vol 0..1: the game's volume)
inline void Toca(int tier, float vol, const std::string& dados)
{
    if (tier < 0 || tier > 3 || vol <= 0.01f) return;
    std::lock_guard<std::mutex> lk(gMutex);
    Prepara(tier, dados, PastaExe());
    Som& s = gSom[tier];
    PlaySoundW(nullptr, nullptr, 0);   // (stops the one playing before its buffer is rewritten)
    if (!s.bruto.empty()) s.tocando = s.bruto;
    else
    {
        const u32 bytes = (u32)(s.pcm.size() * 2);
        s.tocando.assign(44 + bytes, 0);
        u8* h = s.tocando.data();
        auto p32 = [&](int at, u32 v) { memcpy(h + at, &v, 4); };
        auto p16 = [&](int at, u16 v) { memcpy(h + at, &v, 2); };
        memcpy(h, "RIFF", 4); p32(4, 36 + bytes); memcpy(h + 8, "WAVEfmt ", 8); p32(16, 16); p16(20, 1); p16(22, (u16)s.canais);
        p32(24, (u32)s.taxa); p32(28, (u32)(s.taxa * s.canais * 2)); p16(32, (u16)(s.canais * 2)); p16(34, 16); memcpy(h + 36, "data", 4); p32(40, bytes);
        int16_t* o = (int16_t*)(h + 44);
        const float g = std::clamp(vol, 0.f, 1.f);
        for (size_t i = 0; i < s.pcm.size(); i++) o[i] = (int16_t)std::lround(s.pcm[i] * g);
    }
    PlaySoundW((LPCWSTR)s.tocando.data(), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

} // namespace AchSom
