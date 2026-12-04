<p align="center"><img src="assets/banner.png" alt="Classic Trilogy Enhanced" width="100%"></p>

<h3 align="center"><a href="https://github.com/cosminflrn/classic-trilogy-enhanced/releases/latest/download/ClassicTrilogyEnhanced.exe">⬇ Download the latest launcher</a></h3>
<p align="center">Always the newest version. It keeps itself up to date after that.</p>

# Classic Trilogy Enhanced

An unofficial fan enhancement pack for the **classic PC versions** of GTA III, Vice City and San Andreas.

The goal: one launcher that turns your own copy of the games into the best version of all three. It takes the best of every platform (PS2, Xbox, PC, mobile), fixes what the PC ports got wrong, and adds an optional modern look. Everything can be switched on or off from the launcher, so you never have to edit a config file.

> **Status:** early launcher (v0.3.0): installs the games from your own disc images and starts them. No enhancements yet. See [PLAN.md](PLAN.md).

## How to use

1. **[Download ClassicTrilogyEnhanced.exe](https://github.com/cosminflrn/classic-trilogy-enhanced/releases/latest/download/ClassicTrilogyEnhanced.exe)**, a single file with nothing to install or extract. Put it anywhere and run it.
2. Pick the folder with your disc images (`.iso` or `.bin/.cue`).
3. Press **Install all**, then **Play**.

The launcher keeps itself up to date. Games are installed to `C:\Games\Classic Trilogy Enhanced` (it asks first), one folder per game. Each game card has a ••• menu with Open game folder, Reinstall and Uninstall.

All three games stay at their original 30 fps, which their physics and timing are built around: the in-game Frame Limiter is locked on.

Windows may show a blue "Windows protected your PC" box the first time, because the launcher isn't code-signed: click **More info → Run anyway**.

## You need your own copy of the games

This project contains **no Rockstar Games files**: no game code, models, textures, audio or text. It never will, and the installer never downloads them either. Everything it builds is made from the copy you own.

| What you have | What you get |
|---|---|
| The classic trilogy from the Rockstar Store (digital) | The full pack, minus a few San Andreas radio songs removed from later releases |
| + an original San Andreas PC v1.0 disc | Complete: full radio and the original v1.0 executable |
| Original v1.0 US PC discs of all three | Collector mode: built entirely from the original release |

The Definitive Edition is a different engine and is **not** supported.

## Planned features

- **Classic look:** a curated mix of the best of every version: PS2 lighting and colour grading, Xbox rain, PC resolution and mouse aiming
- **Modern look (toggle):** sharper textures generated on your own PC from your own files, real-time shadows and better lighting
- **Smooth and faithful:** game logic stays at the original 30 Hz, so physics, weight and mission timing feel right, while rendering runs as smoothly as your monitor allows
- **No LOD pop-in:** detailed models at every distance and faded swaps for the map
- **Better car handling (toggle):** more weight, body roll and grip
- **Ultrawide and high refresh rate** support
- **Optional CRT shader**, including CRT-style motion clarity on high-refresh OLED screens
- **Quality of life:** mission checkpoints, GPS, weapon wheel
- **One launcher:** find your games, build, play

## Credits

This project builds on the work of the classic GTA modding community, including SilentPatch (Silent), the Widescreen Fixes Pack and Ultimate ASI Loader (ThirteenAG), SkyGfx (aap), Project2DFX (ThirteenAG), dxwrapper (elishacloud), DSOAL and OpenAL Soft (kcat), ReShade (crosire) and plugin-sdk.

Banner title font: Pricedown by Typodermic Fonts. SafeDisc games on Windows 10/11 use [SafeDiscShim](https://github.com/RibShark/SafeDiscShim) by RibShark, which the launcher offers to download from its author's page. Mods are pinned to tested versions and checked against their checksums. SilentPatch (Silent), the Widescreen Fix and Project2DFX (ThirteenAG), dxwrapper (elishacloud), DSOAL and OpenAL Soft (kcat), ReShade (crosire) and the public-domain CRT-Lottes shader (Timothy Lottes, ReShade port by Matsilagi) are included unmodified in `vendor/`, each with its licence and source; see `vendor/README.md`. SilentPatch for Vice City and SkyGfx (aap) are downloaded from their authors' releases, because they can't be redistributed here.

## Legal

Unofficial fan project. Not affiliated with, endorsed by or connected to Rockstar Games or Take-Two Interactive. Grand Theft Auto and related names are trademarks of Take-Two Interactive. Single-player only, non-commercial, and it will always be free.

## Contributions

This is a personal project. Issues and pull requests are not being accepted.
