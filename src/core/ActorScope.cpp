#include "PCH.h"
#include "ActorScope.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr RE::FormID KW_ACTOR_TYPE_NPC = 0x00013794;
    constexpr RE::FormID KW_ACTOR_TYPE_DWARVEN = 0x0001397A;
    constexpr RE::FormID KW_ACTOR_TYPE_DRAGON = 0x00035D59;
    constexpr RE::FormID KW_ACTOR_TYPE_GIANT = 0x0010E984;
    constexpr RE::FormID KW_ACTOR_TYPE_GHOST = 0x000D205E;
    constexpr RE::FormID KW_IMMUNE_PARALYSIS = 0x000F23C5;
    constexpr RE::FormID KW_WEAP_TYPE_WARHAMMER = 0x0006D930;
    constexpr RE::FormID KW_MAGIC_DAMAGE_FROST = 0x0001CEAE;
    constexpr RE::FormID RACE_MAMMOTH = 0x000131FF;
    constexpr RE::FormID WEAP_UNARMED = 0x000001F4;

    constexpr std::size_t MAX_INVENTORY_STEPS = 1024u;
    constexpr std::size_t MAX_SEEN_ARMORS = 32u;

    struct CachedForms
    {
        RE::BGSKeyword* actorTypeNpc{ nullptr };
        RE::BGSKeyword* actorTypeDwarven{ nullptr };
        RE::BGSKeyword* actorTypeDragon{ nullptr };
        RE::BGSKeyword* actorTypeGiant{ nullptr };
        RE::BGSKeyword* actorTypeGhost{ nullptr };
        RE::BGSKeyword* immuneParalysis{ nullptr };
        RE::BGSKeyword* weapTypeWarhammer{ nullptr };
        RE::BGSKeyword* magicDamageFrost{ nullptr };
        RE::TESRace* mammothRace{ nullptr };
        RE::TESObjectWEAP* unarmedWeapon{ nullptr };
    };

    CachedForms g_forms{};

    template <class T>
    [[nodiscard]] T* ResolveSkyrimForm(RE::FormID a_formID, const char* a_label)
    {
        auto* form = RE::TESForm::LookupByID<T>(a_formID);
        if (!form) {
            logger::warn("ActorScope: failed to resolve {} (0x{:08X}).", a_label, a_formID);
        }
        return form;
    }

    [[nodiscard]] bool HasRacePositiveStaminaRegen(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return false;
        }
        const auto* race = a_actor->GetRace();
        if (!race) {
            return true;
        }
        return race->data.staminaRegen > 0.0f;
    }
}

namespace ActorScope
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.actorTypeNpc = ResolveSkyrimForm<RE::BGSKeyword>(KW_ACTOR_TYPE_NPC, "ActorTypeNPC");
        g_forms.actorTypeDwarven = ResolveSkyrimForm<RE::BGSKeyword>(KW_ACTOR_TYPE_DWARVEN, "ActorTypeDwarven");
        g_forms.actorTypeDragon = ResolveSkyrimForm<RE::BGSKeyword>(KW_ACTOR_TYPE_DRAGON, "ActorTypeDragon");
        g_forms.actorTypeGiant = ResolveSkyrimForm<RE::BGSKeyword>(KW_ACTOR_TYPE_GIANT, "ActorTypeGiant");
        g_forms.actorTypeGhost = ResolveSkyrimForm<RE::BGSKeyword>(KW_ACTOR_TYPE_GHOST, "ActorTypeGhost");
        g_forms.immuneParalysis = ResolveSkyrimForm<RE::BGSKeyword>(KW_IMMUNE_PARALYSIS, "ImmuneParalysis");
        g_forms.weapTypeWarhammer = ResolveSkyrimForm<RE::BGSKeyword>(KW_WEAP_TYPE_WARHAMMER, "WeapTypeWarhammer");
        g_forms.magicDamageFrost = ResolveSkyrimForm<RE::BGSKeyword>(KW_MAGIC_DAMAGE_FROST, "MagicDamageFrost");
        g_forms.mammothRace = ResolveSkyrimForm<RE::TESRace>(RACE_MAMMOTH, "MammothRace");
        g_forms.unarmedWeapon = ResolveSkyrimForm<RE::TESObjectWEAP>(WEAP_UNARMED, "Unarmed");

        logger::info(
            "ActorScope: cached forms (NPC={}, Dwarven={}, Dragon={}, Ghost={}, Frost={}, Unarmed={}).",
            g_forms.actorTypeNpc != nullptr,
            g_forms.actorTypeDwarven != nullptr,
            g_forms.actorTypeDragon != nullptr,
            g_forms.actorTypeGhost != nullptr,
            g_forms.magicDamageFrost != nullptr,
            g_forms.unarmedWeapon != nullptr);
    }

    bool IsActionTaxEligible(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor || a_actor->IsDead()) {
            return false;
        }
        if (Util::GetActorValueMaxSafe(a_actor, RE::ActorValue::kStamina) <= 0.0f) {
            return false;
        }
        if (a_actor->IsPlayerRef()) {
            return true;
        }
        if (g_forms.actorTypeNpc && !a_actor->HasKeyword(g_forms.actorTypeNpc)) {
            return false;
        }
        if ((g_forms.actorTypeDwarven && a_actor->HasKeyword(g_forms.actorTypeDwarven)) ||
            (g_forms.actorTypeGhost && a_actor->HasKeyword(g_forms.actorTypeGhost))) {
            return false;
        }
        return HasRacePositiveStaminaRegen(a_actor);
    }

    bool IsMassiveCreature(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor || a_actor->IsPlayerRef()) {
            return false;
        }
        if ((g_forms.actorTypeDragon && a_actor->HasKeyword(g_forms.actorTypeDragon)) ||
            (g_forms.actorTypeGiant && a_actor->HasKeyword(g_forms.actorTypeGiant))) {
            return true;
        }
        if (g_forms.mammothRace && a_actor->GetRace() == g_forms.mammothRace) {
            return true;
        }
        if (const auto* race = a_actor->GetRace()) {
            // RACE_SIZE is a sequential enum (0..3), not bitflags, so compare explicitly via get() (CommonLibSSE-NG/include/RE/T/TESRace.h:35-41).
            const auto size = race->data.raceSize.get();
            if ((size == RE::RACE_SIZE::kLarge || size == RE::RACE_SIZE::kExtraLarge) &&
                race->data.baseMass >= 4.0f) {
                return true;
            }
        }
        return false;
    }

    bool IsBossTier(const RE::Actor* a_actor) noexcept
    {
        if (IsMassiveCreature(a_actor)) {
            return true;
        }
        if (!a_actor || a_actor->IsPlayerRef()) {
            return false;
        }
        if (const auto* base = a_actor->GetActorBase()) {
            if (base->IsUnique() && a_actor->GetLevel() >= 30u) {
                return true;
            }
        }
        return false;
    }

    bool IsFrostBreakEligible(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor || a_actor->IsDead()) {
            return false;
        }
        if (Util::GetActorValueMaxSafe(a_actor, RE::ActorValue::kStamina) <= 0.0f) {
            return false;
        }
        if ((g_forms.actorTypeDwarven && a_actor->HasKeyword(g_forms.actorTypeDwarven)) ||
            (g_forms.actorTypeGhost && a_actor->HasKeyword(g_forms.actorTypeGhost))) {
            return false;
        }
        if (IsMassiveCreature(a_actor)) {
            return false;
        }
        if (Util::GetActorValueSafe(a_actor, RE::ActorValue::kResistFrost) >= 100.0f) {
            return false;
        }
        return true;
    }

    bool IsPushImmune(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return true;
        }
        if (g_forms.mammothRace && a_actor->GetRace() == g_forms.mammothRace) {
            return true;
        }
        return (g_forms.actorTypeDragon && a_actor->HasKeyword(g_forms.actorTypeDragon)) ||
               (g_forms.actorTypeGiant && a_actor->HasKeyword(g_forms.actorTypeGiant)) ||
               (g_forms.actorTypeDwarven && a_actor->HasKeyword(g_forms.actorTypeDwarven)) ||
               (g_forms.immuneParalysis && a_actor->HasKeyword(g_forms.immuneParalysis));
    }

    bool IsPlayerAllyOrSummon(const RE::Actor* a_actor) noexcept
    {
        // Mirrors TrueHUD teammate and commanded-summon filtering (ersh1/TrueHUD/src/Utils.cpp:69-85).
        if (!a_actor) {
            return false;
        }
        if (a_actor->IsPlayerTeammate()) {
            return true;
        }
        if (a_actor->IsCommandedActor()) {
            const auto commander = a_actor->GetCommandingActor();
            if (commander && (commander->IsPlayerRef() || commander->IsPlayerTeammate())) {
                return true;
            }
        }
        return false;
    }

    bool IsUnarmedWeapon(const RE::TESObjectWEAP* a_weapon) noexcept
    {
        if (!a_weapon) {
            return false;
        }
        if (g_forms.unarmedWeapon && a_weapon == g_forms.unarmedWeapon) {
            return true;
        }
        return a_weapon->GetFormID() == WEAP_UNARMED || a_weapon->IsHandToHandMelee();
    }

    bool IsWarhammerWeapon(const RE::TESObjectWEAP* a_weapon) noexcept
    {
        if (!a_weapon) {
            return false;
        }
        return g_forms.weapTypeWarhammer && a_weapon->HasKeyword(g_forms.weapTypeWarhammer);
    }

    bool HasFrostDamageKeyword(const RE::EffectSetting* a_effect) noexcept
    {
        if (!a_effect) {
            return false;
        }
        if (a_effect->data.resistVariable == RE::ActorValue::kResistFrost) {
            return true;
        }
        return g_forms.magicDamageFrost && a_effect->HasKeyword(g_forms.magicDamageFrost);
    }

    RE::TESObjectARMO* GetEquippedShield(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return nullptr;
        }
        if (const auto& biped = a_actor->GetActorRuntimeData().biped) {
            if (auto* shieldObj = biped->GetShieldObject(); shieldObj && shieldObj->item) {
                if (auto* armor = shieldObj->item->As<RE::TESObjectARMO>(); armor && armor->IsShield()) {
                    return armor;
                }
            }
            if (auto* slotItem = biped->objects[RE::BIPED_OBJECTS::kShield].item) {
                if (auto* armor = slotItem->As<RE::TESObjectARMO>(); armor && armor->IsShield()) {
                    return armor;
                }
            }
        }
        if (auto* leftForm = a_actor->GetEquippedObject(true)) {
            if (auto* armor = leftForm->As<RE::TESObjectARMO>(); armor && armor->IsShield()) {
                return armor;
            }
        }
        return nullptr;
    }

    bool IsHoldingTorch(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return false;
        }
        if (auto* leftForm = a_actor->GetEquippedObject(true)) {
            if (auto* light = leftForm->As<RE::TESObjectLIGH>(); light && light->CanBeCarried()) {
                return true;
            }
        }
        return false;
    }

    GuardTier ClassifyGuardTier(const RE::Actor* a_defender, bool a_blockWithWeapon) noexcept
    {
        if (!a_defender) {
            return GuardTier::kNone;
        }
        if (!a_blockWithWeapon) {
            if (auto* shield = GetEquippedShield(a_defender)) {
                return shield->IsHeavyArmor() ? GuardTier::kHeavyShield : GuardTier::kLightShield;
            }
        }
        if (IsHoldingTorch(a_defender)) {
            return GuardTier::kTorch;
        }
        if (auto* rightForm = a_defender->GetEquippedObject(false)) {
            if (auto* weapon = rightForm->As<RE::TESObjectWEAP>()) {
                if (weapon->IsTwoHandedSword() || weapon->IsTwoHandedAxe()) {
                    return GuardTier::kTwoHandWeapon;
                }
            }
        }
        return GuardTier::kOneHandWeapon;
    }

    WeaponPostureClass ClassifyWeaponPosture(const RE::TESObjectWEAP* a_weapon) noexcept
    {
        // Null HitData::weapon marks shield bashes or weaponless hits rather than WEAP 0x1F4 unarmed strikes.
        if (!a_weapon) {
            return WeaponPostureClass::kStandard;
        }
        if (IsUnarmedWeapon(a_weapon)) {
            return WeaponPostureClass::kUnarmed;
        }
        if (a_weapon->IsOneHandedMace() || IsWarhammerWeapon(a_weapon)) {
            return WeaponPostureClass::kBlunt;
        }
        if (a_weapon->IsOneHandedAxe() || a_weapon->IsTwoHandedAxe()) {
            return WeaponPostureClass::kAxe;
        }
        return WeaponPostureClass::kStandard;
    }

    float ComputeArmorConditioningMult(RE::Actor* a_actor, float a_weightFactor, float a_floor) noexcept
    {
        if (!a_actor || a_weightFactor <= 0.0f) {
            return 1.0f;
        }

        const bool hasArmorWeightPerks = a_actor->HasPerkEntries(RE::BGSEntryPoint::ENTRY_POINT::kModArmorWeight);

        float totalEffectiveWeight = 0.0f;
        float heavyWeight = 0.0f;
        float lightWeight = 0.0f;

        std::array<const RE::TESObjectARMO*, MAX_SEEN_ARMORS> seen{};
        std::size_t seenCount = 0;

        auto accumulateArmor = [&](RE::TESObjectARMO* a_armor) {
            if (!a_armor || a_armor->IsClothing()) {
                return;
            }
            for (std::size_t i = 0; i < seenCount; ++i) {
                if (seen[i] == a_armor) {
                    return;
                }
            }
            if (seenCount < seen.size()) {
                seen[seenCount++] = a_armor;
            }

            float pieceWeight = std::max(0.0f, a_armor->weight);
            if (pieceWeight <= 0.0f) {
                return;
            }
            if (hasArmorWeightPerks) {
                // Evaluates Conditioning, Unhindered, Adamant ArmorMastery, and Steed Stone without hardcoded perk FormIDs (CommonLibSSE-NG/include/RE/B/BGSEntryPoint.h:47,154).
                RE::BGSEntryPoint::HandleEntryPoint(
                    RE::BGSEntryPoint::ENTRY_POINT::kModArmorWeight,
                    a_actor,
                    a_armor,
                    &pieceWeight);
            }
            pieceWeight = std::max(0.0f, pieceWeight);
            totalEffectiveWeight += pieceWeight;
            if (a_armor->IsHeavyArmor()) {
                heavyWeight += pieceWeight;
            } else if (a_armor->IsLightArmor()) {
                lightWeight += pieceWeight;
            }
        };

        // Walk BipedAnim fixed array first for zero-allocation O(1) worn armor inspection (CommonLibSSE-NG/include/RE/B/BipedAnim.h:47).
        if (const auto& biped = a_actor->GetActorRuntimeData().biped) {
            for (std::size_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal; ++slot) {
                if (auto* item = biped->objects[slot].item) {
                    if (auto* armor = item->As<RE::TESObjectARMO>()) {
                        accumulateArmor(armor);
                    }
                }
            }
        } else if (auto* changes = a_actor->GetInventoryChanges(); changes && changes->entryList) {
            std::size_t steps = 0;
            for (auto* entry : *changes->entryList) {
                if (++steps > MAX_INVENTORY_STEPS) {
                    break;
                }
                if (!entry || !entry->object || !entry->IsWorn()) {
                    continue;
                }
                if (auto* armor = entry->object->As<RE::TESObjectARMO>()) {
                    accumulateArmor(armor);
                }
            }
        }

        if (totalEffectiveWeight <= 0.0f) {
            return 1.0f;
        }

        const RE::ActorValue dominantSkillAv =
            heavyWeight >= lightWeight ? RE::ActorValue::kHeavyArmor : RE::ActorValue::kLightArmor;
        const float skill = std::clamp(Util::GetActorValueSafe(a_actor, dominantSkillAv), 0.0f, 100.0f);
        const float raw = 1.0f - a_weightFactor * totalEffectiveWeight * (1.0f - 0.50f * (skill / 100.0f));
        return std::clamp(raw, a_floor, 1.0f);
    }

    float ComputeNormalSwingCost(const RE::TESObjectWEAP* a_weapon) noexcept
    {
        const auto tuning = Settings::Snapshot();
        if (!a_weapon || IsUnarmedWeapon(a_weapon)) {
            return tuning.unarmedSwingCost;
        }
        const float weight = std::max(0.0f, a_weapon->weight);
        if (a_weapon->IsTwoHandedSword() || a_weapon->IsTwoHandedAxe()) {
            const float raw = (tuning.twoHandSwingBase + tuning.swingWeightMult * weight) * tuning.twoHandSwingMult;
            return std::clamp(raw, tuning.twoHandSwingMin, tuning.twoHandSwingMax);
        }
        const float raw = tuning.oneHandSwingBase + tuning.swingWeightMult * weight;
        return std::clamp(raw, tuning.oneHandSwingMin, tuning.oneHandSwingMax);
    }
}
