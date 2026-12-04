# Development notes

Working notes for this project: rules, how it is built and released, how the code is laid out, what has been decided and what is open. Read this first, then PLAN.md for the long-term roadmap.

## Rules (never break)

- Solo project by **cosminflrn**. Nobody and no tool other than the owner may appear anywhere in the repo: no co-author lines, no "generated with" text, no bot names in commits, files or release notes.
- **One branch (main), one commit, one release.** Every change is `git commit --amend --no-edit`, then a force push. No PRs, issues, tags by hand or extra branches.
- The release title is the version number only. The download is the launcher only: one `ClassicTrilogyEnhanced.exe`.
- **No Rockstar files** in the repo or downloaded by the launcher, ever.
- **Mods are pinned and live in `vendor/`** (with their licences, see vendor/README.md). Never "latest". Only SilentPatch VC and SkyGfx still download (pinned URL + SHA-256), because their files can't be redistributed.
- **The game .exe on disk is never modified.** Players bring their own .exe (often no-disc builds): never vet, judge or warn about it. All game changes are made in memory at launch (see "In-game changes").
- 30 fps is locked; players must not be able to change it.
- Look: dark, rounded, modern, smooth fonts, Segoe Fluent icons. No boxy UI, no system-default (light) dialogs, no temp files next to the .exe, never mention "send the log" to users. Disabled buttons are dimmed yellow with black text and icon, never black or white.
- Faithful PS2 look over everything ("PS2 is the best"). Every effect on; problems are fixed at the source, not by turning effects off.

## Build and release

```
cd classic-trilogy-enhanced
# edit, then bump version.txt (e.g. 0.15.2 -> 0.15.3)
git add -A && git commit -q --amend --no-edit
OLD=$(git ls-remote origin refs/heads/main | cut -f1)
git push -q --force-with-lease=main:$OLD origin HEAD:main
RID=$(gh run list -R cosminflrn/classic-trilogy-enhanced -L 1 --json databaseId -q '.[0].databaseId')
gh run watch $RID -R cosminflrn/classic-trilogy-enhanced --exit-status
gh run view $RID -R cosminflrn/classic-trilogy-enhanced --log | grep "error CS"
gh release view -R cosminflrn/classic-trilogy-enhanced --json tagName -q .tagName
```

- GitHub Actions (`windows-latest`, `dotnet build`) builds and publishes the release; the workflow uses the RELEASE_TOKEN secret. There is no local Windows build; CI is the compiler check.
- A push warning "expected 'acknowledgments', received 'packfile'" is harmless.
- The launcher updates itself from the tagged release URL (`releases/download/v{version}/...`).

## Code layout

C# .NET Framework 4.8 WinForms, single .exe, mods embedded as resources (`src/ClassicTrilogyEnhanced.csproj`).

- `src/Core.cs`
  - `Settings` (per-user ini in %LOCALAPPDATA%\ClassicTrilogyEnhanced), `Log`.
  - `Installer`: our own InstallShield reader (v6/v7/v9 cabs), SA groups are folders (`WithGroupFolder`), loose disc files, `IsRunning` checks before reinstall/uninstall.
  - `Mods` + `Vendored` (embedded zips checked by SHA-256), `Ini.Set` (keeps comments).
  - Switches: `Looks` (SkyGfx, SA timecyc swap), `Crt` (ReShade 6.8.0 as scripts\ReShade.asi + CRT-Lottes, no overlay, no hotkeys, config rewritten each launch), `Lod` (Project2DFX), `Borderless` (dxwrapper, always installed, writes `LimitPerFrameFPS = 30`), `BetterAudio` (DSOAL + OpenAL Soft, alsoft.ini per launch, HRTF on headphones).
  - `AudioOut` (Core Audio default device), `UserFiles` (saves/settings in Documents; deleted for good, no Recycle Bin), `SaSettings` / `ClassicSettings` (settings-file defaults before launch, below), `Updater`.
  - `BetterAudio.PrepareLogs/ReportLogs`: with Better audio on, DSOAL and OpenAL Soft log to dsoal.log/alsoft.log in the game folder (env vars inherited by the game); after exit their warnings/errors/EAX lines go into launcher.log.
  - `GameImage`, `Launch`, `GameTweaks`: in-memory changes (below).
- `src/MainForm.cs`: window, three game cards, ••• game menu, ⚙ settings menu, Play flow, `Dialog` (dark message box), `DarkRenderer`, `IconButton`/`GlyphButton`, `WinApi`.
- `src/Popups.cs`: `HintPopup` (dark hint beside an open menu, no focus, click-through), `LogView` (live log inside the launcher window, shown with ⚙ Show log: polls launcher.log every 500 ms while visible, coloured lines, copy buttons, opens and stays at the bottom).
- `src/FolderPicker.cs`: dark folder picker. `src/Program.cs`: crash dialog. `src/Native.cs`: ISO/BIN and InstallShield cab readers.
- `assets/defaults/gta3.set`, `gta_vc.set`: complete settings files (from the owner's, normalised at launch) written when a game has none yet, so the first start already has our defaults.
- `.gitattributes`: `vendor/** -text`, `assets/** -text`. The Windows CI checkout otherwise turns text files to CRLF, and the embedded CRTLottes.fx/ReShade.fxh failed their SHA-256 check ("doesn't match the tested version", v0.15.3 and earlier for any newly switched-on CRT).
- ASI loader: Ultimate ASI Loader as d3d8.dll (III/VC, UseD3D8to9=1) and vorbisFile.dll (SA), plugins only from scripts\.

## In-game changes (memory, at launch)

`Launch.Start` starts the game suspended, applies early tweaks, resumes. Every tweak finds its place by **code pattern** (`GameImage.Find`, `??` wildcards, must match exactly once) and reads data addresses out of the instructions, so any .exe with the same code works; otherwise the tweak is skipped and logged.

- **Early (before resume, data only):** SA speed blur off (`CPostEffects::m_SpeedFX` = 0; it caused the ghosting at speed), SA City life density (`PedDensityMultiplier`, `CarDensityMultiplier`), "Frame limiter kept on" in all three (finds the flag, starts the hold), "Resolution locked" (SA, VC: finds the menu fields; no bytes written).
- **Late (`Late = true`, code changes):** applied 2.4 s after the game window appears, retried for 60 s. Reason: patching code before the mods loaded crashed SA (0xC0000005 after 3 s, v0.15.0), because the mods check the original code when they load.
  - Frame limiter locked in all three games (the menu toggle can't change it). SA also shows the row greyed out (code cave reusing the game's own Mip Mapping grey colour).
  - SA Resolution row greyed out: DrawStandardMenus switches on (action − 24) via a jump table (direct, or a byte index table first); the table is the one whose entry 0 (Frame Limiter, action 24) is the limiter row's code; entry 0x20 (Resolution, action 56) is pointed at a cave that sets the grey colour (copied from Mip Mapping's: push 255,47,30,14 / lea / call CRGBA / push eax / call SetColor / add esp,4, calls relocated) and jumps to the row's own code. Any shape not as expected: skipped.
- While the game runs, the launcher's loop keeps the frame limiter flag at 1 (`Hold`) and puts City life density back when a mission resets it to 1.0 (every 400 ms); `Keep` actions run every 50 ms: Resolution locked puts `m_nDisplayVideoMode` back to `m_nPrefsVideoMode` (SA FrontEndMenuManager+0xD4/0xD8, VC +0x5C/0x60), so Enter never has another mode to switch to. III: its CMenuManager layout isn't known yet, not locked.
- **SA PS2 lighting** (`Looks.EnsurePs2Timecycle`, every SA launch, whatever the switches): data\timecyc.dat must be the PS2 timecycp.dat (PC file kept as timecyc.cte-pc.dat), and skygfx.ini usePCTimecyc=0. The PC time cycle's reworked lighting values make props/peds/moving objects flat and over-bright (interiors most); SkyGfx's PS2 preset expects the PS2 file. Before v0.15.5 the swap only happened when Classic PS2 look was first switched on (and not at all if skygfx.asi already existed); turning the look off no longer puts the PC file back.
- **`SaSettings`** (gta_sa.set, before every SA launch; layout from gta-reversed `CMenuManager::Load/SaveSettings`, checked by version 6, the bindings' action ids, and the 'T'/0x1D/'_' markers, else untouched):
  - every launch: video mode 0 (the game then takes its default mode, which the Widescreen Fix makes the desktop size, 32-bit, best refresh rate; `psSelectDevice` → `CheckDefaultVideoModeSupported`), Frame Limiter 1.
  - once per install (`cte-defaults.txt` in the game folder): Brightness 192 (8 of 16 steps); keyboard Sprint/Jump swapped to Left Shift/Space if still Space/Left Shift (actions 13/12, file offset 4 + action×12 + 4).
  - once per install too: sound effects and radio volume 64 (full; SA's range is 0..64); mouse sensitivity 1/640 = 5 of 16 steps (float just before the one-byte settings; slider = value / 0.005, steps of 0.005/15).
  - No gta_sa.set yet (never saved): game defaults until it has one.
- **`ClassicSettings`** (gta3.set / gta_vc.set before every III/VC launch). Layout decoded from the owner's files (sizes 1649 / 1748) and re3/reVC SaveSettings: [VC: int version] bindings 4 types × 41 (III) / 44 (VC) actions × {int key (RsKeyCodes, rsESC = 1000, rsLSHIFT 1046, rsNULL 1056), int order}, filler "stuffmorestuff…" (51 / 50), then one-byte settings; offsets from the filler: III sfx 62, music 63, brightness 68 (low byte; read into its default 256), draw distance float 69, frame sync 75, frame limiter 76, video mode 77, trails 78, skin name 79 (256); VC sfx 58, music 59, brightness 65, trails 66, draw distance 67, frame limiter 73, video mode 74, skin 75 (256), then control method, language, HUD, radar, legend. Checked by exact size, the filler and a sane draw distance.
  - every launch: video mode 0 (default = desktop size via the Widescreen Fix), frame limiter 1, III frame sync 0, Trails 1 with Classic PS2 look (SkyGfx leeds trails = PS2 colour filter; blur/frame blend off in memory) else 0 (the PC Trails is a blurred frame blend: ghosting).
  - once per install (`cte-defaults.txt`, deleted when the file is missing/new): mouse sensitivity 1/640 (5 of 16 steps; III also the vertical one at +56), sfx/music 127 (full), brightness middle (256), Sprint gets Left Shift if it has none (III only had Right Shift), Jump gets Space if it has none (actions 12 / 11).
  - No file yet: written from `assets/defaults` first.
  - The games write these files in text mode: on disk every 0x0A byte is CR LF, so the size varies (owner's: 1651 / 1750). `ClassicSettings` decodes (CR LF → LF), checks the layout (1649 / 1748), edits, and writes back encoded. assets/defaults holds the decoded form. Note: SkyGfx's PS2 preset has `disableGamma=1`, so the brightness slider doesn't change the image in SA.
- **The Widescreen Fixes own the frame limiter in all three games** (FusionFix code; vendored builds match source commit `f398c4d` (2026-11-02) of ThirteenAG/WidescreenFixesPack, not the newer tag commit):
  - III/VC: the value is the same step (1 = 30 FPS). VC NOPs the 12-byte toggle (`31 C0 80 7B 25 00 75 01 40 88 43 25`) with a jump over the first 5; III NOPs the `A2 <flag>` store (its step code edits a copy, so it does nothing). Both turn the main loop's `jz` after `80 3D <flag> 00` into `jmp` (their limiter runs instead). We find the flag early with that jump as a wildcard and remove the hook's jump (5 NOPs) after start.
- **SA Widescreen Fix details** (`source/GTASA.FusionFix/Menu.ixx`, hooks at game init):
  - `m_bPrefsFrameLimiter` becomes a step: 0 off, 1 = 30 FPS, 2 = 40 … up to 240. The row shows "30 FPS"; it limits gameplay itself (its own `MAIN.FPSLimit`, synced from the step) and menus by `MenuFrameLimit` (60; dxwrapper still caps at 30).
  - It NOPs the `jnz` after the main loop's flag check (`75 ? 80 3D ? ? ? ? ? 74 ? B9`) and the 13-byte toggle at 0x57CEC7, with a jump to its step code over the first 5.
  - So we: find the flag early from the loop check with that `jnz` as a wildcard, cross-checked with FrontEndMenuManager (WSF's pattern `B9 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? 6A 01 …`) + 0x4C; lock by matching the hooked form `E9 ?? ?? ?? ?? 90×8 E8 ?? ?? ?? ?? 5F 5E 8A C3` and replacing the jump with `mov ecx, esi` + NOPs. Never patch the unhooked toggle: WSF looks for it at init and would fail.
  - v0.15.2 and earlier looked for the unhooked code after start, so the lock and hold never applied and the row could be stepped.
- Reference v1.0 US addresses (from the owner's .exe files): SA flag 0xBA6794 (FrontEndMenuManager 0xBA6748 + 0x4C), toggle 0x57CEC7, menu row 0x579EF0, TheText 0xC1B340, CText::Get 0x6A0050; VC flag 0x869655 (FrontEndMenuManager+0x25), toggle 0x498DC9; III flag 0x5F2E60, toggle 0x48AF5B.

## Status (v0.16.36)

**v0.16.36 (to test):** Owner: maximum LOD always, no car/ped pop-in, a full city, all three.
- Project2DFX at its maximums in all three (`Mods.LodValues`): DetailDistance 4 (full-detail objects to 1200 m), DrawDistance 5 (low-detail city 5x), ShadowDistance 8. ViewDistance stays 0 (fog). DistantTraffic stays 2 (far traffic drawn as Project2DFX vehicles).
- City life for all three (⚙ ••• City life; setting `cityLife2`, default Packed = 2x; the old `cityLife` key isn't read, so everyone starts at Packed once). SA: peds + traffic as before. III/VC: traffic only, `CCarCtrl::CarDensityMultiplier` by Project2DFX's pattern (III `D8 0D ?? ?? ?? ?? D8 0D ?? ?? ?? ?? DB 05 ?? ?? ?? ?? DE D9`, VC without the tail), first match holding 1.0; put back when a mission resets it, like SA. III/VC pedestrians: no pattern yet.
- Not done yet: car/ped/building LOD swaps up close (the game's own vehicle/ped LOD models and map pop-in fades = our own plugin, PLAN "LOD fades"), spawning out of sight (pop-in), III/VC ped density, SA edge line, reverse-Z.


**v0.16.35:** The launcher can't be closed while a game runs (owner): FormClosing is cancelled with a status line ("Close the game first ...") and a beep; Windows shutdown and Task Manager still close it.


**v0.16.34 (to test):** Owner (VC, phone video): radar round again (v0.16.32 confirmed for VC); a white line at the top of the screen; "flash" when changing menu pages.
- White line = the MSAA edge bug these games have. The Widescreen Fix blacks the edges out (HideAABug) only when the game's own multisampling level is above 1 (MSAA.ixx: `SelectedMultisamplingLevels`); dxwrapper's MSAA is invisible to the game. So III/VC: MSAA 8 by the Widescreen Fix (`[GRAPHICS] ForceMultisamplingLevel = 8`, `HideAABug = 2`, `SMAA = 0`: its note says SMAA doesn't work with MSAA), dxwrapper AntiAliasing 0. SA keeps dxwrapper's 8x (its fix reads the game's own setting, set in the SA menu; not wired yet: if SA shows the line, set its multisampling through gta_sa.set). ReShade log line `MultiSampleType` now copied into launcher.log (with CRT on).
- "Flash" = VC's own page cross-fade (measured: frame brightness 110-121 through the whole clip, no jump); original game, unchanged.


**v0.16.33 (to test):** One window (owner): the log is part of the launcher. ⚙ "Show log" / "Hide log" grows/shrinks the window by the log panel (`LogView`, a UserControl under the cards: same colours, copy buttons on "Starting ..." lines, right-click Copy/Select all/Go to the end); the window is moved up if it would leave the screen. The separate log window (`LogWindow`) is gone.


**v0.16.32:** Radar still square in v0.16.31 (owner screenshot) with the near clip floor gone: the cause was v0.16.29's alpha to coverage (dxwrapper EnableMultisamplingATOC), not the near clip. III's radar mask writes depth with zero-alpha pixels; alpha to coverage makes zero alpha cover no samples, so no mask. ATOC removed. v0.16.30's note blaming the near clip for the radar was wrong (the floor was still ineffective against the flicker).


**v0.16.31 (to test):** Launcher update stuck on "Updating to 0.16.30..." on flaky Wi-Fi (owner): WebClient.DownloadFile had no useful timeout (up to 5 min stalled per read, 6 attempts). Now `Updater.Download`: HttpWebRequest, 15 s connect and 15 s read timeouts, percentage in the status line, 3 s between attempts, 3 minutes in all then it keeps the current version and tries again next start. Version check client (`QuickClient`) also 15 s. While downloading, "Install all" becomes **Cancel update** (✕): stops at once, "Update cancelled. Still on x", the launcher carries on (owner's request). Note: a launcher still on 0.16.30 or older uses the old download code once more.


**v0.16.30:** Near clip floor removed (not added to the tweak list; code kept). v0.16.29 log: the game asks for 0.10 m from the start, later 0.06 m, so the near plane is tiny most of the time (theory right), but the 0.5 m floor (a) didn't stop the distant flicker (owner: bridge still flickers) and (b) broke III's radar: the map was drawn as a square (the radar mask's depth is tied to the near plane). Conclusion after research: distant z-fighting needs reverse-Z with a floating-point depth buffer (as the Skyrim Reversed-Z mod and OpenMW do; OpenMW used a raised near clip only as a stopgap). In D3D9 on NVIDIA there is no float depth buffer, so: DXVK (Vulkan) + our own layer that reverses the projection (fixed-function SetTransform and SkyGfx's shader matrices), the depth compare and the depth clears, and leaves 2D (HUD, radar mask) alone. Not started: needs test runs on the owner's PC.


**v0.16.29 (to test):** Owner goal: a clean image in all three (no flicker, artifacts or aliasing). dxwrapper `EnableMultisamplingATOC = 1` (alpha to coverage with the 8x MSAA: leaves, fences, railings; NVIDIA 'ATOC' FourCC, only on alpha-tested draws). dxwrapper's own transparency supersampling path (SetSSAA) is never enabled in v1.9.8700.25, so ATOC is the available one.
- Next, decided by v0.16.28's "Near clip: the game asked for X m" line: well below 0.5 = the floor fixes it (maybe raise the floor); never below 0.9 = coplanar faces in the game's own models: then our own plugin. Reverse-Z needs a floating-point depth buffer, which NVIDIA's D3D9 driver doesn't offer (D32F_LOCKABLE/D24FS8 not exposed): it would mean running the games through DXVK (Vulkan) plus our own D3D9 layer flipping the projection, depth compare and clears (SkyGfx's vertex shaders carry their own projection). Large; only if the near clip line shows it's needed.


**v0.16.28 (to test):** Distant z-fighting, new cause (searched; Wikipedia's z-fighting article: precision collapses as the near plane gets closer to the eye). The games pull the RenderWare camera's near clip plane in when something is next to the camera (owner: worst on the El railroad, between railings); depth precision far away scales with it. New Late tweak "Near clip floor 0.5 m" (`GameTweaks.NearClip`, all three; RW 3.x RwCameraSetNearClipPlane by the Widescreen Fix's VC pattern `D9 44 24 08 56 8B 74 24 08 56 D9 9E 80 00 00 00`, must match once; SA (RW 3.6) may not have it: then "not changed"): first 5 bytes (fld [esp+8]; push esi) jump to a cave loading max(value, 0.5); normal near plane 0.9 untouched. The cave also stores the lowest value asked for; the launcher logs "Near clip: the game asked for X m (kept at 0.5)" as it drops. If that line never goes below 0.9, this wasn't the cause.


**v0.16.27:** v0.16.26 was wrong: I read the Detailed-distance-off video as clean (only checked the main bridge). Owner: with Detailed distance off there is still z-fighting (the left bridge section seen from the El railroad) plus vanilla LOD pop-in far away, worse than vanilla. So the z-fighting is not Project2DFX. DetailDistance back to 2 (its default; written explicitly so v0.16.26 installs return). Open: z-fighting far away, cause unknown. Left in our chain vs vanilla: SkyGfx (Classic PS2 look), Sharptrails, ReShade CRT (its scanlines/aperture grille can make moving moiré bands on thin far geometry that look like z-fighting), dxwrapper MSAA/AF/D24, the Widescreen Fix, SilentPatch. Next: owner turns off CRT, then Classic PS2 look, one run each, same spot.


**v0.16.25 (to test):**
- v0.16.24 depth: confirmed D24S8 (ReShade log `AutoDepthStencilFormat | 75`), no more z-fighting. Remaining (owner video): the bridges' thin cables/railings broken into stair-steps far away, distant textures glitching = aliasing and texture minification, not depth. dxwrapper `[d3d9] AntiAliasing = 8` (8x MSAA, dxwrapper falls back to fewer samples) and `AnisotropicFiltering = 16`, all three. Widescreen Fix SMAA stays on. Watch for: SkyGfx/Sharptrails/ReShade reading a multisampled back buffer (black or missing PS2 filter/CRT = drop MSAA). Supersedes "Shimmering: not fixable from the launcher".
- dxwrapper's own log (dxwrapper-<exe>.log) cleared before launch, its MultiSample/Anisotropic/StencilFormat/error lines into launcher.log ("dxwrapper (log): ...").
- **Switch check** after every game: "Switch check: all on and loaded (…)" (green) or "Switch check failed: X is on but <file> wasn't loaded" (red). Modules seen in the game process during the run: Classic PS2 look = skygfx.asi (+ sharptrails.asi III/VC), CRT = ReShade.asi, Detailed distance = <game>LodLights.asi + LimitAdjuster, Borderless = dxwrapper.dll, Better audio = dsound.dll + dsoal-aldrv.dll. Loaded ≠ proven effect: the per-mod log lines (ReShade, LimitAdjuster, DSOAL/OpenAL, dxwrapper) are the deeper check.
- Settings menu now opens to the right of the gear (left edges aligned), like the ••• menus.


**v0.16.24 (to test):** Owner (v0.16.23): view distance looks the same with Project2DFX ViewDistance 0 (fine), but the distant bridge in III z-fights. dxwrapper.ini `[d3d9] OverrideStencilFormat = 75` (D3DFMT_D24S8) in all three: the game's depth buffer is forced to 24-bit (the RenderWare D3D8 driver may choose 16-bit). Applies to the auto depth buffer and depth surfaces the game creates. With CRT on, launcher.log shows ReShade's `AutoDepthStencilFormat` line = the format the device really got (expect D3DFMT_D24S8). If the bridge still z-fights with D24S8: it's two models drawn in the same place (Project2DFX LOD + detailed model), next suspect Project2DFX DrawDistance.


**v0.16.23:**
- **Open #0 FIXED (owner, v0.16.23: ground and pedestrians show in III's overhead camera).** Cause: v0.16.22's 512 MB applied ("MemoryAvailable: 512 MB" in the log) but the overhead camera still showed no ground. Owner screenshot (III, 05:58): ground and pedestrians are solid fog colour (pale lilac), while newspapers, leaves, the El train and its stairs are fine = everything near is fully fogged, not untextured. Project2DFX's `DISTANCE.ViewDistance` (default 1000) pushes the timecycle fog start and far clip out by 1000 m; the overhead camera's view range then ends before the fog starts. Now `ViewDistance = 0` (game's own fog and far clip) in all three games (`Mods.LodValues`, written to scripts\<plugin>.cfg before every Play), as PLAN says (Classic keeps the original fog). DrawDistance/DetailDistance stay.
- Log window: a copy button at the right end of every "Starting ..." line copies that line and everything below it (text wraps 40 px earlier so the button covers nothing; follows scrolling).
- Settings menu opens downwards like the ••• menus. "Check for updates" is gone: the version row checks when the menu opens (at most once a minute) and says "latest", "update to x" (click updates), or "couldn't check" (click tries again).


**v0.16.22 (to test):** Open #0 (III overhead camera, ground grey by day / black at night, buildings fine): that look = map models drawn without their textures (prelit colour only), i.e. textures pushed out of a full streaming memory. Only with Project2DFX (its extra detail) and the Widescreen Fix's `NoIslandLoading = 1` (all three islands loaded at once). Limit Adjuster `MemoryAvailable` was `auto` = 256 MB for III/VC (384 SA) on a .exe without large address awareness; now 512 (its maximum for such an .exe) in all three (`Mods.Overrides`, before every Play). Its log is on (`[OPTIONS] Log = 1`), cleared before launch, and its memory/error lines go into launcher.log after exit (`Lod.ReportLog`: "Detailed distance (LimitAdjuster.log): …"). Test: III, overhead camera, day and night, Detailed distance on. If the ground is still bare: next suspect is the Widescreen Fix's zone-cull hook (always visible) with Project2DFX's detail distance; test `NoIslandLoading = 0` in scripts\GTA3.WidescreenFix.ini once to split memory from culling.
- Widescreen Fix builds: the gta3 release asset is still `GTA3.WidescreenFix.zip` with files dated 2026-10-05 (same SHA-256 as ours, checked 2026-12-06), although upstream has many III source changes since (FusionFix, Nov 9 – Dec 4). No newer III build to try yet: the "newer Widescreen Fix" route for #0 waits for an upstream release.


Working (owner-tested): install of all three games, all switches, SA audio detection, speed blur fix, CRT, borderless with G-Sync, SA starts with the late code changes, SA Frame Limiter row greyed + locked at 30 FPS, 30 fps in menus/loading, III/VC frame limiter locked (v0.15.4+), dark hint popups, CRT switching on for III/VC (v0.15.4 checksum fix).

**v0.16.21 (to test):** SA (owner screenshots): coronas too big, image too bright, interior furniture glowing.
- Project2DFX DistantLightSize 0.4 in all three.
- SA skygfx.ini `radiosityIntensity=20` (default 35; the PS2 radiosity glow stays on, softer: it bloomed bright furniture indoors). CRT brightBoost SA 1.1 (VC 1.05, III 1.25).
- SA/VC Resolution row still changes its text for a frame when scrolled even with the 1 ms keep (v0.16.17): polling can't beat the game's own input + draw in one frame. Real fix = patch the row's left/right handling in CMenuManager (needs the .exe's code to find a pattern): open, with #6.

**v0.16.20 (to test):** VC coronas also too big (owner screenshot): VC Project2DFX DistantLightSize 0.4 like III (SA 0.6).

**v0.16.19 (to test):** VC with CRT too bright (owner video): the CRT shader works in VC (aperture grille visible at full resolution), but brightBoost 1.25 on top of VC's bright Trails tint (Sharptrails) blew out the sky: VC brightBoost 1.05 (III/SA stay 1.25; `Crt.WriteConfig(dir, game)`). Menu "acting strange" in the video = VC's own cross-fade between menu pages (two pages overlapping, dark frame between): the original game's, visible at 30 fps; not changed.

**v0.16.18 (to test):**
- **Rule (owner): a switch shown on must really be on.** Check it in the log, not just the file. CRT: ReShade's own log (scripts\ReShade.log) is cleared before every launch, and its errors/warnings/effect/hook lines go into launcher.log after exit ("CRT (ReShade.log): …", or "no ReShade.log" = ReShade didn't start). Owner: VC with CRT on showed no CRT picture although scripts\ReShade.asi was loaded (v0.16.14 log). Cause not known yet: next VC log.
- **Open #0 confirmed (owner):** III top-down camera is fine without Project2DFX: it is Project2DFX issue #127 (open). The newer Widescreen Fix commits since our f398c4d (Nov 2026) show nothing about the top-down camera. Options: wait for an upstream fix, or an older Project2DFX build for III.

**v0.16.17 (to test):**
- Resolution row (SA, VC) still showed another mode for a moment when scrolled: its Keep now also runs about every 1 ms (`Tweak.Fast`, `Launch.KeepFast`, own thread, timeBeginPeriod(1)).
- III coronas still too big at 0.6: III's Project2DFX `DistantLightSize` = 0.4 (VC, SA stay 0.6). The Widescreen Fix has no corona settings.
- Owner: III and VC keep the PS2 look without blur with Sharptrails (v0.16.15): confirmed.
- Frame Sync (III) greyed out: still open #6 (no greyed-row code found for III/VC menus; forced off every launch).

**v0.16.16 (to test):**
- EAX default: owner's III with EAX 3 selected = provider index 3. gta3.set/gta_vc.set: index 3 once per install ("eax" in cte-defaults.txt), only with Better audio on. VC assumed the same list (same Miles .m3d set): check "gta_vc.set: audio hardware index" and the menu.
- EAX echo too prominent, tail heard in the pause menu (owner): alsoft.ini `[reverb] boost = -6` (about half).
- Open #0 (III top-down camera textures): known Project2DFX bug, issue ThirteenAG/III.VC.SA.IV.Project2DFX#127 (open; older P2DFX fine; ThirteenAG, Nov 8 2026: suspects the Widescreen Fix, fixed in its dev build). Next: try a newer GTA3 Widescreen Fix (re-check the frame limiter patterns against it), else an older P2DFX.
- v0.16.15 confirmed: Sharptrails loads (Trails on), EAX works.

**v0.16.15:**
- **PS2 colour filter without blur, III/VC (open #1):** aap's **Sharptrails 2.0a** (MIT), pinned download `https://github.com/aap/sharptrails/releases/download/v2.0a/sharptrails_2.0a.zip` (sha256 `778249ba…5c65`), `sharptrails.dll` → `scripts\sharptrails.asi` (its rwd3d9.dll = SkyGfx's, same sha). Part of Classic PS2 look (`Looks.EnsureSharptrails`, before every Play and on switching): installed/renamed back with the look on, renamed `.off` with it off. Hooks the overlay calls inside CMBlur::MotionBlurRender (III 0x50ADDD/0x50AE2F, VC 0x55D838), SkyGfx 3.0b hooks the MotionBlurRender call itself and on `trailsSwitch=0` calls the original: they chain. Draws the Trails colour on the current frame with a pixel shader (no last-frame blend). gta3.set/gta_vc.set Trails = 1 only when Sharptrails is there, else 0. VC: also Silent's Trails menu option fix inside it.
- EAX default (open #2): "gta3.set/gta_vc.set: audio hardware index N" logged every launch (not changed yet): with EAX 3 selected that's the index to make the default (with DSOAL every provider opens, so the list should be the same on every PC).
- Entry-point gate: the entry point is only put back if our jump is still there (another mod's change would be kept).
- VC result for v0.16.14: works (frame limiter kept on + locked, resolution locked, DSOAL loaded, no System32 DSOUND). The earlier failure was the PE-header limit (0x300) for this gta-vc.exe: so before v0.16.14 VC's early tweaks never applied.

**v0.16.14:** VC (owner, v0.16.13): "couldn't hold the game at its start", and no "Frame limiter kept on" either: the launcher couldn't read gta-vc.exe in memory at 0x400000. Now: the .exe's real base from its PEB (NtQueryInformationProcess), PE header allowed up to 0xF00 (was 0x300) and size up to 128 MB, and each failure logs why (address, error, header offset, size).

**v0.16.13:** EAX in III WORKS (owner, v0.16.12: "Creative Labs EAX 3" accepted; DSOAL DirectSoundCreate, OpenAL Soft 1.25.2 on WASAPI, EAX5.0 found, no System32 DSOUND). Log levels back to warnings (2). One harmless OpenAL error seen: "EAX_REVERB_EFFECT Environment Size out of range (3.6e-44)" (Miles sends a bad value once; rejected, the rest applies). Next for open #2: EAX 3 as the default provider (III .set filler+66 = provider index, list order machine-specific), check VC (also Miles) and SA.

**v0.16.12:** v0.16.11 log: the LdrLoadDll hook (full paths only) still let System32 DSOUND in, and DSOAL still got no DirectSoundCreate. So the System32 copy is loaded by its bare name with a system-only search. The hook now also redirects the bare name "dsound.dll" (and ".../dsound.dll"). OpenAL Soft is locked to WASAPI by env (ALSOFT_DRIVERS=wasapi, or null with no device; ALSOFT_CONF = the game folder's alsoft.ini; ini `drivers = wasapi`), so its DirectSound backend can never load DSOAL into itself.

**v0.16.11:** v0.16.10 log: DSOAL loaded but never got DirectSoundCreate (only "Initializing" + "Loaded dsoal-aldrv.dll"; OpenAL Soft never started), System32 DSOUND still loaded: mss32's load bypasses KERNELBASE!LoadLibraryExW (LoadLibraryA can go to LdrLoadDll directly). Hook moved to the 32-bit NTDLL!LdrLoadDll (UNICODE_STRING name, arg 3): every load. Expect: no System32 DSOUND in "Loaded:", DSOAL trace "DirectSoundCreate", an alsoft.log.

**v0.16.10:** v0.16.9 log: nothing audio loaded at the entry point; DSOAL loads via the hook, but System32 DSOUND appears too (not from DSOAL: its source never loads it; likely OpenAL Soft's DirectSound backend, allowed by the trailing comma in `drivers = wasapi,`). alsoft.ini now `drivers = wasapi,-dsound,`. Log levels raised (DSOAL 3 = trace, OpenAL Soft 3) and up to 30 relevant lines (device creation, QuerySupport, EAX, backend) copied into launcher.log. EAX 3 still "no hardware" in v0.16.9.

**v0.16.9:** "Audio: at the game's start: …" lists dsound/mss32/d3d8/d3d9/dxwrapper/eax DLLs already loaded when the game is held at its entry point (who loads System32 DSOUND before the hook). Owner: EAX 3 still "no hardware" in v0.16.7 (both DSOUNDs loaded).

**v0.16.8:** dsoal.log/alsoft.log with no warnings: their first lines go into launcher.log. v0.16.7 result: DSOAL dsound.dll + dsoal-aldrv.dll now load in III (redirect works); System32 DSOUND still loaded too (probably by mss32 before the entry point).

**v0.16.7 (to test):**
- **Trails reverted (III/VC):** v0.16.2's SkyGfx `trailsSwitch=1` is the **Liberty/Vice City Stories ("leeds") filter**, not the PS2 III/VC one: too bright and blue (owner screenshot). Back to Trails off; skygfx.ini `trailsSwitch=0` written before every Play to undo it; the in-memory blur tweak removed. Open #1 is open again: the PS2 III/VC filter without blur needs Sharptrails-style code (aap/sharptrails, MIT: its own overlay for trailsSwitch 0; needs the RW SDK + rwd3d9 to build, no release binary checked yet) or our own plugin.
- **Distant coronas smaller, all three:** Project2DFX `[LIGHTS] DistantLightSize = 0.6` in scripts\<III|VC|SA>LodLights.cfg (its settings file, ini format; created if missing), before every Play.
- **EAX in III, second try:** the v0.16.4 `.local` folder did nothing (still System32 DSOUND; Windows 11 needs the DevOverrideEnable registry value + restart for .local) and is now removed. New: with Better audio on, `Launch.Start` holds the game at its entry point (5-byte jump to a wait loop in new memory; after Windows loaded the DLLs, before any game code), hot-patches the game's KERNELBASE!LoadLibraryExW (`mov edi,edi` + 5 pad bytes) so any path ending in `\dsound.dll` loads the game folder's DSOAL, then restores the entry point and releases it. Log: "Audio: DirectSound loads go to …\dsound.dll (LoadLibraryExW at 0x…)", then "Loaded:" should show dsound.dll from the game folder and a dsoal.log. Same idea as Verokster's EAX Alchemy Fix v1.0 (edited mss32.dll), without changing any file.

**v0.16.6:** settings-file log marks the once-per-install defaults "(once)" (mouse, volume, brightness, keys). They were already once-only (cte-defaults.txt); the owner read "mouse 5/16" as set on every start. Player changes are never overwritten again unless the settings are reset or the file is new.

**v0.16.5 (to test):** Log window: coloured dots left on the right edge after maximize → restore (rich edit doesn't repaint its right edge when narrower); now redrawn on every size change.

**v0.16.4 (to test):** EAX fix for III (open #2). v0.16.3 log showed the cause: III's Miles (mss32.dll) loads `C:\WINDOWS\SYSTEM32\DSOUND.DLL` by full path, so DSOAL's dsound.dll in the game folder was never used. Fix: DLL redirection with a `<exe>.local` **folder** next to the .exe holding only DSOAL's dsound.dll + dsoal-aldrv.dll (`BetterAudio.Redirect`, before every launch, all three games; removed when Better audio is off). Works without registry changes because the 2002–2005 .exe files have no manifest (else `DevOverrideEnable` would be needed). Not a `.local` file: that would also redirect dxwrapper's System32 d3d9.dll to its own stub. Expect "Loaded: dsound.dll from gta3.exe.local\…", a dsoal.log/alsoft.log, then choose EAX in the audio menu. Then: EAX provider by default.

**v0.16.3 (to test):** "Loaded: …" in launcher.log: the game's sound libraries and plugins (dsound.dll, dsoal-aldrv.dll, OpenAL, mss32.dll, Miles .m3d providers, eax*.dll, .asi), with paths, logged once the window is up and again whenever the set changes (e.g. after choosing another audio provider in the menu). For open #2: shows whether III loads DSOAL's dsound.dll (game folder) or none at all, and which Miles provider it uses.

**v0.16.2 (to test):** PS2 look without the blur in III/VC (open #1). With Classic PS2 look on, Trails is now ON every launch and SkyGfx draws it with the PS2's own code (`trailsSwitch=1` in skygfx.ini, set before every Play): the PS2 colour filter is back. That code also adds a 2-pixel blur and a last-frame blend (no .ini setting: SkyGfx's `trailsBlur`/`trailsMotionBlur`, set to 1 at load); the late tweak "PS2 colour filter without blur (SkyGfx)" sets both to 0. Their addresses come from skygfx.asi's exported `SkyGFXGetParamPtr` (`mov ecx, <name>` … `mov eax, <field>` per name; 3.0b: RVA 0x4434C/0x44350), found with `Launch.Module` (psapi, any loaded module). Sharptrails itself is not used: same author, older, hooks the same call SkyGfx 3.0 hooks (they'd clash), hardcoded addresses, needs rwd3d9. Classic look off: Trails stays off (the PC Trails is a blurred blend). Expect in the log: "Set in gta3.set: trails on (PS2 colour filter)" and "PS2 colour filter without blur (SkyGfx): applied at 0x… (after start)". Check: III/VC colour tint back, no ghosting when turning the camera, overhead camera (open #0) unchanged or better.

**v0.16.1 (to test):** ••• → "Delete saves or reset settings": Delete saves (for good, no Recycle Bin), Reset settings (deletes the settings file and writes the launcher's defaults at once: III/VC complete file + all defaults; SA: the defaults apply when the game has saved gta_sa.set once), both. Mouse sensitivity 5/16 in all three (once per install / after a reset).

**v0.16.0 (to test):**
- III/VC settings files are text mode (CR LF on disk): v0.15.5 said "gta3.set: unknown layout" and changed nothing; now read/written like the game does. Expect "Set in gta3.set: resolution: desktop, trails off, frame sync off, sound effects 127, music 127, brightness 8/16, sprint Left Shift …".
- Trails off every launch (III/VC): no more ghosting/blur (Rockstar support: "blurry … caused by trails"). The overhead camera's missing road textures are a separate bug (Open #0).
- Deleting a settings file re-arms the once-only defaults (III/VC: complete default file written at once; SA: applied as soon as the game saves gta_sa.set again).
- New install: every switch on (Classic PS2 look, borderless, better audio, detailed distance, CRT).
- Log: launcher.log = this session only (previous kept as launcher.prev.log); window centered on screen, word wrap (vertical scroll only, no corner square), filled before it appears (opens at the bottom, no scrolling), launcher icon in the taskbar.
- SA PS2 timecycle every launch (v0.15.5).
- Still untested from v0.15.4/5: SA Resolution row grey + locked and desktop resolution; SA sprint Shift / jump Space, brightness 8/16, full volume; VC Resolution row locked; CRT less blocky (full-width columns, aperture grille, brightBoost 1.25).

**Open, in priority order (owner's requests, not done yet):**
0. ~~III overhead camera: no ground~~ **Fixed in v0.16.23** (owner-confirmed): Project2DFX ViewDistance pushed the fog start past that camera's view range; now ViewDistance = 0 in all three (see Status). Not Project2DFX issue #127 after all, and not streaming memory.
1. PS2 look without motion blur: v0.16.15 Sharptrails 2.0a (to test). (v0.16.2's SkyGfx leeds trails was the Stories filter: reverted.) SA: speed blur off already; its PS2 colour filter is SkyGfx's own (no frame blend).
2. **(v0.16.13: works with the LdrLoadDll redirect; default provider still to do)** **EAX in III does nothing / "hardware not available"** (once it works: EAX on by default in all three). v0.15.5 log: no dsoal.log and no alsoft.log at all → III never loaded DSOAL's dsound.dll (DSOAL creates its log at load). Check: is dsound.dll actually in the III folder (Better audio on)? Does III's Miles (mss32.dll + mss\*.m3d providers) load dsound from System32 by full path? Does dxwrapper/UAL interfere? Try VC and SA too. Then choose the EAX provider by default (III/VC .set byte: III filler+66, VC filler+63 = provider index, list order is machine-specific → set via the menu code or by name).
3. **Same loudness in all three.** Now each at its own maximum (III/VC 127 of 0..127, SA 64 of 0..64 = 100% each). Owner wants them to sound equally loud and balanced (music vs effects): measure (loopback recording of each game at max) and lower the louder ones; consider radio vs sfx balance per game.
4. **HD loading screens, all three, full screen.** Find existing HD loadscreen mods (pinned, licence ok, no Rockstar files we host: download from author like SkyGfx). Full screen: the Widescreen Fix pillarboxes every full-screen sprite in its CSprite2d::Draw hooks (Sprite2d.ixx ComputeContentRect), no setting.
5. **Camera:** cars default "close", on foot "medium" in all three; III/VC "close" car cam is too close. Look for existing mods first (e.g. SaCarCam ASI, Classic Axis, LCS-style car cam for III; **not** Modern Car Camera by GillianMC/SandeMC (MIT, III/VC/SA, 2026): its III/VC camera is derived from re3/reVC, ground rule 6), then zoom defaults (CCamera CarZoomIndicator / PedZoomIndicator, also stored in saves).
6. **III/VC greyed rows** (Frame Limiter, Resolution, Frame Sync): no grey colour code found yet for III/VC menus. Frame Sync in III = vertical sync; now forced off every launch (owner asked whether to remove/grey it: grey + lock like Frame Limiter once the draw code is known). III Resolution lock: III CMenuManager layout unknown.
7. Walk on Alt in III/VC: dropped by the owner (minor).

**Decided against / not possible:**
- Mounting ISOs (doesn't pass the disc check): removed. No "no audio" mode for SA (it needs a sound device). Speed blur option removed (always off).
- Shimmering: was "not fixable from the launcher"; v0.16.25 does MSAA 8x + AF 16x through dxwrapper (see Status).
- Missing orange haze: the in-game draw distance slider at max pushes the fog away; about a third looks original.


## Working with the owner

- Asks in short messages, often several things at once; may be away (school) and wants work done without questions: make the call, he corrects later.
- Tests on Windows 11, 175 Hz G-Sync, NVIDIA, Bluetooth headphones. Owner's files: discs in `C:\Users\Cosmin\Downloads\GTA ISOs\Files`, games in `C:\Games\Classic Trilogy Enhanced`.
- Keep replies short. Ask for only the end of the log (from the last "Starting …" line).
- Wants everything done in one go, all three games treated the same ("make all fixes for all 3 games, it goes without saying"), defaults that are best out of the box, and existing mods found before writing our own. Force-push to main is always allowed. Reads every point of his messages: answer each one.
- Sends screenshots/videos; III/VC .set files from him are raw (text-mode) files.
