#include "PCH.h"
#include "Actions.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

#include "ActorScope.h"
#include "Composure.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr std::size_t SHORT_BREATH_SLOTS = 32u;
    constexpr std::uint64_t SHORT_BREATH_TTL_MS = 2500u;

    struct ShortBreathEntry
    {
        std::atomic<RE::FormID> actorID{ 0 };
        std::atomic<float> paidRatio{ 1.0f };
        std::atomic<std::uint64_t> expireMs{ 0 };
        std::atomic<std::uint8_t> extraDelayPending{ 0 };
    };

    std::array<ShortBreathEntry, SHORT_BREATH_SLOTS> g_shortBreath{};
    std::atomic<std::uint32_t> g_nextShortBreathSlot{ 0 };
    std::atomic_flag g_shortBreathLock = ATOMIC_FLAG_INIT;

    struct ScopedShortBreathLock
    {
        ScopedShortBreathLock() noexcept
        {
            while (g_shortBreathLock.test_and_set(std::memory_order_acquire)) {
                g_shortBreathLock.wait(true, std::memory_order_relaxed);
            }
        }

        ~ScopedShortBreathLock() noexcept
        {
            g_shortBreathLock.clear(std::memory_order_release);
            g_shortBreathLock.notify_one();
        }
    };

    void RecordShortBreath(RE::FormID a_actorID, float a_ratio, bool a_extraDelay) noexcept
    {
        if (a_actorID == 0) {
            return;
        }
        ScopedShortBreathLock guard;
        const std::uint64_t expire = Util::NowMs() + SHORT_BREATH_TTL_MS;
        for (auto& slot : g_shortBreath) {
            if (slot.actorID.load(std::memory_order_relaxed) == a_actorID) {
                slot.paidRatio.store(a_ratio, std::memory_order_relaxed);
                slot.extraDelayPending.store(a_extraDelay ? 1u : 0u, std::memory_order_relaxed);
                slot.expireMs.store(expire, std::memory_order_release);
                return;
            }
        }
        const std::size_t idx = g_nextShortBreathSlot.fetch_add(1u, std::memory_order_relaxed) & (SHORT_BREATH_SLOTS - 1u);
        auto& slot = g_shortBreath[idx];
        slot.actorID.store(0, std::memory_order_release);
        slot.paidRatio.store(a_ratio, std::memory_order_relaxed);
        slot.extraDelayPending.store(a_extraDelay ? 1u : 0u, std::memory_order_relaxed);
        slot.expireMs.store(expire, std::memory_order_relaxed);
        slot.actorID.store(a_actorID, std::memory_order_release);
    }

    void ClearShortBreath(RE::FormID a_actorID) noexcept
    {
        if (a_actorID == 0) {
            return;
        }
        bool needsClear = false;
        for (const auto& slot : g_shortBreath) {
            if (slot.actorID.load(std::memory_order_acquire) == a_actorID) {
                if (slot.expireMs.load(std::memory_order_acquire) != 0u ||
                    slot.extraDelayPending.load(std::memory_order_relaxed) != 0u) {
                    needsClear = true;
                }
                break;
            }
        }
        if (!needsClear) {
            return;
        }
        ScopedShortBreathLock guard;
        for (auto& slot : g_shortBreath) {
            if (slot.actorID.load(std::memory_order_relaxed) == a_actorID) {
                slot.paidRatio.store(1.0f, std::memory_order_relaxed);
                slot.extraDelayPending.store(0u, std::memory_order_relaxed);
                slot.expireMs.store(0u, std::memory_order_release);
                return;
            }
        }
    }

    [[nodiscard]] bool ConsumeExtraDelayPending(RE::FormID a_actorID) noexcept
    {
        if (a_actorID == 0) {
            return false;
        }
        const std::uint64_t nowMs = Util::NowMs();
        for (auto& slot : g_shortBreath) {
            if (slot.actorID.load(std::memory_order_acquire) == a_actorID) {
                if (nowMs <= slot.expireMs.load(std::memory_order_acquire)) {
                    return slot.extraDelayPending.exchange(0u, std::memory_order_acq_rel) != 0u;
                }
                return false;
            }
        }
        return false;
    }

    // H01: wraps GetAttackStaminaCost inside Actor::ApplyAttackStaminaCost RELOCATION_ID(37650, 38603) on HitFrame (CommonLibSSE-NG/include/RE/A/Actor.h:912).
    // Charges normal melee/unarmed swings without locking out 0-SP attacks and appends Short-Breath overdraft delay on power attacks and bashes.
    struct AttackSwingCostHook
    {
        static float thunk(RE::ActorValueOwner* a_owner, RE::BGSAttackData* a_attackData)
        {
            const float cost = func(a_owner, a_attackData);
            if (!Settings::IsActive() || !a_owner || !a_attackData) {
                return cost;
            }

            auto* actor = skyrim_cast<RE::Actor*>(a_owner);
            if (!actor) {
                return cost;
            }

            const auto tuning = Settings::Snapshot();
            const bool taxEligible = ActorScope::IsActionTaxEligible(actor);
            const float curSp = taxEligible ? Util::GetActorValueSafe(actor, RE::ActorValue::kStamina) : 0.0f;

            const bool isPA = a_attackData->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack);
            const bool isBash = a_attackData->data.flags.any(RE::AttackData::AttackFlag::kBashAttack);
            const bool isPowerOrBash = isPA || isBash;
            const auto attackKindMask = static_cast<std::uint8_t>(
                (isPA ? Composure::kAttackKindPower : 0u) |
                (isBash ? Composure::kAttackKindBash : 0u));

            // Snapshot pre-spend composure only when this HitFrame spend crosses a band boundary downward, avoiding slot churn when Composure is off or unchanged.
            const auto recordCrossingBand = [&](float a_spend) noexcept {
                if (tuning.composureMode == 0 || !taxEligible) {
                    return;
                }
                const float maxSp = Util::GetActorValueMaxSafe(actor, RE::ActorValue::kStamina);
                if (maxSp <= 0.0f) {
                    return;
                }
                const float preRatio = std::clamp(curSp / maxSp, 0.0f, 1.0f);
                const float postRatio = std::clamp(std::max(0.0f, curSp - std::max(0.0f, a_spend)) / maxSp, 0.0f, 1.0f);
                const auto preBand = Composure::EvaluateBandForRatio(preRatio, tuning.composureMode, tuning.exhaustedThresholdPct);
                const auto postBand = Composure::EvaluateBandForRatio(postRatio, tuning.composureMode, tuning.exhaustedThresholdPct);
                if (preBand > postBand) {
                    Composure::RecordPreSwingBand(actor->GetFormID(), preBand, attackKindMask);
                } else {
                    Composure::ClearPreSwingBand(actor->GetFormID());
                }
            };

            if (isPowerOrBash) {
                if (tuning.shortBreathPowerAttacks) {
                    if (!taxEligible || !(cost > 0.0f) || curSp >= cost) {
                        // Clear stale Short-Breath state without allocating or locking when HitFrame pays the full or zero cost.
                        ClearShortBreath(actor->GetFormID());
                    } else {
                        const bool hadPreGateDelay = ConsumeExtraDelayPending(actor->GetFormID());
                        // Compute the paid ratio from HitFrame Stamina against actual HitFrame cost so NPC attacks, vanilla clicks, and HitFrame cost discounts scale accurately.
                        const float minReq = std::max(tuning.shortBreathMinStamina, cost * tuning.shortBreathMinRatio);
                        const float ratio = (!hadPreGateDelay && curSp < minReq)
                            ? 0.0f
                            : std::clamp(curSp / cost, tuning.shortBreathMinRatio, 1.0f);
                        RecordShortBreath(actor->GetFormID(), ratio, false);
                        // Queue extra regen delay so H06 appends it after ApplyAttackStaminaCost writes native overdraft staminaRegenDelay.
                        Composure::QueuePendingExtraRegenDelay(actor->GetFormID(), tuning.shortBreathExtraDelaySec);
                    }
                }
                recordCrossingBand(cost);
                return cost;
            }

            if (!tuning.normalSwingStamina || !taxEligible) {
                recordCrossingBand(cost);
                return cost;
            }

            const bool isLeft = a_attackData->IsLeftAttack();
            const auto* equipped = actor->GetEquippedObject(isLeft);
            const auto* weapon = equipped ? equipped->As<RE::TESObjectWEAP>() : nullptr;
            const float swingCost = ActorScope::ComputeNormalSwingCost(weapon);
            if (swingCost <= 0.0f) {
                recordCrossingBand(cost);
                return cost;
            }

            Util::EnsureMinStaminaRegenDelay(actor, Settings::DamagedStaminaRegenDelayGmst());
            const float applied = curSp > 0.0f ? std::min(curSp, swingCost) : 0.0f;
            const float finalCost = std::max(cost, applied);
            recordCrossingBand(finalCost);
            return finalCost;
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // H02: wraps GetAttackStaminaCost inside the pre-attack action gate RELOCATION_ID(38047, 39003).
    // Blocks 1-SP soup spam below max(ShortBreathMinStamina, fullCost * ShortBreathMinRatio) and returns 0.0f to take the native JBE permit branch on Short-Breath attacks.
    struct PreAttackStaminaGateHook
    {
        static float thunk(RE::ActorValueOwner* a_owner, RE::BGSAttackData* a_attackData)
        {
            const float fullCost = func(a_owner, a_attackData);
            if (!Settings::IsActive() || !a_owner || !a_attackData) {
                return fullCost;
            }

            const auto tuning = Settings::Snapshot();
            if (!tuning.shortBreathPowerAttacks) {
                return fullCost;
            }

            const bool isPowerOrBash = a_attackData->data.flags.any(
                RE::AttackData::AttackFlag::kPowerAttack,
                RE::AttackData::AttackFlag::kBashAttack);
            if (!isPowerOrBash) {
                return fullCost;
            }

            auto* actor = skyrim_cast<RE::Actor*>(a_owner);
            if (!actor || !ActorScope::IsActionTaxEligible(actor)) {
                return fullCost;
            }

            if (fullCost <= 0.0f) {
                // An upstream gate patch or zero-cost perk already cleared this attack, so reset any stale Short-Breath state before HitFrame.
                ClearShortBreath(actor->GetFormID());
                Composure::ClearPreSwingBand(actor->GetFormID());
                return fullCost;
            }

            const float curSp = Util::GetActorValueSafe(actor, RE::ActorValue::kStamina);
            if (curSp >= fullCost) {
                ClearShortBreath(actor->GetFormID());
                Composure::ClearPreSwingBand(actor->GetFormID());
                return fullCost;
            }

            const float minReq = std::max(tuning.shortBreathMinStamina, fullCost * tuning.shortBreathMinRatio);
            if (curSp < minReq) {
                // Reject without overwriting an in-flight Short-Breath swing; positive cost lets stamina-gating patches deny while H01 catches vanilla fallback.
                return std::max(fullCost, minReq);
            }

            const float paidRatio = std::clamp(curSp / fullCost, tuning.shortBreathMinRatio, 1.0f);
            RecordShortBreath(actor->GetFormID(), paidRatio, true);
            Composure::ClearPreSwingBand(actor->GetFormID());
            // Returning 0.0f takes the native COMISS/JBE permit path in 38047/39003 across all runtimes and upstream stamina-gate patches.
            return 0.0f;
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // H03: wraps PlayerControls_PerformAction (41271/42350) inside Actor::Jump RELOCATION_ID(36271, 37257).
    // Swim state overrides a false return to allow surfacing, so swim jumps are charged regardless of accepted and never blocked.
    struct JumpFootTakeoffHook
    {
        static bool thunk(
            RE::PlayerControls* a_controls,
            RE::DEFAULT_OBJECT a_action,
            RE::ActionInput::Priority a_priority)
        {
            if (!Settings::IsActive()) {
                return func(a_controls, a_action, a_priority);
            }

            const auto tuning = Settings::Snapshot();
            auto* player = Util::Player();
            if (!tuning.jumpStamina || !player || !ActorScope::IsActionTaxEligible(player)) {
                return func(a_controls, a_action, a_priority);
            }

            const bool swimming = player->IsSwimming();
            if (tuning.blockJumpAtZeroStamina && !swimming &&
                Util::GetActorValueSafe(player, RE::ActorValue::kStamina) <= 0.0f) {
                return false;
            }

            const bool accepted = func(a_controls, a_action, a_priority);
            if ((accepted || swimming) && tuning.jumpStaminaCost > 0.0f) {
                (void)Util::DrainStaminaClamped(player, tuning.jumpStaminaCost);
                Util::EnsureMinStaminaRegenDelay(player, Settings::DamagedStaminaRegenDelayGmst());
            }
            return accepted;
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // H04: wraps TESActionData::Process (40551/41557) inside Actor::Jump RELOCATION_ID(36271, 37257) (CommonLibSSE-NG/include/RE/T/TESActionData.h:22, CommonLibSSE-NG/include/RE/A/ActionInput.h:33).
    // Default MountedJumpPlayerCost = 0.0 keeps mounted horse jumps free for the rider while allowing optional rider cost.
    struct JumpMountTakeoffHook
    {
        static bool thunk(RE::TESActionData* a_actionData)
        {
            const bool accepted = func(a_actionData);
            if (!accepted || !Settings::IsActive() || !a_actionData) {
                return accepted;
            }

            const auto tuning = Settings::Snapshot();
            if (!tuning.jumpStamina || tuning.mountedJumpPlayerCost <= 0.0f) {
                return accepted;
            }

            if (auto* sourceRef = a_actionData->source.get()) {
                if (auto* mount = sourceRef->As<RE::Actor>()) {
                    RE::NiPointer<RE::Actor> rider;
                    if (mount->GetMountedBy(rider) && rider && rider->IsPlayerRef()) {
                        (void)Util::DrainStaminaClamped(rider.get(), tuning.mountedJumpPlayerCost);
                        Util::EnsureMinStaminaRegenDelay(rider.get(), Settings::DamagedStaminaRegenDelayGmst());
                    }
                }
            }
            return accepted;
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // H05: wraps TESObjectWEAP::Fire (17693/18102, 5-arg ABI including stack poison pointer) inside ArrowReleaseHandler::Handle RELOCATION_ID(41778, 42859).
    struct RangedFireCostHook
    {
        static void thunk(
            RE::TESObjectWEAP* a_weapon,
            RE::TESObjectREFR* a_source,
            RE::TESAmmo* a_overrideAmmo,
            RE::EnchantmentItem* a_ammoEnchantment,
            RE::AlchemyItem* a_poison)
        {
            func(a_weapon, a_source, a_overrideAmmo, a_ammoEnchantment, a_poison);

            if (!Settings::IsActive() || !a_weapon || !a_source) {
                return;
            }

            const auto tuning = Settings::Snapshot();
            if (!tuning.rangedStamina) {
                return;
            }

            auto* shooter = a_source->As<RE::Actor>();
            if (!shooter || !ActorScope::IsActionTaxEligible(shooter)) {
                return;
            }

            float fireCost = 0.0f;
            if (a_weapon->IsCrossbow()) {
                fireCost = tuning.crossbowFireCost;
            } else if (a_weapon->IsBow()) {
                fireCost = tuning.bowFireCost;
            }
            if (fireCost <= 0.0f) {
                return;
            }

            (void)Util::DrainStaminaClamped(shooter, fireCost);
            Util::EnsureMinStaminaRegenDelay(shooter, Settings::DamagedStaminaRegenDelayGmst());
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace Actions
{
    void InstallHooks()
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto h01 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(37650, 38603) }.address() + REL::Relocate(0x16E, 0x171);
        if (Util::IsCallSite(h01)) {
            // patchsite 38603+0x171/5, 1.7.104:38603+0x171/5, 1.5.97:37650+0x16E/5
            AttackSwingCostHook::func = trampoline.write_call<5>(h01, AttackSwingCostHook::thunk);
            logger::info("Hooks: installed H01 AttackSwingCostHook at SkyrimSE.exe+{:X}.", h01 - base);
        } else {
            logger::error("Hooks: H01 AttackSwingCostHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h01 - base);
        }

        const auto h02 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(38047, 39003) }.address() + 0xBB;
        if (Util::IsCallSite(h02)) {
            // patchsite 39003+0xBB/5, 1.7.104:39003+0xBB/5, 1.5.97:38047+0xBB/5
            PreAttackStaminaGateHook::func = trampoline.write_call<5>(h02, PreAttackStaminaGateHook::thunk);
            logger::info("Hooks: installed H02 PreAttackStaminaGateHook at SkyrimSE.exe+{:X}.", h02 - base);
        } else {
            logger::error("Hooks: H02 PreAttackStaminaGateHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h02 - base);
        }

        const auto jumpBase = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(36271, 37257) }.address();

        const auto h03 = jumpBase + REL::Relocate(0x96, 0xA1);
        if (Util::IsCallSite(h03)) {
            // patchsite 37257+0xA1/5, 1.7.104:37257+0xA1/5, 1.5.97:36271+0x96/5
            JumpFootTakeoffHook::func = trampoline.write_call<5>(h03, JumpFootTakeoffHook::thunk);
            logger::info("Hooks: installed H03 JumpFootTakeoffHook at SkyrimSE.exe+{:X}.", h03 - base);
        } else {
            logger::error("Hooks: H03 JumpFootTakeoffHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h03 - base);
        }

        const auto h04 = jumpBase + REL::Relocate(0x140, 0x127);
        if (Util::IsCallSite(h04)) {
            // patchsite 37257+0x127/5, 1.7.104:37257+0x127/5, 1.5.97:36271+0x140/5
            JumpMountTakeoffHook::func = trampoline.write_call<5>(h04, JumpMountTakeoffHook::thunk);
            logger::info("Hooks: installed H04 JumpMountTakeoffHook at SkyrimSE.exe+{:X}.", h04 - base);
        } else {
            logger::error("Hooks: H04 JumpMountTakeoffHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h04 - base);
        }

        const auto h05 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(41778, 42859) }.address() + REL::Relocate(0x133, 0x138);
        if (Util::IsCallSite(h05)) {
            // patchsite 42859+0x138/5, 1.7.104:42859+0x138/5, 1.5.97:41778+0x133/5
            RangedFireCostHook::func = trampoline.write_call<5>(h05, RangedFireCostHook::thunk);
            logger::info("Hooks: installed H05 RangedFireCostHook at SkyrimSE.exe+{:X}.", h05 - base);
        } else {
            logger::error("Hooks: H05 RangedFireCostHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h05 - base);
        }
    }

    void ResetTransientState() noexcept
    {
        ScopedShortBreathLock guard;
        for (auto& slot : g_shortBreath) {
            slot.actorID.store(0, std::memory_order_release);
            slot.paidRatio.store(1.0f, std::memory_order_relaxed);
            slot.expireMs.store(0, std::memory_order_relaxed);
            slot.extraDelayPending.store(0, std::memory_order_relaxed);
        }
    }

    float PeekShortBreathRatio(RE::FormID a_actorID) noexcept
    {
        if (a_actorID == 0) {
            return 1.0f;
        }
        const std::uint64_t nowMs = Util::NowMs();
        for (const auto& slot : g_shortBreath) {
            if (slot.actorID.load(std::memory_order_acquire) == a_actorID) {
                if (nowMs <= slot.expireMs.load(std::memory_order_acquire)) {
                    return slot.paidRatio.load(std::memory_order_relaxed);
                }
                return 1.0f;
            }
        }
        return 1.0f;
    }
}
