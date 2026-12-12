#pragma once
// (11/12, v0.8) Tela única: what the game's own UI says the player is looking at. The game draws its screens as
// "views" (app::ui::UIView, Game Freak's gfl2 UI); app::ui::UIViewManager (a singleton) lists the registered ones.
// Each view has a "visible" flag (+0x6C), an "input on" flag (+0x2D), its parent (+0x40) and a list of children
// (+0x48: link -> next link; the child is at [link - 4]). The class name comes from the RTTI before the vtable
// (*(vtable - 4) = typeinfo, typeinfo + 4 = mangled name), kept by the game: no address map per game.
// The manager is found once per game by the first bytes of UIView::DoInputAction: the "bl" at +0x20 goes to
// SingletonAccessor<UIViewManager>::GetInstance, whose literal is the global pointer (Sun/Moon 1.0 00672044,
// Moon 1.2 00674094, Ultra Sun 1.0 006A395C, Ultra Sun/Ultra Moon 1.2 006A599C). Study: estudo/tela_unica/.
// Only reads guest memory; called from the main loop (the emulation thread is the same one).

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace TelaUnica
{
enum class Momento
{
    Desconhecido,   // nothing recognized (keep the layout as it is)
    Campo,          // walking: the bottom screen is the Rotom map
    MenuX,          // the X menu (bottom screen)
    BatalhaEscolha, // FIGHT / POKÉMON / BAG / RUN
    BatalhaGolpes,  // the move list
    BatalhaTurno,   // the turn plays: the bottom screen is an empty background
    Mochila,        // the bag (both screens matter)
    Equipe,         // the party list (only the bottom screen matters)
    Pokedex,        // the Pokédex (both screens matter)
    Pelago,         // Poké Pelago (the game is on the bottom screen)
    Plaza,          // Festival Plaza (bottom screen menus)
    Surf,           // Mantine Surf (top screen)
    BaixoAtivo,     // some other bottom-screen view waits for the player
    CampoEvento,    // in the field with the Rotom map not taking input: a talk, an event, a cutscene
    RotomFala,      // walking, and the Rotom speaks / asks something on the bottom screen
    Titulo,         // the title / continue screen (one screen is enough)
};

inline const char* Nome(Momento m)
{
    static const char* n[] = { "desconhecido", "campo", "menu X", "batalha: escolha", "batalha: golpes", "batalha: turno",
                               "mochila", "equipe", "pokédex", "pelago", "plaza", "surf", "tela de baixo ativa", "campo: evento", "rotom falando", "título" };
    return n[(int)m];
}

struct View
{
    std::string classe;
    bool visivel = false, entrada = false;
    int nivel = 0;
    uint32_t endereco = 0;   // (the view object in guest memory)
    uint32_t extra = 0;      // App::FieldMenu::MenuBase: +0xD0 = the Rotom message shown (8 = none)
};

// the memory access the detector needs (bound to the core's Memory in main.cpp)
struct Acesso
{
    std::function<bool(uint32_t)> valido;
    std::function<uint32_t(uint32_t)> r32;
    std::function<uint8_t(uint32_t)> r8;
    std::function<bool(uint32_t, uint8_t*, size_t)> bloco;   // read a block (false = not readable)
};

class Detector
{
public:
    // looks for the manager in the game's code (once; again after a game change). True = found
    bool Procura(const Acesso& m)
    {
        ponteiro_ = 0;
        // DoInputAction from its 3rd instruction on: the recompiler patches the start of every translated function in
        // memory (a jump to the native code), so the first words differ from the file. 2 matches per game (a sibling
        // function 0xC4 later): the "bl GetInstance" at +0x20 tells them apart
        static const uint32_t kPadrao[] = { 0xE5900000, 0xE5901040, 0xE1A00004, 0xE12FFF31, 0xE3500000 };
        std::vector<uint8_t> pag(0x1000 + sizeof(kPadrao));
        int achados = 0;
        uint32_t ptr = 0;
        for (uint32_t a = 0x00100000; a < 0x00800000; a += 0x1000)
        {
            if (!m.valido(a) || !m.bloco(a, pag.data(), 0x1000)) break;   // (the end of the code)
            if (!m.valido(a + 0x1000) || !m.bloco(a + 0x1000, pag.data() + 0x1000, sizeof(kPadrao))) std::fill(pag.begin() + 0x1000, pag.end(), 0);
            for (uint32_t o = 0; o < 0x1000; o += 4)
            {
                if (memcmp(pag.data() + o, kPadrao, sizeof(kPadrao)) != 0) continue;
                const uint32_t f = a + o - 8, bl = m.r32(f + 0x20);
                if (((bl >> 24) & 0xF) != 0xB) continue;
                int32_t d = (int32_t)(bl << 8) >> 8;
                const uint32_t gi = f + 0x20 + 8 + (uint32_t)(d * 4);
                // GetInstance = "ldr r0, [pc, #4]; ldr r0, [r0]; bx lr; .word <pointer>" (its 1st word is patched too)
                if (m.r32(gi + 4) != 0xE5900000 || m.r32(gi + 8) != 0xE12FFF1E) continue;
                if (!achados) ptr = m.r32(gi + 12);   // (the first = the main program's; modules come after it)
                achados++;
            }
        }
        if (achados >= 1) ponteiro_ = ptr;
        achados_ = achados;
        return ponteiro_ != 0;
    }
    uint32_t Ponteiro() const { return ponteiro_; }
    int Achados() const { return achados_; }

    // the views now (roots and their children), with the class names
    std::vector<View> Views(const Acesso& m) const
    {
        std::vector<View> v;
        if (!ponteiro_) return v;
        const uint32_t man = m.r32(ponteiro_);
        if (!man || !m.valido(man)) return v;
        std::function<void(uint32_t, int)> arvore = [&](uint32_t view, int nivel) {
            View x;
            x.classe = Classe(m, view);
            x.visivel = m.r8(view + 0x6C) != 0;
            x.entrada = m.r8(view + 0x2D) != 0;
            x.nivel = nivel;
            x.endereco = view;
            if (x.classe == "App::FieldMenu::MenuBase") x.extra = m.r32(view + 0xD0);
            v.push_back(x);
            if (nivel > 6 || v.size() > 200) return;
            const uint32_t cab = view + 0x48;
            int n = 0;
            for (uint32_t p = m.r32(cab); p && m.valido(p) && p != cab && n < 40; p = m.r32(p), n++)
                if (const uint32_t f = m.r32(p - 4); f && m.valido(f)) arvore(f, nivel + 1);
        };
        for (int k = 0; k < 32; k++)
            if (const uint32_t view = m.r32(man + 4 * k); view && m.valido(view) && !m.r32(view + 0x40)) arvore(view, 0);
        return v;
    }

    // what the player is looking at, from the views
    static Momento Classifica(const std::vector<View>& vs)
    {
        auto tem = [&](const char* parte, bool precisaEntrada) {
            for (const View& v : vs)
                if (v.visivel && (!precisaEntrada || v.entrada) && v.classe.find(parte) != std::string::npos) return true;
            return false;
        };
        bool batalha = false;
        for (const View& v : vs) batalha = batalha || v.classe.rfind("btl::", 0) == 0;
        if (tem("BattleUISkillSelectLowerDraw", true)) return Momento::BatalhaGolpes;
        if (tem("BattleUIActSelectLowerDraw", true)) return Momento::BatalhaEscolha;
        if (batalha)
        {
            // another bottom-screen view of the battle waits for the player (the party list, the bag, a yes/no)
            for (const View& v : vs)
                if (v.visivel && v.entrada && v.classe.find("Lower") != std::string::npos && v.classe.find("BG") == std::string::npos &&
                    v.classe.find("BattleUIActSelect") == std::string::npos && v.classe.find("BattleUISkillSelect") == std::string::npos)
                    return Momento::BaixoAtivo;
            return Momento::BatalhaTurno;
        }
        if (tem("PokeList::PokeListDraw", false)) return Momento::Equipe;
        if (tem("app::bag::BagDraw", false)) return Momento::Mochila;
        if (tem("app::zukan::", false)) return Momento::Pokedex;
        if (tem("App::Resort::", false)) return Momento::Pelago;
        if (tem("JoinFestaSubScreen", true)) return Momento::Plaza;
        if (tem("MantainSurf::", false)) return Momento::Surf;
        if (tem("FieldMenu::MenuDraw", true)) return Momento::MenuX;
        // the field menu's other screens that wait for the player (the Poké Ride list, the save report, Quick Link...):
        // a bottom-screen screen of its own (its class is the scene's name)
        for (const View& v : vs)
            if (v.visivel && v.entrada && v.classe.rfind("App::FieldMenu::", 0) == 0 && v.classe != "App::FieldMenu::MenuBase" &&
                v.classe != "App::FieldMenu::NaviDraw" && v.classe != "App::FieldMenu::MenuDraw")
                return Momento::BaixoAtivo;
        if (tem("App::TitleMenu::", false)) return Momento::Titulo;
        if (tem("FieldMenu::NaviDraw", true))
        {
            // (11/12) the field menu's +0xD0 is the Rotom message on screen: 8 = none (measured: 8 -> 3 while it talks)
            for (const View& v : vs)
                if (v.classe == "App::FieldMenu::MenuBase" && v.extra < 8) return Momento::RotomFala;
            return Momento::Campo;
        }
        // the field menu is there but nothing of it takes input (a talk, an event; maybe the Rotom speaking)
        if (tem("FieldMenu::MenuBase", false))
        {
            for (const View& v : vs)
                if (v.visivel && v.entrada && v.classe.find("Lower") != std::string::npos && v.classe.find("FieldMenu") == std::string::npos)
                    return Momento::BaixoAtivo;
            return Momento::CampoEvento;
        }
        for (const View& v : vs)
            if (v.visivel && v.entrada && v.classe.find("Lower") != std::string::npos) return Momento::BaixoAtivo;
        return Momento::Desconhecido;
    }

    // the scene's key for the player's own layouts: the moment's name when it is known; otherwise the class of the
    // deepest view that is visible and waits for input (a screen this table does not know: a shop, a summary...)
    static std::string Chave(Momento m, const std::vector<View>& vs)
    {
        if (m != Momento::Desconhecido && m != Momento::BaixoAtivo) return Nome(m);
        std::string c;
        for (const View& v : vs)
            if (v.visivel && v.entrada && !v.classe.empty()) c = v.classe;
        return c.empty() ? std::string(Nome(m)) : c;
    }

private:
    // "N3App8PokeList12PokeListDrawE" -> "App::PokeList::PokeListDraw"
    static std::string Classe(const Acesso& m, uint32_t view)
    {
        const uint32_t vt = m.r32(view);
        if (!vt || !m.valido(vt - 4)) return "";
        const uint32_t ti = m.r32(vt - 4);
        if (!ti || !m.valido(ti + 4)) return "";
        const uint32_t s = m.r32(ti + 4);
        std::string g;
        for (uint32_t a = s; a && m.valido(a) && g.size() < 160; a++)
        {
            const char c = (char)m.r8(a);
            if (!c) break;
            g += c;
        }
        std::string o;
        size_t i = (!g.empty() && g[0] == 'N') ? 1 : 0;
        while (i < g.size() && g[i] >= '0' && g[i] <= '9')
        {
            size_t n = 0;
            while (i < g.size() && g[i] >= '0' && g[i] <= '9') n = n * 10 + (size_t)(g[i++] - '0');
            if (!o.empty()) o += "::";
            o += g.substr(i, n);
            i += n;
        }
        return o.empty() ? g : o;
    }
    uint32_t ponteiro_ = 0;
    int achados_ = 0;
};
} // namespace TelaUnica
