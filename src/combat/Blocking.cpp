#include "PCH.h"
#include "Blocking.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "Actions.h"
#include "ActorScope.h"
#include "ApiInternal.h"
#include "Composure.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    struct ThreadLocalBlockHitCtx
    {
        bool active{ false };
        bool suppressVanillaBlockCost{ false };
        bool controlRecoil{ false };
        bool allowRecoil{ true };
    };

    thread_local ThreadLocalBlockHitCtx tl_blockCtx{};

    struct ScopedBlockHitCtx
    {
        ThreadLocalBlockHitCtx previous;

        ScopedBlockHitCtx() noexcept : previous(tl_blockCtx)
        {
            tl_blockCtx = {};
        }

        ~ScopedBlockHitCtx() noexcept
        {
            tl_blockCtx = previous;
        }
    };

    struct ScopedForcedBreakClear
    {
        RE::FormID actorID{ 0 };

        ~ScopedForcedBreakClear() noexcept
        {
            if (actorID != 0) {
                Composure::ClearForcedBreak(actorID);
            }
        }
    };

    [[nodiscard]] const char* GuardSubtypeForTier(ActorScope::GuardTier a_tier) noexcept
    {
        switch (a_tier) {
        case ActorScope::GuardTier::kHeavyShield:
        case ActorScope::GuardTier::kLightShield:
            return "Shield";
        case ActorScope::GuardTier::kTorch:
            return "Torch";
        default:
            return "Weapon";
        }
    }

    // H09: wraps HitData::ApplyDamageReduction inside HitData::Populate RELOCATION_ID(42832, 44001) (CommonLibSSE-NG/include/RE/H/HitData.h:48,66).
    // Scales Short-Breath PA/Bash hits, Exhausted outgoing damage, Fresh stagger, and Wind-Up stagger, then tags blocked hits for CalibrePreCrit.
    struct PreDamageReductionHook
    {
        static void thunk(RE::HitData* a_hitData, bool a_disableBlocking)
        {
            if (Settings::IsActive() && a_hitData) {
                const auto tuning = Settings::Snapshot();
                const auto aggressorPtr = a_hitData->aggressor.get();
                const auto targetPtr = a_hitData->target.get();
                auto* aggressor = aggressorPtr.get();
                auto* target = targetPtr.get();

                const bool isPA = a_hitData->flags.any(RE::HitData::Flag::kPowerAttack);
                const bool isBash = a_hitData->flags.any(RE::HitData::Flag::kBash);
                const auto attackKindMask = static_cast<std::uint8_t>(
                    (isPA ? Composure::kAttackKindPower : 0u) |
                    (isBash ? Composure::kAttackKindBash : 0u));

                if (tuning.shortBreathPowerAttacks && aggressor && (isPA || isBash)) {
                    const float paidRatio = Actions::PeekShortBreathRatio(aggressor->GetFormID());
                    if (paidRatio < 0.999f) {
                        // Evaluate bash before power attack so Power Bashes (kPowerAttack | kBash) use the bash scalar.
                        if (isBash) {
                            a_hitData->totalDamage *= (0.25f + 0.75f * paidRatio);
                        } else {
                            a_hitData->totalDamage *= 0.50f * (1.0f + paidRatio);
                        }
                        a_hitData->stagger *= (0.25f + 0.75f * paidRatio);
                        if (isBash && paidRatio < 0.35f) {
                            a_hitData->flags.reset(RE::HitData::Flag::kTimedBash);
                        }
                    }
                }

                const auto attackBand = aggressor
                    ? Composure::EvaluateAttackBand(aggressor, a_hitData->attackData != nullptr, attackKindMask)
                    : kCalibreComposure_Composed;
                if (attackBand == kCalibreComposure_Exhausted) {
                    a_hitData->totalDamage *= tuning.exhaustedDamageMult;
                }

                if (tuning.composureMode >= 2 && attackBand == kCalibreComposure_Fresh) {
                    a_hitData->stagger *= 1.10f;
                }

                if (tuning.calibrePunishWindows && target && !a_disableBlocking &&
                    Composure::DetectWindUp(target) != Composure::WindUpKind::kNone) {
                    a_hitData->stagger *= tuning.windUpBonusStaggerMult;
                }
            }

            func(a_hitData, a_disableBlocking);

            if (Settings::IsActive() && a_hitData && !a_hitData->flags.any(RE::HitData::Flag::kPredictDamage)) {
                if (const auto targetPtr = a_hitData->target.get(); auto* target = targetPtr.get()) {
                    const bool blocked = a_hitData->flags.any(RE::HitData::Flag::kBlocked);
                    const bool blockWithWeapon = a_hitData->flags.any(RE::HitData::Flag::kBlockWithWeapon);
                    Composure::SetThreadLocalHitBlockTag(target->GetFormID(), blocked, blockWithWeapon);
                }
            }
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // H10: wraps the damage-application callee (37633/38586) inside Actor::CombatHit RELOCATION_ID(37673, 38627).
    // Installed at kPostLoad so CalibreCriticalOverhaul (kDataLoaded) runs outermost and finalized post-crit totalDamage redirects into block Stamina.
    struct CombatHitBlockHook
    {
        static void thunk(RE::Actor* a_target, RE::HitData* a_hitData)
        {
            ScopedBlockHitCtx scopedCtx;

            if (!Settings::IsActive() || !a_target || !a_hitData) {
                func(a_target, a_hitData);
                Composure::ClearThreadLocalHitBlockTag();
                return;
            }

            const auto tuning = Settings::Snapshot();
            const auto aggressorPtr = a_hitData->aggressor.get();
            auto* aggressor = aggressorPtr.get();
            const bool isBlocked = a_hitData->flags.any(RE::HitData::Flag::kBlocked);

            if (tuning.calibrePunishWindows && !isBlocked) {
                const auto windUp = Composure::DetectWindUp(a_target);
                if (windUp != Composure::WindUpKind::kNone) {
                    CalibrePostureEvent ev{};
                    ev.apiVersion = CALIBRE_STAMINA_API_VERSION;
                    ev.kind = kCalibrePostureEvent_WindUpInterrupt;
                    ev.target = a_target;
                    ev.aggressor = aggressor;
                    ev.windowDurationSec = 0.0f;
                    ev.magnitude = tuning.windUpBonusStaggerMult;
                    Api::DispatchPostureEvent(ev, Composure::WindUpLabel(windUp));
                }
            }

            ScopedForcedBreakClear breakClearGuard{};
            bool armedBreakStagger = false;

            if (isBlocked && a_hitData->percentBlocked > 0.0f && a_hitData->totalDamage > 0.0f) {
                const bool blockWithWeapon = a_hitData->flags.any(RE::HitData::Flag::kBlockWithWeapon);
                const auto tier = ActorScope::ClassifyGuardTier(a_target, blockWithWeapon);
                const bool isShieldTier =
                    tier == ActorScope::GuardTier::kHeavyShield || tier == ActorScope::GuardTier::kLightShield;
                const bool handled = isShieldTier ? tuning.shieldBlockRedirection : tuning.weaponParrySplit;

                const auto weaponClass = ActorScope::ClassifyWeaponPosture(a_hitData->weapon);
                const bool isPowerAttack = a_hitData->flags.any(RE::HitData::Flag::kPowerAttack);
                const bool isComposed = !Composure::IsExhausted(a_target);

                tl_blockCtx.active = true;
                tl_blockCtx.suppressVanillaBlockCost = handled;
                tl_blockCtx.controlRecoil = tuning.composedShieldRecoil;
                tl_blockCtx.allowRecoil =
                    isShieldTier && isComposed && !isPowerAttack &&
                    weaponClass != ActorScope::WeaponPostureClass::kBlunt &&
                    weaponClass != ActorScope::WeaponPostureClass::kAxe;

                if (handled) {
                    const float dPost = std::max(0.0f, a_hitData->totalDamage);
                    const float dPhys = std::max(dPost, a_hitData->physicalDamage);
                    const float p = std::clamp(a_hitData->percentBlocked, 0.0f, 0.99f);
                    const float blockSkill =
                        std::clamp(Util::GetActorValueSafe(a_target, RE::ActorValue::kBlock), 0.0f, 100.0f) * 0.01f;
                    const float fMit = dPost / std::max(0.15f, 1.0f - p);
                    const float fPosture = 0.50f * (dPhys + fMit);

                    float mAtt = 1.0f;
                    if (tuning.postureWeaponMultipliers) {
                        switch (weaponClass) {
                        case ActorScope::WeaponPostureClass::kBlunt:
                            mAtt *= tuning.bluntBlockStaminaMult;
                            break;
                        case ActorScope::WeaponPostureClass::kUnarmed:
                            mAtt *= tuning.unarmedBlockStaminaMult;
                            break;
                        case ActorScope::WeaponPostureClass::kAxe:
                            mAtt *= tuning.axeBlockStaminaMult;
                            break;
                        default:
                            break;
                        }
                        if (isPowerAttack) {
                            mAtt *= tuning.powerAttackBlockStaminaMult;
                        }
                    }
                    if (!isComposed) {
                        mAtt *= tuning.exhaustedBlockDrainMult;
                    }

                    const float curSp = std::max(0.0f, Util::GetActorValueSafe(a_target, RE::ActorValue::kStamina));
                    float deltaSp = 0.0f;
                    float newTotalDamage = dPost;
                    bool guardBroke = false;

                    if (isShieldTier) {
                        const float mSh = tier == ActorScope::GuardTier::kHeavyShield
                                              ? tuning.heavyShieldStabilityMult
                                              : tuning.lightShieldStabilityMult;
                        deltaSp = fPosture * mSh * (1.0f - 0.35f * p) * (1.0f - 0.30f * blockSkill) * mAtt;
                        if (deltaSp <= 0.0f || curSp >= deltaSp) {
                            (void)Util::DrainStaminaClamped(a_target, deltaSp);
                            newTotalDamage = 0.0f;
                        } else {
                            const float alpha = std::clamp(curSp / deltaSp, 0.0f, 1.0f);
                            (void)Util::DrainStaminaClamped(a_target, curSp);
                            newTotalDamage = fMit * (1.0f - alpha) * (1.0f - 0.5f * p);
                            guardBroke = true;
                        }
                    } else {
                        float rho = tuning.oneHandChipRedirectShare;
                        float mParry = tuning.oneHandParryDrainMult * (1.0f - 0.20f * blockSkill);
                        if (tier == ActorScope::GuardTier::kTwoHandWeapon) {
                            rho = tuning.twoHandChipRedirectShare;
                            mParry = tuning.twoHandParryDrainMult * (1.0f - 0.25f * blockSkill);
                        } else if (tier == ActorScope::GuardTier::kTorch) {
                            rho = tuning.torchChipRedirectShare;
                            mParry = tuning.torchParryDrainMult * (1.0f - 0.15f * blockSkill);
                        }

                        deltaSp = (fPosture * p * 0.75f + dPost * rho) * mParry * mAtt;
                        if (deltaSp <= 0.0f || curSp >= deltaSp) {
                            (void)Util::DrainStaminaClamped(a_target, deltaSp);
                            newTotalDamage = dPost * (1.0f - rho);
                        } else {
                            const float alpha = std::clamp(curSp / deltaSp, 0.0f, 1.0f);
                            (void)Util::DrainStaminaClamped(a_target, curSp);
                            newTotalDamage = dPost * (1.0f - rho * alpha) + fMit * p * 0.5f * (1.0f - alpha);
                            guardBroke = true;
                        }
                    }

                    // Mutates only totalDamage (+0x50), keeping physicalDamage (+0x54) intact for Paths of Empyrean Rebound (InTheBottle/Empyrean/src/hooks/Block.cpp:84, compat).
                    a_hitData->totalDamage = std::max(0.0f, newTotalDamage);
                    Util::EnsureMinStaminaRegenDelay(a_target, Settings::DamagedStaminaRegenDelayGmst());

                    if (guardBroke) {
                        tl_blockCtx.allowRecoil = false;
                        float punishSec = 0.0f;
                        if (Composure::TryArmBreak(
                                a_target,
                                aggressor,
                                kCalibrePostureEvent_GuardBreak,
                                GuardSubtypeForTier(tier),
                                punishSec)) {
                            a_hitData->stagger = std::max(a_hitData->stagger, 0.75f);
                            breakClearGuard.actorID = a_target->GetFormID();
                            armedBreakStagger = true;
                        }
                    }
                }
            }

            func(a_target, a_hitData);
            Composure::ClearThreadLocalHitBlockTag();

            // If vanilla CombatHit never reached Actor::Stagger (for example a blocked arrow breaking guard), fire the single forced break stagger now.
            if (armedBreakStagger && !a_target->IsDead() && Composure::HasPendingForcedBreak(a_target->GetFormID())) {
                a_target->Stagger(0.75f, aggressor);
            }
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // H11: wraps GetBlockCost (25864/26430) inside 37633/38586 so blocks handled by H10 are never double-charged by vanilla fStaminaBlockDmgMult.
    struct VanillaBlockCostSuppressHook
    {
        static float thunk(RE::HitData* a_hitData)
        {
            if (tl_blockCtx.active && tl_blockCtx.suppressVanillaBlockCost) {
                return 0.0f;
            }
            return func(a_hitData);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // H12: wraps Actor::TriggerRecoil (36699/37708) inside 37633/38586; vanilla invokes it on all melee blocked hits, so we filter to Composed Shield light swings.
    struct AttackerBlockRecoilHook
    {
        static void thunk(RE::Actor* a_attacker, bool a_largeRecoil)
        {
            if (tl_blockCtx.active && tl_blockCtx.controlRecoil && !tl_blockCtx.allowRecoil) {
                return;
            }
            func(a_attacker, a_largeRecoil);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // V01: hooks VTABLE_ValueModifierEffect[0] slot 0x20 (CommonLibSSE-NG/include/RE/V/ValueModifierEffect.h:36) for pure Stamina damage spells and poisons.
    struct ValueModStaminaEffectHook
    {
        static void thunk(
            RE::ValueModifierEffect* a_this,
            RE::Actor* a_actor,
            float a_value,
            RE::ActorValue a_actorValue)
        {
            if (!Settings::IsActive() || !a_this || !a_actor ||
                a_actorValue != RE::ActorValue::kStamina || a_value >= 0.0f) {
                func(a_this, a_actor, a_value, a_actorValue);
                return;
            }

            const auto* base = a_this->GetBaseObject();
            if (!base || (!base->IsDetrimental() && !base->IsHostile())) {
                func(a_this, a_actor, a_value, a_actorValue);
                return;
            }

            const auto tuning = Settings::Snapshot();
            const bool isFrost = ActorScope::HasFrostDamageKeyword(base);
            if (isFrost && a_actor->IsBlocking() && tuning.postureWeaponMultipliers && tuning.frostBlockStaminaMult > 1.0f) {
                a_value *= tuning.frostBlockStaminaMult;
            }

            const float prevSp = Util::GetActorValueSafe(a_actor, RE::ActorValue::kStamina);
            func(a_this, a_actor, a_value, a_actorValue);

            if (prevSp > 0.0f &&
                Util::GetActorValueSafe(a_actor, RE::ActorValue::kStamina) <= 0.0f &&
                ActorScope::IsFrostBreakEligible(a_actor)) {
                const auto casterPtr = a_this->GetCasterActor();
                auto* caster = casterPtr.get();
                if (!caster || caster != a_actor) {
                    float punishSec = 0.0f;
                    if (Composure::TryArmBreak(
                            a_actor,
                            caster,
                            kCalibrePostureEvent_FrostBreak,
                            isFrost ? "Frost" : "StaminaMagic",
                            punishSec)) {
                        ScopedForcedBreakClear breakClear{ a_actor->GetFormID() };
                        a_actor->Stagger(0.75f, caster);
                    }
                }
            }
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // V02: hooks VTABLE_DualValueModifierEffect[0] slot 0x20 (CommonLibSSE-NG/include/RE/D/DualValueModifierEffect.h:22).
    // Calls ValueModifierEffect::ModifyActorValue non-virtually so V01 and V02 never double-fire; applies extra Frost block gouge strictly to Stamina so Health damage stays exact.
    struct DualValueModFrostEffectHook
    {
        static void thunk(
            RE::DualValueModifierEffect* a_this,
            RE::Actor* a_actor,
            float a_value,
            RE::ActorValue a_actorValue)
        {
            if (!Settings::IsActive() || !a_this || !a_actor || a_value >= 0.0f) {
                func(a_this, a_actor, a_value, a_actorValue);
                return;
            }

            const auto* base = a_this->GetBaseObject();
            const RE::ActorValue secondaryAv = a_this->GetAdditionalActorValue();
            const bool affectsStamina =
                a_actorValue == RE::ActorValue::kStamina || secondaryAv == RE::ActorValue::kStamina;
            if (!affectsStamina || !base || (!base->IsDetrimental() && !base->IsHostile())) {
                func(a_this, a_actor, a_value, a_actorValue);
                return;
            }

            const auto tuning = Settings::Snapshot();
            const bool isFrost = ActorScope::HasFrostDamageKeyword(base);
            const float prevSp = Util::GetActorValueSafe(a_actor, RE::ActorValue::kStamina);

            func(a_this, a_actor, a_value, a_actorValue);

            if (isFrost && a_actor->IsBlocking() && tuning.postureWeaponMultipliers && tuning.frostBlockStaminaMult > 1.0f) {
                const float baseSpDrain = a_actorValue == RE::ActorValue::kStamina
                                              ? std::abs(a_value)
                                              : std::abs(a_value * a_this->GetSecondaryAVWeight());
                const float extraDrain = baseSpDrain * (tuning.frostBlockStaminaMult - 1.0f);
                if (extraDrain > 0.0f) {
                    Util::DrainStaminaClamped(a_actor, extraDrain);
                }
            }

            if (prevSp > 0.0f &&
                Util::GetActorValueSafe(a_actor, RE::ActorValue::kStamina) <= 0.0f &&
                ActorScope::IsFrostBreakEligible(a_actor)) {
                const auto casterPtr = a_this->GetCasterActor();
                auto* caster = casterPtr.get();
                if (!caster || caster != a_actor) {
                    float punishSec = 0.0f;
                    if (Composure::TryArmBreak(
                            a_actor,
                            caster,
                            kCalibrePostureEvent_FrostBreak,
                            isFrost ? "Frost" : "StaminaMagic",
                            punishSec)) {
                        ScopedForcedBreakClear breakClear{ a_actor->GetFormID() };
                        a_actor->Stagger(0.75f, caster);
                    }
                }
            }
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace Blocking
{
    void InstallHooks()
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto h09 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42832, 44001) }.address() + REL::Relocate(0x37C, 0x358);
        if (Util::IsCallSite(h09)) {
            // patchsite 44001+0x358/5, 1.7.104:44001+0x358/5, 1.5.97:42832+0x37C/5
            PreDamageReductionHook::func = trampoline.write_call<5>(h09, PreDamageReductionHook::thunk);
            logger::info("Hooks: installed H09 PreDamageReductionHook at SkyrimSE.exe+{:X}.", h09 - base);
        } else {
            logger::error("Hooks: H09 PreDamageReductionHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h09 - base);
        }

        const auto h10 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(37673, 38627) }.address() + REL::Relocate(0x3C0, 0x4A8);
        if (Util::IsCallSite(h10)) {
            // patchsite 38627+0x4A8/5, 1.7.104:38627+0x4A8/5, 1.5.97:37673+0x3C0/5
            CombatHitBlockHook::func = trampoline.write_call<5>(h10, CombatHitBlockHook::thunk);
            logger::info("Hooks: installed H10 CombatHitBlockHook at SkyrimSE.exe+{:X}.", h10 - base);
        } else {
            logger::error("Hooks: H10 CombatHitBlockHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h10 - base);
        }

        const auto hitCalleeBase = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(37633, 38586) }.address();

        const auto h11 = hitCalleeBase + REL::Relocate(0x8D4, 0xB39);
        if (Util::IsCallSite(h11)) {
            // patchsite 38586+0xB39/5, 1.7.104:38586+0xB39/5, 1.5.97:37633+0x8D4/5
            VanillaBlockCostSuppressHook::func = trampoline.write_call<5>(h11, VanillaBlockCostSuppressHook::thunk);
            logger::info("Hooks: installed H11 VanillaBlockCostSuppressHook at SkyrimSE.exe+{:X}.", h11 - base);
        } else {
            logger::error("Hooks: H11 VanillaBlockCostSuppressHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h11 - base);
        }

        const auto h12 = hitCalleeBase + REL::Relocate(0x8B0, 0xB15);
        if (Util::IsCallSite(h12)) {
            // patchsite 38586+0xB15/5, 1.7.104:38586+0xB15/5, 1.5.97:37633+0x8B0/5
            AttackerBlockRecoilHook::func = trampoline.write_call<5>(h12, AttackerBlockRecoilHook::thunk);
            logger::info("Hooks: installed H12 AttackerBlockRecoilHook at SkyrimSE.exe+{:X}.", h12 - base);
        } else {
            logger::error("Hooks: H12 AttackerBlockRecoilHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h12 - base);
        }

        REL::Relocation<std::uintptr_t> vmeVtbl{ RE::VTABLE_ValueModifierEffect[0] };
        ValueModStaminaEffectHook::func = vmeVtbl.write_vfunc(0x20, &ValueModStaminaEffectHook::thunk);
        logger::info("Hooks: installed V01 ValueModStaminaEffectHook on VTABLE_ValueModifierEffect[0] slot 0x20.");

        REL::Relocation<std::uintptr_t> dvmeVtbl{ RE::VTABLE_DualValueModifierEffect[0] };
        DualValueModFrostEffectHook::func = dvmeVtbl.write_vfunc(0x20, &DualValueModFrostEffectHook::thunk);
        logger::info("Hooks: installed V02 DualValueModFrostEffectHook on VTABLE_DualValueModifierEffect[0] slot 0x20.");
    }
}
