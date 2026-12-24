// (23/12) What the player tries, for the advanced log: how many times each 3DS button, the D-pad, the Circle Pad and the touch
// screen were used, from the keyboard or the controller, and the keys that do nothing. A report of "it froze" in the first scene
// showed the buttons but not whether the stick had been moved - the only thing that mattered. Only counts, one line every 30 s when
// something was pressed, and one warning when the arrows / D-pad / keys without use are pressed over and over and the Circle Pad
// never was. Included by main.cpp (uses gCfg, kBtnName, PorteLog). Test: PORTE_TESTE_ENTRADA=1 presses the arrows by itself
namespace EntradaLog
{
static int gBotao[B_Count] = {}, gTotal[B_Count] = {};
static std::map<int, int> gSemUso;   // keyboard keys (scancode) that do nothing in the game
static int gToque = 0, gTeclado = 0, gControle = 0, gPerdidas = 0;
static float gAnalogico = 0;         // the farthest the controller's stick went (0..1), also inside the dead zone
static bool gAvisou = false;

static bool Direcional(int b) { return b >= B_Up && b <= B_Right; }
static bool Circle(int b) { return b >= B_CUp && b <= B_CRight; }
static void Botao(int b, bool controle)
{
    if (b < 0 || b >= B_Count) return;
    gBotao[b]++; gTotal[b]++;
    (controle ? gControle : gTeclado)++;
}
static void Tecla(int sc)
{
    bool usou = false;
    for (int b = 0; b < B_Count; b++) if (gCfg.keys[b] == sc) { Botao(b, false); usou = true; }
    if (!usou) { gSemUso[sc]++; gPerdidas++; gTeclado++; }
}
static void Analogico(float x, float y) { gAnalogico = std::max(gAnalogico, std::min(1.f, std::sqrt(x * x + y * y))); }

static void Segundo()   // once a second, from the main loop
{
    if (!PorteLog::on) return;
    if (static const bool teste = getenv("PORTE_TESTE_ENTRADA") != nullptr; teste)
        for (const int sc : { (int)SDL_SCANCODE_UP, (int)SDL_SCANCODE_D })
            for (const Uint32 tipo : { SDL_KEYDOWN, SDL_KEYUP }) { SDL_Event e {}; e.type = tipo; e.key.keysym.scancode = (SDL_Scancode)sc; SDL_PushEvent(&e); }
    int dir = 0, circ = 0;
    for (int b = 0; b < B_Count; b++) { if (Direcional(b)) dir += gTotal[b]; if (Circle(b)) circ += gTotal[b]; }
    if (!gAvisou && circ == 0 && dir + gPerdidas >= 12)
    {
        gAvisou = true;
        PorteLog::Line("AVISO entrada: %d apertos no direcional e %d em teclas sem função, e o Circle Pad (andar) nunca foi usado; analógico do controle foi até %.0f%% (zona morta %d%%)",
                       dir, gPerdidas, gAnalogico * 100, gCfg.deadzone);
    }
    static int s = 0;
    if (++s < 30) return;
    s = 0;
    if (gTeclado + gControle + gToque == 0) return;
    std::string t;
    int d = 0, c = 0;
    for (int b = 0; b < B_Count; b++)
    {
        if (Direcional(b)) d += gBotao[b];
        else if (Circle(b)) c += gBotao[b];
        else if (gBotao[b]) t += " " + std::string(b == B_CSlow ? "devagar" : kBtnName[b]) + " " + std::to_string(gBotao[b]);
    }
    std::string nada;
    for (const auto& [sc, n] : gSemUso) nada += " " + std::string(SDL_GetScancodeName((SDL_Scancode)sc)) + " " + std::to_string(n);
    PorteLog::Line("entrada (30 s): teclado %d, controle %d | Circle Pad %d (sessão %d) | direcional %d | toque %d |%s | sem função:%s | analógico até %.0f%%", gTeclado, gControle, c, circ, d,
                   gToque, t.empty() ? " nenhum botão" : t.c_str(), nada.empty() ? " nenhuma" : nada.c_str(), gAnalogico * 100);
    std::fill(std::begin(gBotao), std::end(gBotao), 0);
    gSemUso.clear();
    gToque = gTeclado = gControle = 0;
}
}
