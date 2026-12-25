// (23/12) Before the game starts for the first time: a big page with the controls. Two players took the bed of the first scene for a
// freeze (only the Circle Pad gets out of it, and it is I J K L on the keyboard). The game waits behind it, stopped; Enter / A / a
// click goes on, or straight to the menu's Controls page. Shown only the first time the game is opened (config.ini aviso_controles). Included by main.cpp
// Tests: PORTE_AVISO_CONTROLES=1 shows it in a hidden run too, =0 never, =4 a hidden run that decides and writes config.ini like the real game
static bool gAvisoCtl = false;
static std::atomic<int> gAvisoCtlDesenhos{ 0 };
static double gAvisoCtlT = 0;
static int gAvisoCtlSel = 0;
static Rect gAvisoCtlBtn[2];

static void AvisoCtlInicia()
{
    const char* e = getenv("PORTE_AVISO_CONTROLES");
    gAvisoCtl = e && atoi(e) != 4 ? atoi(e) != 0 : (e || !gHiddenRun) && !gCfg.viuControles;
    if (e) fprintf(stderr, "aviso dos controles: %s\n", gAvisoCtl ? "MOSTRA" : "nao mostra");
}
// the game stops only once the page is on the screen (its first picture brings the window to life)
static bool AvisoCtlSegura()
{
    const bool segura = gAvisoCtl && gAvisoCtlDesenhos >= 3;
    // seen as soon as it is on the screen: closing the window here must not bring it back the next time
    if (segura && !gCfg.viuControles) { gCfg.viuControles = true; SaveConfig(); }
    // (test) PORTE_AVISO_CONTROLES=2 / 3: presses Enter by itself after 3 s, on the first / the second button
    static const int aperta = getenv("PORTE_AVISO_CONTROLES") ? atoi(getenv("PORTE_AVISO_CONTROLES")) : 0;
    static bool feito = false;
    if (segura && aperta >= 2 && !feito && NowSec() - gAvisoCtlT > 3)
    {
        feito = true;
        SDL_Event e {};
        e.type = SDL_KEYDOWN;
        if (aperta == 3) { e.key.keysym.scancode = SDL_SCANCODE_RIGHT; SDL_PushEvent(&e); }
        e.key.keysym.scancode = SDL_SCANCODE_RETURN;
        SDL_PushEvent(&e);
        fprintf(stderr, "aviso dos controles: teste apertou Enter\n");
    }
    return segura;
}

static std::string AvisoCtlTecla(int sc)
{
    switch (sc)
    {
    case 0: return "-";
    case SDL_SCANCODE_UP: return "↑";
    case SDL_SCANCODE_DOWN: return "↓";
    case SDL_SCANCODE_LEFT: return "←";
    case SDL_SCANCODE_RIGHT: return "→";
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return "Enter";
    case SDL_SCANCODE_SPACE: return T("Espaço", "Space");
    default: { const char* n = SDL_GetScancodeName((SDL_Scancode)sc); return n && *n ? n : "?"; }
    }
}
// a key centred on x, never wider than "max": a long name (Backspace, Print Screen) gets smaller letters, the key keeps its height
static void AvisoCtlTampa(const std::string& t, float x, float y, float alt, float max, Color corpo, Color letra)
{
    FaceScope fs(F_Bold);
    const float larg = std::clamp(TextWidth(t, alt * 0.5f) + alt * 0.55f, alt, max), tam = Fit(t, alt * 0.5f, larg - alt * 0.3f);
    RoundRect({ x - larg / 2, y + alt * 0.08f, larg, alt }, alt * 0.2f, WithAlpha(Hex(0x000000), 0.45f));
    RoundRect({ x - larg / 2, y, larg, alt }, alt * 0.2f, corpo);
    Text(t, x, y + alt / 2 - tam * 0.54f, tam, letra, 1);
}
static void DrawAvisoCtl(int w, int h)
{
    const Color fundo = Hex(0x0b1b27), cartao = Hex(0x13283a), linha = Hex(0x18304a), texto = Hex(0xf3ead9), fraco = Hex(0xa9c2c9), ouro = Hex(0xffd166),
                tampa = Hex(0xf3ead9), tinta = Hex(0x0b1b27);
    const float s = std::min(w / 1280.f, h / 720.f), ox = (w - 1280 * s) / 2, oy = (h - 720 * s) / 2;
    const auto X = [&](float x) { return ox + x * s; };
    const auto Y = [&](float y) { return oy + y * s; };
    FillRect({ 0, 0, (float)w, (float)h }, fundo);
    const std::string titulo = T("ANTES DE JOGAR: OS CONTROLES", "BEFORE YOU PLAY: THE CONTROLS");
    Text(titulo, X(640), Y(34), Fit(titulo, 58 * s, 1160 * s), texto, 1, F_Title);

    // walking: the big card
    RoundRect({ X(50), Y(130), 440 * s, 430 * s }, 22 * s, cartao);
    RoundRect({ X(50), Y(130), 440 * s, 12 * s }, 6 * s, ouro);
    const std::string andar = T("ANDAR", "WALK");
    { FaceScope fs(F_Title); Text(andar, X(270), Y(158), Fit(andar, 52 * s, 400 * s), ouro, 1); }
    const float k = 66 * s, vao = 8 * s, cx = X(270);
    const auto tecla = [&](int b, float x, float y) {   // (the same size for the four, the name shrunk to fit)
        const std::string t = AvisoCtlTecla(gCfg.keys[b]);
        RoundRect({ x, y + k * 0.08f, k, k }, k * 0.2f, WithAlpha(Hex(0x000000), 0.45f));
        RoundRect({ x, y, k, k }, k * 0.2f, tampa);
        FaceScope fs(F_Bold);
        const float tam = Fit(t, k * 0.52f, k * 0.86f);
        Text(t, x + k / 2, y + k / 2 - tam * 0.54f, tam, tinta, 1);
    };
    tecla(B_CUp, cx - k / 2, Y(236));
    tecla(B_CLeft, cx - k * 1.5f - vao, Y(236) + k + vao);
    tecla(B_CDown, cx - k / 2, Y(236) + k + vao);
    tecla(B_CRight, cx + k / 2 + vao, Y(236) + k + vao);
    {
        const std::string t = PadIcon(SDL_CONTROLLER_BUTTON_LEFTSTICK) + "  " + T("Analógico esquerdo", "Left stick");
        Text(t, cx, Y(402), Fit(t, 32 * s, 400 * s), texto, 1, F_Bold);
    }
    bool setas = false;   // (the arrows given to the Circle Pad by the player: then they do walk)
    for (const int b : { B_CUp, B_CDown, B_CLeft, B_CRight }) setas |= gCfg.keys[b] >= SDL_SCANCODE_RIGHT && gCfg.keys[b] <= SDL_SCANCODE_UP;
    if (!setas)
    {
        // in two lines, cut at the space nearest the middle (Japanese and Chinese: anywhere)
        const std::string t = T("As setas e o direcional não fazem o personagem andar neste jogo.", "The arrow keys and the D-pad do not walk in this game.");
        size_t corte = std::string::npos;
        for (size_t i = 1; i < t.size(); i++)
            if ((t[i] == ' ' || (gCfg.lang != Idiomas::PT && t.find(' ') == std::string::npos && ((u8)t[i] & 0xC0) == 0xC0)) &&
                (corte == std::string::npos || std::llabs((long long)i * 2 - (long long)t.size()) < std::llabs((long long)corte * 2 - (long long)t.size()))) corte = i;
        const std::string a = t.substr(0, corte), b = corte == std::string::npos ? "" : t.substr(t[corte] == ' ' ? corte + 1 : corte);
        const float tam = std::min(Fit(a, 24 * s, 405 * s), b.empty() ? 24 * s : Fit(b, 24 * s, 405 * s));
        Text(a, cx, Y(466), tam, ouro, 1);
        Text(b, cx, Y(466) + tam * 1.35f, tam, ouro, 1);
    }

    // the other buttons
    RoundRect({ X(510), Y(130), 720 * s, 430 * s }, 22 * s, cartao);
    const std::string cab[3] = { "3DS", T("Teclado", "Keyboard"), T("Controle", "Controller") };
    static const int ord[] = { B_A, B_B, B_X, B_Y, B_L, B_R, B_Start, B_Select };
    for (int c = 0; c < 2; c++)
    {
        const float x0 = 526 + 352.f * c;
        for (int i = 0; i < 3; i++) Text(cab[i], X(x0 + (i == 0 ? 50 : i == 1 ? 160 : 276)), Y(146), Fit(cab[i], 21 * s, 112 * s), fraco, 1);
        for (int i = 0; i < 4; i++)
        {
            const int b = ord[c * 4 + i];
            const float y = 176 + 56.f * i;
            if (b == B_X) RoundRect({ X(x0) - 3 * s, Y(y) - 3 * s, 342 * s, 56 * s }, 15 * s, ouro);   // (the one of the game's menu, below)
            RoundRect({ X(x0), Y(y), 336 * s, 50 * s }, 12 * s, linha);
            const std::string t = AvisoCtlTecla(gCfg.keys[b]);
            Text(kBtnName[b], X(x0 + 50), Y(y + 10), Fit(kBtnName[b], 28 * s, 88 * s), b == B_X ? ouro : texto, 1, F_Bold);
            AvisoCtlTampa(t, X(x0 + 160), Y(y + 6), 36 * s, 88 * s, tampa, tinta);
            Text(gCfg.pad[b] < 0 ? "-" : PadIcon(gCfg.pad[b]), X(x0 + 276), Y(y + 8), 30 * s, texto, 1);
        }
    }
    {
        RoundRect({ X(526), Y(400), 688 * s, 36 * s }, 12 * s, linha);
        const std::string d = T("Direcional", "D-pad") + ":  " + AvisoCtlTecla(gCfg.keys[B_Up]) + " " + AvisoCtlTecla(gCfg.keys[B_Down]) + " " +
                              AvisoCtlTecla(gCfg.keys[B_Left]) + " " + AvisoCtlTecla(gCfg.keys[B_Right]) + "   /   " + (gCfg.pad[B_Up] < 0 ? "-" : PadIcon(gCfg.pad[B_Up]));
        Text(d, X(870), Y(406), Fit(d, 21 * s, 660 * s), texto, 1);
        const std::string m = T("Tela de baixo: clique com o mouse.", "Bottom screen: click with the mouse.");
        Text(m, X(640), Y(568), Fit(m, 22 * s, 1160 * s), texto, 1);
    }
    {
        // (25/12) the game's menu: players looked for it in Start and Select. The 3DS's X is the S key and the Y of an Xbox controller, so
        // what is drawn is the key and the button of the player, never the letter X alone
        RoundRect({ X(526), Y(448), 688 * s, 100 * s }, 16 * s, ouro);
        RoundRect({ X(529), Y(451), 682 * s, 94 * s }, 14 * s, Hex(0x0b1b27));
        const std::string t = T("MENU DO JOGO", "GAME MENU"), itens = T("Pokédex, Pokémon, Mochila e Salvar", "Pokédex, Pokémon, Bag and Save"),
                          nao = T("Start e Select não abrem esse menu.", "Start and Select do not open it.");
        AvisoCtlTampa(AvisoCtlTecla(gCfg.keys[B_X]), X(584), Y(469), 54 * s, 88 * s, tampa, tinta);
        Text("/", X(640), Y(480), 28 * s, fraco, 1, F_Bold);
        Text(gCfg.pad[B_X] < 0 ? "-" : PadIcon(gCfg.pad[B_X]), X(692), Y(472), 46 * s, texto, 1);
        Text(t, X(970), Y(455), Fit(t, 30 * s, 460 * s), ouro, 1, F_Title);
        Text(itens, X(970), Y(491), Fit(itens, 22 * s, 460 * s), texto, 1, F_Bold);
        Text(nao, X(970), Y(518), Fit(nao, 19 * s, 460 * s), fraco, 1);
    }

    const std::string muda = T("Dá para mudar todos os botões depois, no menu (Esc ou F1) > Controles.", "You can change every button later, in the menu (Esc or F1) > Controls.");
    Text(muda, X(640), Y(595), Fit(muda, 22 * s, 1160 * s), fraco, 1);
    const std::string bt[2] = { T("Entendi, jogar", "Got it, play"), T("Mudar agora", "Change now") };
    for (int i = 0; i < 2; i++)
    {
        const Rect r { X(i == 0 ? 330 : 690), Y(630), (i == 0 ? 340 : 260) * s, 62 * s };
        const bool on = gAvisoCtlSel == i;
        if (on) RoundRect({ r.x - 4 * s, r.y - 4 * s, r.w + 8 * s, r.h + 8 * s }, 20 * s, texto);
        RoundRect(r, 16 * s, i == 0 ? Hex(0x0f8f86) : linha);
        FaceScope fs(F_Bold);
        const float tam = Fit(bt[i], 29 * s, r.w - 30 * s);
        Text(bt[i], r.x + r.w / 2, r.y + r.h / 2 - tam * 0.54f, tam, Hex(0xffffff), 1);
        gAvisoCtlBtn[i] = r;
    }
    if (gAvisoCtlDesenhos == 0) gAvisoCtlT = NowSec();
    if (gAvisoCtlDesenhos < 1000) gAvisoCtlDesenhos++;
}
static void AvisoCtlEscolhe(int i)
{
    if (NowSec() - gAvisoCtlT < 0.6 || gAvisoCtlDesenhos < 3) return;   // (a key still down from opening the game)
    gAvisoCtl = false;
    gCfg.viuControles = true;
    SaveConfig();
    if (i != 1) return;
    OpenMenu();
    gMenu.page = P_Controls;
    gMenu.sel = 0;
}
// true = the event was for the page
static bool AvisoCtlEvento(const SDL_Event& e)
{
    if (!gAvisoCtl) return false;
    std::lock_guard<std::recursive_mutex> lk(gUiMutex);
    switch (e.type)
    {
    case SDL_KEYDOWN:
    {
        const SDL_Scancode sc = e.key.keysym.scancode;
        if (sc == gCfg.hot[H_Full]) return false;
        if (e.key.repeat) return true;
        if (sc == SDL_SCANCODE_LEFT || sc == gCfg.keys[B_CLeft]) gAvisoCtlSel = 0;
        else if (sc == SDL_SCANCODE_RIGHT || sc == gCfg.keys[B_CRight]) gAvisoCtlSel = 1;
        else if (sc == SDL_SCANCODE_TAB) gAvisoCtlSel ^= 1;
        else if (sc == SDL_SCANCODE_ESCAPE) AvisoCtlEscolhe(0);
        else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_SPACE || sc == gCfg.keys[B_A]) AvisoCtlEscolhe(gAvisoCtlSel);
        return true;
    }
    case SDL_CONTROLLERBUTTONDOWN:
        if (e.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_LEFT) gAvisoCtlSel = 0;
        else if (e.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) gAvisoCtlSel = 1;
        else if (e.cbutton.button == SDL_CONTROLLER_BUTTON_A || e.cbutton.button == SDL_CONTROLLER_BUTTON_START || e.cbutton.button == gCfg.pad[B_A]) AvisoCtlEscolhe(gAvisoCtlSel);
        return true;
    case SDL_CONTROLLERAXISMOTION:
        if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX && std::abs((int)e.caxis.value) > 20000) gAvisoCtlSel = e.caxis.value > 0;
        return true;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEMOTION:
    {
        float x = 0, y = 0;
        const bool b = e.type == SDL_MOUSEBUTTONDOWN;
        if ((b ? e.button.windowID : e.motion.windowID) != SDL_GetWindowID(gWindow.win)) return true;
        gWindow.ToDrawable(b ? e.button.x : e.motion.x, b ? e.button.y : e.motion.y, x, y);
        for (int i = 0; i < 2; i++)
            if (gAvisoCtlBtn[i].Contains(x, y)) { gAvisoCtlSel = i; if (b && e.button.button == SDL_BUTTON_LEFT) AvisoCtlEscolhe(i); break; }
        return true;
    }
    case SDL_MOUSEBUTTONUP: case SDL_MOUSEWHEEL: return true;
    default: return false;
    }
}
