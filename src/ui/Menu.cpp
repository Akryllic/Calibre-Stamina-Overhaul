#include "PCH.h"
#include "Menu.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <string_view>

#include <FUCK_API.h>

#include "Bridges.h"
#include "Composure.h"
#include "FlickCompat.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr ImVec4 COL_GOOD{ 0.212f, 0.561f, 0.447f, 1.0f };
    constexpr ImVec4 COL_ALERT{ 0.831f, 0.216f, 0.451f, 1.0f };
    constexpr ImVec4 COL_STEEL{ 0.459f, 0.620f, 0.784f, 1.0f };
    constexpr std::uint64_t GLOBAL_MIRROR_INTERVAL_MS = 500u;

    Settings::RuntimeTuning g_ui{};
    std::atomic_bool g_settingsDirty{ true };
    std::atomic<std::uint64_t> g_lastMirrorMs{ 0 };

    void SyncFromSettings()
    {
        g_ui = Settings::Snapshot();
        if (Settings::HasLuminaStartupGlobal()) {
            g_ui.enabled = Settings::CachedGlobalEnabled();
        }
    }

    void QueueMainThreadGlobalMirror()
    {
        if (!Settings::HasLuminaStartupGlobal()) {
            return;
        }
        const auto gen = Composure::LoadGeneration();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([gen]() {
                if (Composure::LoadGeneration() != gen) {
                    return;
                }
                Settings::RefreshCachedGlobalOnMainThread();
            });
        }
    }

    void QueueMainThreadGlobalWrite(bool a_enabled)
    {
        if (!Settings::HasLuminaStartupGlobal()) {
            return;
        }
        const auto gen = Composure::LoadGeneration();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            Settings::BeginUiGlobalWrite(a_enabled);
            tasks->AddTask([gen, a_enabled]() {
                if (Composure::LoadGeneration() != gen) {
                    Settings::CancelUiGlobalWrite();
                    return;
                }
                Settings::WriteLuminaGlobalOnMainThread(a_enabled);
            });
        }
    }

    void Toggle(
        const char* a_label,
        bool* a_val,
        std::string_view a_section,
        std::string_view a_key,
        const char* a_help)
    {
        if (FUCK::Checkbox(a_label, a_val)) {
            logger::info("Menu: [{}] {} = {}", a_section, a_key, *a_val ? 1 : 0);
            Settings::SaveSetting(a_section, a_key, *a_val ? 1.0f : 0.0f);
        }
        if (a_help) {
            FUCK::SetTooltip(a_help);
        }
    }

    // Persists on IsItemDeactivatedAfterEdit rather than per-frame drag ticks (Lumina/Lumina-StartUp/src/Menu.cpp:62-65).
    void SliderF(
        const char* a_label,
        float* a_val,
        std::string_view a_section,
        std::string_view a_key,
        float a_min,
        float a_max,
        const char* a_format,
        const char* a_help)
    {
        float v = std::clamp(*a_val, a_min, a_max);
        if (FUCK::SliderFloat(a_label, &v, a_min, a_max, a_format)) {
            *a_val = std::clamp(v, a_min, a_max);
        }
        if (FUCK::IsItemDeactivatedAfterEdit()) {
            logger::info("Menu: [{}] {} = {:.4f}", a_section, a_key, *a_val);
            Settings::SaveSetting(a_section, a_key, *a_val);
        }
        if (a_help) {
            FUCK::SetTooltip(a_help);
        }
    }

    void SliderI(
        const char* a_label,
        std::int32_t* a_val,
        std::string_view a_section,
        std::string_view a_key,
        std::int32_t a_min,
        std::int32_t a_max,
        const char* a_help)
    {
        int v = std::clamp(*a_val, a_min, a_max);
        if (FUCK::SliderInt(a_label, &v, a_min, a_max, "%d")) {
            *a_val = std::clamp(v, a_min, a_max);
        }
        if (FUCK::IsItemDeactivatedAfterEdit()) {
            logger::info("Menu: [{}] {} = {}", a_section, a_key, *a_val);
            Settings::SaveSetting(a_section, a_key, static_cast<float>(*a_val));
        }
        if (a_help) {
            FUCK::SetTooltip(a_help);
        }
    }

    void DrawGeneralSection()
    {
        if (!FUCK::CollapsingHeader("General & Startup Sync")) {
            return;
        }

        if (Settings::HasLuminaStartupGlobal()) {
            const bool globOn = Settings::CachedGlobalEnabled();
            FUCK::TextColored(
                globOn ? COL_GOOD : COL_ALERT,
                "Lumina Startup Global (0x802): %s",
                globOn ? "On" : "Off");
        } else {
            FUCK::TextColored(COL_STEEL, "%s", "Standalone INI Mode");
        }

        bool enabled = Settings::HasLuminaStartupGlobal() ? Settings::CachedGlobalEnabled() : g_ui.enabled;
        if (FUCK::Checkbox("Enable Stamina Overhaul", &enabled)) {
            g_ui.enabled = enabled;
            Settings::SaveSetting("General", "Enabled", enabled ? 1.0f : 0.0f);
            QueueMainThreadGlobalWrite(enabled);
        }
        FUCK::SetTooltip("Master toggle; disables all stamina, blocking, composure, and stagger hooks mid-save when off.");

        Toggle(
            "Force INI State On Save Load",
            &g_ui.forceOnLoad,
            "General",
            "ForceOnLoad",
            "When off, your per-character Lumina startup choice persists across reloads. When on, the INI Enabled value overwrites the save global on load.");
    }

    void DrawCommitmentsSection()
    {
        if (!FUCK::CollapsingHeader("Action Commitments")) {
            return;
        }

        Toggle("Normal Swing Stamina", &g_ui.normalSwingStamina, "Commitments", "NormalSwingStamina",
            "Charges discrete Stamina on committed normal melee and unarmed swings for the player and humanoid NPCs.");
        SliderF("Unarmed Swing Cost", &g_ui.unarmedSwingCost, "Commitments", "UnarmedSwingCost", 0.0f, 20.0f, "%.1f SP",
            "Stamina cost per unarmed strike.");
        SliderF("1H Swing Min", &g_ui.oneHandSwingMin, "Commitments", "OneHandSwingMin", 0.0f, 15.0f, "%.1f SP",
            "Minimum Stamina cost for light one-handed weapons.");
        SliderF("1H Swing Max", &g_ui.oneHandSwingMax, "Commitments", "OneHandSwingMax", 3.5f, 25.0f, "%.1f SP",
            "Maximum Stamina cost for heavy one-handed weapons.");
        SliderF("2H Swing Min", &g_ui.twoHandSwingMin, "Commitments", "TwoHandSwingMin", 0.0f, 20.0f, "%.1f SP",
            "Minimum Stamina cost for two-handed weapons.");
        SliderF("2H Swing Max", &g_ui.twoHandSwingMax, "Commitments", "TwoHandSwingMax", 7.5f, 30.0f, "%.1f SP",
            "Maximum Stamina cost for heavy two-handed weapons.");

        Toggle("Jump Stamina", &g_ui.jumpStamina, "Commitments", "JumpStamina",
            "Charges Stamina on foot and swim jump takeoffs.");
        SliderF("Jump Takeoff Cost", &g_ui.jumpStaminaCost, "Commitments", "JumpStaminaCost", 0.0f, 25.0f, "%.1f SP",
            "Stamina drained on takeoff.");
        SliderF("Mounted Jump Rider Cost", &g_ui.mountedJumpPlayerCost, "Commitments", "MountedJumpPlayerCost", 0.0f, 20.0f, "%.1f SP",
            "Stamina charged to the rider when a mount jumps (0 keeps mount jumps free for the rider).");
        Toggle("Block Jump At Zero Stamina", &g_ui.blockJumpAtZeroStamina, "Commitments", "BlockJumpAtZeroStamina",
            "Prevents jumping while completely out of Stamina (off by default to protect exploration and platforming).");

        Toggle("Bow & Crossbow Stamina", &g_ui.rangedStamina, "Commitments", "RangedStamina",
            "Charges bow release, full-draw over-hold drain, and crossbow bolt fire.");
        SliderF("Bow Release Cost", &g_ui.bowFireCost, "Commitments", "BowFireCost", 0.0f, 20.0f, "%.1f SP",
            "Stamina spent when releasing an arrow.");
        SliderF("Bow Full-Draw Grace", &g_ui.bowHoldGraceSec, "Commitments", "BowHoldGraceSec", 0.0f, 8.0f, "%.1f s",
            "Free steady-aim window once fully drawn before over-hold drain starts.");
        SliderF("Bow Over-Hold Drain", &g_ui.bowOverHoldDrainPerSec, "Commitments", "BowOverHoldDrainPerSec", 0.0f, 25.0f, "%.1f SP/s",
            "Stamina drained per second past the full-draw grace window.");
        SliderF("Crossbow Fire Cost", &g_ui.crossbowFireCost, "Commitments", "CrossbowFireCost", 0.0f, 25.0f, "%.1f SP",
            "Stamina spent when firing a crossbow bolt.");

        Toggle("Short-Breath Power Attacks & Bashes", &g_ui.shortBreathPowerAttacks, "Commitments", "ShortBreathPowerAttacks",
            "Permits power attacks and bashes below full cost above a soup-proof floor, scaling bonus damage and stagger proportionally.");
        SliderF("Short-Breath Min Floor", &g_ui.shortBreathMinStamina, "Commitments", "ShortBreathMinStamina", 2.0f, 35.0f, "%.1f SP",
            "Minimum Stamina required to initiate a short-breath power attack or bash.");
        SliderF("Short-Breath Extra Delay", &g_ui.shortBreathExtraDelaySec, "Commitments", "ShortBreathExtraDelaySec", 0.0f, 3.0f, "%.2f s",
            "Extra Stamina regeneration delay added when spending into overdraft.");
    }

    void DrawAimSwaySection()
    {
        if (!FUCK::CollapsingHeader("Marksmanship Aim Sway")) {
            return;
        }

        FUCK::TextColored(
            Bridges::TdmAvailable() ? COL_GOOD : COL_STEEL,
            "True Directional Movement API: %s",
            Bridges::TdmAvailable() ? "Connected (Target-Lock Pause Active)" : "Not Detected");

        Toggle("Marksmanship Aim Sway", &g_ui.aimSway, "AimSway", "AimSway",
            "Applies player-only physical angular aim sway synchronized across 1st-person sights, 3rd-person reticles, and arrow trajectories.");
        SliderF("Novice Max Sway", &g_ui.aimSwayMaxDegrees, "AimSway", "AimSwayMaxDegrees", 0.0f, 5.0f, "%.2f deg",
            "Peak baseline half-angle sway excursion in degrees at novice Marksman skill (Archery <= 5).");
        SliderF("Master Min Skill Mult", &g_ui.aimSwayMinSkillMult, "AimSway", "AimSwayMinSkillMult", 0.0f, 1.0f, "x%.2f",
            "Remaining sway amplitude fraction at master Marksman skill (Archery >= 100).");
        SliderF("Base Breathing Frequency", &g_ui.aimSwayBaseFreqHz, "AimSway", "AimSwayBaseFreqHz", 0.10f, 2.00f, "%.2f Hz",
            "Baseline dual-harmonic breathing oscillation frequency above 60% Stamina.");
        SliderF("Exhausted Amplitude Mult", &g_ui.aimSwayExhaustedMult, "AimSway", "AimSwayExhaustedMult", 1.00f, 4.00f, "x%.2f",
            "Quadratic sway amplitude multiplier reached at 0% Stamina (ramps smoothly below 60% Stamina).");
        SliderF("Exhausted Frequency Mult", &g_ui.aimSwayExhaustedFreqMult, "AimSway", "AimSwayExhaustedFreqMult", 1.00f, 3.00f, "x%.2f",
            "Quadratic sway oscillation frequency multiplier reached at 0% Stamina (ramps smoothly below 60% Stamina).");
        SliderF("Initial Bow Pull Mult", &g_ui.aimSwayDrawUnsettledMult, "AimSway", "AimSwayDrawUnsettledMult", 1.00f, 2.50f, "x%.2f",
            "Sway amplitude multiplier during initial bow pull before easing to 1.00x over 0.35 s at full draw.");
        SliderF("Crossbow Aim Mult", &g_ui.aimSwayCrossbowMult, "AimSway", "AimSwayCrossbowMult", 0.00f, 1.50f, "x%.2f",
            "Crossbow sway scalar applied strictly while actively aiming or zoomed (0.0 sway when loaded at hip).");
        SliderF("Sneak Stance Mult", &g_ui.aimSwaySneakMult, "AimSway", "AimSwaySneakMult", 0.20f, 1.25f, "x%.2f",
            "Sway amplitude scalar while crouched.");
        SliderF("Eagle Eye Zoom Mult", &g_ui.aimSwayZoomMult, "AimSway", "AimSwayZoomMult", 0.20f, 1.25f, "x%.2f",
            "Sway amplitude scalar while zoomed in.");
    }

    void DrawRecoverySection()
    {
        if (!FUCK::CollapsingHeader("Recovery & Conditioning")) {
            return;
        }

        Toggle("Action-State Stamina Regen Pause", &g_ui.actionRegenPause, "Recovery", "ActionRegenPause",
            "Freezes Stamina recovery while blocking, swinging, bashing, drawing a bow, aiming a crossbow, or staggered.");
        SliderF("Neutral Combat Regen Multiplier", &g_ui.neutralCombatRegenMult, "Recovery", "NeutralCombatRegenMult", 0.5f, 4.0f, "x%.2f",
            "Scales combat Stamina recovery when guard is dropped in neutral footing.");
        Toggle("Pause Magicka Regen While Staggered", &g_ui.pauseMagickaRegenOnStagger, "Recovery", "PauseMagickaRegenOnStagger",
            "Freezes Magicka recovery strictly during active stagger frames.");
        Toggle("In-Combat Armor Conditioning", &g_ui.armorConditioning, "Recovery", "ArmorConditioning",
            "Reduces neutral combat Stamina recovery by up to the floor based on perk-mitigated worn armor weight and skill.");
        SliderF("Armor Conditioning Floor", &g_ui.armorConditioningFloor, "Recovery", "ArmorConditioningFloor", 0.50f, 1.00f, "x%.2f",
            "Lowest combat recovery multiplier applied under heavy unmitigated armor load.");
    }

    void DrawBlockingSection()
    {
        if (!FUCK::CollapsingHeader("Shield & Weapon Blocking")) {
            return;
        }

        Toggle("Shield Stamina Redirection", &g_ui.shieldBlockRedirection, "Blocking", "ShieldBlockRedirection",
            "Redirects physical damage through shields into Stamina while Stamina holds, bleeding overflow to Health on Guard-Break.");
        SliderF("Heavy Shield Stability", &g_ui.heavyShieldStabilityMult, "Blocking", "HeavyShieldStabilityMult", 0.30f, 2.00f, "x%.2f",
            "Lower values drain less Stamina when blocking with heavy shields.");
        SliderF("Light Shield Stability", &g_ui.lightShieldStabilityMult, "Blocking", "LightShieldStabilityMult", 0.30f, 2.00f, "x%.2f",
            "Lower values drain less Stamina when blocking with light shields.");

        Toggle("Weapon & Torch Parry Split", &g_ui.weaponParrySplit, "Blocking", "WeaponParrySplit",
            "Splits weapon and torch parries across Health and Stamina so shields retain distinct physical stability.");
        SliderF("2H Chip Redirect Share", &g_ui.twoHandChipRedirectShare, "Blocking", "TwoHandChipRedirectShare", 0.0f, 1.0f, "%.2f",
            "Share of unblocked physical chip redirected into Stamina during two-handed parries.");
        SliderF("1H Chip Redirect Share", &g_ui.oneHandChipRedirectShare, "Blocking", "OneHandChipRedirectShare", 0.0f, 1.0f, "%.2f",
            "Share of unblocked physical chip redirected into Stamina during one-handed parries.");
        SliderF("Torch Chip Redirect Share", &g_ui.torchChipRedirectShare, "Blocking", "TorchChipRedirectShare", 0.0f, 1.0f, "%.2f",
            "Share of unblocked physical chip redirected into Stamina during torch blocks.");

        Toggle("Composed Block Crit & Stagger Mitigation", &g_ui.composedBlockMitigation, "Blocking", "ComposedBlockMitigation",
            "Dampens incoming stagger and Calibre bonus critical damage while blocking above the Exhausted threshold.");
        Toggle("Composed Shield Light-Attack Recoil", &g_ui.composedShieldRecoil, "Blocking", "ComposedShieldRecoil",
            "Recoils light melee attacks off composed shield blocks while letting heavy and guard-breaking blows press through.");
        Toggle("Weapon & Frost Posture Multipliers", &g_ui.postureWeaponMultipliers, "Blocking", "PostureWeaponMultipliers",
            "Applies blunt, unarmed, axe, power-attack, and hostile Frost multipliers against blocking Stamina.");
        Toggle("Magic Ward Posture Defense", &g_ui.wardPostureDefense, "Blocking", "WardPostureDefense",
            "Active magic wards dampen incoming stagger scaling with accumulated ward power.");
    }

    void DrawComposureSection()
    {
        if (!FUCK::CollapsingHeader("Composure & Calibre Punishes")) {
            return;
        }

        FUCK::TextColored(
            Bridges::CalibreApiConnected() ? COL_GOOD : COL_STEEL,
            "CalibreAPI v1: %s",
            Bridges::CalibreApiConnected() ? "Connected" : "Standalone (CalibreCriticalOverhaul not detected)");

        const char* modes[] = { "Off", "2-Band (Exhausted / Composed)", "3-Band (+ Fresh >= 80%)" };
        int mode = std::clamp(g_ui.composureMode, 0, 2);
        if (FUCK::Combo("Composure Model", &mode, modes, static_cast<int>(std::size(modes)))) {
            g_ui.composureMode = mode;
            Settings::SaveSetting("Composure", "ComposureMode", static_cast<float>(mode));
        }
        FUCK::SetTooltip("Selects 2-Band default (< 20% Exhausted) or optional 3-Band adding Fresh stagger force at >= 80% Stamina.");

        SliderF("Exhausted Threshold", &g_ui.exhaustedThresholdPct, "Composure", "ExhaustedThresholdPct", 5.0f, 40.0f, "%.0f%%",
            "Stamina percentage below which actors enter the Exhausted band.");
        SliderF("Exhausted Outgoing Damage", &g_ui.exhaustedDamageMult, "Composure", "ExhaustedDamageMult", 0.50f, 1.00f, "x%.2f",
            "Physical weapon damage multiplier while Exhausted.");
        Toggle("Exhausted Spell Strain", &g_ui.exhaustedSpellStrain, "Composure", "ExhaustedSpellStrain",
            "Increases castable spell Magicka cost while below the Exhausted Stamina threshold.");
        SliderF("Exhausted Spell Cost Mult", &g_ui.exhaustedSpellCostMult, "Composure", "ExhaustedSpellCostMult", 1.00f, 1.75f, "x%.2f",
            "Magicka cost scalar on castable spells while Exhausted.");

        Toggle("Calibre Break & Wind-Up Punishes", &g_ui.calibrePunishWindows, "Composure", "CalibrePunishWindows",
            "Feeds Guard-Break, Frost-Break, and Wind-Up Interrupt critical chance bonuses into Calibre Critical Overhaul.");
        SliderF("Break Punish Window", &g_ui.breakPunishWindowSec, "Composure", "BreakPunishWindowSec", 0.5f, 6.0f, "%.1f s",
            "Duration of the post-break vulnerability window.");
        SliderF("Break Bonus Crit Chance", &g_ui.breakBonusCritChancePct, "Composure", "BreakBonusCritChancePct", 0.0f, 60.0f, "+%.0f%%",
            "Additive pre-DR critical chance while a target is guard-broken or frost-broken.");
        SliderF("Wind-Up Bonus Crit Chance", &g_ui.windUpBonusCritChancePct, "Composure", "WindUpBonusCritChancePct", 0.0f, 40.0f, "+%.0f%%",
            "Additive pre-DR critical chance when interrupting a non-massive enemy mid power attack, bow draw, or spell charge.");
    }

    void DrawPoiseSection()
    {
        if (!FUCK::CollapsingHeader("Anti-Stagger-Lock & Poise")) {
            return;
        }

        Toggle("Anti-Stagger-Lock & Poise Immunity", &g_ui.antiStaggerLock, "Poise", "AntiStaggerLock",
            "Diminishes consecutive staggers and grants a temporary poise recovery window after N chained staggers.");
        SliderI("Player Max Stagger Chain", &g_ui.playerMaxStaggerChain, "Poise", "PlayerMaxStaggerChain", 1, 6,
            "Consecutive staggers before the player gains poise recovery immunity.");
        SliderF("Player Poise Immunity", &g_ui.playerPoiseImmunitySec, "Poise", "PlayerPoiseImmunitySec", 0.5f, 8.0f, "%.1f s",
            "Stagger immunity duration after hitting the player chain limit.");
        SliderI("NPC Max Stagger Chain", &g_ui.npcMaxStaggerChain, "Poise", "NpcMaxStaggerChain", 1, 6,
            "Consecutive staggers before standard NPCs gain poise recovery immunity.");
        SliderF("NPC Poise Immunity", &g_ui.npcPoiseImmunitySec, "Poise", "NpcPoiseImmunitySec", 0.5f, 8.0f, "%.1f s",
            "Stagger immunity duration after hitting the NPC chain limit.");
        SliderI("Boss Max Stagger Chain", &g_ui.bossMaxStaggerChain, "Poise", "BossMaxStaggerChain", 1, 6,
            "Consecutive staggers before massive creatures and bosses gain poise recovery immunity.");
        SliderF("Boss Poise Immunity", &g_ui.bossPoiseImmunitySec, "Poise", "BossPoiseImmunitySec", 0.5f, 8.0f, "%.1f s",
            "Stagger immunity duration after hitting the boss chain limit.");

        Toggle("Stagger-Break Radial Crowd Shove", &g_ui.staggerBreakCrowdShove, "Poise", "StaggerBreakCrowdShove",
            "Opt-in non-ragdoll shove pushing nearby hostiles back when player poise recovery triggers (zero Health invulnerability frames).");
        SliderF("Crowd Shove Radius", &g_ui.crowdShoveRadius, "Poise", "CrowdShoveRadius", 100.0f, 360.0f, "%.0f u",
            "Radius around the player checked with 360-degree line of sight.");
        SliderF("Crowd Shove Speed", &g_ui.crowdShoveSpeedMps, "Poise", "CrowdShoveSpeedMps", 2.0f, 8.0f, "%.1f m/s",
            "Horizontal Havok push velocity applied to non-immune hostiles.");
    }

    void DrawHudSection()
    {
        if (!FUCK::CollapsingHeader("TrueHUD Integration")) {
            return;
        }

        FUCK::TextColored(COL_STEEL, "TrueHUD Special Bar: %s", Bridges::TrueHudBarStateLabel());

        const char* barModes[] = { "Off", "Auto (Yield To Poise Mods)", "Force Claim" };
        int barMode = std::clamp(g_ui.trueHudPoiseBar, 0, 2);
        if (FUCK::Combo("Poise Special Bar Mode", &barMode, barModes, static_cast<int>(std::size(barModes)))) {
            g_ui.trueHudPoiseBar = barMode;
            Settings::SaveSetting("HUD", "TrueHudPoiseBar", static_cast<float>(barMode));
        }
        FUCK::SetTooltip("Auto yields the Special Bar when Chocolate Poise or another poise plugin owns it (restart required for ownership changes).");

        Toggle("Flash Stamina Bar On 0-SP Break", &g_ui.trueHudFlashOnBreak, "HUD", "TrueHudFlashOnBreak",
            "Flashes the TrueHUD Stamina meter on Guard-Break and Frost-Break even when another mod owns the Special Bar.");
    }

    class SettingsPage : public FUCK::ITool
    {
    public:
        const char* Name() const override
        {
            return "Stamina Overhaul";
        }

        const char* Group() const override
        {
            return "Calibre";
        }

        void OnOpen() override
        {
            g_settingsDirty.store(true, std::memory_order_release);
            g_lastMirrorMs.store(Util::NowMs(), std::memory_order_release);
            QueueMainThreadGlobalMirror();
        }

        void Draw() override
        {
            if (g_settingsDirty.exchange(false, std::memory_order_acquire)) {
                SyncFromSettings();
            }

            const std::uint64_t nowMs = Util::NowMs();
            if (nowMs - g_lastMirrorMs.load(std::memory_order_acquire) >= GLOBAL_MIRROR_INTERVAL_MS) {
                g_lastMirrorMs.store(nowMs, std::memory_order_release);
                QueueMainThreadGlobalMirror();
            }

            DrawGeneralSection();

            const bool inactive = !Settings::IsActiveForUI();
            FUCK::BeginDisabled(inactive);
            DrawCommitmentsSection();
            DrawAimSwaySection();
            DrawRecoverySection();
            DrawBlockingSection();
            DrawComposureSection();
            DrawPoiseSection();
            DrawHudSection();
            FUCK::EndDisabled();

            FUCK::SeparatorText("Maintenance");
            if (FUCK::Button("Reset All Settings To Defaults")) {
                Settings::ResetToDefaults();
                QueueMainThreadGlobalWrite(Settings::Snapshot().enabled);
                SyncFromSettings();
            }
        }
    };

    SettingsPage g_settingsPage;
}

namespace Menu
{
    void Register()
    {
        if (!FUCK::Connect(SKSE::GetPluginName().data())) {
            logger::info("Menu: FLICK not connected; continuing in INI-only mode.");
            return;
        }
        FlickCompat::CacheVersion();
        SyncFromSettings();
        FUCK::RegisterTool(&g_settingsPage);
        logger::info("Menu: registered Stamina Overhaul page under Calibre FLICK group (API v{}).",
            FlickCompat::ApiVersion());
    }

    void MarkSettingsDirty() noexcept
    {
        g_settingsDirty.store(true, std::memory_order_release);
    }
}
