#pragma once

#include <cstdint>
#include <mutex>
#include <string_view>

namespace Settings
{
    // Lock-free snapshot of runtime tuning values populated on Load, SaveSetting, and ResetToDefaults.
    // Hot combat and regen hooks read a snapshot via Snapshot() without taking g_lock.
    struct RuntimeTuning
    {
        bool enabled{ true };
        bool forceOnLoad{ false };

        bool normalSwingStamina{ true };
        float unarmedSwingCost{ 4.0f };
        float oneHandSwingBase{ 3.0f };
        float twoHandSwingBase{ 3.5f };
        float swingWeightMult{ 0.25f };
        float twoHandSwingMult{ 1.15f };
        float oneHandSwingMin{ 3.5f };
        float oneHandSwingMax{ 10.0f };
        float twoHandSwingMin{ 7.5f };
        float twoHandSwingMax{ 13.5f };

        bool jumpStamina{ true };
        float jumpStaminaCost{ 6.0f };
        float mountedJumpPlayerCost{ 0.0f };
        bool blockJumpAtZeroStamina{ false };

        bool rangedStamina{ true };
        float bowFireCost{ 4.0f };
        float bowHoldGraceSec{ 2.0f };
        float bowOverHoldDrainPerSec{ 6.0f };
        float crossbowFireCost{ 8.0f };

        bool shortBreathPowerAttacks{ true };
        float shortBreathMinStamina{ 10.0f };
        float shortBreathMinRatio{ 0.25f };
        float shortBreathExtraDelaySec{ 0.75f };

        bool aimSway{ true };
        float aimSwayMaxDegrees{ 1.75f };
        float aimSwayMinSkillMult{ 0.15f };
        float aimSwayBaseFreqHz{ 0.55f };
        float aimSwayExhaustedMult{ 2.25f };
        float aimSwayExhaustedFreqMult{ 1.80f };
        float aimSwayDrawUnsettledMult{ 1.25f };
        float aimSwayCrossbowMult{ 0.40f };
        float aimSwaySneakMult{ 0.70f };
        float aimSwayZoomMult{ 0.60f };

        bool actionRegenPause{ true };
        float neutralCombatRegenMult{ 2.25f };
        bool pauseMagickaRegenOnStagger{ true };
        bool armorConditioning{ true };
        float armorWeightRegenFactor{ 0.0035f };
        float armorConditioningFloor{ 0.80f };

        bool shieldBlockRedirection{ true };
        float heavyShieldStabilityMult{ 0.85f };
        float lightShieldStabilityMult{ 0.95f };
        bool weaponParrySplit{ true };
        float twoHandChipRedirectShare{ 0.50f };
        float oneHandChipRedirectShare{ 0.25f };
        float torchChipRedirectShare{ 0.15f };
        float twoHandParryDrainMult{ 0.95f };
        float oneHandParryDrainMult{ 1.15f };
        float torchParryDrainMult{ 1.35f };

        bool composedBlockMitigation{ true };
        float composedShieldMitigationMult{ 0.50f };
        float composedWeaponMitigationMult{ 0.75f };
        bool composedShieldRecoil{ true };

        bool postureWeaponMultipliers{ true };
        float bluntBlockStaminaMult{ 1.35f };
        float unarmedBlockStaminaMult{ 1.30f };
        float axeBlockStaminaMult{ 1.15f };
        float powerAttackBlockStaminaMult{ 1.25f };
        float frostBlockStaminaMult{ 1.35f };

        bool wardPostureDefense{ true };
        float wardStaggerReductionMin{ 0.35f };
        float wardStaggerReductionMax{ 0.60f };

        std::int32_t composureMode{ 1 };
        float exhaustedThresholdPct{ 20.0f };
        float exhaustedDamageMult{ 0.80f };
        float exhaustedBlockDrainMult{ 1.25f };
        float exhaustedIncomingStaggerMult{ 1.25f };

        bool exhaustedSpellStrain{ true };
        float exhaustedSpellCostMult{ 1.15f };

        bool calibrePunishWindows{ true };
        float breakStaggerCooldownSec{ 8.0f };
        float breakPunishWindowSec{ 2.5f };
        float breakBonusCritChancePct{ 25.0f };
        float windUpBonusCritChancePct{ 15.0f };
        float windUpBonusStaggerMult{ 1.35f };

        bool antiStaggerLock{ true };
        std::int32_t playerMaxStaggerChain{ 3 };
        float playerChainResetSec{ 4.0f };
        float playerPoiseImmunitySec{ 2.5f };
        float playerPoiseCooldownSec{ 5.0f };
        float playerStep2StaggerMult{ 0.60f };
        float playerStep3StaggerMult{ 0.30f };

        std::int32_t npcMaxStaggerChain{ 3 };
        float npcChainResetSec{ 3.5f };
        float npcPoiseImmunitySec{ 2.0f };
        float npcPoiseCooldownSec{ 6.0f };
        float npcStep2StaggerMult{ 0.65f };
        float npcStep3StaggerMult{ 0.35f };

        std::int32_t bossMaxStaggerChain{ 2 };
        float bossChainResetSec{ 4.5f };
        float bossPoiseImmunitySec{ 3.5f };
        float bossPoiseCooldownSec{ 5.0f };
        float bossStep2StaggerMult{ 0.45f };

        bool staggerBreakCrowdShove{ false };
        float crowdShoveRadius{ 220.0f };
        float crowdShoveSpeedMps{ 4.5f };
        float crowdShoveCooldownSec{ 12.0f };

        std::int32_t trueHudPoiseBar{ 1 };
        bool trueHudFlashOnBreak{ true };
    };

    // Reads Data/SKSE/Plugins/CalibreStaminaOverhaul.ini and populates the lock-free runtime cache.
    void Load();

    // Resolves the optional Lumina Start Up global 0x802 and caches GMSTs.
    // Call once on SKSE kDataLoaded after Load().
    void OnDataLoaded();

    // Seeds GLOB 0x802 from INI Enabled before RaceSexMenu opens so LuminaStartUp inherits the default selection.
    void OnNewGame();

    // Enforces ForceOnLoad = 0 (save wins) vs ForceOnLoad = 1 (INI overrides save global) on SKSE kPostLoadGame.
    void OnPostLoadGame();

    // Hot-path lock-free activation check for main/combat threads (false when GLOB 0x802 or INI Enabled is 0).
    [[nodiscard]] bool IsActive() noexcept;

    // Off-thread safe activation check for FLICK UI rendering (reads only cached atomics, never dereferencing TESGlobal*).
    [[nodiscard]] bool IsActiveForUI() noexcept;

    [[nodiscard]] bool HasLuminaStartupGlobal() noexcept;
    [[nodiscard]] bool CachedGlobalEnabled() noexcept;
    [[nodiscard]] float DamagedStaminaRegenDelayGmst() noexcept;

    // Immediately updates the UI-mirrored enabled atomic and increments pending-write count before queueing main-thread GLOB 0x802 write.
    void BeginUiGlobalWrite(bool a_enabled) noexcept;

    // Decrements pending-write count when a load boundary cancels a queued main-thread GLOB 0x802 write.
    void CancelUiGlobalWrite() noexcept;

    // Reads GLOB 0x802 on the main thread so off-thread FLICK UI reflects console or LuminaStartUp edits.
    void RefreshCachedGlobalOnMainThread() noexcept;

    // Writes GLOB 0x802 on the main thread when the user toggles Enabled from FLICK and decrements pending-write count.
    void WriteLuminaGlobalOnMainThread(bool a_enabled) noexcept;

    // Returns a fast lock-free copy of active runtime tuning for combat and regen hooks.
    [[nodiscard]] RuntimeTuning Snapshot() noexcept;

    [[nodiscard]] float GetSetting(std::string_view a_section, std::string_view a_key, float a_fallback);
    void SaveSetting(std::string_view a_section, std::string_view a_key, float a_value);
    void ResetToDefaults();

    // Shared recursive mutex serializing INI map access and file I/O across FLICK UI and SKSE load events.
    [[nodiscard]] std::unique_lock<std::recursive_mutex> Lock();
}
