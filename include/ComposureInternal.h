#pragma once

#include <atomic>
#include <cstdint>

#include "CalibreStaminaAPI.h"

namespace Composure::Detail
{
    inline constexpr std::uint64_t ARMOR_CACHE_TTL_MS = 1000u;
    inline constexpr std::uint64_t POST_BREAK_DOGPILE_GRACE_MS = 350u;

    // Fixed-capacity lock-free per-actor posture, poise, punish, and armor-conditioning state slot.
    struct ActorStateSlot
    {
        std::atomic<RE::FormID> formID{ 0 };
        std::atomic<std::uint64_t> lastTouchMs{ 0 };
        std::atomic<std::uint64_t> lastStaggerMs{ 0 };
        std::atomic<std::uint64_t> poiseImmuneUntilMs{ 0 };
        std::atomic<std::uint64_t> poiseCooldownUntilMs{ 0 };
        std::atomic<std::uint64_t> breakIcdUntilMs{ 0 };
        std::atomic<std::uint64_t> punishUntilMs{ 0 };
        std::atomic<std::uint64_t> crowdShoveCooldownUntilMs{ 0 };
        std::atomic<std::uint64_t> armorCacheUntilMs{ 0 };
        std::atomic<std::uint64_t> forcedBreakExpireMs{ 0 };
        std::atomic<std::uint64_t> preSwingExpireMs{ 0 };
        std::atomic<float> cachedArmorMult{ 1.0f };
        std::atomic<float> cachedEquipWeight{ -1.0f };
        std::atomic<float> pendingExtraRegenDelaySec{ 0.0f };
        std::atomic<std::uint8_t> staggerChain{ 0 };
        std::atomic<std::uint8_t> preSwingPacked{ static_cast<std::uint8_t>(kCalibreComposure_Composed << 4) };

        void ClearValues() noexcept
        {
            lastStaggerMs.store(0, std::memory_order_relaxed);
            poiseImmuneUntilMs.store(0, std::memory_order_relaxed);
            poiseCooldownUntilMs.store(0, std::memory_order_relaxed);
            breakIcdUntilMs.store(0, std::memory_order_relaxed);
            punishUntilMs.store(0, std::memory_order_relaxed);
            crowdShoveCooldownUntilMs.store(0, std::memory_order_relaxed);
            armorCacheUntilMs.store(0, std::memory_order_relaxed);
            forcedBreakExpireMs.store(0, std::memory_order_relaxed);
            preSwingExpireMs.store(0, std::memory_order_relaxed);
            cachedArmorMult.store(1.0f, std::memory_order_relaxed);
            cachedEquipWeight.store(-1.0f, std::memory_order_relaxed);
            pendingExtraRegenDelaySec.store(0.0f, std::memory_order_relaxed);
            staggerChain.store(0, std::memory_order_relaxed);
            preSwingPacked.store(static_cast<std::uint8_t>(kCalibreComposure_Composed << 4), std::memory_order_relaxed);
        }
    };

    [[nodiscard]] ActorStateSlot* FindSlot(RE::FormID a_id) noexcept;
    [[nodiscard]] ActorStateSlot* AcquireSlot(RE::FormID a_id, std::uint64_t a_nowMs) noexcept;
    void ResetSlots() noexcept;
}
