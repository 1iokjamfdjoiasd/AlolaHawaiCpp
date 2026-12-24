// coop_fantasma.h: (23/12/2026, TEST, off unless PORTE_COOP is set) a friend's character walking in this game's map.
// Included by interp_rec.cpp, after Replay. Nothing of the game's memory or save is touched: the player's own draws are drawn a second
// time, with the bones of the friend.
//   PORTE_COOP=eco:<pictures late>[:<step aside>]   the ghost walks where the player was that many pictures ago (30 = 1 second)
//   PORTE_COOP=lan[:<ip>]   two computers of the same house: they find each other (UDP 28790-28793, private addresses only)
// How: the game hands the bones already as the camera sees them. The pieces of the map all share one matrix (the camera, with the
// map's place), so inverse(that) x bone = the bone in the map; the other game puts its own camera in front of it.
// (its headers, winsock2 / deque / map / array, are at the top of interp_rec.cpp: this file is inside a namespace)
namespace Coop
{
struct M34 { float m[3][4]; };
static bool Finita(const M34& a) { for (const auto& l : a.m) for (const float v : l) if (!std::isfinite(v) || std::fabs(v) > 1e6f) return false; return true; }
static M34 Le(const OpDraw& d, int r) { M34 o; for (int i = 0; i < 3; i++) for (int k = 0; k < 4; k++) o.m[i][k] = d.uf[r + i][k]; return o; }
static M34 Vezes(const M34& a, const M34& b)
{
    M34 o;
    for (int i = 0; i < 3; i++) for (int k = 0; k < 4; k++)
        o.m[i][k] = a.m[i][0] * b.m[0][k] + a.m[i][1] * b.m[1][k] + a.m[i][2] * b.m[2][k] + (k == 3 ? a.m[i][3] : 0.0f);
    return o;
}
static bool Inversa(const M34& a, M34& o)
{
    const auto& m = a.m;
    const double d = (double)m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - (double)m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) + (double)m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (!(std::fabs(d) > 1e-9)) return false;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++)
    {
        const int a1 = (j + 1) % 3, a2 = (j + 2) % 3, b1 = (i + 1) % 3, b2 = (i + 2) % 3;
        o.m[i][j] = (float)(((double)m[a1][b1] * m[a2][b2] - (double)m[a1][b2] * m[a2][b1]) / d);
    }
    for (int i = 0; i < 3; i++) o.m[i][3] = -(o.m[i][0] * m[0][3] + o.m[i][1] * m[1][3] + o.m[i][2] * m[2][3]);
    return true;
}
// one piece of the character: which one it is, and its bones (c10-c84: 25) in the map
struct Peca { u32 sig = 0; std::vector<M34> osso; std::vector<u8> ok; };
struct Pose { std::vector<Peca> p; float lugar[3] = {}; bool aqui = true; int cena = 0, conheco = 0; };   // (aqui: the same map as mine)
static std::deque<Pose> sFila;
static double sPoseT = -100;
static int sModo = -1, sAtraso = 30; static float sLado = 0;
static SOCKET sSock = INVALID_SOCKET; static sockaddr_in sPara{}; static bool sTemPar = false; static double sOuvi = -100; static u32 sParId = 0;
static u32 sSeq = 0, sEuId = 0; static std::atomic<int> sNovidade{ 0 };   // (1 looking for the friend, 2 found, 3 lost: main.cpp says it on the screen)
static in_addr sIpDito{};
static bool Ligado()
{
    if (sModo >= 0) return sModo > 0;
    sModo = 0;
    const char* e = getenv("PORTE_COOP");
    if (!e) return false;
    if (sscanf(e, "eco:%d:%f", &sAtraso, &sLado) >= 1) { sAtraso = std::clamp(sAtraso, 0, 900); sModo = 1; }
    else if (strncmp(e, "lan", 3) == 0)
    {
        WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
        sSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        BOOL sim = TRUE; int tam = 1 << 20; u_long nb = 1;
        setsockopt(sSock, SOL_SOCKET, SO_BROADCAST, (const char*)&sim, sizeof sim);
        setsockopt(sSock, SOL_SOCKET, SO_RCVBUF, (const char*)&tam, sizeof tam);
        sockaddr_in meu{}; meu.sin_family = AF_INET; meu.sin_addr.s_addr = htonl(INADDR_ANY);
        for (int p = 0; p < 4 && sModo != 2; p++)   // (four doors: two games on one computer also work)
        {
            meu.sin_port = htons((u_short)(28790 + p));
            if (bind(sSock, (sockaddr*)&meu, sizeof meu) == 0 && ioctlsocket(sSock, FIONBIO, &nb) == 0) sModo = 2;
        }
        sEuId = (u32)(std::chrono::high_resolution_clock::now().time_since_epoch().count() * 2654435761ull >> 16) ^ (u32)GetCurrentProcessId() * 40503u | 1u;
        if (e[3] == ':') inet_pton(AF_INET, e + 4, &sIpDito);
        if (sModo == 2) sNovidade = 1;
    }
    fprintf(stderr, "coop (teste): modo %d (%s)\n", sModo, e);
    return sModo > 0;
}
static void Diz(int onde, const char* que, double a = 0, double b = 0, double c = 0)   // (why nothing is drawn: each reason at most every 2 s)
{
    static double t[16] = {};
    if (NowS() - t[onde & 15] < 2) return;
    t[onde & 15] = NowS();
    fprintf(stderr, "coop (teste): %s (%.2f %.2f %.2f)\n", que, a, b, c);
}
static u32 Sig(const OpDraw& d)
{
    const auto& t = d.regs.texturing;
    return ((u32)d.regs.pipeline.num_vertices * 2654435761u) ^ (u32)d.progId ^ ((u32)t.texture0.width.Value() << 20) ^ ((u32)t.texture0.height.Value() << 8) ^ (u32)t.texture0_format.Value();
}
// the camera (the matrix most pieces of the picture share) and the pieces of the player, in the picture being recorded
static std::unordered_map<u32, std::pair<int, int>> sConhece;   // by mesh: pictures seen with the player, pictures the player was there
static std::vector<size_t> sJog;
static bool Acha(const FrameList& L, M34& cam)
{
    sJog.clear();
    static std::map<std::array<float, 12>, int> grupo;
    grupo.clear();
    for (size_t i = 0; i < L.drawsUsed; i++)
    {
        const OpDraw& d = *L.draws[i];
        if (d.hud || !Gfl2Layout(d) || d.progK != d.prog) continue;   // (progK: the ghost's own pieces)
        const M34 a = Le(d, 10);
        if (!Finita(a)) continue;
        std::array<float, 12> k; memcpy(k.data(), a.m, sizeof a.m);
        grupo[k]++;
    }
    int melhor = 0; const std::array<float, 12>* mapa = nullptr;
    for (const auto& [k, n] : grupo) if (n > melhor) { melhor = n; mapa = &k; }
    if (melhor < 8) { Diz(1, "não achei o mapa: peças, desenhos", melhor, (double)L.drawsUsed); return false; }
    // the player: a place shared by 3+ pieces (the face), in front of the camera, the nearest to the middle of the picture
    float perto = 0.35f; const std::array<float, 12>* raiz = nullptr;
    for (const auto& [k, n] : grupo)
    {
        if (n < 3 || &k == mapa || !(k[11] < -100.0f && k[11] > -4000.0f)) continue;
        const float f = std::hypot(k[3], k[7]) / -k[11];
        if (f < perto) { perto = f; raiz = &k; }
    }
    if (!raiz) { Diz(2, "não achei o personagem: grupos, peças do mapa", (double)grupo.size(), melhor); return false; }
    memcpy(cam.m, mapa->data(), sizeof cam.m);
    static std::unordered_map<u32, bool> agora;
    agora.clear();
    static std::vector<size_t> perto2; perto2.clear();
    for (size_t i = 0; i < L.drawsUsed; i++)
    {
        const OpDraw& d = *L.draws[i];
        if (d.hud || !Gfl2Layout(d) || d.progK != d.prog) continue;   // (progK: the ghost's own pieces)
        float m = 0;
        const int e[3] = { 3, 7, 11 };
        for (int k = 0; k < 3; k++) m = std::max(m, std::fabs(d.uf[10 + k][3] - (*raiz)[e[k]]));
        if (!(m < 170.0f)) continue;
        agora[d.mesh] = true;
        perto2.push_back(i);
    }
    for (auto& [me, on] : agora) if (!sConhece.count(me)) sConhece[me] = { 0, 0 };
    for (auto it = sConhece.begin(); it != sConhece.end();)
    {
        auto& [com, tot] = it->second;
        tot++; com += agora.count(it->first) ? 1 : 0;
        if (tot >= 90) { tot /= 2; com /= 2; }
        if (tot > 20 && com * 2 < tot) it = sConhece.erase(it); else ++it;
    }
    for (const size_t i : perto2) { const auto& c = sConhece[L.draws[i]->mesh]; if (c.second >= 15 && c.first * 10 >= c.second * 9) sJog.push_back(i); }
    if (sJog.size() < 5) Diz(3, "personagem ainda não conhecido: firmes, perto, conhecidas", (double)sJog.size(), (double)perto2.size(), (double)sConhece.size());
    return sJog.size() >= 5;
}
static void Tira(const FrameList& L, const M34& inv, Pose& o)
{
    o.p.clear();
    for (const size_t i : sJog)
    {
        const OpDraw& d = *L.draws[i];
        Peca q; q.sig = Sig(d); q.osso.resize(25); q.ok.resize(25);
        for (int b = 0; b < 25; b++)
        {
            const M34 v = Le(d, 10 + 3 * b);
            q.ok[b] = Finita(v);
            if (q.ok[b]) q.osso[b] = Vezes(inv, v);
        }
        o.p.push_back(std::move(q));
    }
    const M34 r = Vezes(inv, Le(*L.draws[sJog[0]], 10));
    for (int k = 0; k < 3; k++) o.lugar[k] = r.m[k][3];
}
// The network. A pose = the scenery I see (numbers of the pieces of the map: the friend is only shown when his scenery is one I know),
// the pieces of the character and a list of bones (the pieces share most of them). Cut in parts of up to 1200 bytes.
struct Cab { u32 magica, versao, id, seq; u16 parte, partes; u32 tam; };
static constexpr u32 MAGICA = 0x504F4350u, VERSAO = 2; static constexpr u32 PARTE = 1200, MAXPOSE = 60000;
static bool Privado(const in_addr& a)
{
    const u32 v = ntohl(a.s_addr);
    return v >> 24 == 127 || v >> 24 == 10 || v >> 20 == 0xAC1 || v >> 16 == 0xC0A8 || v >> 16 == 0xA9FE;
}
static void Chama()   // "is anyone there?", once a second, on every network of this computer
{
    static double t = -100;
    if (NowS() - t < 1) return;
    t = NowS();
    const Cab c{ MAGICA, VERSAO, sEuId, 0, 0, 0, 0 };
    std::vector<u32> onde{ htonl(INADDR_LOOPBACK) };
    INTERFACE_INFO ii[24]; DWORD n = 0;
    if (WSAIoctl(sSock, SIO_GET_INTERFACE_LIST, nullptr, 0, ii, sizeof ii, &n, nullptr, nullptr) == 0)
        for (DWORD k = 0; k < n / sizeof ii[0]; k++)
        {
            const in_addr ip = ii[k].iiAddress.AddressIn.sin_addr; const u32 m = ii[k].iiNetmask.AddressIn.sin_addr.s_addr;
            if ((ii[k].iiFlags & IFF_UP) && Privado(ip) && ntohl(ip.s_addr) >> 24 != 127) onde.push_back(ip.s_addr | ~m);
        }
    if (sIpDito.s_addr) onde.push_back(sIpDito.s_addr);
    for (const u32 a : onde) for (int p = 0; p < 4; p++)
    {
        sockaddr_in d{}; d.sin_family = AF_INET; d.sin_port = htons((u_short)(28790 + p)); d.sin_addr.s_addr = a;
        sendto(sSock, (const char*)&c, sizeof c, 0, (const sockaddr*)&d, sizeof d);
    }
}
static std::vector<u32> sCena;                       // the pieces of the map I see now
static std::unordered_map<u32, double> sCenaVista;   // ...and saw in the last seconds
static u64 sBytes = 0; static size_t sOssosUnicos = 0;
static void Manda(const Pose& o)
{
    if (!sTemPar) return;
    static std::vector<u8> b; b.clear();
    const auto poe = [](const void* p, size_t n) { b.insert(b.end(), (const u8*)p, (const u8*)p + n); };
    static std::vector<M34> lista; lista.clear();
    static std::unordered_map<u64, u8> onde; onde.clear();
    const u16 nc = (u16)std::min<size_t>(sCena.size(), 120), np = (u16)std::min<size_t>(o.p.size(), 64);
    static std::vector<u8> pecas; pecas.clear();
    for (u16 i = 0; i < np; i++)
    {
        pecas.insert(pecas.end(), (const u8*)&o.p[i].sig, (const u8*)&o.p[i].sig + 4);
        for (int k = 0; k < 25; k++)
        {
            u8 q = 255;
            if (o.p[i].ok[k])
            {
                const u64 h = Common::ComputeHash64(&o.p[i].osso[k], sizeof(M34));
                if (const auto it = onde.find(h); it != onde.end()) q = it->second;
                else if (lista.size() < 250) { q = (u8)lista.size(); onde[h] = q; lista.push_back(o.p[i].osso[k]); }
            }
            pecas.push_back(q);
        }
    }
    const u16 no = (u16)lista.size(); sOssosUnicos = no;
    poe(&nc, 2); poe(&np, 2); poe(&no, 2); poe(o.lugar, 12);
    poe(sCena.data(), nc * 4); poe(pecas.data(), pecas.size()); poe(lista.data(), no * sizeof(M34));
    sSeq++;
    const u32 partes = ((u32)b.size() + PARTE - 1) / PARTE;
    char m[sizeof(Cab) + PARTE];
    for (u32 k = 0; k < partes; k++)
    {
        const Cab c{ MAGICA, VERSAO, sEuId, sSeq, (u16)k, (u16)partes, (u32)b.size() };
        const u32 n = std::min(PARTE, (u32)b.size() - k * PARTE);
        memcpy(m, &c, sizeof c); memcpy(m + sizeof c, b.data() + k * PARTE, n);
        sendto(sSock, m, (int)(sizeof c + n), 0, (const sockaddr*)&sPara, sizeof sPara);
        sBytes += sizeof c + n;
    }
}
static bool Abre(const std::vector<u8>& b, Pose& o)   // (everything that comes from outside is measured before it is read)
{
    if (b.size() < 18) return false;
    u16 nc, np, no; memcpy(&nc, b.data(), 2); memcpy(&np, b.data() + 2, 2); memcpy(&no, b.data() + 4, 2);
    if (nc > 120 || np > 64 || no > 250 || b.size() != 18 + nc * 4u + np * 29u + no * sizeof(M34)) return false;
    memcpy(o.lugar, b.data() + 6, 12);
    for (const float v : o.lugar) if (!std::isfinite(v)) return false;
    const u8* c = b.data() + 18; const u8* p = c + nc * 4; const u8* l = p + np * 29;
    int conheco = 0;
    for (int i = 0; i < nc; i++) { u32 v; memcpy(&v, c + 4 * i, 4); conheco += sCenaVista.count(v) ? 1 : 0; }
    o.aqui = conheco >= 6 && conheco * 2 >= nc;
    o.cena = nc; o.conheco = conheco;
    o.p.assign(np, {});
    for (int i = 0; i < np; i++, p += 29)
    {
        Peca& q = o.p[i]; memcpy(&q.sig, p, 4); q.osso.resize(25); q.ok.assign(25, 0);
        for (int k = 0; k < 25; k++) if (p[4 + k] < no) { memcpy(&q.osso[k], l + p[4 + k] * sizeof(M34), sizeof(M34)); q.ok[k] = Finita(q.osso[k]); }
    }
    return true;
}
static std::deque<Pose> sChegou;
static void Recebe()
{
    static std::vector<u8> b; static std::vector<u8> tem; static u32 seq = 0, faltam = 0;
    char m[sizeof(Cab) + PARTE + 16];
    for (int voltas = 0; voltas < 600; voltas++)
    {
        sockaddr_in de{}; int td = sizeof de;
        const int n = recvfrom(sSock, m, sizeof m, 0, (sockaddr*)&de, &td);
        if (n < 0) { const int er = WSAGetLastError(); if (er == WSAECONNRESET || er == WSAEMSGSIZE) continue; break; }
        Cab c;
        if (n < (int)sizeof c || !Privado(de.sin_addr)) continue;
        memcpy(&c, m, sizeof c);
        if (c.magica != MAGICA || c.versao != VERSAO || c.id == sEuId || c.id == 0) continue;
        if (!sTemPar)   // (the first that answers is the friend, until he goes away)
        {
            sTemPar = true; sParId = c.id; sPara = de; sOuvi = NowS(); sChegou.clear(); seq = 0; faltam = 0; sNovidade = 2;
            char ip[32] = {}; inet_ntop(AF_INET, &de.sin_addr, ip, sizeof ip);
            fprintf(stderr, "coop (teste): amigo encontrado em %s:%d\n", ip, ntohs(de.sin_port));
        }
        if (c.id != sParId) continue;
        sOuvi = NowS(); sPara = de;
        if (c.partes == 0) continue;   // (a call)
        if (c.tam < 18 || c.tam > MAXPOSE || c.partes != (c.tam + PARTE - 1) / PARTE || c.parte >= c.partes) continue;
        const u32 quer = std::min(PARTE, c.tam - c.parte * PARTE);
        if (n != (int)(sizeof c + quer)) continue;
        if ((s32)(c.seq - seq) > 0 || seq - c.seq > 1000) { seq = c.seq; b.assign(c.tam, 0); tem.assign(c.partes, 0); faltam = c.partes; }
        else if (c.seq != seq) continue;   // (late)
        if (b.size() != c.tam || tem.size() != c.partes || tem[c.parte]) continue;
        memcpy(b.data() + c.parte * PARTE, m + sizeof c, quer);
        tem[c.parte] = 1;
        if (--faltam == 0) { Pose p; if (Abre(b, p)) sChegou.push_back(std::move(p)); }
    }
    if (sTemPar && NowS() - sOuvi > 5) { sTemPar = false; sChegou.clear(); sNovidade = 3; fprintf(stderr, "coop (teste): o amigo saiu\n"); }
}
// The friend's pieces are drawn right after the player's own ones (the same effects come over both: the dark of the night, the shadows).
// Which meshes are the map and the player is known from the picture before; the camera comes with the first piece of the map, so the
// pieces before it wait for it.
static u64 sFeito = 0; static u64 sDesenhos = 0, sSemMapa = 0;
static std::unordered_set<u32> sMalhaMapa, sMalhaEu;
static std::vector<size_t> sEspera; static u64 sQuadro = 0; static bool sTemCam = false; static M34 sCam;
static std::unordered_map<u32, int> sVez;
static bool sTemPose = false; static Pose sPose;   // the friend in this picture
static bool sDentro = false;
static const Peca* PecaDele(u32 s)
{
    int quero = sVez[s]++;
    for (const Peca& c : sPose.p) if (c.sig == s && c.osso.size() == 25 && quero-- == 0) return &c;
    return nullptr;   // (other clothes)
}
static void PoeOssos(const Peca& q, Pica::Uniforms& u)
{
    for (int b = 0; b < 25; b++)
        if (q.ok[b])
        {
            M34 w = q.osso[b];
            w.m[0][3] += sLado;
            const M34 v = Vezes(sCam, w);
            for (int l = 0; l < 3; l++) for (int k = 0; k < 4; k++) u.f[10 + 3 * b + l][k] = Pica::f24::FromFloat32(v.m[l][k]);
        }
}
static void Grava(VideoCore::RasterizerInterface* in, bool indexado)
{
    FrameList& L = *sBuild;
    RecordDraw(indexado);
    L.draws[L.drawsUsed - 1]->progK ^= 0xC00FA57A5A5A5A5Aull;   // (a kind of its own: never paired with the player's piece)
    if (!in->AccelerateDrawBatch(indexado)) { L.ops.pop_back(); L.drawsUsed--; }
    else sDesenhos++;
}
// the pieces that waited: everything of each draw is put back as it was then
static void Atrasadas(VideoCore::RasterizerInterface* in)
{
    FrameList& L = *sBuild;
    auto& pica = Core::System::GetInstance().GPU().PicaCore();
    auto& vs = pica.vs_setup;
    static Pica::RegsInternal saveRegs; static Pica::Uniforms saveUni; static Pica::ProgramCode saveProg; static Pica::SwizzleData saveSwz; static TableSnap saveTables;
    saveRegs = pica.regs.internal; saveUni = vs.uniforms; saveProg = vs.GetProgramCode(); saveSwz = vs.GetSwizzleData();
    const u32 pSize = vs.GetBiggestProgramSize(), sSize = vs.GetBiggestSwizzleSize();
    const u64 pHash = vs.GetProgramCodeHash(), sHash = vs.GetSwizzleDataHash();
    const u32 entry = vs.entry_point;
    const Pica::AttributeBuffer fixo = pica.input_default_attributes;
    TakeTables(saveTables, pica);
    static Pica::RegsInternal ultimo; ultimo = saveRegs;
    const std::vector<size_t> meus = sEspera;
    for (const size_t i : meus)
    {
        const OpDraw d = *L.draws[i];   // (a copy: recording may move the list)
        const Peca* q = PecaDele(Sig(d));
        if (!q) continue;
        pica.regs.internal = d.regs;
        vs.uniforms = d.uni;
        PoeOssos(*q, vs.uniforms);
        PutTables(*L.snaps[d.tables], pica);
        pica.input_default_attributes = d.fixedAttr;
        if (vs.GetProgramCodeHash() != d.prog) { const ProgCopy& pc = *sProgs[d.prog]; vs.UpdateProgramCode(pc.code, pc.size); }
        if (vs.GetSwizzleDataHash() != d.swz) { const SwzCopy& sc = *sSwzs[d.swz]; vs.UpdateSwizzleData(sc.data, sc.size); }
        vs.entry_point = d.entry;
        vs.uniforms_dirty = true;
        MarkChanged(pica, ultimo, d.regs);
        ultimo = d.regs;
        Grava(in, d.indexed);
    }
    pica.regs.internal = saveRegs;
    vs.uniforms = saveUni;
    if (vs.GetProgramCodeHash() != pHash) vs.UpdateProgramCode(saveProg, pSize);
    if (vs.GetSwizzleDataHash() != sHash) vs.UpdateSwizzleData(saveSwz, sSize);
    vs.entry_point = entry;
    vs.uniforms_dirty = true;
    PutTables(saveTables, pica);
    pica.input_default_attributes = fixo;
    MarkChanged(pica, ultimo, saveRegs);
}
// after each draw of the game (already drawn and recorded: the last of the list)
static void Depois(VideoCore::RasterizerInterface* in)
{
    if (sDentro || sMalhaEu.empty()) return;
    FrameList& L = *sBuild;
    if (sQuadro != sGenCounter + 1) { sQuadro = sGenCounter + 1; sTemCam = false; sEspera.clear(); sVez.clear(); }
    if (!sTemPose || !L.drawsUsed) return;
    const size_t i = L.drawsUsed - 1;
    const u32 malha = L.draws[i]->mesh;
    if (L.draws[i]->hud || !Gfl2Layout(*L.draws[i])) return;
    sDentro = true;
    const bool meu = sMalhaEu.count(malha) != 0;
    if (meu) sEspera.push_back(i);
    if (!sTemCam && !meu && sMalhaMapa.count(malha)) { sCam = Le(*L.draws[i], 10); sTemCam = Finita(sCam); if (sTemCam && !sEspera.empty()) { Atrasadas(in); sEspera.clear(); } }
    else if (sTemCam && meu)
    {
        sEspera.clear();
        if (const Peca* q = PecaDele(Sig(*L.draws[i])))
        {
            auto& vs = Core::System::GetInstance().GPU().PicaCore().vs_setup;
            static Pica::Uniforms saveUni; saveUni = vs.uniforms;
            const bool indexado = L.draws[i]->indexed;
            PoeOssos(*q, vs.uniforms);
            vs.uniforms_dirty = true;
            Grava(in, indexado);
            vs.uniforms = saveUni;
            vs.uniforms_dirty = true;
        }
    }
    sDentro = false;
}
// once a picture, when the 3D of the top screen is done: learns who is who, takes the player's pose, chooses the friend's for the next
static void Aprende()
{
    FrameList& L = *sBuild;
    if (sFeito == sGenCounter + 1) return;
    if (sModo == 2) { Recebe(); Chama(); }   // (keeps the friend while a menu or a battle has no map)
    M34 cam, inv;
    if (!Acha(L, cam) || !Inversa(cam, inv)) { sSemMapa++; if (!sTemCam) { sMalhaEu.clear(); sTemPose = false; } return; }
    sFeito = sGenCounter + 1;
    sMalhaMapa.clear(); sMalhaEu.clear(); sCena.clear();
    for (const size_t i : sJog) sMalhaEu.insert(L.draws[i]->mesh);
    for (size_t i = 0; i < L.drawsUsed; i++)
    {
        const OpDraw& d = *L.draws[i];
        if (d.hud || !Gfl2Layout(d) || sMalhaEu.count(d.mesh)) continue;
        const M34 a = Le(d, 10);
        if (memcmp(a.m, cam.m, sizeof a.m) == 0 && sMalhaMapa.insert(d.mesh).second) { sCena.push_back(Sig(d)); sCenaVista[sCena.back()] = NowS(); }
    }
    if (sCenaVista.size() > 1500) sCenaVista.clear();
    for (auto it = sCenaVista.begin(); it != sCenaVista.end();) if (NowS() - it->second > 20) it = sCenaVista.erase(it); else ++it;
    static Pose eu;
    Tira(L, inv, eu);
    sTemPose = false;
    if (sModo == 1)
    {
        if (!sFila.empty())   // (another map, a door: the path starts again)
        {
            float m = 0; for (int k = 0; k < 3; k++) m = std::max(m, std::fabs(eu.lugar[k] - sFila.back().lugar[k]));
            if (m > 400.0f) sFila.clear();
        }
        sFila.push_back(eu);
        if ((int)sFila.size() > sAtraso) { while ((int)sFila.size() > sAtraso + 1) sFila.pop_front(); sPose = sFila.front(); sTemPose = true; }
    }
    else
    {
        Manda(eu);
        // one pose of his for each picture of mine, two kept in hand: the network comes in bursts
        static bool enche = true;
        while (sChegou.size() > 6) sChegou.pop_front();
        if (sChegou.empty()) enche = true;
        if (sChegou.size() >= 3) enche = false;
        if (!enche) { sPose = std::move(sChegou.front()); sChegou.pop_front(); sPoseT = NowS(); }
        sTemPose = sTemPar && NowS() - sPoseT < 2.0 && sPose.aqui;
        if (sTemPar && !sPose.aqui) Diz(6, "o amigo está em outro lugar: peças do cenário dele, que eu conheço", sPose.cena, sPose.conheco);
    }
    if (!sTemPose) { Diz(4, "sem amigo ainda: na fila", (double)sFila.size(), (double)sJog.size()); return; }
    static double diz = 0;
    if (NowS() - diz > 2)
    {
        diz = NowS();
        fprintf(stderr, "coop (teste): %zu peças minhas, amigo com %zu, %llu desenhos dele, %zu ossos, %llu KB enviados; eu em (%.0f %.0f %.0f), ele em (%.0f %.0f %.0f); sem mapa %llu\n", sJog.size(), sPose.p.size(), (unsigned long long)sDesenhos, sOssosUnicos, (unsigned long long)(sBytes >> 10),
                eu.lugar[0], eu.lugar[1], eu.lugar[2], sPose.lugar[0], sPose.lugar[1], sPose.lugar[2], (unsigned long long)sSemMapa);
        sDesenhos = 0; sBytes = 0;
    }
}
// the picture is about to be copied (to the screen, or to an effect): only the buffer the 3D was drawn in
static bool HoraDaCopia(const Pica::DisplayTransferConfig& c)
{
    const FrameList& L = *sBuild;
    if (L.drawsUsed < 12 || sFeito == sGenCounter + 1) return false;
    int n = 0;
    const u32 de = c.GetPhysicalInputAddress();
    for (size_t i = 0; i < L.drawsUsed; i++)
    {
        const u32 cb = L.draws[i]->regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress();
        n += !L.draws[i]->hud && Gfl2Layout(*L.draws[i]) && cb <= de && de < cb + 0x5DC00;   // (the copy may start inside the picture: 240 x 400 x 4)
    }
    return n >= 12;
}
}
