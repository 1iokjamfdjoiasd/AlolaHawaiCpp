# Alola PC · AlolaHawaiCpp

Play **Pokémon Sun, Moon, Ultra Sun and Ultra Moon** on Windows using your own decrypted US game dumps. The installer recompiles the game's ARM code on your PC. All four games share one launcher.

**[Download the latest release](https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp/releases/latest)** · [Installation](#installation) · [Translation mods](#translation-mods) · [How it works](#how-it-works) · [Report a bug](https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp/issues)

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

> **Alpha software.** Back up your saves before trying a new version. You may still see visual glitches or hear occasional audio stutters.
>
> This repository includes no game code, assets, ROMs, updates or keys. Please use your own dumps. Requests for game files or keys will be closed.

> **This project was made with AI.** The code, tools and research in this repository were written by an AI (Claude, by Anthropic, through Claude Code), directed and play-tested by me. Expect rough edges, and please report what you find in the issues.

> **This is a personal project.** I work on it in my free time, mainly so my friends and I can play. There is no schedule and no guarantee of support: **updates may stop at any time, without notice.** The source stays available under the GPL, so anyone is free to fork it and continue.

> **Sun and Moon are less tested.** The focus is **Ultra Sun and Ultra Moon**: new features are built and tested there first. Sun and Moon work and share the same code, but some features may reach them later and their bugs may take longer to fix. Saves and reports from Sun and Moon players help a lot.

## Installation

You'll need 64-bit Windows 10 or 11, a CPU with SSE4.2, **a GPU with Vulkan 1.1** (for example NVIDIA GTX 600, AMD RX 400, Intel UHD 620, or newer) with an up-to-date driver, and about 6 GB of free space during installation.

1. Download and extract the **Windows install-or-update ZIP** from [Releases](https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp/releases/latest).
2. Run `Instalador.exe`. Choose your decrypted base game, select an installation folder and click **Install**. The installer builds the native game library locally, which can take several minutes.
3. Open `Pokemon Alola PC.exe`, select your game and press **Play**. Press **Esc** in the game to open the PC menu.

### Official game update 1.2

Starting with **Alola PC v0.7.0-alpha**, all four games support their respective 1.2 updates. In `Instalador.exe`, choose your own decrypted update `.cia` under **1.2 update (optional)**. Make sure it matches the game you selected. You can add it during installation or run the installer again later. The base game runs as 1.0 without it.

**On RecompLauncher**, the setup step asks for each game's 1.2 update on its **Add-ons** page (you can skip it). If the game is already installed, open its page and choose **⋯ → Setup Options → Add-ons → Set Up**, then pick your update. Your in-game save is kept.

### Updating Alola PC

The launcher checks GitHub for releases and offers an **Update** button. It backs up your saves before replacing files. To update manually, extract the latest ZIP and run `Instalador.exe`. It detects your installation and offers **Update**. You can reuse the installed game without selecting the ROM again. When a release changes the translator (as v0.9.5 did), updating also rebuilds each game's native code, which takes about 9 minutes per game.

## Playing on PC

- **Graphics** — Choose a higher internal resolution, 16:9 widescreen and FXAA. Frame interpolation smooths motion while preserving the game's timing at 100% speed. The number of extra frames varies by scene and hardware. With the xBRZ texture filter, **Sharp text** (on by default) keeps the game's letters crisp and free of halos. **Remove outlines** hides the dark lines around characters.
- **Graphics card** — On PCs with more than one GPU (e.g. laptops with integrated and dedicated graphics), the launcher asks once which one to use; the game uses the dedicated one by default. Change it under **Graphics → Image → Graphics card**. The game also warns when the GPU is integrated or its video memory is low or almost full.
- **Controls** — Use a keyboard or controller, with Xbox or PlayStation prompts in the game's menus. For motion controls such as Poké Finder, use a supported controller's gyroscope or the right stick. Since v0.9.6, every shortcut (fast-forward, save states, photo mode...) can also be set to any controller button or combination in **Controls → Controller shortcuts**.
- **QR Scanner** — Open the game's QR Scanner (X menu), then drop a picture of a QR code on the window, or copy it and press **Ctrl+V**. No webcam is used.
- **Photo mode** — Press **F9** with interpolation enabled to pause and explore the current frame with a free camera. Hide the interface and press **F12** to take a screenshot.
- **PC menu** — Press **Esc** or the controller's Guide button for screen layouts, audio, controls, save states and achievements. The menu, the launcher and the installer are available in 15 languages (**Look → Idioma / Language**).
- **Discord Rich Presence** — Turn it off under **System** if you prefer.

## Translation mods

Alola PC supports **RomFS file replacements**, including compatible fan translations. The PC menu language and the game's dialogue language are separate settings.

1. Launch the game you want to mod. Press **Esc → Home** and scroll past the save states to **Mods**.
2. Click **Open the mods folder**. Extract the mod there so its folder contains `romfs` directly. For example, `My Translation/romfs/a/...`. Do not put the `romfs` folder by itself in the mods folder: since v0.7.1 the menu shows **romfs folder missing** for it and explains what to move.
3. Turn mods on in **Home → Mods** (or on the launcher's **Mods** page) and choose **Home → Restart**.

Since v0.9 several mods can be active at once. When two of them change the same file, the one higher in the list wins; reorder them in the list. **Turn all off** goes back to the original game. Check that the translation matches your game and update version. Mods that require executable patches such as `exefs`, `code.ips` or `code.bin` are unsupported.

## How it works

The installer translates ARM11 game code from your dump into C and compiles it into a native x86-64 library. A modified [Azahar](https://github.com/azahar-emu/azahar) core runs that library and provides Vulkan graphics, DSP audio emulation and 3DS system services. Alola PC adds its own launcher, menus, controls, frame interpolation and presentation code.

Almost all game code runs from the recompiled library. The interpreter handles the rest, so code the translator misses still works. Reaching 100% native code is not a goal: what matters is how the game plays on PC. Replacing Azahar is outside the current plan.

## Project direction

I'm focusing on the PC experience: near-perfect frame interpolation, fewer bugs, stability, and making both 3DS screens comfortable to use on PC. Since v0.8, an experimental **Single screen** mode (Screen > Single screen) shows the top screen and brings in the bottom one only when the game needs it: the battle buttons cut to their shapes, the Rotom minimap while walking, and layouts you can customize per scene. The goal is to keep the information and touch controls you need within reach during exploration and battles.

I work on this project in my free time, mainly so my friends and I can play. Once the four games are stable and the features I set out to build are complete, I plan to end active maintenance. There is no fixed schedule. The source will remain available under the GPL for anyone who wants to continue development.

### Bug reports

Please [open an issue](https://github.com/1iokjamfdjoiasd/AlolaHawaiCpp/issues) with your game, game update version, Alola PC version, and steps to reproduce the issue. If the game crashes, its crash window can open a pre-filled issue and a .zip with the logs for you (no names or paths in it). For performance problems, include the scene, speed limit, CPU clock setting and interpolation target. If you use a mod, mention which one.

### Anonymous data (optional)

The launcher asks once whether you want to send anonymous data, and nothing is sent unless you answer **Yes**. With Yes, starting a game sends only the port's version, which of the four games and whether it runs game update 1.0 or 1.2, at most once a day. No ID, name, hardware details, ROM or save data are ever sent. You can change your answer at the top right of the launcher.

The launcher and the game also read this project's public GitHub page (new versions and announcements) to show them in the launcher and in the menu. Nothing about you is sent.

## Building from source

Toolchain: MSYS2 UCRT64 (GCC, CMake, Ninja), Python 3 with `capstone` and `pyinstaller`.

```sh
# 1. Azahar at the exact commit the patch was made against
git clone --recursive https://github.com/azahar-emu/azahar.git
cd azahar && git checkout 219d743 && git submodule update --init --recursive
git apply ../azahar-patches/porte.patch
git -C externals/sdl2/SDL apply ../../../../azahar-patches/sdl2-steam-controller.patch   # (Steam Controllers without Steam)
cd ..

# 2. Configure: the frontend is injected through CMAKE_PROJECT_INCLUDE
cmake -S azahar -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DENABLE_QT=OFF -DENABLE_TESTS=OFF -DENABLE_ROOM=OFF -DENABLE_VULKAN=ON -DENABLE_OPENGL=ON \
      -DENABLE_LTO=OFF -DENABLE_QT_TRANSLATION=OFF -DENABLE_SCRIPTING=OFF -DENABLE_WEB_SERVICE=OFF \
      -DENABLE_GDBSTUB=OFF -DENABLE_LIBUSB=OFF -DENABLE_BUILTIN_KEYBLOB=OFF -DCITRA_WARNINGS_AS_ERRORS=OFF \
      -DCMAKE_PROJECT_INCLUDE="$PWD/porte/um_hook.cmake"
cmake --build build --target PokemonUltraMoonRecomp      # -> bin/PokemonUltraMoon-Recomp.exe

# 3. Launcher
sh porte/launcher/compilar.sh                            # -> bin/Pokemon Alola PC.exe

# 4. Installer (optional): the window (C++) and its engine (Python, packed)
sh porte/launcher/compilar_instalador.sh                 # -> bin/Instalador.exe
cd instalador && python -m PyInstaller --noconfirm Instalador.spec   # -> dist/instalador_motor.exe
# (releases use a PyInstaller bootloader built with instalador/pyinstaller-wine.patch, so the installer also opens under Wine / Proton)
```

The launcher and the installer window use Direct2D with the Windows 11 look (Mica, Segoe UI Variable, the
system's accent colour and light / dark theme); on Windows 10 they draw a solid background instead.

The native game library is **not** built here: it is produced by the installer from the user's own dump
(`ferramentas/extrair.py` → `ferramentas/recomp/recomp2.py` → GCC).

## Layout

| Folder | Contents |
|---|---|
| `porte/` | Frontend (menu, interpolation, Vulkan presenter), recompiled-code host, launcher |
| `ferramentas/` | Dump reader, ARM → C translator, controller icon generator |
| `instalador/` | Installer and per-title lists of function entry addresses (addresses only) |
| `azahar-patches/` | Changes to the Azahar core (GPLv2+) |

## Legal

This is an unofficial, non-commercial, fan-made project. It is not affiliated with, endorsed or sponsored by
Nintendo, Game Freak, Creatures or The Pokémon Company. All trademarks belong to their respective owners and are
used only to describe compatibility. No copyrighted game data is distributed: everything game-specific is
generated locally from the user's own legally obtained copy.

Licensed under the **GNU General Public License v2.0 or later** (see `LICENSE`), like the Azahar core it is built on.
Third-party components are listed in `THIRD_PARTY.md`.
