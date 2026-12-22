#include "PCH.h"
#include "SettingsInternal.h"

#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

#include "IniText.h"
#include "logger.h"

namespace
{
    using IniText::StripComment;
    using IniText::ToLower;
    using IniText::Trim;

    struct DefaultEntry
    {
        const char* section;
        const char* key;
        float value;
    };

    // Canonical defaults across all eight INI sections so ResetToDefaults restores every key in deterministic order.
    constexpr DefaultEntry kDefaults[] = {
        { "General", "Enabled", 1.0f },
        { "General", "ForceOnLoad", 0.0f },
        { "Commitments", "NormalSwingStamina", 1.0f },
        { "Commitments", "UnarmedSwingCost", 4.0f },
        { "Commitments", "OneHandSwingBase", 3.0f },
        { "Commitments", "TwoHandSwingBase", 3.5f },
        { "Commitments", "SwingWeightMult", 0.25f },
        { "Commitments", "TwoHandSwingMult", 1.15f },
        { "Commitments", "OneHandSwingMin", 3.5f },
        { "Commitments", "OneHandSwingMax", 10.0f },
        { "Commitments", "TwoHandSwingMin", 7.5f },
        { "Commitments", "TwoHandSwingMax", 13.5f },
        { "Commitments", "JumpStamina", 1.0f },
        { "Commitments", "JumpStaminaCost", 6.0f },
        { "Commitments", "MountedJumpPlayerCost", 0.0f },
        { "Commitments", "BlockJumpAtZeroStamina", 0.0f },
        { "Commitments", "RangedStamina", 1.0f },
        { "Commitments", "BowFireCost", 4.0f },
        { "Commitments", "BowHoldGraceSec", 2.0f },
        { "Commitments", "BowOverHoldDrainPerSec", 6.0f },
        { "Commitments", "CrossbowFireCost", 8.0f },
        { "Commitments", "ShortBreathPowerAttacks", 1.0f },
        { "Commitments", "ShortBreathMinStamina", 10.0f },
        { "Commitments", "ShortBreathMinRatio", 0.25f },
        { "Commitments", "ShortBreathExtraDelaySec", 0.75f },
        { "AimSway", "AimSway", 1.0f },
        { "AimSway", "AimSwayMaxDegrees", 1.75f },
        { "AimSway", "AimSwayMinSkillMult", 0.15f },
        { "AimSway", "AimSwayBaseFreqHz", 0.55f },
        { "AimSway", "AimSwayExhaustedMult", 2.25f },
        { "AimSway", "AimSwayExhaustedFreqMult", 1.80f },
        { "AimSway", "AimSwayDrawUnsettledMult", 1.25f },
        { "AimSway", "AimSwayCrossbowMult", 0.40f },
        { "AimSway", "AimSwaySneakMult", 0.70f },
        { "AimSway", "AimSwayZoomMult", 0.60f },
        { "Recovery", "ActionRegenPause", 1.0f },
        { "Recovery", "NeutralCombatRegenMult", 2.25f },
        { "Recovery", "PauseMagickaRegenOnStagger", 1.0f },
        { "Recovery", "ArmorConditioning", 1.0f },
        { "Recovery", "ArmorWeightRegenFactor", 0.0035f },
        { "Recovery", "ArmorConditioningFloor", 0.80f },
        { "Blocking", "ShieldBlockRedirection", 1.0f },
        { "Blocking", "HeavyShieldStabilityMult", 0.85f },
        { "Blocking", "LightShieldStabilityMult", 0.95f },
        { "Blocking", "WeaponParrySplit", 1.0f },
        { "Blocking", "TwoHandChipRedirectShare", 0.50f },
        { "Blocking", "OneHandChipRedirectShare", 0.25f },
        { "Blocking", "TorchChipRedirectShare", 0.15f },
        { "Blocking", "TwoHandParryDrainMult", 0.95f },
        { "Blocking", "OneHandParryDrainMult", 1.15f },
        { "Blocking", "TorchParryDrainMult", 1.35f },
        { "Blocking", "ComposedBlockMitigation", 1.0f },
        { "Blocking", "ComposedShieldMitigationMult", 0.50f },
        { "Blocking", "ComposedWeaponMitigationMult", 0.75f },
        { "Blocking", "ComposedShieldRecoil", 1.0f },
        { "Blocking", "PostureWeaponMultipliers", 1.0f },
        { "Blocking", "BluntBlockStaminaMult", 1.35f },
        { "Blocking", "UnarmedBlockStaminaMult", 1.30f },
        { "Blocking", "AxeBlockStaminaMult", 1.15f },
        { "Blocking", "PowerAttackBlockStaminaMult", 1.25f },
        { "Blocking", "FrostBlockStaminaMult", 1.35f },
        { "Blocking", "WardPostureDefense", 1.0f },
        { "Blocking", "WardStaggerReductionMin", 0.35f },
        { "Blocking", "WardStaggerReductionMax", 0.60f },
        { "Composure", "ComposureMode", 1.0f },
        { "Composure", "ExhaustedThresholdPct", 20.0f },
        { "Composure", "ExhaustedDamageMult", 0.80f },
        { "Composure", "ExhaustedBlockDrainMult", 1.25f },
        { "Composure", "ExhaustedIncomingStaggerMult", 1.25f },
        { "Composure", "ExhaustedSpellStrain", 1.0f },
        { "Composure", "ExhaustedSpellCostMult", 1.15f },
        { "Composure", "CalibrePunishWindows", 1.0f },
        { "Composure", "BreakStaggerCooldownSec", 8.0f },
        { "Composure", "BreakPunishWindowSec", 2.5f },
        { "Composure", "BreakBonusCritChancePct", 25.0f },
        { "Composure", "WindUpBonusCritChancePct", 15.0f },
        { "Composure", "WindUpBonusStaggerMult", 1.35f },
        { "Poise", "AntiStaggerLock", 1.0f },
        { "Poise", "PlayerMaxStaggerChain", 3.0f },
        { "Poise", "PlayerChainResetSec", 4.0f },
        { "Poise", "PlayerPoiseImmunitySec", 2.5f },
        { "Poise", "PlayerPoiseCooldownSec", 5.0f },
        { "Poise", "PlayerStep2StaggerMult", 0.60f },
        { "Poise", "PlayerStep3StaggerMult", 0.30f },
        { "Poise", "NpcMaxStaggerChain", 3.0f },
        { "Poise", "NpcChainResetSec", 3.5f },
        { "Poise", "NpcPoiseImmunitySec", 2.0f },
        { "Poise", "NpcPoiseCooldownSec", 6.0f },
        { "Poise", "NpcStep2StaggerMult", 0.65f },
        { "Poise", "NpcStep3StaggerMult", 0.35f },
        { "Poise", "BossMaxStaggerChain", 2.0f },
        { "Poise", "BossChainResetSec", 4.5f },
        { "Poise", "BossPoiseImmunitySec", 3.5f },
        { "Poise", "BossPoiseCooldownSec", 5.0f },
        { "Poise", "BossStep2StaggerMult", 0.45f },
        { "Poise", "StaggerBreakCrowdShove", 0.0f },
        { "Poise", "CrowdShoveRadius", 220.0f },
        { "Poise", "CrowdShoveSpeedMps", 4.5f },
        { "Poise", "CrowdShoveCooldownSec", 12.0f },
        { "HUD", "TrueHudPoiseBar", 1.0f },
        { "HUD", "TrueHudFlashOnBreak", 1.0f },
    };

    // Updates an existing key in place while preserving user comments, or appends at the end of the target section when missing.
    void ApplyKeyToLines(
        std::vector<std::string>& a_lines,
        std::string_view a_section,
        std::string_view a_key,
        const std::string& a_formatted)
    {
        const auto wantedSection = ToLower(std::string(a_section));
        const auto wantedKey = ToLower(std::string(a_key));

        std::string section;
        bool written = false;
        std::size_t sectionEnd = 0;
        bool sawSection = false;

        for (std::size_t i = 0; i < a_lines.size() && !written; ++i) {
            const auto bare = StripComment(a_lines[i]);
            if (!bare.empty() && bare.front() == '[' && bare.back() == ']') {
                section = ToLower(Trim(bare.substr(1, bare.size() - 2)));
                if (section == wantedSection) {
                    sawSection = true;
                    sectionEnd = i + 1;
                }
                continue;
            }
            if (section != wantedSection) {
                continue;
            }
            sectionEnd = i + 1;

            const auto eq = bare.find('=');
            if (eq != std::string::npos && ToLower(Trim(bare.substr(0, eq))) == wantedKey) {
                a_lines[i] = a_formatted;
                written = true;
            }
        }

        if (!written) {
            if (sawSection) {
                a_lines.insert(a_lines.begin() + static_cast<std::ptrdiff_t>(sectionEnd), a_formatted);
            } else {
                if (!a_lines.empty()) {
                    a_lines.emplace_back();
                }
                a_lines.push_back(std::format("[{}]", a_section));
                a_lines.push_back(a_formatted);
            }
        }
    }

    // Strips trailing carriage returns on read so text updates never double CRLF line endings when flushed back out.
    [[nodiscard]] std::vector<std::string> ReadIniLinesLocked()
    {
        std::vector<std::string> lines;
        std::ifstream in(Settings::Detail::INI_PATH);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            lines.push_back(std::move(line));
        }
        return lines;
    }

    [[nodiscard]] bool FlushIniLinesLocked(const std::vector<std::string>& a_lines)
    {
        std::ofstream out(Settings::Detail::INI_PATH, std::ios::trunc);
        if (!out.is_open()) {
            return false;
        }
        for (const auto& line : a_lines) {
            out << line << '\n';
        }
        return true;
    }
}

namespace Settings::Detail
{
    std::string MakeKey(std::string_view a_section, std::string_view a_key)
    {
        std::string out;
        out.reserve(a_section.size() + 1 + a_key.size());
        out.append(a_section);
        out.push_back('.');
        out.append(a_key);
        return ToLower(std::move(out));
    }

    bool ParseIniFileLocked(std::unordered_map<std::string, float>& a_outMap)
    {
        std::ifstream in(INI_PATH);
        if (!in.is_open()) {
            return false;
        }

        std::string line;
        std::string section;
        while (std::getline(in, line)) {
            const auto bare = Trim(StripComment(line));
            if (bare.empty()) {
                continue;
            }
            if (bare.front() == '[' && bare.back() == ']') {
                section = ToLower(Trim(bare.substr(1, bare.size() - 2)));
                continue;
            }
            if (section.empty()) {
                continue;
            }

            const auto eq = bare.find('=');
            if (eq == std::string::npos) {
                continue;
            }

            const auto key = ToLower(Trim(bare.substr(0, eq)));
            const auto text = Trim(bare.substr(eq + 1));
            try {
                a_outMap[MakeKey(section, key)] = std::stof(text);
            } catch (const std::exception&) {
                logger::warn("Settings: {} is not a number, ignoring [{}] {} in {}.", text, section, key, INI_PATH);
            }
        }
        return true;
    }

    void WriteKeyLocked(std::string_view a_section, std::string_view a_key, const std::string& a_formatted)
    {
        auto lines = ReadIniLinesLocked();
        ApplyKeyToLines(lines, a_section, a_key, a_formatted);
        if (!FlushIniLinesLocked(lines)) {
            logger::error("Settings: could not write [{}] {} to {}.", a_section, a_key, INI_PATH);
            return;
        }
        logger::info("Settings: saved [{}] {} to {}.", a_section, a_formatted, INI_PATH);
    }

    std::size_t ApplyDefaultsLocked(std::unordered_map<std::string, float>& a_outMap)
    {
        a_outMap.clear();
        auto lines = ReadIniLinesLocked();
        for (const auto& entry : kDefaults) {
            a_outMap[MakeKey(entry.section, entry.key)] = entry.value;
            ApplyKeyToLines(lines, entry.section, entry.key, std::format("{} = {}", entry.key, entry.value));
        }
        if (!FlushIniLinesLocked(lines)) {
            logger::error("Settings: failed to flush default settings to {}.", INI_PATH);
        }
        return std::size(kDefaults);
    }
}
