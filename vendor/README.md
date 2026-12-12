# Vendored mods

Frozen copies of every third-party mod whose licence allows redistribution, so installs never depend on outside hosting. None of these files contain Rockstar Games data. The launcher checks each one against the SHA-256 below before use.

| Folder | What | Author | Licence | Source |
|---|---|---|---|---|
| `widescreenfix/` | Widescreen Fix + Ultimate ASI Loader | ThirteenAG | GPL-3.0 / MIT | see its README |
| `project2dfx/` | Project2DFX + limit adjuster | ThirteenAG | GPL-3.0 | see its README |
| `silentpatch/` | SilentPatch III, SA and DDraw, 1.1-BUILD34.1-SA (unmodified release zips) | Silent | MIT | [release](https://github.com/CookiePLMonster/SilentPatch/releases/tag/1.1-BUILD34.1-SA) |
| `dxwrapper/` | `dxwrapper.dll` and `Stub/d3d9.dll` from v1.9.8700.25 (repacked, unmodified) | elishacloud | zlib | [release](https://github.com/elishacloud/dxwrapper/releases/tag/v1.9.8700.25) |
| `dsoal/` | DSOAL r697 + OpenAL Soft, Win32 build (repacked, unmodified) | kcat | LGPL-2.1 (see licence files) | [DSOAL](https://github.com/kcat/dsoal), [OpenAL Soft](https://github.com/kcat/openal-soft) |

Not vendored, downloaded from the author at a pinned version and checked: **SilentPatch VC** (its release includes edited Rockstar map files), **SkyGfx** (no licence that allows redistribution), **Interactive Menu Map v0.120** (gennariarmando, no licence; [release](https://github.com/gennariarmando/menu-map/releases/tag/v0.120), MenuMapIII.zip `eda103f3…`, MenuMapVC.zip `623c7e3d…`) and **Sharptrails 2.0a** (aap, MIT, [release](https://github.com/aap/sharptrails/releases/tag/v2.0a)).

Built into our own plugin (`plugin/`, `scripts\cte.asi`): **MinHook v1.3.3** (Tsuda Kageyu, BSD-2-Clause, [source](https://github.com/TsudaKageyu/minhook)), fetched at that tag when the release is built.
