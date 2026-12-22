#pragma once

#include "Settings.h"

namespace AimSway
{
    // Applies per-frame physical angular aim sway for the player from H06 (RestoreStaminaRegen 37510/38452) before Actor::Update and PlayerCamera::Update.
    void UpdatePlayerFromRegenTick(
        RE::Actor* a_player,
        float a_delta,
        const Settings::RuntimeTuning& a_tuning) noexcept;

    // Tears down active draw sway and settle timer when the master toggle or sway setting disables mid-draw.
    void ClearActiveSway() noexcept;

    // Resets continuous Lissajous phase accumulators and draw-settle timer on draw exit or save/new-game boundaries.
    void ResetTransientState() noexcept;
}
