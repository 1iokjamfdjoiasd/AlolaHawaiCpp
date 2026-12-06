// (06/12, Astra 10ª #2 e #3) teste isolado da reserva do anel de uniforms e da tabela de offsets do PorteRepeat:
// a lógica antiga x a nova, sem GPU. Compilar: g++ -O2 -std=c++17 teste_reserva.cpp -o teste_reserva.exe
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <vector>
using u32 = uint32_t;
struct Cap { std::vector<int> slot_draw; std::vector<u32> slot_offset0; };
struct Anel {   // o que importa do StreamBuffer aqui: o que foi pedido e entregue
    u32 offset = 4096, maps = 0, commits = 0, pedido = 0, usado = 0;
    std::vector<unsigned char> mem;
    explicit Anel(std::size_t tam = 1 << 22) : mem(tam) {}
    std::pair<unsigned char*, u32> Map(u32 b) { maps++; pedido += b; return {mem.data() + offset, offset}; }
    void Commit(u32 b) { commits++; usado += b; offset += b; }
};
static const u32* g_tab = nullptr;   // g_porte_exec_table
using Fila = std::vector<std::function<void()>>;
static long alocacoes = 0;
struct Saida { bool aceito; std::vector<u32> lidos; };

// a ANTIGA (vk_rasterizer.cpp de hoje)
static bool Antiga(const Cap& cap, const std::vector<int>& valido, u32 stride, u32 limite, Anel& anel, Fila& fila,
                   std::vector<u32>* lidos) {
    const std::size_t n = cap.slot_draw.size(), count = valido.size();
    auto table = std::make_shared<std::vector<u32>>(cap.slot_offset0); alocacoes++;
    if (n > 0) {
        const u32 bytes = static_cast<u32>(n) * stride;
        if (bytes > limite) return false;
        auto [ptr, offset] = anel.Map(bytes);
        u32 used = 0;
        for (std::size_t s = 0; s < n; s++) {
            const int d = cap.slot_draw[s];
            if (d < 0 || static_cast<std::size_t>(d) >= count || !valido[d]) continue;
            std::memset(ptr + used, d + 1, stride);
            (*table)[s] = offset + used;
            used += stride;
        }
        anel.Commit(used);
    }
    fila.push_back([table, lidos] { g_tab = table->data(); *lidos = *table; g_tab = nullptr; });
    return true;
}
// a NOVA (a mesma lógica que vai para vk_rasterizer.cpp)
static bool Nova(const std::shared_ptr<const Cap>& cap, const std::vector<int>& valido, u32 stride, u32 limite,
                 Anel& anel, Fila& fila, std::vector<u32>* lidos) {
    const std::size_t n = cap->slot_draw.size(), count = valido.size();
    auto elegivel = [&](std::size_t s) {
        const int d = cap->slot_draw[s];
        return d >= 0 && static_cast<std::size_t>(d) < count && valido[d];
    };
    std::size_t m = 0;
    for (std::size_t s = 0; s < n; s++) m += elegivel(s) ? 1 : 0;
    if (m > 0 && (stride == 0 || m > limite / stride)) return false;
    std::shared_ptr<std::vector<u32>> table;
    if (m > 0) {
        table = std::make_shared<std::vector<u32>>(cap->slot_offset0); alocacoes++;
        auto [ptr, offset] = anel.Map(static_cast<u32>(m) * stride);
        u32 used = 0;
        for (std::size_t s = 0; s < n; s++) {
            if (!elegivel(s)) continue;
            std::memset(ptr + used, cap->slot_draw[s] + 1, stride);
            (*table)[s] = offset + used;
            used += stride;
        }
        anel.Commit(used);
    }
    fila.push_back([cap, table, lidos] {
        g_tab = table ? table->data() : cap->slot_offset0.data();
        *lidos = std::vector<u32>(g_tab, g_tab + cap->slot_offset0.size());
        g_tab = nullptr;
    });
    return true;
}
int main() {
    int falhas = 0;
    const u32 stride = 256, limite = (8u << 20) / 4;
    // exemplo do Astra: slot_draw=[-1,0,3,0], count=2, per_draw[0] válido
    {
        auto cap = std::make_shared<Cap>(Cap{{-1, 0, 3, 0}, {111, 222, 333, 444}});
        Anel anel; Fila fila; std::vector<u32> lidos;
        Nova(cap, {1, 0}, stride, limite, anel, fila, &lidos);
        for (auto& f : fila) f();
        const bool ok = anel.pedido == 2 * stride && lidos[0] == 111 && lidos[2] == 333 && lidos[1] == 4096 &&
                        lidos[3] == 4096 + stride;
        std::printf("exemplo do Astra: pedido %u (2x%u), tabela %u %u %u %u -> %s\n", anel.pedido, stride, lidos[0],
                    lidos[1], lidos[2], lidos[3], ok ? "ok" : "FALHOU");
        falhas += !ok;
    }
    // no limite, um acima, captura grande com poucos elegíveis, zero elegíveis
    {
        struct { const char* nome; std::size_t n, eleg; } casos[] = {
            {"exatamente no limite", limite / stride, limite / stride},
            {"um slot acima", limite / stride + 1, limite / stride + 1},
            {"grande, poucos elegíveis", limite / stride + 500, 3},
            {"zero elegíveis", 50, 0}};
        for (auto& c : casos) {
            Cap cap; cap.slot_draw.assign(c.n, -1); cap.slot_offset0.assign(c.n, 7);
            for (std::size_t s = 0; s < c.eleg; s++) cap.slot_draw[s] = 0;
            auto cp = std::make_shared<Cap>(cap);
            Anel a1, a2; Fila f1, f2; std::vector<u32> l1, l2;
            const bool r1 = Antiga(cap, {1}, stride, limite, a1, f1, &l1), r2 = Nova(cp, {1}, stride, limite, a2, f2, &l2);
            for (auto& f : f1) f();
            for (auto& f : f2) f();
            std::printf("%-26s antiga: %s pedido %8u maps %u | nova: %s pedido %8u maps %u%s\n", c.nome,
                        r1 ? "aceita" : "RECUSA", a1.pedido, a1.maps, r2 ? "aceita" : "RECUSA", a2.pedido, a2.maps,
                        (r1 && r2 && l1 != l2) ? "  TABELAS DIFERENTES" : "");
            if (r1 && r2 && l1 != l2) falhas++;
            if (r1 && !r2) falhas++;   // a nova nunca recusa o que a antiga aceitava
        }
    }
    // aleatórios: quando as duas aceitam, a tabela lida e os bytes escritos são iguais
    std::mt19937 rng(7);
    long pedA = 0, pedN = 0, recA = 0, recN = 0;
    for (int t = 0; t < 100000; t++) {
        Cap cap;
        const std::size_t n = rng() % 40, count = rng() % 8;
        std::vector<int> val(count);
        for (auto& v : val) v = rng() % 3 != 0;
        for (std::size_t s = 0; s < n; s++) { cap.slot_draw.push_back(int(rng() % 10) - 2); cap.slot_offset0.push_back(rng()); }
        const u32 st = 64u << (rng() % 4), lim = st * (rng() % 50);
        auto cp = std::make_shared<Cap>(cap);
        Anel a1(64 << 10), a2(64 << 10); Fila f1, f2; std::vector<u32> l1, l2;
        const bool r1 = Antiga(cap, val, st, lim, a1, f1, &l1), r2 = Nova(cp, val, st, lim, a2, f2, &l2);
        for (auto& f : f1) f();
        for (auto& f : f2) f();
        recA += !r1; recN += !r2;
        if (r1) pedA += a1.pedido;
        if (r1) pedN += a2.pedido;
        const bool igual = !r1 || !r2 || (l1 == l2 && a1.usado == a2.usado &&
                           !std::memcmp(a1.mem.data() + 4096, a2.mem.data() + 4096, a1.usado));
        if (!igual || (r1 && !r2)) { falhas++; if (falhas < 5) std::printf("aleatório %d diferente\n", t); }
    }
    std::printf("aleatórios: recusas antiga %ld nova %ld | bytes pedidos (casos aceitos pelas duas) antiga %ld nova %ld\n",
                recA, recN, pedA, pedN);
    // a tabela de cada repetição vive até a sua execução: três repetições na fila antes de consumir
    {
        auto cap = std::make_shared<Cap>(Cap{{0, -1, 1}, {10, 20, 30}});
        Anel anel; Fila fila; std::vector<u32> l0, lA, lB;
        Nova(cap, {0, 0}, stride, limite, anel, fila, &l0);   // nada escrito: tabela original
        Nova(cap, {1, 0}, stride, limite, anel, fila, &lA);   // alterada A
        Nova(cap, {1, 1}, stride, limite, anel, fila, &lB);   // alterada B
        for (auto& f : fila) f();
        const bool ok = l0 == std::vector<u32>{10, 20, 30} && lA == std::vector<u32>{4096, 20, 30} &&
                        lB == std::vector<u32>{4096 + stride, 20, 4096 + 2 * stride} && !g_tab;
        std::printf("fila com 3 repetições: original %u %u %u | A %u %u %u | B %u %u %u -> %s\n", l0[0], l0[1], l0[2],
                    lA[0], lA[1], lA[2], lB[0], lB[1], lB[2], ok ? "ok" : "FALHOU");
        falhas += !ok;
    }
    // alocações: recusa, aceita sem escrita, aceita com escrita
    {
        auto cap = std::make_shared<Cap>(Cap{std::vector<int>(20000, 0), std::vector<u32>(20000, 1)});
        auto cap0 = std::make_shared<Cap>(Cap{{-1, -1}, {1, 2}});
        auto cap1 = std::make_shared<Cap>(Cap{{0, -1}, {1, 2}});
        for (int v = 0; v < 2; v++) {
            long a0;
            Anel anel; Fila fila; std::vector<u32> l;
            a0 = alocacoes; v ? (void)Nova(cap, {1}, stride, limite, anel, fila, &l) : (void)Antiga(*cap, {1}, stride, limite, anel, fila, &l);
            const long rec = alocacoes - a0;
            a0 = alocacoes; v ? (void)Nova(cap0, {1}, stride, limite, anel, fila, &l) : (void)Antiga(*cap0, {1}, stride, limite, anel, fila, &l);
            const long sem = alocacoes - a0;
            a0 = alocacoes; v ? (void)Nova(cap1, {1}, stride, limite, anel, fila, &l) : (void)Antiga(*cap1, {1}, stride, limite, anel, fila, &l);
            const long com = alocacoes - a0;
            std::printf("alocações da tabela (%s): recusa %ld, sem escrita %ld, com escrita %ld\n", v ? "nova  " : "antiga", rec, sem, com);
        }
    }
    std::printf("%s (%d falhas)\n", falhas ? "FALHOU" : "TUDO CERTO", falhas);
    return falhas != 0;
}
