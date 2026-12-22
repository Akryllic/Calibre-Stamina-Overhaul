#include "PCH.h"
#include "Regen.h"

#include <algorithm>
#include <atomic>
#include <cmath>

#include "ActorScope.h"
#include "AimSway.h"
#include "Composure.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr float MAX_HOLD_DT = 0.25f;
    constexpr float CROSSBOW_ZOOM_GRACE_SEC = 2.5f;
    constexpr float CROSSBOW_ZOOM_DRAIN_PER_SEC = 4.0f;
    constexpr std::uint64_t BOW_CANCEL_RETRY_MS = 150u;

    std::atomic<float> g_bowDrawnHoldSec{ 0.0f };
    std::atomic<float> g_xbowZoomHoldSec{ 0.0f };
    std::atomic<std::uint64_t> g_lastBowCancelMs{ 0u };

    [[nodiscard]] bool IsPlayerBowZoomed() noexcept
    {
        if (const auto* cam = RE::PlayerCamera::GetSingleton()) {
            return cam->GetRuntimeData2().bowZoomedIn;
        }
        return false;
    }

    [[nodiscard]] const RE::TESObjectWEAP* EquippedRightWeapon(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return nullptr;
        }
        const auto* form = a_actor->GetEquippedObject(false);
        return form ? form->As<RE::TESObjectWEAP>() : nullptr;
    }

    [[nodiscard]] bool IsAimingCrossbow(const RE::Actor* a_actor) noexcept
    {
        const auto* weapon = EquippedRightWeapon(a_actor);
        if (!weapon || !weapon->IsCrossbow()) {
            return false;
        }
        const auto* state = a_actor->AsActorState();
        if (state && state->actorState2.wantBlocking != 0) {
            return true;
        }
        return a_actor->IsPlayerRef() && IsPlayerBowZoomed();
    }

    // Evaluates EP 27 (kModPowerAttackStamina) relative to EagleEye30's SetValue 10 baseline so EagleEye2 (SetValue 5) halves over-hold drain without EagleEye30 raising it.
    [[nodiscard]] float BowOverHoldPerkScale(RE::Actor* a_player, RE::TESObjectWEAP* a_bow) noexcept
    {
        if (!a_player || !a_bow || !a_player->HasPerkEntries(RE::BGSEntryPoint::ENTRY_POINT::kModPowerAttackStamina)) {
            return 1.0f;
        }
        float probe = 10.0f;
        RE::BGSEntryPoint::HandleEntryPoint(
            RE::BGSEntryPoint::ENTRY_POINT::kModPowerAttackStamina,
            a_player,
            a_bow,
            &probe);
        if (!std::isfinite(probe)) {
            return 1.0f;
        }
        return std::clamp(probe / 10.0f, 0.25f, 1.0f);
    }

    void ClearPlayerRangedHoldIfDirty() noexcept
    {
        if (g_bowDrawnHoldSec.load(std::memory_order_relaxed) != 0.0f) {
            g_bowDrawnHoldSec.store(0.0f, std::memory_order_relaxed);
        }
        if (g_xbowZoomHoldSec.load(std::memory_order_relaxed) != 0.0f) {
            g_xbowZoomHoldSec.store(0.0f, std::memory_order_relaxed);
        }
        if (g_lastBowCancelMs.load(std::memory_order_relaxed) != 0u) {
            g_lastBowCancelMs.store(0u, std::memory_order_relaxed);
        }
    }

    void TickPlayerRangedHold(RE::Actor* a_player, float a_delta, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.rangedStamina) {
            ClearPlayerRangedHoldIfDirty();
            return;
        }
        if (!a_player || !std::isfinite(a_delta) || a_delta <= 0.0f) {
            return;
        }
        const float dt = std::min(a_delta, MAX_HOLD_DT);
        auto* state = a_player->AsActorState();
        if (!state) {
            return;
        }

        const auto atk = state->GetAttackState();
        auto* rightForm = a_player->GetEquippedObject(false);
        auto* weapon = rightForm ? rightForm->As<RE::TESObjectWEAP>() : nullptr;

        // Bow grace timer begins strictly once kBowDrawn [10] is reached so PoE Long Draw pull time is never taxed (CommonLibSSE-NG/include/RE/A/ActorState.h:35).
        if (weapon && weapon->IsBow() && atk == RE::ATTACK_STATE_ENUM::kBowDrawn) {
            g_xbowZoomHoldSec.store(0.0f, std::memory_order_relaxed);
            const float held = g_bowDrawnHoldSec.load(std::memory_order_relaxed) + dt;
            g_bowDrawnHoldSec.store(held, std::memory_order_relaxed);

            if (held > a_tuning.bowHoldGraceSec && a_tuning.bowOverHoldDrainPerSec > 0.0f) {
                const float rate = a_tuning.bowOverHoldDrainPerSec * BowOverHoldPerkScale(a_player, weapon);
                Util::DrainStaminaClamped(a_player, rate * dt);
                if (Util::GetActorValueSafe(a_player, RE::ActorValue::kStamina) <= 0.0f) {
                    const std::uint64_t nowMs = Util::NowMs();
                    const std::uint64_t lastCancelMs = g_lastBowCancelMs.load(std::memory_order_relaxed);
                    if (nowMs - lastCancelMs >= BOW_CANCEL_RETRY_MS) {
                        g_lastBowCancelMs.store(nowMs, std::memory_order_relaxed);
                        state->actorState2.wantBlocking = 0;
                        a_player->NotifyAnimationGraph("bowZoomStop");
                        // Mirrors ReadyWeaponHandler::ProcessButton (41354/42428) cancelling a drawn bow via PlayerControls::PerformAction (41271/42350) with kActionRightInterrupt (CommonLibSSE-NG/include/RE/B/BGSDefaultObjectManager.h:65, CommonLibSSE-NG/include/RE/A/ActionInput.h:22).
                        if (auto* controls = RE::PlayerControls::GetSingleton()) {
                            using PerformActionFn = bool (*)(RE::PlayerControls*, RE::DEFAULT_OBJECT, RE::ActionInput::Priority);
                            static const REL::Relocation<PerformActionFn> performAction{ RELOCATION_ID(41271, 42350) };
                            performAction(controls, RE::DEFAULT_OBJECT::kActionRightInterrupt, RE::ActionInput::Priority::kTry);
                        }
                        Util::EnsureMinStaminaRegenDelay(a_player, Settings::DamagedStaminaRegenDelayGmst());
                    }
                }
            }
            return;
        }

        g_bowDrawnHoldSec.store(0.0f, std::memory_order_relaxed);
        g_lastBowCancelMs.store(0u, std::memory_order_relaxed);

        if (weapon && weapon->IsCrossbow() && IsPlayerBowZoomed()) {
            const float held = g_xbowZoomHoldSec.load(std::memory_order_relaxed) + dt;
            g_xbowZoomHoldSec.store(held, std::memory_order_relaxed);

            if (held > CROSSBOW_ZOOM_GRACE_SEC) {
                Util::DrainStaminaClamped(a_player, CROSSBOW_ZOOM_DRAIN_PER_SEC * dt);
                if (Util::GetActorValueSafe(a_player, RE::ActorValue::kStamina) <= 0.0f) {
                    state->actorState2.wantBlocking = 0;
                    a_player->NotifyAnimationGraph("bowZoomStop");
                    g_xbowZoomHoldSec.store(0.0f, std::memory_order_relaxed);
                    Util::EnsureMinStaminaRegenDelay(a_player, Settings::DamagedStaminaRegenDelayGmst());
                }
            }
            return;
        }

        g_xbowZoomHoldSec.store(0.0f, std::memory_order_relaxed);
    }

    // H06: wraps Character::Update_RegenDelay_ (37516/38461) inside RestoreStaminaRegen RELOCATION_ID(37510, 38452).
    // Returning true skips Stamina restoration on this tick while still ticking native staminaRegenDelay at real-time 1.0x.
    struct StaminaRegenPauseHook
    {
        static bool thunk(RE::Actor* a_actor, RE::ActorValue a_av, float a_delta)
        {
            if (Settings::IsActive() && a_actor && a_av == RE::ActorValue::kStamina) {
                // Append queued Short-Breath extra delay after ApplyAttackStaminaCost wrote native overdraft delay and before Update_RegenDelay_ decrements it.
                const float extraDelay = Composure::TakePendingExtraRegenDelay(a_actor->GetFormID());
                if (extraDelay > 0.0f) {
                    Util::AddStaminaRegenDelay(a_actor, extraDelay);
                }
            }

            const bool delayed = func(a_actor, a_av, a_delta);
            if (!a_actor || a_av != RE::ActorValue::kStamina) {
                return delayed;
            }
            if (!Settings::IsActive()) {
                if (a_actor->IsPlayerRef()) {
                    ClearPlayerRangedHoldIfDirty();
                    AimSway::ClearActiveSway();
                }
                return delayed;
            }

            const auto tuning = Settings::Snapshot();
            if (a_actor->IsPlayerRef()) {
                TickPlayerRangedHold(a_actor, a_delta, tuning);
                AimSway::UpdatePlayerFromRegenTick(a_actor, a_delta, tuning);
            }

            if (delayed) {
                return true;
            }
            if (tuning.actionRegenPause && Regen::IsRegenPausedByAction(a_actor)) {
                return true;
            }
            return false;
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // H07: wraps RestoreActorValue (SE 37513) / ApplyRegenRateAndRestore (AE 38459) inside RestoreStaminaRegen RELOCATION_ID(37510, 38452).
    // Both runtimes pass (Actor*, ActorValue, float) returning void; scaling arg3 scales restored SP identically on 1.5.97, 1.6.1170, and 1.7.104.
    struct StaminaRegenScaleHook
    {
        static void thunk(RE::Actor* a_actor, RE::ActorValue a_av, float a_amountOrDelta)
        {
            if (Settings::IsActive() && a_actor && a_av == RE::ActorValue::kStamina && a_actor->IsInCombat()) {
                const auto tuning = Settings::Snapshot();
                float scale = tuning.neutralCombatRegenMult;
                if (tuning.armorConditioning) {
                    scale *= Composure::GetCachedArmorConditioningMult(a_actor);
                }
                a_amountOrDelta *= scale;
            }
            func(a_actor, a_av, a_amountOrDelta);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // H08: wraps Character::Update_RegenDelay_ (37516/38461) inside RestoreMagickaRegen RELOCATION_ID(37511, 38453).
    // Pauses Magicka recovery strictly while actorState2.staggered != 0 (CommonLibSSE-NG/include/RE/A/ActorState.h:139,205).
    struct MagickaRegenPauseHook
    {
        static bool thunk(RE::Actor* a_actor, RE::ActorValue a_av, float a_delta)
        {
            const bool delayed = func(a_actor, a_av, a_delta);
            if (delayed || !Settings::IsActive() || !a_actor || a_av != RE::ActorValue::kMagicka) {
                return delayed;
            }
            const auto tuning = Settings::Snapshot();
            if (tuning.pauseMagickaRegenOnStagger && a_actor->AsActorState() && a_actor->AsActorState()->IsStaggered()) {
                return true;
            }
            return false;
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // H14: wraps BGSEntryPoint::HandleEntryPoint (EP 38 kModSpellCost) inside MagicItem::CalculateCost RELOCATION_ID(11213, 11321) (CommonLibSSE-NG/src/RE/M/MagicItem.cpp:42-47).
    // Runs on both auto-calc and manual-cost spells only when a_caster != nullptr, never altering TESForm::GetGoldValue.
    struct SpellStrainCostHook
    {
        static void thunk(
            RE::BGSEntryPoint::ENTRY_POINT a_ep,
            RE::Actor* a_caster,
            RE::MagicItem* a_spell,
            float* a_cost)
        {
            func(a_ep, a_caster, a_spell, a_cost);
            if (!Settings::IsActive() || !a_caster || !a_spell || !a_cost || *a_cost <= 0.0f) {
                return;
            }
            if (a_spell->GetFormType() != RE::FormType::Spell ||
                a_spell->GetSpellType() != RE::MagicSystem::SpellType::kSpell) {
                return;
            }
            const auto tuning = Settings::Snapshot();
            if (tuning.exhaustedSpellStrain && Composure::IsExhausted(a_caster)) {
                *a_cost *= tuning.exhaustedSpellCostMult;
            }
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace Regen
{
    void InstallHooks()
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto staminaRegenBase = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(37510, 38452) }.address();

        const auto h06 = staminaRegenBase + REL::Relocate(0x1B, 0x2C);
        if (Util::IsCallSite(h06)) {
            // patchsite 38452+0x2C/5, 1.7.104:38452+0x2C/5, 1.5.97:37510+0x1B/5
            StaminaRegenPauseHook::func = trampoline.write_call<5>(h06, StaminaRegenPauseHook::thunk);
            logger::info("Hooks: installed H06 StaminaRegenPauseHook at SkyrimSE.exe+{:X}.", h06 - base);
        } else {
            logger::error("Hooks: H06 StaminaRegenPauseHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h06 - base);
        }

        const auto h07 = staminaRegenBase + REL::Relocate(0x176, 0xE1);
        if (Util::IsCallSite(h07)) {
            // patchsite 38452+0xE1/5, 1.7.104:38452+0xE1/5, 1.5.97:37510+0x176/5
            StaminaRegenScaleHook::func = trampoline.write_call<5>(h07, StaminaRegenScaleHook::thunk);
            logger::info("Hooks: installed H07 StaminaRegenScaleHook at SkyrimSE.exe+{:X}.", h07 - base);
        } else {
            logger::error("Hooks: H07 StaminaRegenScaleHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h07 - base);
        }

        const auto h08 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(37511, 38453) }.address() + 0x19;
        if (Util::IsCallSite(h08)) {
            // patchsite 38453+0x19/5, 1.7.104:38453+0x19/5, 1.5.97:37511+0x19/5
            MagickaRegenPauseHook::func = trampoline.write_call<5>(h08, MagickaRegenPauseHook::thunk);
            logger::info("Hooks: installed H08 MagickaRegenPauseHook at SkyrimSE.exe+{:X}.", h08 - base);
        } else {
            logger::error("Hooks: H08 MagickaRegenPauseHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h08 - base);
        }

        const auto h14 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(11213, 11321) }.address() + REL::Relocate(0xDB, 0xD8);
        if (Util::IsCallSite(h14)) {
            // patchsite 11321+0xD8/5, 1.7.104:11321+0xD8/5, 1.5.97:11213+0xDB/5
            SpellStrainCostHook::func = trampoline.write_call<5>(h14, SpellStrainCostHook::thunk);
            logger::info("Hooks: installed H14 SpellStrainCostHook at SkyrimSE.exe+{:X}.", h14 - base);
        } else {
            logger::error("Hooks: H14 SpellStrainCostHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h14 - base);
        }
    }

    void ResetTransientState() noexcept
    {
        g_bowDrawnHoldSec.store(0.0f, std::memory_order_relaxed);
        g_xbowZoomHoldSec.store(0.0f, std::memory_order_relaxed);
        g_lastBowCancelMs.store(0u, std::memory_order_relaxed);
    }

    bool IsRegenPausedByAction(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return false;
        }
        if (a_actor->IsBlocking()) {
            return true;
        }
        const auto* state = a_actor->AsActorState();
        if (!state) {
            return false;
        }
        if (state->IsStaggered()) {
            return true;
        }
        const auto atk = static_cast<std::uint32_t>(state->GetAttackState());
        if (atk >= static_cast<std::uint32_t>(RE::ATTACK_STATE_ENUM::kDraw) &&
            atk <= static_cast<std::uint32_t>(RE::ATTACK_STATE_ENUM::kBash)) {
            return true;
        }
        const auto* weapon = EquippedRightWeapon(a_actor);
        if (weapon && weapon->IsCrossbow()) {
            return IsAimingCrossbow(a_actor) ||
                   atk == static_cast<std::uint32_t>(RE::ATTACK_STATE_ENUM::kBowDraw) ||
                   atk == static_cast<std::uint32_t>(RE::ATTACK_STATE_ENUM::kBowReleasing);
        }
        return atk >= static_cast<std::uint32_t>(RE::ATTACK_STATE_ENUM::kBowDraw) &&
               atk <= static_cast<std::uint32_t>(RE::ATTACK_STATE_ENUM::kBowReleasing);
    }
}
