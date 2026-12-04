# Classic Trilogy Enhanced: Plan

The project's reference document: what we're building, the rules we build by, and what's been decided. Update it whenever a decision changes.

## Goal

**Any official copy in, the best version of all three games out.**

One launcher that finds the user's own copy of GTA III, Vice City and San Andreas (classic PC versions) and builds the definitive way to play them. That means the best of every platform, the PC ports' problems fixed, smooth on modern high-refresh screens, and faithful in feel. Everything is a toggle in the launcher. Nobody edits config files.

## Ground rules

These are not negotiable. They are what keeps the project online.

1. **No Rockstar files in the repo, ever.** No game code, models, textures, audio, text or data files, including edited copies.
2. **The installer never downloads Rockstar content**, not even from third-party mods. It only fetches code mods, from their authors' own release pages.
3. **Game files are changed by patch lists**, applied to the user's own copy. We never ship a whole modified file (for example handling.cfg or timecyc.dat).
4. **Anything derived from game assets is generated on the user's PC**, such as upscaled textures.
5. **No disc-check bypass and no cracked executables**, even for people who own the disc.
6. **Nothing built on re3/reVC** or any other decompiled Rockstar code. Our plugins hook the user's own executable at runtime, like SilentPatch does.
7. **Non-commercial, single-player, free.** No paid tiers or donation-gated builds.
8. **Not presented as official.** No Rockstar logos, no "GTA" in the project name, and a clear unofficial-fan-project notice.
9. **Third-party mod licences are respected.** Where a mod's terms don't allow automatic downloading, we ask its author or leave it out.

Background: Take-Two says it generally won't act against PC mod projects that are single-player, non-commercial and respect its IP, but it reserves the right to change that. In December 2025 DOS Zone's browser port of Vice City was taken down within about a week, even though it required players' own game files. An ownership check is no protection. Not distributing Rockstar's work is.

## What users bring

The launcher finds what's installed and any disc images, then builds the best possible result from whatever it found. A missing source never blocks the build. The launcher just says what it unlocks.

| Source | Result |
|---|---|
| Classic trilogy, digital (Rockstar Store) | Full pack, minus San Andreas radio songs removed from later releases |
| + San Andreas PC v1.0 disc | Complete: full radio and the original v1.0 executable |
| Original v1.0 US PC discs of all three | Collector mode: built entirely from the original release |
| PS2 discs (optional) | Any PS2-only files found worth adding (to be determined by research) |

At launch, the launcher mounts the disc image if one is needed and unmounts it on exit. For III and Vice City the Install and Play discs are one set: files come from both at install time, and the **Play** disc is the one mounted to play. Some 2002–2005 retail executables use copy protection that Windows 10/11 can't run. If so, the launcher falls back to the official digital executable rather than bypassing anything.

## Reference versions

- **US PC v1.0** is the reference for all three games. Nearly every mod targets the San Andreas v1.0 US executable.
- English only.
- Our plugins should support both San Andreas v1.0 and the current digital executable, as SilentPatch does, so digital-only users aren't second-class.
- The Definitive Edition is out of scope.

## Looks

### Classic (default)

One curated look: the best version of each effect, not a "PS2 mode" or an "Xbox mode". Every pick gets recorded in the curation log below with a reason.

Starting picks:

- **Colour grading and lighting:** PS2, including San Andreas's PS2 colour filter
- **Trails and light effects:** PS2 (III, VC)
- **Rain:** Xbox-style raindrops on screen
- **Resolution, ultrawide, field of view, mouse aiming:** PC with fixes
- **Distant night lights:** PC, via Project2DFX-style effects
- **Fog and draw distance:** original fog distance, with full-detail models inside it

### Modern (toggle)

The same game underneath, with modern features on top, without going grey and "realistic":

- Higher-resolution textures, **generated locally** from the user's own files with an AI upscaler, plus hand fixes for text, signs and faces
- Real-time shadows, per-pixel lighting, ambient occlusion, better reflections
- Longer draw distance, which may need improved distant models (later stage)
- Evaluate existing community render hooks; test RTX Remix as an experiment for III/VC

### CRT (toggle, off by default)

- **Image:** ReShade CRT shader (scanlines, mask, bloom), with HDR to make up the brightness
- **Motion:** Blur Busters CRT beam simulator (ShaderBeam). At 175 Hz the clean rate is about 58.3 fps (3 refreshes per frame). Not combinable with frame generation.

## Smoothness and physics

The games tie physics and timing to frame rate. Framerate Vigilante (60 fps logic) is abandoned and never fully fixed it.

**Our approach (main plugin):**

- Game logic stays at a **fixed 30 Hz**, exactly like the PS2. Physics, vehicle weight, AI fire rate and mission scripts are unchanged.
- Rendering runs at the **display's refresh rate**, interpolating between the last two world states.
- The mouse camera updates every rendered frame, for responsive aiming.

The hard parts are character animations, particles, HUD and cutscenes. San Andreas comes first.

**Fallback until then:** 60 fps game logic with timing fixes, plus NVIDIA Smooth Motion (via DXVK → Vulkan) or Lossless Scaling frame generation.

DLSS 5 is not relevant here: it's a neural lighting model that games have to build in, not frame generation.

## Level of detail

- Always draw the highest-detail vehicle and character models.
- Raise map LOD swap distances, and lift the streaming and memory limits.
- Our own plugin: **fade** between LOD and full-detail models instead of swapping them instantly.
- Classic keeps the original fog. Modern pushes the distance out.

## Car handling (toggle)

GTA IV/V physics can't be reproduced exactly, but these can: vehicle weight, body roll, suspension, braking, grip, camera follow and engine sound. Rebalanced handling (as patch lists) plus plugins. San Andreas has the most to build on.

## Content and quality of life

- Complete radio from the San Andreas v1.0 disc, plus the custom music player
- SilentPatch fixes and restored content
- Features from mobile and the Definitive Edition, **rewritten as our own code**: mission checkpoints and restart, GPS route, weapon wheel
- Content found only in other versions' files is used only if the user owns that version

## Launcher

- A tile per game, with a **Classic / Modern** switch and individual toggles (CRT, smoothing mode, handling, quality of life)
- First run: "Find my games" → check sources against known disc fingerprints → "Build"
- One-click mod updates from GitHub releases
- Full backup and "restore original"

## Roadmap

1. **Plan doc:** this file
2. **Disc catalogue (done):** the launcher identifies each disc itself and logs its details; the separate scanning script was retired. It produces a text report of disc checksums (to compare with redump.org), file lists, file checksums and executable versions. No game data leaves the user's PC. Then compare v1.0 vs digital vs PS2.
3. **Launcher (done):** single .exe (C# / .NET Framework 4.8, built by the release workflow). Finds the disc images, installs all three games silently (our own InstallShield reader, based on unshield, MIT), installs SilentPatch and the Widescreen Fix, updates itself. Dark, rounded UI; per-game menu with open folder, reinstall, uninstall and save/settings clean-up.
4. **Optional switches per game (done, all off by default, awaiting testing):** Classic PS2 look (SkyGfx), CRT screen (ReShade + CRT-Lottes), Detailed distance (Project2DFX), Borderless window (dxwrapper), Better audio (DSOAL + OpenAL Soft: EAX, HRTF).
5. **Next:** frame pacing at 30 fps on high-refresh screens (waiting on test videos), then **our plugins**, in order of value: 30 Hz logic with smooth rendering → LOD fades → handling → quality-of-life features
6. **Modern look:** local texture generation, then lighting
7. **Release:** author permissions, README, name check, licence choice

## Decided so far

- Repo: one commit, one branch (main), one release (always the latest, rebuilt by .github/workflows/release.yml with the owner's token), no issues, PRs, wiki, projects or deployments. The launcher (ClassicTrilogyEnhanced.exe) updates itself from the latest release
- All commits authored by the owner only
- Mods are pinned to tested versions, never "latest": SilentPatch 2026 Update Hotfix #1, SkyGfx, dxwrapper, DSOAL, ReShade and CRT-Lottes are checksum-verified downloads from their authors; the Widescreen Fix and Project2DFX (GPL-3.0) are frozen in vendor/

- Name: **Classic Trilogy Enhanced**
- US v1.0 PC is the reference version; English only
- One curated Classic look plus a Modern toggle
- PS2 colour grading stays
- CRT shader is a toggle, off by default
- 30 Hz game logic, rendering up to the display's refresh rate
- Detailed LOD with faded swaps
- Launcher with toggles; no config editing
- Public repo, solo project: no outside contributors
- Owner's role: tester and curator
- Licence: undecided (none for now)

## Reference collection

The owner's discs, used for the catalogue and for comparing versions:

- GTA III, Vice City, San Andreas: **PC, US, v1.0** (disc images)
  - GTA III: 2 CDs (Install + Play)
  - Vice City: 2 CDs (Install + Play)
  - San Andreas: 1 DVD
- PS2 discs, US and EU

Test machine: RTX 5070, 3440×1440 175 Hz OLED, keyboard and mouse.

## Curation log

| Feature | Pick | Why |
|---|---|---|
| San Andreas colour grading | PS2 | It is the game's atmosphere |
| III/VC Trails colour filter | PS2, without its blur and frame blend | The tint is the atmosphere; the blur only smears and ghosts the picture |

*(Every Classic-look decision gets a row here.)*
