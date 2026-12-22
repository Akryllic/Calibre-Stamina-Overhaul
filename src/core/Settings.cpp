#include "PCH.h"
#include "Settings.h"
#include "SettingsInternal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <format>
#include <mutex>
#include <string>
#include <type_traits>
#include <unordered_map>

#include "logger.h"

namespace
{
    constexpr auto LUMINA_STARTUP_PLUGIN = "Lumina - Start Up.esp";
    constexpr RE::FormID LUMINA_STAMINA_GLOBAL_LOCAL_ID = 0x802;

    std::unordered_map<std::string, float> g_settings;
    // FLICK saves off the game thread while loads run on engine threads, so map and file I/O share one recursive lock.
    std::recursive_mutex g_lock;

    static_assert(std::is_trivially_copyable_v<Settings::RuntimeTuning>);
    constexpr std::size_t TUNING_WORDS =
        (sizeof(Settings::RuntimeTuning) + sizeof(std::uint64_t) - 1u) / sizeof(std::uint64_t);

    // Atomic-word seqlock storage so combat and regen threads read lock-free with zero C++23 data-race UB even under unpaused menus.
    struct AtomicTuningStorage
    {
        std::array<std::atomic<std::uint64_t>, TUNING_WORDS> words{};

        AtomicTuningStorage() noexcept
        {
            const Settings::RuntimeTuning defaults{};
            std::array<std::uint64_t, TUNING_WORDS> raw{};
            std::memcpy(raw.data(), std::addressof(defaults), sizeof(defaults));
            for (std::size_t i = 0; i < TUNING_WORDS; ++i) {
                words[i].store(raw[i], std::memory_order_relaxed);
            }
        }
    };

    AtomicTuningStorage g_publishedTuning{};
    std::atomic<std::uint32_t> g_tuningSeq{ 0 };

    std::atomic_bool g_iniEnabled{ true };
    std::atomic<RE::TESGlobal*> g_enabledGlobal{ nullptr };
    std::atomic_bool g_cachedGlobalEnabled{ true };
    std::atomic<std::uint32_t> g_pendingUiGlobalWrites{ 0 };
    std::atomic<float> g_damagedStaminaRegenDelay{ 0.50f };

    [[nodiscard]] float ReadMapLocked(std::string_view a_section, std::string_view a_key, float a_fallback)
    {
        const auto it = g_settings.find(Settings::Detail::MakeKey(a_section, a_key));
        return it != g_settings.end() ? it->second : a_fallback;
    }

    [[nodiscard]] float ClampF(float a_val, float a_lo, float a_hi) noexcept
    {
        return std::isfinite(a_val) ? std::clamp(a_val, a_lo, a_hi) : a_lo;
    }

    [[nodiscard]] std::int32_t ClampI(float a_val, std::int32_t a_lo, std::int32_t a_hi) noexcept
    {
        if (!std::isfinite(a_val)) {
            return a_lo;
        }
        return std::clamp(static_cast<std::int32_t>(std::lround(a_val)), a_lo, a_hi);
    }

    void PublishTuningLocked()
    {
        Settings::RuntimeTuning next{};
        next.enabled = ReadMapLocked("General", "Enabled", 1.0f) != 0.0f;
        next.forceOnLoad = ReadMapLocked("General", "ForceOnLoad", 0.0f) != 0.0f;

        next.normalSwingStamina = ReadMapLocked("Commitments", "NormalSwingStamina", 1.0f) != 0.0f;
        next.unarmedSwingCost = ClampF(ReadMapLocked("Commitments", "UnarmedSwingCost", 4.0f), 0.0f, 50.0f);
        next.oneHandSwingBase = ClampF(ReadMapLocked("Commitments", "OneHandSwingBase", 3.0f), 0.0f, 50.0f);
        next.twoHandSwingBase = ClampF(ReadMapLocked("Commitments", "TwoHandSwingBase", 3.5f), 0.0f, 50.0f);
        next.swingWeightMult = ClampF(ReadMapLocked("Commitments", "SwingWeightMult", 0.25f), 0.0f, 5.0f);
        next.twoHandSwingMult = ClampF(ReadMapLocked("Commitments", "TwoHandSwingMult", 1.15f), 0.1f, 5.0f);
        next.oneHandSwingMin = ClampF(ReadMapLocked("Commitments", "OneHandSwingMin", 3.5f), 0.0f, 50.0f);
        next.oneHandSwingMax = ClampF(ReadMapLocked("Commitments", "OneHandSwingMax", 10.0f), next.oneHandSwingMin, 100.0f);
        next.twoHandSwingMin = ClampF(ReadMapLocked("Commitments", "TwoHandSwingMin", 7.5f), 0.0f, 50.0f);
        next.twoHandSwingMax = ClampF(ReadMapLocked("Commitments", "TwoHandSwingMax", 13.5f), next.twoHandSwingMin, 100.0f);

        next.jumpStamina = ReadMapLocked("Commitments", "JumpStamina", 1.0f) != 0.0f;
        next.jumpStaminaCost = ClampF(ReadMapLocked("Commitments", "JumpStaminaCost", 6.0f), 0.0f, 50.0f);
        next.mountedJumpPlayerCost = ClampF(ReadMapLocked("Commitments", "MountedJumpPlayerCost", 0.0f), 0.0f, 50.0f);
        next.blockJumpAtZeroStamina = ReadMapLocked("Commitments", "BlockJumpAtZeroStamina", 0.0f) != 0.0f;

        next.rangedStamina = ReadMapLocked("Commitments", "RangedStamina", 1.0f) != 0.0f;
        next.bowFireCost = ClampF(ReadMapLocked("Commitments", "BowFireCost", 4.0f), 0.0f, 50.0f);
        next.bowHoldGraceSec = ClampF(ReadMapLocked("Commitments", "BowHoldGraceSec", 2.0f), 0.0f, 15.0f);
        next.bowOverHoldDrainPerSec = ClampF(ReadMapLocked("Commitments", "BowOverHoldDrainPerSec", 6.0f), 0.0f, 50.0f);
        next.crossbowFireCost = ClampF(ReadMapLocked("Commitments", "CrossbowFireCost", 8.0f), 0.0f, 50.0f);

        next.shortBreathPowerAttacks = ReadMapLocked("Commitments", "ShortBreathPowerAttacks", 1.0f) != 0.0f;
        next.shortBreathMinStamina = ClampF(ReadMapLocked("Commitments", "ShortBreathMinStamina", 10.0f), 1.0f, 100.0f);
        next.shortBreathMinRatio = ClampF(ReadMapLocked("Commitments", "ShortBreathMinRatio", 0.25f), 0.05f, 1.0f);
        next.shortBreathExtraDelaySec = ClampF(ReadMapLocked("Commitments", "ShortBreathExtraDelaySec", 0.75f), 0.0f, 5.0f);

        next.aimSway = ReadMapLocked("AimSway", "AimSway", 1.0f) != 0.0f;
        next.aimSwayMaxDegrees = ClampF(ReadMapLocked("AimSway", "AimSwayMaxDegrees", 1.75f), 0.0f, 8.0f);
        next.aimSwayMinSkillMult = ClampF(ReadMapLocked("AimSway", "AimSwayMinSkillMult", 0.15f), 0.0f, 1.0f);
        next.aimSwayBaseFreqHz = ClampF(ReadMapLocked("AimSway", "AimSwayBaseFreqHz", 0.55f), 0.05f, 4.0f);
        next.aimSwayExhaustedMult = ClampF(ReadMapLocked("AimSway", "AimSwayExhaustedMult", 2.25f), 1.0f, 5.0f);
        next.aimSwayExhaustedFreqMult = ClampF(ReadMapLocked("AimSway", "AimSwayExhaustedFreqMult", 1.80f), 1.0f, 4.0f);
        next.aimSwayDrawUnsettledMult = ClampF(ReadMapLocked("AimSway", "AimSwayDrawUnsettledMult", 1.25f), 1.0f, 3.0f);
        next.aimSwayCrossbowMult = ClampF(ReadMapLocked("AimSway", "AimSwayCrossbowMult", 0.40f), 0.0f, 2.0f);
        next.aimSwaySneakMult = ClampF(ReadMapLocked("AimSway", "AimSwaySneakMult", 0.70f), 0.10f, 1.5f);
        next.aimSwayZoomMult = ClampF(ReadMapLocked("AimSway", "AimSwayZoomMult", 0.60f), 0.10f, 1.5f);

        next.actionRegenPause = ReadMapLocked("Recovery", "ActionRegenPause", 1.0f) != 0.0f;
        next.neutralCombatRegenMult = ClampF(ReadMapLocked("Recovery", "NeutralCombatRegenMult", 2.25f), 0.25f, 6.0f);
        next.pauseMagickaRegenOnStagger = ReadMapLocked("Recovery", "PauseMagickaRegenOnStagger", 1.0f) != 0.0f;
        next.armorConditioning = ReadMapLocked("Recovery", "ArmorConditioning", 1.0f) != 0.0f;
        next.armorWeightRegenFactor = ClampF(ReadMapLocked("Recovery", "ArmorWeightRegenFactor", 0.0035f), 0.0f, 0.05f);
        next.armorConditioningFloor = ClampF(ReadMapLocked("Recovery", "ArmorConditioningFloor", 0.80f), 0.25f, 1.0f);

        next.shieldBlockRedirection = ReadMapLocked("Blocking", "ShieldBlockRedirection", 1.0f) != 0.0f;
        next.heavyShieldStabilityMult = ClampF(ReadMapLocked("Blocking", "HeavyShieldStabilityMult", 0.85f), 0.1f, 3.0f);
        next.lightShieldStabilityMult = ClampF(ReadMapLocked("Blocking", "LightShieldStabilityMult", 0.95f), 0.1f, 3.0f);
        next.weaponParrySplit = ReadMapLocked("Blocking", "WeaponParrySplit", 1.0f) != 0.0f;
        next.twoHandChipRedirectShare = ClampF(ReadMapLocked("Blocking", "TwoHandChipRedirectShare", 0.50f), 0.0f, 1.0f);
        next.oneHandChipRedirectShare = ClampF(ReadMapLocked("Blocking", "OneHandChipRedirectShare", 0.25f), 0.0f, 1.0f);
        next.torchChipRedirectShare = ClampF(ReadMapLocked("Blocking", "TorchChipRedirectShare", 0.15f), 0.0f, 1.0f);
        next.twoHandParryDrainMult = ClampF(ReadMapLocked("Blocking", "TwoHandParryDrainMult", 0.95f), 0.1f, 3.0f);
        next.oneHandParryDrainMult = ClampF(ReadMapLocked("Blocking", "OneHandParryDrainMult", 1.15f), 0.1f, 3.0f);
        next.torchParryDrainMult = ClampF(ReadMapLocked("Blocking", "TorchParryDrainMult", 1.35f), 0.1f, 3.0f);

        next.composedBlockMitigation = ReadMapLocked("Blocking", "ComposedBlockMitigation", 1.0f) != 0.0f;
        next.composedShieldMitigationMult = ClampF(ReadMapLocked("Blocking", "ComposedShieldMitigationMult", 0.50f), 0.0f, 1.0f);
        next.composedWeaponMitigationMult = ClampF(ReadMapLocked("Blocking", "ComposedWeaponMitigationMult", 0.75f), 0.0f, 1.0f);
        next.composedShieldRecoil = ReadMapLocked("Blocking", "ComposedShieldRecoil", 1.0f) != 0.0f;

        next.postureWeaponMultipliers = ReadMapLocked("Blocking", "PostureWeaponMultipliers", 1.0f) != 0.0f;
        next.bluntBlockStaminaMult = ClampF(ReadMapLocked("Blocking", "BluntBlockStaminaMult", 1.35f), 0.5f, 3.0f);
        next.unarmedBlockStaminaMult = ClampF(ReadMapLocked("Blocking", "UnarmedBlockStaminaMult", 1.30f), 0.5f, 3.0f);
        next.axeBlockStaminaMult = ClampF(ReadMapLocked("Blocking", "AxeBlockStaminaMult", 1.15f), 0.5f, 3.0f);
        next.powerAttackBlockStaminaMult = ClampF(ReadMapLocked("Blocking", "PowerAttackBlockStaminaMult", 1.25f), 0.5f, 3.0f);
        next.frostBlockStaminaMult = ClampF(ReadMapLocked("Blocking", "FrostBlockStaminaMult", 1.35f), 0.5f, 3.0f);

        next.wardPostureDefense = ReadMapLocked("Blocking", "WardPostureDefense", 1.0f) != 0.0f;
        next.wardStaggerReductionMin = ClampF(ReadMapLocked("Blocking", "WardStaggerReductionMin", 0.35f), 0.0f, 0.90f);
        next.wardStaggerReductionMax = ClampF(ReadMapLocked("Blocking", "WardStaggerReductionMax", 0.60f), next.wardStaggerReductionMin, 0.95f);

        next.composureMode = ClampI(ReadMapLocked("Composure", "ComposureMode", 1.0f), 0, 2);
        next.exhaustedThresholdPct = ClampF(ReadMapLocked("Composure", "ExhaustedThresholdPct", 20.0f), 5.0f, 50.0f);
        next.exhaustedDamageMult = ClampF(ReadMapLocked("Composure", "ExhaustedDamageMult", 0.80f), 0.25f, 1.0f);
        next.exhaustedBlockDrainMult = ClampF(ReadMapLocked("Composure", "ExhaustedBlockDrainMult", 1.25f), 1.0f, 2.5f);
        next.exhaustedIncomingStaggerMult = ClampF(ReadMapLocked("Composure", "ExhaustedIncomingStaggerMult", 1.25f), 1.0f, 2.5f);

        next.exhaustedSpellStrain = ReadMapLocked("Composure", "ExhaustedSpellStrain", 1.0f) != 0.0f;
        next.exhaustedSpellCostMult = ClampF(ReadMapLocked("Composure", "ExhaustedSpellCostMult", 1.15f), 1.0f, 2.5f);

        next.calibrePunishWindows = ReadMapLocked("Composure", "CalibrePunishWindows", 1.0f) != 0.0f;
        next.breakStaggerCooldownSec = ClampF(ReadMapLocked("Composure", "BreakStaggerCooldownSec", 8.0f), 1.0f, 30.0f);
        next.breakPunishWindowSec = ClampF(ReadMapLocked("Composure", "BreakPunishWindowSec", 2.5f), 0.5f, 10.0f);
        next.breakBonusCritChancePct = ClampF(ReadMapLocked("Composure", "BreakBonusCritChancePct", 25.0f), 0.0f, 100.0f);
        next.windUpBonusCritChancePct = ClampF(ReadMapLocked("Composure", "WindUpBonusCritChancePct", 15.0f), 0.0f, 100.0f);
        next.windUpBonusStaggerMult = ClampF(ReadMapLocked("Composure", "WindUpBonusStaggerMult", 1.35f), 1.0f, 3.0f);

        next.antiStaggerLock = ReadMapLocked("Poise", "AntiStaggerLock", 1.0f) != 0.0f;
        next.playerMaxStaggerChain = ClampI(ReadMapLocked("Poise", "PlayerMaxStaggerChain", 3.0f), 1, 6);
        next.playerChainResetSec = ClampF(ReadMapLocked("Poise", "PlayerChainResetSec", 4.0f), 0.5f, 15.0f);
        next.playerPoiseImmunitySec = ClampF(ReadMapLocked("Poise", "PlayerPoiseImmunitySec", 2.5f), 0.5f, 15.0f);
        next.playerPoiseCooldownSec = ClampF(ReadMapLocked("Poise", "PlayerPoiseCooldownSec", 5.0f), 0.0f, 30.0f);
        next.playerStep2StaggerMult = ClampF(ReadMapLocked("Poise", "PlayerStep2StaggerMult", 0.60f), 0.0f, 1.0f);
        next.playerStep3StaggerMult = ClampF(ReadMapLocked("Poise", "PlayerStep3StaggerMult", 0.30f), 0.0f, 1.0f);

        next.npcMaxStaggerChain = ClampI(ReadMapLocked("Poise", "NpcMaxStaggerChain", 3.0f), 1, 6);
        next.npcChainResetSec = ClampF(ReadMapLocked("Poise", "NpcChainResetSec", 3.5f), 0.5f, 15.0f);
        next.npcPoiseImmunitySec = ClampF(ReadMapLocked("Poise", "NpcPoiseImmunitySec", 2.0f), 0.5f, 15.0f);
        next.npcPoiseCooldownSec = ClampF(ReadMapLocked("Poise", "NpcPoiseCooldownSec", 6.0f), 0.0f, 30.0f);
        next.npcStep2StaggerMult = ClampF(ReadMapLocked("Poise", "NpcStep2StaggerMult", 0.65f), 0.0f, 1.0f);
        next.npcStep3StaggerMult = ClampF(ReadMapLocked("Poise", "NpcStep3StaggerMult", 0.35f), 0.0f, 1.0f);

        next.bossMaxStaggerChain = ClampI(ReadMapLocked("Poise", "BossMaxStaggerChain", 2.0f), 1, 6);
        next.bossChainResetSec = ClampF(ReadMapLocked("Poise", "BossChainResetSec", 4.5f), 0.5f, 15.0f);
        next.bossPoiseImmunitySec = ClampF(ReadMapLocked("Poise", "BossPoiseImmunitySec", 3.5f), 0.5f, 15.0f);
        next.bossPoiseCooldownSec = ClampF(ReadMapLocked("Poise", "BossPoiseCooldownSec", 5.0f), 0.0f, 30.0f);
        next.bossStep2StaggerMult = ClampF(ReadMapLocked("Poise", "BossStep2StaggerMult", 0.45f), 0.0f, 1.0f);

        next.staggerBreakCrowdShove = ReadMapLocked("Poise", "StaggerBreakCrowdShove", 0.0f) != 0.0f;
        next.crowdShoveRadius = ClampF(ReadMapLocked("Poise", "CrowdShoveRadius", 220.0f), 64.0f, 512.0f);
        next.crowdShoveSpeedMps = ClampF(ReadMapLocked("Poise", "CrowdShoveSpeedMps", 4.5f), 1.0f, 12.0f);
        next.crowdShoveCooldownSec = ClampF(ReadMapLocked("Poise", "CrowdShoveCooldownSec", 12.0f), 1.0f, 60.0f);

        next.trueHudPoiseBar = ClampI(ReadMapLocked("HUD", "TrueHudPoiseBar", 1.0f), 0, 2);
        next.trueHudFlashOnBreak = ReadMapLocked("HUD", "TrueHudFlashOnBreak", 1.0f) != 0.0f;

        std::array<std::uint64_t, TUNING_WORDS> raw{};
        std::memcpy(raw.data(), std::addressof(next), sizeof(next));

        const std::uint32_t seq = g_tuningSeq.load(std::memory_order_relaxed);
        g_tuningSeq.store(seq + 1u, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (std::size_t i = 0; i < TUNING_WORDS; ++i) {
            g_publishedTuning.words[i].store(raw[i], std::memory_order_relaxed);
        }
        g_tuningSeq.store(seq + 2u, std::memory_order_release);
        g_iniEnabled.store(next.enabled, std::memory_order_release);
    }
}

namespace Settings
{
    void Load()
    {
        std::scoped_lock lock(g_lock);
        g_settings.clear();

        if (!Detail::ParseIniFileLocked(g_settings)) {
            logger::warn("Settings: {} not found, every setting falls back to its default.", Detail::INI_PATH);
            PublishTuningLocked();
            return;
        }

        PublishTuningLocked();
        logger::info("Settings: loaded {} key(s) from {}.", g_settings.size(), Detail::INI_PATH);
    }

    void OnDataLoaded()
    {
        const auto tuning = Snapshot();

        if (auto* gmsts = RE::GameSettingCollection::GetSingleton()) {
            if (auto* delay = gmsts->GetSetting("fDamagedStaminaRegenDelay")) {
                const float val = delay->GetFloat();
                if (std::isfinite(val) && val > 0.0f) {
                    g_damagedStaminaRegenDelay.store(val, std::memory_order_release);
                }
            }
        }

        auto* dataHandler = RE::TESDataHandler::GetSingleton();
        if (!dataHandler) {
            return;
        }

        if (auto* glob = dataHandler->LookupForm<RE::TESGlobal>(LUMINA_STAMINA_GLOBAL_LOCAL_ID, LUMINA_STARTUP_PLUGIN)) {
            g_enabledGlobal.store(glob, std::memory_order_release);
            g_cachedGlobalEnabled.store(glob->value != 0.0f, std::memory_order_release);
            logger::info(
                "Settings: resolved {} GLOB 0x{:08X} (initial value={:.1f}, ForceOnLoad={}).",
                LUMINA_STARTUP_PLUGIN,
                glob->GetFormID(),
                glob->value,
                tuning.forceOnLoad ? 1 : 0);
        } else {
            g_enabledGlobal.store(nullptr, std::memory_order_release);
            g_cachedGlobalEnabled.store(tuning.enabled, std::memory_order_release);
            logger::info("Settings: standalone INI mode ({} GLOB 0x802 not present, Enabled={}).",
                LUMINA_STARTUP_PLUGIN,
                tuning.enabled ? 1 : 0);
        }
    }

    void OnNewGame()
    {
        g_pendingUiGlobalWrites.store(0u, std::memory_order_release);
        if (auto* glob = g_enabledGlobal.load(std::memory_order_acquire)) {
            // Seed GLOB 0x802 before RaceSexMenu opens so LuminaStartUp inherits the INI default unless the player flips it (Lumina/Lumina-StartUp/src/Startup.cpp:68-73,131-134).
            const bool iniOn = g_iniEnabled.load(std::memory_order_acquire);
            glob->value = iniOn ? 1.0f : 0.0f;
            g_cachedGlobalEnabled.store(iniOn, std::memory_order_release);
            logger::info("Settings: kNewGame seeded GLOB 0x{:08X} = {:.1f}.", glob->GetFormID(), glob->value);
        }
    }

    void OnPostLoadGame()
    {
        g_pendingUiGlobalWrites.store(0u, std::memory_order_release);
        if (auto* glob = g_enabledGlobal.load(std::memory_order_acquire)) {
            const auto tuning = Snapshot();
            if (tuning.forceOnLoad) {
                glob->value = tuning.enabled ? 1.0f : 0.0f;
                logger::info("Settings: kPostLoadGame ForceOnLoad=1 set GLOB 0x{:08X} = {:.1f}.", glob->GetFormID(), glob->value);
            } else {
                logger::info("Settings: kPostLoadGame preserved save GLOB 0x{:08X} = {:.1f}.", glob->GetFormID(), glob->value);
            }
            g_cachedGlobalEnabled.store(glob->value != 0.0f, std::memory_order_release);
        }
    }

    bool IsActive() noexcept
    {
        // Single aligned float read from TESGlobal::value (+0x34, CommonLibSSE-NG/include/RE/T/TESGlobal.h:45) with zero locks.
        if (const auto* glob = g_enabledGlobal.load(std::memory_order_relaxed)) {
            return glob->value != 0.0f;
        }
        return g_iniEnabled.load(std::memory_order_relaxed);
    }

    bool IsActiveForUI() noexcept
    {
        if (g_enabledGlobal.load(std::memory_order_acquire) != nullptr) {
            return g_cachedGlobalEnabled.load(std::memory_order_acquire);
        }
        return g_iniEnabled.load(std::memory_order_acquire);
    }

    bool HasLuminaStartupGlobal() noexcept
    {
        return g_enabledGlobal.load(std::memory_order_acquire) != nullptr;
    }

    bool CachedGlobalEnabled() noexcept
    {
        return g_cachedGlobalEnabled.load(std::memory_order_acquire);
    }

    float DamagedStaminaRegenDelayGmst() noexcept
    {
        return g_damagedStaminaRegenDelay.load(std::memory_order_relaxed);
    }

    void BeginUiGlobalWrite(bool a_enabled) noexcept
    {
        g_cachedGlobalEnabled.store(a_enabled, std::memory_order_release);
        g_pendingUiGlobalWrites.fetch_add(1u, std::memory_order_acq_rel);
    }

    // Cancels a pending UI global write when a load boundary invalidates a queued AddTask lambda.
    void CancelUiGlobalWrite() noexcept
    {
        const std::uint32_t prev = g_pendingUiGlobalWrites.load(std::memory_order_acquire);
        if (prev > 0u) {
            g_pendingUiGlobalWrites.fetch_sub(1u, std::memory_order_acq_rel);
        }
    }

    void RefreshCachedGlobalOnMainThread() noexcept
    {
        if (g_pendingUiGlobalWrites.load(std::memory_order_acquire) > 0u) {
            return;
        }
        if (const auto* glob = g_enabledGlobal.load(std::memory_order_acquire)) {
            g_cachedGlobalEnabled.store(glob->value != 0.0f, std::memory_order_release);
        } else {
            g_cachedGlobalEnabled.store(g_iniEnabled.load(std::memory_order_acquire), std::memory_order_release);
        }
    }

    void WriteLuminaGlobalOnMainThread(bool a_enabled) noexcept
    {
        if (auto* glob = g_enabledGlobal.load(std::memory_order_acquire)) {
            glob->value = a_enabled ? 1.0f : 0.0f;
            logger::info("Settings: updated GLOB 0x{:08X} = {:.1f} from menu.", glob->GetFormID(), glob->value);
        }
        const std::uint32_t prev = g_pendingUiGlobalWrites.load(std::memory_order_acquire);
        if (prev > 0u) {
            g_pendingUiGlobalWrites.fetch_sub(1u, std::memory_order_acq_rel);
        }
        if (g_pendingUiGlobalWrites.load(std::memory_order_acquire) == 0u) {
            g_cachedGlobalEnabled.store(a_enabled, std::memory_order_release);
        }
    }

    RuntimeTuning Snapshot() noexcept
    {
        for (;;) {
            const std::uint32_t seq1 = g_tuningSeq.load(std::memory_order_acquire);
            if ((seq1 & 1u) != 0u) {
                continue;
            }
            std::array<std::uint64_t, TUNING_WORDS> raw{};
            for (std::size_t i = 0; i < TUNING_WORDS; ++i) {
                raw[i] = g_publishedTuning.words[i].load(std::memory_order_relaxed);
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            if (g_tuningSeq.load(std::memory_order_relaxed) == seq1) {
                RuntimeTuning copy{};
                std::memcpy(std::addressof(copy), raw.data(), sizeof(copy));
                return copy;
            }
        }
    }

    float GetSetting(std::string_view a_section, std::string_view a_key, float a_fallback)
    {
        std::scoped_lock lock(g_lock);
        return ReadMapLocked(a_section, a_key, a_fallback);
    }

    void SaveSetting(std::string_view a_section, std::string_view a_key, float a_value)
    {
        std::scoped_lock lock(g_lock);
        g_settings[Detail::MakeKey(a_section, a_key)] = a_value;
        PublishTuningLocked();
        Detail::WriteKeyLocked(a_section, a_key, std::format("{} = {}", a_key, a_value));
    }

    void ResetToDefaults()
    {
        std::scoped_lock lock(g_lock);
        const std::size_t count = Detail::ApplyDefaultsLocked(g_settings);
        PublishTuningLocked();
        logger::info("Settings: reset {} tuning key(s) to shipping defaults in {}.", count, Detail::INI_PATH);
    }

    std::unique_lock<std::recursive_mutex> Lock()
    {
        return std::unique_lock(g_lock);
    }
}
