# Calibre - Stamina Overhaul

SKSE plugin (`CommonLibSSE-NG`, C++23) that adds action stamina commitments, physical marksmanship aim sway, neutral-footing recovery with perk-aware armor conditioning, 5-tier shield and weapon blocking redirection, composure scaling, guard-break and wind-up punish bridges into `Calibre - Critical Overhaul`, and native diminishing stagger anti-stagger-lock across `1.5.97`, `1.6.1170`, and `1.7.104` from a single zero-ESP DLL with zero co-save records.

## Architecture

| File | Responsibility |
|---|---|
| `src/plugin.cpp` | SKSE lifecycle, 256-byte trampoline reservation, `kPostLoad` hook installation order, and save/new-game state sync |
| `src/Hooks.cpp` | Centralized installer verifying `0xE8` call sites for all 14 `write_call<5>` hooks (`H01`–`H14`) and 2 `write_vfunc` hooks (`V01`–`V02`) |
| `src/combat/Actions.cpp` | Normal melee and unarmed swing costs (`H01`), Short-Breath power attack and bash gate (`H02`), foot/swim/mounted jump costs (`H03`/`H04`), and bow/crossbow fire costs (`H05`) |
| `src/combat/AimSway.cpp` | Player-only physical angular Marksmanship Aim Sway ticked pre-camera from `H06` (`0` extra hooks): Archery skill curve, `< 60%` SP fatigue ramp, bow draw settle, sneak/zoom scaling, crossbow aimed-only asymmetry, and `TDM_API` V1 lock-on pause |
| `src/combat/Regen.cpp` | Action-state stamina regen pause, player bow over-hold drain/auto-cancel, and `AimSway` dispatch (`H06`), neutral combat regen scaling with `EP 32`-aware armor conditioning (`H07`), staggered magicka pause (`H08`), and exhausted spell-strain cost scaling (`H14`) |
| `src/combat/Blocking.cpp` | Pre-reduction Short-Breath/Exhausted/Wind-Up scaling (`H09`), 5-tier shield/weapon/torch redirection and `0`-SP guard-break (`H10`), vanilla block cost suppression (`H11`), composed shield light-attack recoil (`H12`), and Frost/Stamina magic break detection (`V01`/`V02`) |
| `src/combat/StaggerBreak.cpp` | Unified `Actor::Stagger` pipeline (`H13`) with magic ward posture defense, composed block mitigation, diminishing stagger chains, post-chain poise immunity, and optional non-ragdoll radial crowd shove |
| `src/core/Composure.cpp`, `src/core/PoiseChain.cpp`, `src/core/ActorScope.cpp` | Lock-free 64-slot per-actor poise/punish/armor cache, diminishing stagger-chain evaluation, composure bands, creature guardrails, and `CalibreAPI` v1 pre-crit callback |
| `include/CalibreStaminaAPI.h`, `src/Api.cpp` | Versioned, lock-free `extern "C"` interop surface (`CALIBRE_STAMINA_API_VERSION = 1`) and SKSE `ModCallbackEvent` notifications |
| `src/core/Settings.cpp`, `src/core/SettingsIni.cpp`, `data/SKSE/Plugins/CalibreStaminaOverhaul.ini` | Comment-preserving 101-key INI loader/writer across 8 sections and lock-free atomic-word seqlock tuning snapshot |
| `src/core/Bridges.cpp`, `src/ui/Menu.cpp` | Optional runtime bridges for `CalibreCriticalOverhaul.dll`, `TrueHUD.dll`, `TrueDirectionalMovement.dll`, and shared `Calibre` FLICK settings page |

## Configuration

All 101 settings across 8 sections (`[General]`, `[Commitments]`, `[AimSway]`, `[Recovery]`, `[Blocking]`, `[Composure]`, `[Poise]`, `[HUD]`) live in `Data/SKSE/Plugins/CalibreStaminaOverhaul.ini` and update live from the optional FLICK menu (`Calibre` -> `Stamina Overhaul`). Setting `Enabled = 0` passes all hooks through cleanly mid-save.

## Public C-ABI (`include/CalibreStaminaAPI.h`)

Companion SKSE plugins can resolve exports dynamically at `kPostLoad` or `kDataLoaded` via `CalibreStaminaAPI::Endpoints::Resolve()` (`GetModuleHandleW(L"CalibreStaminaOverhaul.dll")` + `GetProcAddress`, zero link-time dependency, `CALIBRE_STAMINA_API_VERSION = 1`):

* `CalibreStamina_QueryActorState`: lock-free read of an actor's live composure band, action regen-pause state, active poise-immunity or break punish window, and effective combat regen multiplier (`sizeof(CalibreActorStaminaState) == 0x20`).
* `CalibreStamina_RegisterPostureCallback`: registers up to 8 lock-free synchronous callbacks for `GuardBreak`, `FrostBreak`, `WindUpInterrupt`, and `PoiseImmunityStart` (`sizeof(CalibrePostureEvent) == 0x20`).
* `CalibreStamina_GrantPoiseImmunity`: grants or refreshes a temporary stagger-immunity poise window on an actor.

## Requirements

* [CMake](https://cmake.org/) 3.24+
* [vcpkg](https://github.com/microsoft/vcpkg) (`VCPKG_ROOT` set)
* [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) (`COMMONLIB_SSE_FOLDER` set)
* Visual Studio (MSVC C++23 toolset)

## Building

From the repository root:

```powershell
.\build.bat release configure
```

Outputs `CalibreStaminaOverhaul.dll` and `data/SKSE/Plugins/CalibreStaminaOverhaul.ini`.

## Credits

* [alandtse](https://github.com/alandtse/CommonLibSSE-NG) and the CommonLibSSE-NG contributors
* [Ershin](https://github.com/ersh1/TrueHUD) for TrueHUD (`TrueHUDAPI.h`) and [True Directional Movement](https://github.com/ersh1/TrueDirectionalMovement) (`TrueDirectionalMovementAPI.h`)
* [Fuzzlesz](https://github.com/Fuzzlesz/FUCK_API) for FLICK (`FUCK_API.h`, GPL-3.0)
