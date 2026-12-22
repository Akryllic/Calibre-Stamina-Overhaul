#include "PCH.h"

#define CALIBRE_STAMINA_API_EXPORTS
#include "CalibreStaminaAPI.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "ApiInternal.h"
#include "Composure.h"
#include "Regen.h"
#include "Settings.h"
#include "logger.h"

namespace
{
    // Fixed lock-free listener array populated during SKSE startup and scanned via acquire loads on combat threads.
    std::array<std::atomic<CalibrePostureEventCallback>, CALIBRE_STAMINA_API_MAX_LISTENERS> g_postureCallbacks{};
    std::atomic<std::uint32_t> g_postureCount{ 0 };

    [[nodiscard]] const char* EventNameForKind(std::uint8_t a_kind) noexcept
    {
        switch (a_kind) {
        case kCalibrePostureEvent_GuardBreak:
            return "CalibreStamina_GuardBreak";
        case kCalibrePostureEvent_FrostBreak:
            return "CalibreStamina_FrostBreak";
        case kCalibrePostureEvent_WindUpInterrupt:
            return "CalibreStamina_WindUpInterrupt";
        case kCalibrePostureEvent_PoiseImmunityStart:
            return "CalibreStamina_PoiseImmunityStart";
        default:
            return nullptr;
        }
    }
}

namespace Api
{
    void DispatchPostureEvent(const CalibrePostureEvent& a_event, const char* a_strArg) noexcept
    {
        const std::uint32_t count = g_postureCount.load(std::memory_order_acquire);
        for (std::uint32_t i = 0; i < count && i < CALIBRE_STAMINA_API_MAX_LISTENERS; ++i) {
            if (const auto fn = g_postureCallbacks[i].load(std::memory_order_acquire)) {
                fn(std::addressof(a_event));
            }
        }

        const char* eventName = EventNameForKind(a_event.kind);
        if (!eventName || !a_event.target) {
            return;
        }

        // Emit a zero-header SKSE ModCallbackEvent alongside C-ABI listeners so Papyrus and lightweight SKSE mods can subscribe without CalibreStaminaAPI.h.
        if (auto* source = SKSE::GetModCallbackEventSource()) {
            const SKSE::ModCallbackEvent modEvent{
                RE::BSFixedString(eventName),
                RE::BSFixedString(a_strArg ? a_strArg : ""),
                a_event.kind == kCalibrePostureEvent_WindUpInterrupt ? a_event.magnitude : a_event.windowDurationSec,
                a_event.target
            };
            source->SendEvent(std::addressof(modEvent));
        }
    }
}

extern "C"
{
    CalibreStaminaApiResult __cdecl CalibreStamina_QueryActorState(
        std::uint32_t a_apiVersion,
        RE::Actor* a_actor,
        CalibreActorStaminaState* a_outState) noexcept
    {
        if (a_apiVersion != CALIBRE_STAMINA_API_VERSION) {
            return kCalibreStaminaApi_VersionMismatch;
        }
        if (!a_actor || !a_outState) {
            return kCalibreStaminaApi_InvalidArg;
        }

        *a_outState = CalibreActorStaminaState{};
        a_outState->apiVersion = CALIBRE_STAMINA_API_VERSION;
        a_outState->systemActive = Settings::IsActive();
        a_outState->composureBand = Composure::EvaluateBand(a_actor);
        a_outState->regenPausedByAction = Regen::IsRegenPausedByAction(a_actor);

        const auto poise = Composure::QueryPoiseSnapshot(a_actor);
        a_outState->poiseImmune = poise.poiseImmune;
        a_outState->punishWindowActive = poise.punishActive;
        a_outState->currentStaggerChain = poise.currentChain;
        a_outState->maxStaggerChain = poise.maxChain;
        a_outState->poiseRemainingSec = poise.poiseRemainingSec;
        a_outState->punishRemainingSec = poise.punishRemainingSec;

        const auto tuning = Settings::Snapshot();
        const float armorMult = Composure::GetCachedArmorConditioningMult(a_actor);
        a_outState->effectiveCombatRegenMult = a_outState->systemActive
                                                   ? (tuning.neutralCombatRegenMult * armorMult)
                                                   : 1.0f;
        return kCalibreStaminaApi_OK;
    }

    CalibreStaminaApiResult __cdecl CalibreStamina_RegisterPostureCallback(
        std::uint32_t a_apiVersion,
        CalibrePostureEventCallback a_callback) noexcept
    {
        if (a_apiVersion != CALIBRE_STAMINA_API_VERSION) {
            return kCalibreStaminaApi_VersionMismatch;
        }
        if (!a_callback) {
            return kCalibreStaminaApi_InvalidArg;
        }

        // CAS slot claiming prevents lost updates when multiple plugins register concurrently without sharing a mutex.
        for (;;) {
            const std::uint32_t count = g_postureCount.load(std::memory_order_acquire);
            for (std::uint32_t i = 0; i < count && i < CALIBRE_STAMINA_API_MAX_LISTENERS; ++i) {
                if (g_postureCallbacks[i].load(std::memory_order_acquire) == a_callback) {
                    return kCalibreStaminaApi_AlreadyRegistered;
                }
            }
            if (count >= CALIBRE_STAMINA_API_MAX_LISTENERS) {
                logger::warn("API: posture callback table full ({} listeners).", CALIBRE_STAMINA_API_MAX_LISTENERS);
                return kCalibreStaminaApi_TableFull;
            }

            CalibrePostureEventCallback expected = nullptr;
            if (g_postureCallbacks[count].compare_exchange_strong(
                    expected, a_callback, std::memory_order_release, std::memory_order_relaxed)) {
                g_postureCount.fetch_add(1u, std::memory_order_release);
                logger::info("API: registered posture listener #{}.", count + 1u);
                return kCalibreStaminaApi_OK;
            }
        }
    }

    CalibreStaminaApiResult __cdecl CalibreStamina_GrantPoiseImmunity(
        std::uint32_t a_apiVersion,
        RE::Actor* a_actor,
        float a_durationSec) noexcept
    {
        if (a_apiVersion != CALIBRE_STAMINA_API_VERSION) {
            return kCalibreStaminaApi_VersionMismatch;
        }
        if (!a_actor || !std::isfinite(a_durationSec) || a_durationSec <= 0.0f) {
            return kCalibreStaminaApi_InvalidArg;
        }

        Composure::GrantPoiseImmunity(a_actor->GetFormID(), a_durationSec);
        return kCalibreStaminaApi_OK;
    }
}
