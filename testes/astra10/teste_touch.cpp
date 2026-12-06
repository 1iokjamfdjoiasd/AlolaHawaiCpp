// (06/12, Astra 10ª #1) teste diferencial isolado do StreamBuffer::PorteTouch: a função antiga x a nova
// compilar: g++ -O2 -std=c++17 teste_touch.cpp -o teste_touch.exe
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>
using u64 = uint64_t;
using u32 = uint32_t;
struct Watch { u64 tick{}; u64 upper_bound{}; };
static u64 g_visitas = 0;

static void TouchAntigo(std::vector<Watch>& watches, std::size_t count, u32 lo, u32 hi, u64 tick) {
    u64 prev = 0;
    for (std::size_t i = 0; i < count && i < watches.size(); i++) {
        g_visitas++;
        Watch& w = watches[i];
        if (w.upper_bound > lo && prev < hi && w.tick < tick) w.tick = tick;
        prev = w.upper_bound;
    }
}
// a nova (a mesma que vai para vk_stream_buffer.cpp)
static void TouchNovo(std::vector<Watch>& watches, std::size_t count, u32 lo, u32 hi, u64 tick) {
    const std::size_t n = std::min(count, watches.size());
    // upper_bound não decresce no prefixo válido: o primeiro registro que termina depois de lo
    std::size_t i = static_cast<std::size_t>(
        std::upper_bound(watches.begin(), watches.begin() + n, static_cast<u64>(lo),
                         [](u64 v, const Watch& w) { return v < w.upper_bound; }) - watches.begin());
    u64 prev = i ? watches[i - 1].upper_bound : 0;
    for (; i < n && prev < hi; i++) {
        g_visitas++;
        Watch& w = watches[i];
        if (w.tick < tick) w.tick = tick;
        prev = w.upper_bound;
    }
}
static bool Igual(const std::vector<Watch>& a, const std::vector<Watch>& b) {
    for (std::size_t i = 0; i < a.size(); i++)
        if (a[i].tick != b[i].tick || a[i].upper_bound != b[i].upper_bound) return false;
    return a.size() == b.size();
}
static int falhas = 0;
static void Caso(const char* nome, std::vector<Watch> w, std::size_t count, u32 lo, u32 hi, u64 tick,
                 const std::vector<u64>* esperado) {
    auto a = w, b = w;
    TouchAntigo(a, count, lo, hi, tick);
    TouchNovo(b, count, lo, hi, tick);
    bool ok = Igual(a, b);
    if (esperado)
        for (std::size_t i = 0; i < esperado->size(); i++) ok = ok && b[i].tick == (*esperado)[i];
    if (!ok) falhas++;
    if (esperado || !ok) {
        std::printf("%-34s [%u,%u): ", nome, lo, hi);
        for (auto& x : b) std::printf("%llu ", (unsigned long long)x.tick);
        std::printf("%s\n", ok ? "ok" : "FALHOU");
    }
}
int main() {
    const std::vector<Watch> base = {{3, 64}, {4, 128}, {9, 256}};
    const std::vector<u64> e1 = {3, 7, 9}, e2 = {7, 7, 9}, e3 = {3, 4, 9};
    Caso("exemplo do Astra 1", base, 3, 64, 128, 7, &e1);
    Caso("exemplo do Astra 2", base, 3, 63, 65, 7, &e2);
    Caso("exemplo do Astra 3", base, 3, 128, 256, 7, &e3);
    // count menor que size (o resto é capacidade inativa, com lixo)
    std::vector<Watch> cap = {{1, 10}, {1, 20}, {1, 30}, {1, 5}, {1, 999}};
    Caso("count < size", cap, 3, 0, 1000, 5, nullptr);
    Caso("count > size", cap, 9, 0, 1000, 5, nullptr);
    // limites repetidos (Commit(0))
    std::vector<Watch> rep = {{1, 10}, {1, 10}, {1, 10}, {1, 20}, {1, 20}, {1, 40}};
    for (u32 lo = 0; lo < 45; lo++)
        for (u32 hi = lo; hi < 45; hi++) Caso("repetidos", rep, rep.size(), lo, hi, 5, nullptr);
    // lo == hi dentro de uma faixa
    Caso("lo==hi dentro", base, 3, 100, 100, 7, nullptr);
    Caso("lo==hi na borda", base, 3, 128, 128, 7, nullptr);
    Caso("vazio", {}, 0, 0, 100, 7, nullptr);
    // aleatórios: duas gerações (previous até a marca, current até o cursor), como o anel faz
    std::mt19937_64 rng(12345);
    for (int t = 0; t < 200000; t++) {
        const std::size_t sz = 1 + rng() % 40;
        std::vector<Watch> gen[2];
        std::size_t cnt[2];
        for (int g = 0; g < 2; g++) {
            gen[g].resize(sz);
            cnt[g] = rng() % (sz + 3);
            u64 off = 0;
            for (std::size_t i = 0; i < sz; i++) {
                if (i < cnt[g]) { off += (rng() % 4 == 0) ? 0 : rng() % 300; gen[g][i].upper_bound = off; }
                else gen[g][i].upper_bound = rng() % 5000;   // capacidade inativa: lixo
                gen[g][i].tick = rng() % 10;
            }
        }
        const u32 lo = static_cast<u32>(rng() % 6000), hi = static_cast<u32>(lo + rng() % 3000 * (rng() % 5 != 0));
        for (int g = 0; g < 2; g++) Caso("aleatório", gen[g], cnt[g], lo, hi, 1 + rng() % 12, nullptr);
    }
    // visitas e tempo num anel grande (4096 registros, faixa pequena no meio)
    std::vector<Watch> grande(4096);
    for (std::size_t i = 0; i < grande.size(); i++) grande[i] = {1, (i + 1) * 256};
    for (int v = 0; v < 2; v++) {
        g_visitas = 0;
        auto w = grande;
        const auto t0 = std::chrono::steady_clock::now();
        for (int k = 0; k < 20000; k++) {
            const u32 lo = 256u * (1000 + k % 2000), hi = lo + 2048;
            if (v == 0) TouchAntigo(w, w.size(), lo, hi, 2 + k);
            else TouchNovo(w, w.size(), lo, hi, 2 + k);
        }
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%s: %.1f visitas/chamada, %.3f us/chamada\n", v ? "nova  " : "antiga", g_visitas / 20000.0, us / 20000);
    }
    std::printf("%s (%d falhas)\n", falhas ? "FALHOU" : "TODOS IGUAIS", falhas);
    return falhas != 0;
}
