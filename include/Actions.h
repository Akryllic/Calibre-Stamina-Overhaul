#pragma once

#include <cstdint>

namespace Actions
{
    // Installs H01 (ApplyAttackStaminaCost), H02 (PreAttackStaminaGate), H03/H04 (Jump), and H05 (RangedFire) at kPostLoad.
    void InstallHooks();

    // Clears the transient 32-slot Short-Breath paid-ratio ring buffer on kPreLoadGame or kNewGame.
    void ResetTransientState() noexcept;

    // Non-destructive read of the actor's active Short-Breath paid ratio [0.25f, 1.0f], returning 1.0f when absent or expired.
    [[nodiscard]] float PeekShortBreathRatio(RE::FormID a_actorID) noexcept;
}
