#include "PCH.h"
#include "Composure.h"
#include "ComposureInternal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "ActorScope.h"
#include "ApiInternal.h"
#include "Bridges.h"
#include "Settings.h"
#include "Util.h"

namespace
{
    constexpr std::size_t STATE_TABLE_CAPACITY = 64u;
    constexpr std::uint64_t HIT_TAG_TTL_MS = 50u;
    constexpr std::uint64_t FORCED_BREAK_TTL_MS = 250u;
    // 150 ms covers vanilla same-frame HitFrame-to-Populate and Precision cleave contacts while expiring before a fast follow-up swing connects.
    constexpr std::uint64_t PRE_SWING_BAND_TTL_MS = 150u;
    constexpr float FRESH_THRESHOLD_RATIO = 0.80f;

    std::array<Composure::Detail::ActorStateSlot, STATE_TABLE_CAPACITY> g_slots{};
    // Serializes only cold slot creation, eviction, and load resets so lookups stay wait-free with zero duplicate slots or publish-before-clear races.
    std::atomic_flag g_tableClaimLock = ATOMIC_FLAG_INIT;
    std::atomic<std::uint64_t> g_loadGeneration{ 1 };

    struct ScopedSpinLock
    {
        std::atomic_flag& flag;

        explicit ScopedSpinLock(std::atomic_flag& a_flag) noexcept : flag(a_flag)
        {
            while (flag.test_and_set(std::memory_order_acquire)) {
                flag.wait(true, std::memory_order_relaxed);
            }
        }

        ~ScopedSpinLock() noexcept
        {
            flag.clear(std::memory_order_release);
            flag.notify_one();
        }
    };

    struct ThreadLocalHitTag
    {
        RE::FormID targetID{ 0 };
        std::uint64_t stampMs{ 0 };
        bool blocked{ false };
        bool blockWithWeapon{ false };
    };

    thread_local ThreadLocalHitTag tl_hitTag{};

    [[nodiscard]] bool IsCastingMagicWindUp(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return false;
        }
        const auto& rt = a_actor->GetActorRuntimeData();
        for (std::size_t slot = 0; slot < 2; ++slot) {
            if (const auto* caster = rt.magicCasters[slot]) {
                const auto state = caster->state.get();
                if (state == RE::MagicCaster::State::kUnk01 ||
                    state == RE::MagicCaster::State::kUnk02 ||
                    state == RE::MagicCaster::State::kCharging) {
                    return true;
                }
            }
        }
        return false;
    }
}

namespace Composure::Detail
{
    ActorStateSlot* FindSlot(RE::FormID a_id) noexcept
    {
        if (a_id == 0) {
            return nullptr;
        }
        for (auto& slot : g_slots) {
            if (slot.formID.load(std::memory_order_acquire) == a_id) {
                return std::addressof(slot);
            }
        }
        return nullptr;
    }

    ActorStateSlot* AcquireSlot(RE::FormID a_id, std::uint64_t a_nowMs) noexcept
    {
        if (a_id == 0) {
            return nullptr;
        }
        if (auto* existing = FindSlot(a_id)) {
            existing->lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
            return existing;
        }

        ScopedSpinLock guard(g_tableClaimLock);
        if (auto* existing = FindSlot(a_id)) {
            existing->lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
            return existing;
        }

        // Claim an empty slot: clear every field while formID == 0 before publishing a_id with release semantics.
        for (auto& slot : g_slots) {
            if (slot.formID.load(std::memory_order_relaxed) == 0) {
                slot.ClearValues();
                slot.lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
                slot.formID.store(a_id, std::memory_order_release);
                return std::addressof(slot);
            }
        }

        // Table full: evict the least-recently-touched non-player slot while invisible (formID == 0).
        std::size_t victimIdx = 0;
        std::uint64_t oldest = UINT64_MAX;
        for (std::size_t i = 0; i < g_slots.size(); ++i) {
            const RE::FormID id = g_slots[i].formID.load(std::memory_order_relaxed);
            if (id == 0x14) {
                continue;
            }
            const std::uint64_t touched = g_slots[i].lastTouchMs.load(std::memory_order_relaxed);
            if (touched < oldest) {
                oldest = touched;
                victimIdx = i;
            }
        }

        auto& victim = g_slots[victimIdx];
        victim.formID.store(0, std::memory_order_release);
        victim.ClearValues();
        victim.lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
        victim.formID.store(a_id, std::memory_order_release);
        return std::addressof(victim);
    }

    void ResetSlots() noexcept
    {
        ScopedSpinLock guard(g_tableClaimLock);
        for (auto& slot : g_slots) {
            slot.formID.store(0, std::memory_order_release);
            slot.lastTouchMs.store(0, std::memory_order_relaxed);
            slot.ClearValues();
        }
    }
}

namespace Composure
{
    void ResetTransientState() noexcept
    {
        Detail::ResetSlots();
        ClearThreadLocalHitBlockTag();
    }

    std::uint64_t BumpLoadGeneration() noexcept
    {
        return g_loadGeneration.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    }

    std::uint64_t LoadGeneration() noexcept
    {
        return g_loadGeneration.load(std::memory_order_acquire);
    }

    CalibreComposureBand EvaluateBandForRatio(
        float a_staminaRatio,
        std::int32_t a_composureMode,
        float a_exhaustedThresholdPct) noexcept
    {
        if (a_composureMode == 0) {
            return kCalibreComposure_Composed;
        }
        const float exhaustedRatio = std::clamp(a_exhaustedThresholdPct * 0.01f, 0.05f, 0.50f);
        if (a_staminaRatio < exhaustedRatio) {
            return kCalibreComposure_Exhausted;
        }
        if (a_composureMode >= 2 && a_staminaRatio >= FRESH_THRESHOLD_RATIO) {
            return kCalibreComposure_Fresh;
        }
        return kCalibreComposure_Composed;
    }

    CalibreComposureBand EvaluateBand(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return kCalibreComposure_Composed;
        }
        const auto tuning = Settings::Snapshot();
        if (tuning.composureMode == 0 || !ActorScope::IsActionTaxEligible(a_actor)) {
            return kCalibreComposure_Composed;
        }
        return EvaluateBandForRatio(Util::GetStaminaRatio(a_actor), tuning.composureMode, tuning.exhaustedThresholdPct);
    }

    bool IsExhausted(const RE::Actor* a_actor) noexcept
    {
        return EvaluateBand(a_actor) == kCalibreComposure_Exhausted;
    }

    bool IsFresh(const RE::Actor* a_actor) noexcept
    {
        return EvaluateBand(a_actor) == kCalibreComposure_Fresh;
    }

    void RecordPreSwingBand(RE::FormID a_actorID, CalibreComposureBand a_band, std::uint8_t a_attackKindMask) noexcept
    {
        if (a_actorID == 0) {
            return;
        }
        const std::uint64_t nowMs = Util::NowMs();
        if (auto* slot = Detail::AcquireSlot(a_actorID, nowMs)) {
            const auto packed = static_cast<std::uint8_t>(
                (static_cast<std::uint8_t>(a_band) << 4) | (a_attackKindMask & 0x0Fu));
            slot->preSwingPacked.store(packed, std::memory_order_relaxed);
            slot->preSwingExpireMs.store(nowMs + PRE_SWING_BAND_TTL_MS, std::memory_order_release);
        }
    }

    void ClearPreSwingBand(RE::FormID a_actorID) noexcept
    {
        if (auto* slot = Detail::FindSlot(a_actorID)) {
            slot->preSwingExpireMs.store(0u, std::memory_order_release);
        }
    }

    CalibreComposureBand EvaluateAttackBand(
        const RE::Actor* a_actor,
        bool a_hasAttackData,
        std::uint8_t a_attackKindMask) noexcept
    {
        if (!a_actor) {
            return kCalibreComposure_Composed;
        }
        const auto tuning = Settings::Snapshot();
        if (tuning.composureMode == 0 || !ActorScope::IsActionTaxEligible(a_actor)) {
            return kCalibreComposure_Composed;
        }

        const auto liveBand = EvaluateBandForRatio(
            Util::GetStaminaRatio(a_actor),
            tuning.composureMode,
            tuning.exhaustedThresholdPct);
        if (!a_hasAttackData || liveBand == kCalibreComposure_Fresh) {
            return liveBand;
        }

        if (const auto* slot = Detail::FindSlot(a_actor->GetFormID())) {
            const std::uint64_t exp = slot->preSwingExpireMs.load(std::memory_order_acquire);
            if (exp > 0u && Util::NowMs() <= exp) {
                const std::uint8_t packed = slot->preSwingPacked.load(std::memory_order_relaxed);
                if ((packed & 0x0Fu) == (a_attackKindMask & 0x0Fu)) {
                    auto cachedBand = static_cast<CalibreComposureBand>(packed >> 4);
                    if (cachedBand == kCalibreComposure_Fresh && tuning.composureMode < 2) {
                        cachedBand = kCalibreComposure_Composed;
                    }
                    // ApplyAttackStaminaCost only drains Stamina downward, so a higher live band after potions or healing always wins.
                    return std::max(liveBand, cachedBand);
                }
            }
        }
        return liveBand;
    }

    WindUpKind DetectWindUp(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor || a_actor->IsDead() || ActorScope::IsMassiveCreature(a_actor)) {
            return WindUpKind::kNone;
        }
        const auto* state = a_actor->AsActorState();
        if (!state) {
            return WindUpKind::kNone;
        }

        const auto attackState = state->GetAttackState();
        if (attackState == RE::ATTACK_STATE_ENUM::kBowDraw ||
            attackState == RE::ATTACK_STATE_ENUM::kBowAttached ||
            attackState == RE::ATTACK_STATE_ENUM::kBowDrawn) {
            const auto* rightForm = a_actor->GetEquippedObject(false);
            const auto* weapon = rightForm ? rightForm->As<RE::TESObjectWEAP>() : nullptr;
            if (weapon && weapon->IsCrossbow()) {
                // Loaded idle crossbows sit in kBowAttached (9), so only treat crossbow reload or active aim as Wind-Up.
                const bool zoomed = a_actor->IsPlayerRef() && RE::PlayerCamera::GetSingleton() &&
                                    RE::PlayerCamera::GetSingleton()->GetRuntimeData2().bowZoomedIn;
                if (attackState == RE::ATTACK_STATE_ENUM::kBowAttached &&
                    state->actorState2.wantBlocking == 0 && !zoomed) {
                    return WindUpKind::kNone;
                }
            }
            return WindUpKind::kBowDraw;
        }

        if ((attackState == RE::ATTACK_STATE_ENUM::kDraw || attackState == RE::ATTACK_STATE_ENUM::kSwing) &&
            a_actor->IsPowerAttacking()) {
            return WindUpKind::kPowerAttack;
        }

        if (IsCastingMagicWindUp(a_actor)) {
            return WindUpKind::kSpellCast;
        }
        return WindUpKind::kNone;
    }

    const char* WindUpLabel(WindUpKind a_kind) noexcept
    {
        switch (a_kind) {
        case WindUpKind::kPowerAttack:
            return "PowerAttack";
        case WindUpKind::kBowDraw:
            return "BowDraw";
        case WindUpKind::kSpellCast:
            return "SpellCast";
        default:
            return "None";
        }
    }

    void SetThreadLocalHitBlockTag(RE::FormID a_targetID, bool a_blocked, bool a_blockWithWeapon) noexcept
    {
        tl_hitTag.targetID = a_targetID;
        tl_hitTag.stampMs = Util::NowMs();
        tl_hitTag.blocked = a_blocked;
        tl_hitTag.blockWithWeapon = a_blockWithWeapon;
    }

    void ClearThreadLocalHitBlockTag() noexcept
    {
        tl_hitTag = {};
    }

    void __cdecl OnCalibrePreCrit(CalibrePreCritContext* a_context) noexcept
    {
        if (!Settings::IsActive() || !a_context || !a_context->target) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        auto* target = a_context->target;
        const std::uint64_t nowMs = Util::NowMs();

        if (tuning.calibrePunishWindows) {
            bool appliedBreakBonus = false;
            if (auto* slot = Detail::FindSlot(target->GetFormID())) {
                if (nowMs < slot->punishUntilMs.load(std::memory_order_acquire)) {
                    a_context->addFlatChancePct += tuning.breakBonusCritChancePct;
                    appliedBreakBonus = true;
                }
            }
            if (!appliedBreakBonus && !a_context->isMagic && DetectWindUp(target) != WindUpKind::kNone) {
                a_context->addFlatChancePct += tuning.windUpBonusCritChancePct;
            }
        }

        if (tuning.composedBlockMitigation && !a_context->isMagic) {
            bool isBlockedHit = false;
            bool blockWithWeapon = false;
            if (tl_hitTag.targetID == target->GetFormID() && nowMs - tl_hitTag.stampMs <= HIT_TAG_TTL_MS) {
                isBlockedHit = tl_hitTag.blocked;
                blockWithWeapon = tl_hitTag.blockWithWeapon;
            } else if (target->IsBlocking()) {
                isBlockedHit = true;
                blockWithWeapon = (ActorScope::GetEquippedShield(target) == nullptr);
            }

            if (isBlockedHit && !IsExhausted(target)) {
                const float resistMult = blockWithWeapon
                                             ? tuning.composedWeaponMitigationMult
                                             : tuning.composedShieldMitigationMult;
                a_context->mulIncomingCritResist *= resistMult;
            }
        }
    }

    bool TryArmBreak(
        RE::Actor* a_target,
        RE::Actor* a_aggressor,
        CalibrePostureEventKind a_kind,
        const char* a_subtype,
        float& a_outPunishSec) noexcept
    {
        a_outPunishSec = 0.0f;
        if (!a_target || a_target->IsDead()) {
            return false;
        }
        const auto tuning = Settings::Snapshot();
        const std::uint64_t nowMs = Util::NowMs();
        auto* slot = Detail::AcquireSlot(a_target->GetFormID(), nowMs);
        if (!slot) {
            return false;
        }

        const std::uint64_t icdUntil = slot->breakIcdUntilMs.load(std::memory_order_acquire);
        if (nowMs < icdUntil) {
            return false;
        }

        const std::uint64_t icdMs = Util::SecToMs(tuning.breakStaggerCooldownSec);
        const std::uint64_t punishMs = tuning.calibrePunishWindows ? Util::SecToMs(tuning.breakPunishWindowSec) : 0u;
        slot->breakIcdUntilMs.store(nowMs + icdMs, std::memory_order_release);
        if (punishMs > 0u) {
            slot->punishUntilMs.store(nowMs + punishMs, std::memory_order_release);
            a_outPunishSec = tuning.breakPunishWindowSec;
        }
        slot->forcedBreakExpireMs.store(nowMs + FORCED_BREAK_TTL_MS, std::memory_order_release);

        Bridges::FlashStaminaOnBreak(a_target);

        CalibrePostureEvent ev{};
        ev.apiVersion = CALIBRE_STAMINA_API_VERSION;
        ev.kind = a_kind;
        ev.target = a_target;
        ev.aggressor = a_aggressor;
        ev.windowDurationSec = a_outPunishSec;
        ev.magnitude = tuning.calibrePunishWindows ? tuning.breakBonusCritChancePct : 0.0f;
        Api::DispatchPostureEvent(ev, a_subtype);
        return true;
    }

    bool HasPendingForcedBreak(RE::FormID a_actorID) noexcept
    {
        if (const auto* slot = Detail::FindSlot(a_actorID)) {
            const std::uint64_t exp = slot->forcedBreakExpireMs.load(std::memory_order_acquire);
            return exp > 0u && Util::NowMs() <= exp;
        }
        return false;
    }

    bool TryConsumeForcedBreak(RE::FormID a_actorID) noexcept
    {
        if (auto* slot = Detail::FindSlot(a_actorID)) {
            const std::uint64_t exp = slot->forcedBreakExpireMs.exchange(0u, std::memory_order_acq_rel);
            return exp > 0u && Util::NowMs() <= exp;
        }
        return false;
    }

    void ClearForcedBreak(RE::FormID a_actorID) noexcept
    {
        if (auto* slot = Detail::FindSlot(a_actorID)) {
            slot->forcedBreakExpireMs.store(0u, std::memory_order_release);
        }
    }

    void QueuePendingExtraRegenDelay(RE::FormID a_actorID, float a_extraSeconds) noexcept
    {
        if (a_actorID == 0 || !std::isfinite(a_extraSeconds) || a_extraSeconds <= 0.0f) {
            return;
        }
        if (auto* slot = Detail::AcquireSlot(a_actorID, Util::NowMs())) {
            slot->pendingExtraRegenDelaySec.store(a_extraSeconds, std::memory_order_release);
        }
    }

    float TakePendingExtraRegenDelay(RE::FormID a_actorID) noexcept
    {
        if (auto* slot = Detail::FindSlot(a_actorID)) {
            return slot->pendingExtraRegenDelaySec.exchange(0.0f, std::memory_order_acq_rel);
        }
        return 0.0f;
    }
}
