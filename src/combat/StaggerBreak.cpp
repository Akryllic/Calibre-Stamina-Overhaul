#include "PCH.h"
#include "StaggerBreak.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "ActorScope.h"
#include "ApiInternal.h"
#include "Bridges.h"
#include "Composure.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr float MIN_STAGGER_THRESHOLD = 0.08f;
    constexpr float FORCED_BREAK_MIN_STAGGER = 0.75f;
    constexpr float SHOVE_MAX_Z_DELTA = 160.0f;
    constexpr float SHOVE_VELOCITY_TIME = 0.24f;
    constexpr std::size_t MAX_HIGH_ACTOR_SCAN = 512u;
    constexpr std::size_t MAX_SHOVE_TARGETS = 32u;

    // 360-degree Havok LOS raycast avoids PlayerCharacter::HasLineOfSight camera frustum culling (CommonLibSSE-NG/include/RE/B/bhkWorld.h:41,46, CommonLibSSE-NG/include/RE/B/bhkPickData.h:14-19).
    [[nodiscard]] bool HasRadialLineOfSight(RE::Actor* a_originActor, RE::Actor* a_target) noexcept
    {
        auto* cell = a_originActor ? a_originActor->GetParentCell() : nullptr;
        auto* world = cell ? cell->GetbhkWorld() : nullptr;
        if (!world || !a_target) {
            return true;
        }

        const auto from = a_originActor->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, 52.0f };
        const auto to = a_target->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, 44.0f };
        const float worldScale = RE::bhkWorld::GetWorldScale();

        RE::bhkPickData pick{};
        pick.rayInput.from = RE::hkVector4(from * worldScale);
        pick.rayInput.to = RE::hkVector4(to * worldScale);
        pick.rayInput.enableShapeCollectionFilter = false;

        RE::CFilter filter{};
        a_originActor->GetCollisionFilterInfo(filter);
        filter.SetCollisionLayer(RE::COL_LAYER::kLOS);
        pick.rayInput.filterInfo = filter;
        pick.rayOutput.Reset();
        world->PickObject(pick);

        if (!pick.rayOutput.HasHit() || !std::isfinite(pick.rayOutput.hitFraction)) {
            return true;
        }
        auto* hitRef = pick.rayOutput.rootCollidable
                           ? RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable)
                           : nullptr;
        return hitRef && hitRef->As<RE::Actor>() != nullptr;
    }

    // Opt-in non-ragdoll horizontal radial shove via Actor::ApplyCurrent with zero Health invulnerability frames.
    void ExecuteCrowdShove(RE::Actor* a_player, float a_radius, float a_speedMps) noexcept
    {
        if (!a_player || a_player->IsDead() || a_player->IsDisabled() || !a_player->Is3DLoaded()) {
            return;
        }
        auto* lists = RE::ProcessLists::GetSingleton();
        if (!lists) {
            return;
        }

        const auto origin = a_player->GetPosition();
        const float radiusSq = a_radius * a_radius;
        std::array<RE::NiPointer<RE::Actor>, MAX_SHOVE_TARGETS> struck{};
        std::size_t struckCount = 0;

        // Collect candidates into a bounded stack buffer before invoking Havok push physics (ItzIvy05/IvysAltDeathMod/src/CalmSystem.cpp:54-61).
        std::size_t scanned = 0;
        for (auto& handle : lists->highActorHandles) {
            if (++scanned > MAX_HIGH_ACTOR_SCAN || struckCount >= MAX_SHOVE_TARGETS) {
                break;
            }
            auto actor = handle.get();
            if (!actor || actor.get() == a_player || actor->IsDead() || actor->IsDisabled() ||
                !actor->Is3DLoaded() || actor->IsInKillMove()) {
                continue;
            }
            const auto pos = actor->GetPosition();
            if (std::abs(pos.z - origin.z) > SHOVE_MAX_Z_DELTA) {
                continue;
            }
            if (pos.GetSquaredDistance(origin) > radiusSq) {
                continue;
            }
            if (!actor->IsHostileToActor(a_player) ||
                ActorScope::IsPlayerAllyOrSummon(actor.get()) ||
                ActorScope::IsPushImmune(actor.get())) {
                continue;
            }
            if (!HasRadialLineOfSight(a_player, actor.get())) {
                continue;
            }
            struck[struckCount++] = std::move(actor);
        }

        const float playerYaw = a_player->GetAngleZ();
        for (std::size_t i = 0; i < struckCount; ++i) {
            auto* victim = struck[i].get();
            if (!victim || victim->IsDead() || victim->IsDisabled() || !victim->Is3DLoaded() || victim->IsInKillMove()) {
                continue;
            }
            if (auto* ctrl = victim->GetCharController();
                ctrl && !ctrl->flags.any(RE::CHARACTER_FLAGS::kNotPushable, RE::CHARACTER_FLAGS::kNotPushablePermanent)) {
                const auto pos = victim->GetPosition();
                float dx = pos.x - origin.x;
                float dy = pos.y - origin.y;
                const float len = std::hypot(dx, dy);
                if (len > 1.0e-3f) {
                    dx /= len;
                    dy /= len;
                } else {
                    dx = std::sin(playerYaw);
                    dy = std::cos(playerYaw);
                }
                victim->ApplyCurrent(SHOVE_VELOCITY_TIME, RE::hkVector4{ dx * a_speedMps, dy * a_speedMps, 0.0f, 0.0f });
            }
        }
    }

    void QueueCrowdShove(RE::Actor* a_player, float a_radius, float a_speedMps) noexcept
    {
        if (!a_player) {
            return;
        }
        const auto handle = a_player->GetHandle();
        const auto gen = Composure::LoadGeneration();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([handle, a_radius, a_speedMps, gen]() {
                if (Composure::LoadGeneration() != gen) {
                    return;
                }
                if (const auto refr = handle.get()) {
                    if (auto* player = refr->As<RE::Actor>()) {
                        ExecuteCrowdShove(player, a_radius, a_speedMps);
                    }
                }
            });
        }
    }

    // H13: wraps BGSEntryPoint::HandleEntryPoint (EP 33 kModIncomingStagger) inside Actor::Stagger RELOCATION_ID(36700, 37710) (CommonLibSSE-NG/src/RE/A/Actor.cpp:1351-1356, CommonLibSSE-NG/include/RE/B/BGSEntryPoint.h:48).
    // Setting *a_staggerMag <= 0.0f triggers the engine's native abort right after the call before graph vars or kActionStaggerStart fire.
    struct UnifiedStaggerHook
    {
        static void thunk(
            RE::BGSEntryPoint::ENTRY_POINT a_ep,
            RE::Actor* a_target,
            RE::Actor* a_aggressor,
            float* a_staggerMag)
        {
            func(a_ep, a_target, a_aggressor, a_staggerMag);

            if (!Settings::IsActive() || !a_target || !a_staggerMag) {
                return;
            }

            // Always consume any pending forced break token before checking EP 33 zeroing so perk immunities (Guardian, Tower of Strength) do not leave stale tokens or trigger a second Stagger call.
            const bool forcedBreak = Composure::TryConsumeForcedBreak(a_target->GetFormID());
            if (*a_staggerMag <= 0.0f) {
                return;
            }

            if (forcedBreak) {
                *a_staggerMag = std::max(*a_staggerMag, FORCED_BREAK_MIN_STAGGER);
                bool unusedImm = false;
                float unusedSec = 0.0f;
                (void)Composure::EvaluateIncomingStaggerChain(a_target, true, unusedImm, unusedSec);
                return;
            }

            const auto tuning = Settings::Snapshot();
            float mag = *a_staggerMag;

            if (tuning.wardPostureDefense) {
                const float wardPower = Util::GetActorValueSafe(a_target, RE::ActorValue::kWardPower);
                if (wardPower > 0.0f) {
                    const float reduction = std::clamp(
                        tuning.wardStaggerReductionMin +
                            (tuning.wardStaggerReductionMax - tuning.wardStaggerReductionMin) * (wardPower / 80.0f),
                        tuning.wardStaggerReductionMin,
                        tuning.wardStaggerReductionMax);
                    mag *= (1.0f - reduction);
                }
            }

            if (tuning.composedBlockMitigation && a_target->IsBlocking() && !Composure::IsExhausted(a_target)) {
                const bool hasShield = ActorScope::GetEquippedShield(a_target) != nullptr;
                mag *= hasShield ? tuning.composedShieldMitigationMult : tuning.composedWeaponMitigationMult;
            }

            if (Composure::IsExhausted(a_target)) {
                mag *= tuning.exhaustedIncomingStaggerMult;
            }

            bool startedImmunity = false;
            float immunitySec = 0.0f;
            const float chainMult = Composure::EvaluateIncomingStaggerChain(a_target, false, startedImmunity, immunitySec);
            mag *= chainMult;

            if (mag < MIN_STAGGER_THRESHOLD) {
                mag = 0.0f;
            }
            *a_staggerMag = mag;

            if (startedImmunity) {
                Bridges::FlashPoiseSpecialBar(a_target);
                const auto profile = Composure::GetPoiseProfile(a_target);

                CalibrePostureEvent ev{};
                ev.apiVersion = CALIBRE_STAMINA_API_VERSION;
                ev.kind = kCalibrePostureEvent_PoiseImmunityStart;
                ev.target = a_target;
                ev.aggressor = a_aggressor;
                ev.windowDurationSec = immunitySec;
                ev.magnitude = mag;
                Api::DispatchPostureEvent(ev, profile.tierLabel);

                if (tuning.staggerBreakCrowdShove &&
                    a_target->IsPlayerRef() &&
                    Composure::TryConsumeCrowdShoveCooldown(a_target->GetFormID(), tuning.crowdShoveCooldownSec)) {
                    QueueCrowdShove(a_target, tuning.crowdShoveRadius, tuning.crowdShoveSpeedMps);
                }
            }
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace StaggerBreak
{
    void InstallHooks()
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto h13 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(36700, 37710) }.address() + REL::Relocate(0xAE, 0xB9);
        if (Util::IsCallSite(h13)) {
            // patchsite 37710+0xB9/5, 1.7.104:37710+0xB9/5, 1.5.97:36700+0xAE/5
            UnifiedStaggerHook::func = trampoline.write_call<5>(h13, UnifiedStaggerHook::thunk);
            logger::info("Hooks: installed H13 UnifiedStaggerHook at SkyrimSE.exe+{:X}.", h13 - base);
        } else {
            logger::error("Hooks: H13 UnifiedStaggerHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h13 - base);
        }
    }
}
