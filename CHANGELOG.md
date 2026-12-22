# Changelog

## 1.0.0

* Initial release supporting Skyrim SE `1.5.97`, `1.6.1170`, and `1.7.104` from a single zero-ESP, zero-co-save SKSE plugin (`CommonLibSSE-NG v22.1.0`).
* Action Stamina commitments: weight-scaled normal melee and unarmed swings (0-SP swings permitted at Exhausted scaling), Short-Breath power attacks and bashes above a `10.0` SP / `25%` floor with proportional bonus damage/stagger scaling and `+0.75 s` overdraft delay, foot/swim jump takeoff costs, bow release + `2.0 s` full-draw grace + `6.0 SP/s` over-hold drain + `0`-SP auto-cancel, and crossbow bolt fire costs.
* Physical Marksmanship Aim Sway synchronized across 1st-person sights, 3rd-person reticles, and projectile trajectories, scaling with Archery skill (`5..100`), `< 60%` Stamina fatigue, initial draw settle, sneaking, *Eagle Eye* zoom, aimed-only crossbow asymmetry, and `True Directional Movement` target-lock pause.
* Action-based Stamina regen pause, staggered Magicka regen pause, neutral-footing combat Stamina recovery (`2.25x` vanilla combat rate), perk-aware in-combat armor conditioning (`0.80x` floor), and `< 20%` Exhausted composure scaling (`0.80x` outgoing physical damage, `1.25x` block drain and stagger, `+15%` castable spell Magicka cost).
* 5-tier Shield, Two-Handed, One-Handed, Torch, and Unarmed blocking redirection, `0`-SP Guard-Break and Frost-Break punish windows, composed shield light-attack recoil, weapon/Frost posture multipliers, and native Block XP preservation.
* Native diminishing consecutive stagger chains and poise recovery windows (Player 3, NPC 3, Boss/Massive 2), Magic Ward posture defense (`35%`–`60%`), Wind-Up Interrupt bonuses, and opt-in non-ragdoll `CrowdShove`.
* Optional runtime integrations for FLICK (shared `Calibre` sidebar settings page), `Calibre - Critical Overhaul` (`CalibreAPI` v1), `TrueHUD` (`Auto` Special Bar yield + Stamina break flashes), `True Directional Movement` (`TDM_API` V1), `101`-key `CalibreStaminaOverhaul.ini`, and public `CalibreStaminaAPI.h` v1 C-ABI.
