#pragma once

#include <cstdint>

namespace ActorScope
{
    enum class GuardTier : std::uint8_t
    {
        kNone = 0,
        kHeavyShield,
        kLightShield,
        kTwoHandWeapon,
        kOneHandWeapon,
        kTorch
    };

    enum class WeaponPostureClass : std::uint8_t
    {
        kStandard = 0,
        kBlunt,
        kUnarmed,
        kAxe
    };

    // Resolves core Skyrim.esm keywords, races, and Unarmed weapon once on SKSE kDataLoaded.
    void LoadForms();

    // True for the player or ActorTypeNPC actors with positive max Stamina, positive base staminaRegen, and neither Dwarven nor Ghost keywords.
    [[nodiscard]] bool IsActionTaxEligible(const RE::Actor* a_actor) noexcept;

    // True for massive creatures (Dragon, Giant, Mammoth, or Large/ExtraLarge race with baseMass >= 4.0f) exempt from Frost-Break and Wind-Up Interrupts.
    [[nodiscard]] bool IsMassiveCreature(const RE::Actor* a_actor) noexcept;

    // True for actors using the Boss poise chain tier (massive creatures plus unique Lv 30+ bosses).
    [[nodiscard]] bool IsBossTier(const RE::Actor* a_actor) noexcept;

    // True when an actor can suffer 0-SP Frost-Break (excludes Massive/Dragon, Dwarven, Ghost, 100% Frost Resist, and maxSP <= 0).
    [[nodiscard]] bool IsFrostBreakEligible(const RE::Actor* a_actor) noexcept;

    // True when an actor is immune to CrowdShove (Mammoth, Dragon, Giant, Dwarven, ImmuneParalysis).
    [[nodiscard]] bool IsPushImmune(const RE::Actor* a_actor) noexcept;

    // True for followers or player-commanded summons so CrowdShove never pushes allies.
    [[nodiscard]] bool IsPlayerAllyOrSummon(const RE::Actor* a_actor) noexcept;

    [[nodiscard]] bool IsUnarmedWeapon(const RE::TESObjectWEAP* a_weapon) noexcept;
    [[nodiscard]] bool IsWarhammerWeapon(const RE::TESObjectWEAP* a_weapon) noexcept;
    [[nodiscard]] bool HasFrostDamageKeyword(const RE::EffectSetting* a_effect) noexcept;

    [[nodiscard]] RE::TESObjectARMO* GetEquippedShield(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsHoldingTorch(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] GuardTier ClassifyGuardTier(const RE::Actor* a_defender, bool a_blockWithWeapon) noexcept;
    [[nodiscard]] WeaponPostureClass ClassifyWeaponPosture(const RE::TESObjectWEAP* a_weapon) noexcept;

    // Evaluates EP 32 (kModArmorWeight) mitigated worn armor weight and Light/Heavy skill into [floor, 1.0f] without heap allocations.
    [[nodiscard]] float ComputeArmorConditioningMult(RE::Actor* a_actor, float a_weightFactor, float a_floor) noexcept;

    // Computes normal swing discrete Stamina cost for unarmed, 1H, or 2H melee weapons.
    [[nodiscard]] float ComputeNormalSwingCost(const RE::TESObjectWEAP* a_weapon) noexcept;
}
