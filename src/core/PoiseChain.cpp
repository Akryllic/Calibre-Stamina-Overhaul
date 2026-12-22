#include "PCH.h"
#include "Composure.h"
#include "ComposureInternal.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "ActorScope.h"
#include "Settings.h"
#include "Util.h"

namespace Composure
{
    PoiseProfile GetPoiseProfile(const RE::Actor* a_actor) noexcept
    {
        const auto tuning = Settings::Snapshot();
        PoiseProfile out{};
        if (a_actor && a_actor->IsPlayerRef()) {
            out.maxChain = static_cast<std::uint8_t>(std::clamp(tuning.playerMaxStaggerChain, 1, 6));
            out.chainResetSec = tuning.playerChainResetSec;
            out.immunitySec = tuning.playerPoiseImmunitySec;
            out.cooldownSec = tuning.playerPoiseCooldownSec;
            out.step2Mult = tuning.playerStep2StaggerMult;
            out.step3Mult = tuning.playerStep3StaggerMult;
            out.tierLabel = "Player";
            return out;
        }
        if (ActorScope::IsBossTier(a_actor)) {
            out.maxChain = static_cast<std::uint8_t>(std::clamp(tuning.bossMaxStaggerChain, 1, 6));
            out.chainResetSec = tuning.bossChainResetSec;
            out.immunitySec = tuning.bossPoiseImmunitySec;
            out.cooldownSec = tuning.bossPoiseCooldownSec;
            out.step2Mult = tuning.bossStep2StaggerMult;
            out.step3Mult = tuning.bossStep2StaggerMult;
            out.tierLabel = "Boss";
            return out;
        }
        out.maxChain = static_cast<std::uint8_t>(std::clamp(tuning.npcMaxStaggerChain, 1, 6));
        out.chainResetSec = tuning.npcChainResetSec;
        out.immunitySec = tuning.npcPoiseImmunitySec;
        out.cooldownSec = tuning.npcPoiseCooldownSec;
        out.step2Mult = tuning.npcStep2StaggerMult;
        out.step3Mult = tuning.npcStep3StaggerMult;
        out.tierLabel = "NPC";
        return out;
    }

    float EvaluateIncomingStaggerChain(
        RE::Actor* a_target,
        bool a_forcedBreak,
        bool& a_outStartedImmunity,
        float& a_outImmunitySec) noexcept
    {
        a_outStartedImmunity = false;
        a_outImmunitySec = 0.0f;
        if (!a_target) {
            return 1.0f;
        }
        const auto tuning = Settings::Snapshot();
        const std::uint64_t nowMs = Util::NowMs();
        const auto profile = GetPoiseProfile(a_target);
        auto* slot = Detail::AcquireSlot(a_target->GetFormID(), nowMs);
        if (!slot) {
            return 1.0f;
        }

        if (a_forcedBreak) {
            // Forced Guard-Break or Frost-Break lands once, caps chain for post-break recovery, and arms brief dogpile protection.
            slot->staggerChain.store(profile.maxChain, std::memory_order_release);
            slot->lastStaggerMs.store(nowMs, std::memory_order_release);
            const std::uint64_t graceUntil = nowMs + Detail::POST_BREAK_DOGPILE_GRACE_MS;
            const std::uint64_t existingImmune = slot->poiseImmuneUntilMs.load(std::memory_order_acquire);
            if (graceUntil > existingImmune) {
                slot->poiseImmuneUntilMs.store(graceUntil, std::memory_order_release);
            }
            return 1.0f;
        }

        const std::uint64_t immuneUntil = slot->poiseImmuneUntilMs.load(std::memory_order_acquire);
        if (nowMs < immuneUntil) {
            return 0.0f;
        }

        if (!tuning.antiStaggerLock) {
            return 1.0f;
        }

        const std::uint64_t resetMs = Util::SecToMs(profile.chainResetSec);
        const std::uint64_t lastStag = slot->lastStaggerMs.load(std::memory_order_acquire);
        std::uint8_t chain = slot->staggerChain.load(std::memory_order_acquire);
        if (lastStag == 0u || nowMs - lastStag > resetMs) {
            chain = 0u;
        }

        if (chain >= profile.maxChain) {
            // Already at cap (post-break follow-up): arm immunity and block stagger only when poise recovery is off cooldown.
            const std::uint64_t cdUntil = slot->poiseCooldownUntilMs.load(std::memory_order_acquire);
            if (nowMs >= cdUntil) {
                const std::uint64_t immMs = Util::SecToMs(profile.immunitySec);
                const std::uint64_t cdMs = Util::SecToMs(profile.cooldownSec);
                slot->poiseImmuneUntilMs.store(nowMs + immMs, std::memory_order_release);
                slot->poiseCooldownUntilMs.store(nowMs + immMs + cdMs, std::memory_order_release);
                slot->staggerChain.store(0u, std::memory_order_release);
                a_outStartedImmunity = true;
                a_outImmunitySec = profile.immunitySec;
                return 0.0f;
            }
            // On poise cooldown: restart chain cleanly instead of granting silent immunity during cooldown.
            chain = 0u;
        }

        const std::uint8_t nextStep = static_cast<std::uint8_t>(chain + 1u);
        slot->lastStaggerMs.store(nowMs, std::memory_order_release);

        float stepMult = 1.0f;
        if (nextStep == 2u) {
            stepMult = profile.step2Mult;
        } else if (nextStep >= 3u) {
            stepMult = profile.step3Mult;
        }

        if (nextStep >= profile.maxChain) {
            const std::uint64_t cdUntil = slot->poiseCooldownUntilMs.load(std::memory_order_acquire);
            if (nowMs >= cdUntil) {
                const std::uint64_t immMs = Util::SecToMs(profile.immunitySec);
                const std::uint64_t cdMs = Util::SecToMs(profile.cooldownSec);
                slot->poiseImmuneUntilMs.store(nowMs + immMs, std::memory_order_release);
                slot->poiseCooldownUntilMs.store(nowMs + immMs + cdMs, std::memory_order_release);
                // Reset chain to 0 immediately so immunity expires cleanly at PoiseImmunitySec instead of lingering until ChainResetSec.
                slot->staggerChain.store(0u, std::memory_order_release);
                a_outStartedImmunity = true;
                a_outImmunitySec = profile.immunitySec;
            } else {
                // Cooldown active: keep chain capped below immunity so follow-ups stay diminished without free immunity.
                slot->staggerChain.store(static_cast<std::uint8_t>(std::max<int>(profile.maxChain - 1, 0)), std::memory_order_release);
            }
        } else {
            slot->staggerChain.store(nextStep, std::memory_order_release);
        }

        return stepMult;
    }

    bool TryConsumeCrowdShoveCooldown(RE::FormID a_actorID, float a_cooldownSec) noexcept
    {
        const std::uint64_t nowMs = Util::NowMs();
        auto* slot = Detail::AcquireSlot(a_actorID, nowMs);
        if (!slot) {
            return false;
        }
        const std::uint64_t until = slot->crowdShoveCooldownUntilMs.load(std::memory_order_acquire);
        if (nowMs < until) {
            return false;
        }
        slot->crowdShoveCooldownUntilMs.store(nowMs + Util::SecToMs(a_cooldownSec), std::memory_order_release);
        return true;
    }

    void GrantPoiseImmunity(RE::FormID a_actorID, float a_durationSec) noexcept
    {
        if (a_actorID == 0 || !std::isfinite(a_durationSec) || a_durationSec <= 0.0f) {
            return;
        }
        const std::uint64_t nowMs = Util::NowMs();
        if (auto* slot = Detail::AcquireSlot(a_actorID, nowMs)) {
            const std::uint64_t nextUntil = nowMs + Util::SecToMs(a_durationSec);
            const std::uint64_t curUntil = slot->poiseImmuneUntilMs.load(std::memory_order_acquire);
            if (nextUntil > curUntil) {
                slot->poiseImmuneUntilMs.store(nextUntil, std::memory_order_release);
            }
            slot->staggerChain.store(0u, std::memory_order_release);
        }
    }

    float GetCachedArmorConditioningMult(RE::Actor* a_actor) noexcept
    {
        const auto tuning = Settings::Snapshot();
        if (!tuning.armorConditioning || !a_actor || !ActorScope::IsActionTaxEligible(a_actor)) {
            return 1.0f;
        }
        const std::uint64_t nowMs = Util::NowMs();
        const float equipWt = a_actor->GetActorRuntimeData().equippedWeight;
        auto* slot = Detail::AcquireSlot(a_actor->GetFormID(), nowMs);
        if (slot) {
            const std::uint64_t cacheUntil = slot->armorCacheUntilMs.load(std::memory_order_acquire);
            const float prevWt = slot->cachedEquipWeight.load(std::memory_order_relaxed);
            if (nowMs < cacheUntil && std::abs(prevWt - equipWt) < 0.01f) {
                return slot->cachedArmorMult.load(std::memory_order_relaxed);
            }
        }

        const float mult = ActorScope::ComputeArmorConditioningMult(
            a_actor,
            tuning.armorWeightRegenFactor,
            tuning.armorConditioningFloor);

        if (slot) {
            slot->cachedArmorMult.store(mult, std::memory_order_relaxed);
            slot->cachedEquipWeight.store(equipWt, std::memory_order_relaxed);
            slot->armorCacheUntilMs.store(nowMs + Detail::ARMOR_CACHE_TTL_MS, std::memory_order_release);
        }
        return mult;
    }

    ActorPoiseSnapshot QueryPoiseSnapshot(const RE::Actor* a_actor) noexcept
    {
        ActorPoiseSnapshot snap{};
        if (!a_actor) {
            return snap;
        }
        const auto profile = GetPoiseProfile(a_actor);
        snap.maxChain = profile.maxChain;

        const std::uint64_t nowMs = Util::NowMs();
        if (auto* slot = Detail::FindSlot(a_actor->GetFormID())) {
            const std::uint64_t immuneUntil = slot->poiseImmuneUntilMs.load(std::memory_order_acquire);
            if (nowMs < immuneUntil) {
                snap.poiseImmune = true;
                snap.poiseRemainingSec = static_cast<float>(immuneUntil - nowMs) * 0.001f;
            }
            const std::uint64_t punishUntil = slot->punishUntilMs.load(std::memory_order_acquire);
            if (nowMs < punishUntil) {
                snap.punishActive = true;
                snap.punishRemainingSec = static_cast<float>(punishUntil - nowMs) * 0.001f;
            }
            const std::uint64_t lastStag = slot->lastStaggerMs.load(std::memory_order_acquire);
            const std::uint64_t resetMs = Util::SecToMs(profile.chainResetSec);
            if (lastStag > 0u && nowMs - lastStag <= resetMs) {
                snap.currentChain = std::min(slot->staggerChain.load(std::memory_order_acquire), profile.maxChain);
            }
        }
        return snap;
    }
}
