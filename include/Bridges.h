#pragma once

namespace Bridges
{
    enum class TrueHudBarState : std::uint8_t
    {
        kAbsent = 0,
        kDisabled,
        kYielded,
        kOwned
    };

    // Connects optional CalibreCriticalOverhaul (CalibreAPI v1), TrueHUD (V2/V1), and TrueDirectionalMovement (V1) interfaces on kDataLoaded.
    void Register();

    // Flashes the actor's TrueHUD Stamina meter on 0-SP Guard-Break or Frost-Break when TrueHudFlashOnBreak == 1.
    void FlashStaminaOnBreak(RE::Actor* a_actor) noexcept;

    // Flashes the TrueHUD Special Bar on Poise Recovery activation when this plugin owns the Special Bar.
    void FlashPoiseSpecialBar(RE::Actor* a_actor) noexcept;

    [[nodiscard]] bool CalibreApiConnected() noexcept;
    [[nodiscard]] bool TrueHudAvailable() noexcept;
    [[nodiscard]] TrueHudBarState GetTrueHudBarState() noexcept;
    [[nodiscard]] const char* TrueHudBarStateLabel() noexcept;

    // Thread-safe check whether TrueDirectionalMovement.dll V1 interface was resolved at startup.
    [[nodiscard]] bool TdmAvailable() noexcept;

    // Main-thread query returning true while True Directional Movement has an active target lock (false when unlocked or absent).
    [[nodiscard]] bool IsTdmTargetLocked() noexcept;
}
