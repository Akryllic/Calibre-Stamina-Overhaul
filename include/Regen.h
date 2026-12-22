#pragma once

namespace Regen
{
    // Installs H06 (StaminaRegenPause), H07 (StaminaRegenScale), H08 (MagickaRegenPause), and H14 (SpellStrainCost) at kPostLoad.
    void InstallHooks();

    // Resets player bow/crossbow hold timers on kPreLoadGame or kNewGame.
    void ResetTransientState() noexcept;

    // True when the actor is blocking, mid-swing, bashing, drawing a bow, aiming a crossbow, or staggered.
    [[nodiscard]] bool IsRegenPausedByAction(const RE::Actor* a_actor) noexcept;
}
