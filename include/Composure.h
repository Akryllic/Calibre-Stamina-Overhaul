#pragma once

#include <cstdint>

#include "CalibreAPI.h"
#include "CalibreStaminaAPI.h"

namespace Composure
{
    enum class WindUpKind : std::uint8_t
    {
        kNone = 0,
        kPowerAttack,
        kBowDraw,
        kSpellCast
    };

    struct PoiseProfile
    {
        std::uint8_t maxChain{ 3 };
        float chainResetSec{ 4.0f };
        float immunitySec{ 2.5f };
        float cooldownSec{ 5.0f };
        float step2Mult{ 0.60f };
        float step3Mult{ 0.30f };
        const char* tierLabel{ "NPC" };
    };

    struct ActorPoiseSnapshot
    {
        bool poiseImmune{ false };
        bool punishActive{ false };
        std::uint8_t currentChain{ 0 };
        std::uint8_t maxChain{ 3 };
        float poiseRemainingSec{ 0.0f };
        float punishRemainingSec{ 0.0f };
    };

    // Clears all transient per-actor poise, punish, cooldown, and armor caches on kPreLoadGame or kNewGame.
    void ResetTransientState() noexcept;

    // Increments and returns the load generation so queued AddTask lambdas abort cleanly across reloads.
    std::uint64_t BumpLoadGeneration() noexcept;
    [[nodiscard]] std::uint64_t LoadGeneration() noexcept;

    // Bitmask tags separating normal swings, power attacks, and bashes in the pre-swing composure snapshot.
    inline constexpr std::uint8_t kAttackKindNormal = 0u;
    inline constexpr std::uint8_t kAttackKindPower = 1u << 0;
    inline constexpr std::uint8_t kAttackKindBash = 1u << 1;

    [[nodiscard]] CalibreComposureBand EvaluateBandForRatio(
        float a_staminaRatio,
        std::int32_t a_composureMode,
        float a_exhaustedThresholdPct) noexcept;
    [[nodiscard]] CalibreComposureBand EvaluateBand(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsExhausted(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsFresh(const RE::Actor* a_actor) noexcept;

    // Snapshots the attacker's pre-spend composure band on HitFrame (H01) when a swing crosses a band boundary downward so H09 does not double-tax Composed swings.
    void RecordPreSwingBand(RE::FormID a_actorID, CalibreComposureBand a_band, std::uint8_t a_attackKindMask) noexcept;

    // Wait-free invalidation of any cached pre-swing composure snapshot on new attack initiation (H02) or non-crossing HitFrame (H01).
    void ClearPreSwingBand(RE::FormID a_actorID) noexcept;

    // Evaluates melee hit composure using the pre-spend snapshot only when attack kind matches and live Stamina dropped below it.
    [[nodiscard]] CalibreComposureBand EvaluateAttackBand(
        const RE::Actor* a_actor,
        bool a_hasAttackData,
        std::uint8_t a_attackKindMask) noexcept;
    [[nodiscard]] WindUpKind DetectWindUp(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] const char* WindUpLabel(WindUpKind a_kind) noexcept;
    [[nodiscard]] PoiseProfile GetPoiseProfile(const RE::Actor* a_actor) noexcept;

    // Thread-local bridge from H09 (HitData::Populate) to CalibreCriticalOverhaul OnCalibrePreCrit on the same combat hit.
    void SetThreadLocalHitBlockTag(RE::FormID a_targetID, bool a_blocked, bool a_blockWithWeapon) noexcept;
    void ClearThreadLocalHitBlockTag() noexcept;

    // Lock-free callback registered with CalibreCriticalOverhaul.dll (CalibreAPI v1) on kDataLoaded.
    void __cdecl OnCalibrePreCrit(CalibrePreCritContext* a_context) noexcept;

    // Arms a Guard-Break or Frost-Break stagger token, ICD, and Calibre punish window if off cooldown.
    // Returns true when the break fired (off ICD), false when suppressed by BreakStaggerCooldownSec.
    [[nodiscard]] bool TryArmBreak(
        RE::Actor* a_target,
        RE::Actor* a_aggressor,
        CalibrePostureEventKind a_kind,
        const char* a_subtype,
        float& a_outPunishSec) noexcept;

    // Non-destructive check whether a forced Guard-Break or Frost-Break token is still queued and unexpired for a_actorID.
    [[nodiscard]] bool HasPendingForcedBreak(RE::FormID a_actorID) noexcept;

    // Consumes a pending forced Guard-Break or Frost-Break token inside Actor::Stagger (H13).
    [[nodiscard]] bool TryConsumeForcedBreak(RE::FormID a_actorID) noexcept;

    // Unconditionally clears any leftover forced break token after CombatHit or magic break returns.
    void ClearForcedBreak(RE::FormID a_actorID) noexcept;

    // Queues Short-Breath extra Stamina regen delay from H01 to be appended on the next H06 tick after native overdraft writes staminaRegenDelay.
    void QueuePendingExtraRegenDelay(RE::FormID a_actorID, float a_extraSeconds) noexcept;
    [[nodiscard]] float TakePendingExtraRegenDelay(RE::FormID a_actorID) noexcept;

    // Evaluates and updates the actor's diminishing stagger chain and post-chain poise immunity inside Actor::Stagger (H13).
    // Writes a_outStartedImmunity = true when a new poise-immunity window begins on this stagger.
    [[nodiscard]] float EvaluateIncomingStaggerChain(
        RE::Actor* a_target,
        bool a_forcedBreak,
        bool& a_outStartedImmunity,
        float& a_outImmunitySec) noexcept;

    // Returns true and stamps the cooldown if CrowdShove is off cooldown for a_actor.
    [[nodiscard]] bool TryConsumeCrowdShoveCooldown(RE::FormID a_actorID, float a_cooldownSec) noexcept;

    // Grants or refreshes stagger immunity via CalibreStamina_GrantPoiseImmunity.
    void GrantPoiseImmunity(RE::FormID a_actorID, float a_durationSec) noexcept;

    // Cached 1 Hz per-actor armor conditioning multiplier keyed by FormID and equippedWeight change.
    [[nodiscard]] float GetCachedArmorConditioningMult(RE::Actor* a_actor) noexcept;

    // Lock-free snapshot for CalibreStamina_QueryActorState and TrueHUD special bar.
    [[nodiscard]] ActorPoiseSnapshot QueryPoiseSnapshot(const RE::Actor* a_actor) noexcept;
}
