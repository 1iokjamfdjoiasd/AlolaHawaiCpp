#pragma once
// (23/12) A ceiling for the computer's RAM, against leaks. Two steps, and neither ends the game:
// - from 80% of it on, everything that can be read again is given back (Common::g_porte_ram_aperto) and the log says so;
// - at the ceiling Windows itself holds the process there: what is beyond goes to the disk (slower, never closed). A limit that DENIED
//   memory would close the game at the first allocation.
// The reserved memory is watched too: with the ceiling on, a leak shows there and not in the RAM.
// With custom textures on there is no ceiling: everything as before (the owner's rule, 23/12).
// PORTE_RAM_MAX_MB=<n> (test; 0 = no ceiling). Included by main.cpp; RamVigia() from the main loop
#include "common/porte_counters.h"
static void RamVigia()
{
    static const long long teto = getenv("PORTE_RAM_MAX_MB") ? atoll(getenv("PORTE_RAM_MAX_MB")) : 2560;
    static double ultima = -10, aviso = -1e9, inicio = NowSec();
    static size_t base = 0, avisada = 0;
    static int posto = -1;   // 1 = the ceiling is on
    const double agora = NowSec();
    if (teto <= 0 || agora - ultima < 2) return;
    ultima = agora;
    // custom textures on: no ceiling, as it always was (a heavy pack uses 3 GB)
    const int quer = Settings::values.custom_textures.GetValue() ? 0 : 1;
    // (Astra F5) Windows may refuse: it only counts as done when it was; asked again every 30 s
    static double recusou = -100;
    if (posto != quer && !(posto < 0 && !quer) && agora - recusou >= 30)
    {
        const BOOL ok = SetProcessWorkingSetSizeEx(GetCurrentProcess(), (SIZE_T)32 << 20, (SIZE_T)teto << 20,
                                                   QUOTA_LIMITS_HARDWS_MIN_DISABLE | (quer ? QUOTA_LIMITS_HARDWS_MAX_ENABLE : QUOTA_LIMITS_HARDWS_MAX_DISABLE));
        fprintf(stderr, "memória: teto de %lld MB de RAM %s (erro %lu)\n", teto, !ok ? "NÃO mudou" : quer ? "ligado" : "desligado (texturas personalizadas)", ok ? 0ul : GetLastError());
        if (ok) posto = quer; else recusou = agora;
    }
    PROCESS_MEMORY_COUNTERS_EX pm {};
    pm.cb = sizeof(pm);
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof(pm))) return;
    const size_t ram = pm.WorkingSetSize >> 20, reserva = pm.PrivateUsage >> 20;
    const bool antes = Common::g_porte_ram_aperto, aperto = ram > (size_t)teto * (antes ? 70 : 80) / 100;
    if (!quer) Common::g_porte_ram_aperto = false;
    else if (aperto != antes)
    {
        Common::g_porte_ram_aperto = aperto;
        fprintf(stderr, aperto ? "memória: %zu MB em uso, perto do teto de %lld: soltando o que dá\n" : "memória: de volta a %zu MB (teto %lld)\n", ram, teto);
    }
    // a leak: the reserved memory keeps going up, 1 GB at a time, from what it was after the first minute
    if (agora - inicio > 60)
    {
        if (!base) base = avisada = reserva;
        else if (reserva > avisada + 1024 && agora - aviso > 30)
        {
            aviso = agora;
            avisada = reserva;
            fprintf(stderr, "memória: POSSÍVEL VAZAMENTO: reservada %zu MB, era %zu MB no primeiro minuto (RAM %zu MB)\n", reserva, base, ram);
        }
    }
}
