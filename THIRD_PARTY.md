# Third-party components

| Component | Where | License |
|---|---|---|
| [Azahar](https://github.com/azahar-emu/azahar) (3DS emulator core; this project patches it) | `azahar-patches/` (applied to upstream commit `219d743`) | GPLv2 or later |
| [Unicorn Engine](https://github.com/unicorn-engine/unicorn) headers | `porte/unicorn/` | GPLv2 |
| [Nunito](https://github.com/googlefonts/nunito) (distance-field atlas in `porte/fontes/ui_fontes.bin`, made by `porte/fontes/gerar_fontes.py`) | menu text | SIL Open Font License 1.1 (`porte/fontes/OFL-Nunito.txt`) |
| [Anton](https://github.com/googlefonts/AntonFont) (same atlas) | menu titles | SIL Open Font License 1.1 (`porte/fontes/OFL-Anton.txt`) |
| [Capstone](https://www.capstone-engine.org/) (used by the translator / installer) | Python dependency | BSD 3-Clause |
| GCC / MinGW-w64 (bundled with the release package to compile on the user's PC) | release package only | GPL (sources at gcc.gnu.org and mingw-w64.org) |

## SDL 3 (part of it)
The support for the 2026 Steam Controller comes from [SDL](https://github.com/libsdl-org/SDL) 3 (`SDL_hidapi_steam_triton.c` and its two headers),
altered to work with SDL 2 (`azahar-patches/sdl2-steam-controller.patch`). Copyright (C) 1997-2026 Sam Lantinga, zlib license.
