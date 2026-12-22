#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace Util
{
    [[nodiscard]] inline RE::PlayerCharacter* Player() noexcept
    {
        return RE::PlayerCharacter::GetSingleton();
    }

    // Monotonic millisecond clock used for transient poise, punish, cooldown, and cache expiry windows.
    [[nodiscard]] inline std::uint64_t NowMs() noexcept
    {
        using namespace std::chrono;
        return static_cast<std::uint64_t>(
            duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
    }

    [[nodiscard]] inline std::uint64_t SecToMs(float a_seconds) noexcept
    {
        if (!std::isfinite(a_seconds) || a_seconds <= 0.0f) {
            return 0u;
        }
        return static_cast<std::uint64_t>(std::llround(a_seconds * 1000.0f));
    }

    // Matches Actor::GetActorValueMax (CommonLibSSE-NG/src/RE/A/Actor.cpp:358-362) while guarding null ActorValueOwner.
    [[nodiscard]] inline float GetActorValueMaxSafe(const RE::Actor* a_actor, RE::ActorValue a_av) noexcept
    {
        if (!a_actor) {
            return 0.0f;
        }
        const auto* owner = a_actor->AsActorValueOwner();
        if (!owner) {
            return 0.0f;
        }
        const float maxVal = owner->GetPermanentActorValue(a_av) +
                             a_actor->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kTemporary, a_av);
        return std::isfinite(maxVal) && maxVal > 0.0f ? maxVal : 0.0f;
    }

    [[nodiscard]] inline float GetActorValueSafe(const RE::Actor* a_actor, RE::ActorValue a_av) noexcept
    {
        if (!a_actor) {
            return 0.0f;
        }
        const auto* owner = a_actor->AsActorValueOwner();
        if (!owner) {
            return 0.0f;
        }
        const float curVal = owner->GetActorValue(a_av);
        return std::isfinite(curVal) ? curVal : 0.0f;
    }

    // Returns [0.0f, 1.0f] Stamina fraction, or 1.0f when maxStamina <= 0 so zero-stamina creatures never divide by zero.
    [[nodiscard]] inline float GetStaminaRatio(const RE::Actor* a_actor) noexcept
    {
        const float maxSp = GetActorValueMaxSafe(a_actor, RE::ActorValue::kStamina);
        if (maxSp <= 0.0f) {
            return 1.0f;
        }
        const float curSp = GetActorValueSafe(a_actor, RE::ActorValue::kStamina);
        return std::clamp(curSp / maxSp, 0.0f, 1.0f);
    }

    // Deducts Stamina via native kDamage modifier clamped at 0.0f and returns the exact amount removed.
    // Never touches kPermanent or kTemporary actor value buckets.
    inline float DrainStaminaClamped(RE::Actor* a_actor, float a_amount) noexcept
    {
        if (!a_actor || !std::isfinite(a_amount) || a_amount <= 0.0f) {
            return 0.0f;
        }
        auto* owner = a_actor->AsActorValueOwner();
        if (!owner) {
            return 0.0f;
        }
        const float curSp = owner->GetActorValue(RE::ActorValue::kStamina);
        if (!std::isfinite(curSp) || curSp <= 0.0f) {
            return 0.0f;
        }
        const float spend = std::min(curSp, a_amount);
        owner->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kStamina, -spend);
        return spend;
    }

    // Applies native fDamagedStaminaRegenDelay or custom delay directly to HighProcessData::staminaRegenDelay (+0x20, CommonLibSSE-NG/include/RE/H/HighProcessData.h:156).
    inline void AddStaminaRegenDelay(RE::Actor* a_actor, float a_extraSeconds) noexcept
    {
        if (!a_actor || !std::isfinite(a_extraSeconds) || a_extraSeconds <= 0.0f) {
            return;
        }
        if (auto* high = a_actor->GetHighProcess()) {
            const float current = std::isfinite(high->staminaRegenDelay) ? std::max(0.0f, high->staminaRegenDelay) : 0.0f;
            high->staminaRegenDelay = current + a_extraSeconds;
        }
    }

    // Sets a minimum floor on staminaRegenDelay when our own hook spends Stamina outside ApplyAttackStaminaCost.
    inline void EnsureMinStaminaRegenDelay(RE::Actor* a_actor, float a_minSeconds) noexcept
    {
        if (!a_actor || !std::isfinite(a_minSeconds) || a_minSeconds <= 0.0f) {
            return;
        }
        if (auto* high = a_actor->GetHighProcess()) {
            const float current = std::isfinite(high->staminaRegenDelay) ? high->staminaRegenDelay : 0.0f;
            if (current < a_minSeconds) {
                high->staminaRegenDelay = a_minSeconds;
            }
        }
    }

    // Verifies the target address lies inside .text and starts on a 5-byte relative CALL opcode (0xE8) before patching.
    [[nodiscard]] inline bool IsCallSite(std::uintptr_t a_site) noexcept
    {
        const auto text = REL::Module::get().segment(REL::Segment::textx);
        if (!a_site || a_site < text.address() || a_site + 5 > text.address() + text.size()) {
            return false;
        }
        return *reinterpret_cast<const std::uint8_t*>(a_site) == 0xE8;
    }
}
