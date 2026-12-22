#include "PCH.h"
#include "Bridges.h"

#include <algorithm>
#include <atomic>

#include "CalibreAPI.h"
#include "Composure.h"
#include "Settings.h"
#include "TrueDirectionalMovement-API.h"
#include "TrueHUD-API.h"
#include "logger.h"

namespace
{
    std::atomic_bool g_calibreConnected{ false };
    std::atomic<TRUEHUD_API::IVTrueHUD1*> g_trueHud{ nullptr };
    std::atomic<Bridges::TrueHudBarState> g_barState{ Bridges::TrueHudBarState::kAbsent };
    std::atomic<TDM_API::IVTDM1*> g_tdm{ nullptr };

    float GetCurrentSpecialResource(RE::Actor* a_actor)
    {
        if (!a_actor || !Settings::IsActive()) {
            return 0.0f;
        }
        const auto poise = Composure::QueryPoiseSnapshot(a_actor);
        const float maxVal = static_cast<float>(std::max<std::uint8_t>(poise.maxChain, 1u));
        if (poise.poiseImmune) {
            const auto profile = Composure::GetPoiseProfile(a_actor);
            const float frac = profile.immunitySec > 0.0f
                                   ? std::clamp(poise.poiseRemainingSec / profile.immunitySec, 0.0f, 1.0f)
                                   : 0.0f;
            return frac * maxVal;
        }
        const std::uint8_t rem = poise.maxChain > poise.currentChain
                                     ? static_cast<std::uint8_t>(poise.maxChain - poise.currentChain)
                                     : 0u;
        return static_cast<float>(rem);
    }

    float GetMaxSpecialResource(RE::Actor* a_actor)
    {
        if (!a_actor || !Settings::IsActive()) {
            return 0.0f;
        }
        const auto poise = Composure::QueryPoiseSnapshot(a_actor);
        return static_cast<float>(std::max<std::uint8_t>(poise.maxChain, 1u));
    }

    void RegisterCalibreApi()
    {
        const auto endpoints = CalibreAPI::Endpoints::Resolve();
        if (!endpoints.Available()) {
            g_calibreConnected.store(false, std::memory_order_release);
            logger::info("Bridges: CalibreCriticalOverhaul.dll not detected; running standalone without crit punish bridge.");
            return;
        }

        const auto res = endpoints.registerPreCritModifier(CALIBRE_API_VERSION, &Composure::OnCalibrePreCrit);
        if (res == kCalibreApi_OK || res == kCalibreApi_AlreadyRegistered) {
            g_calibreConnected.store(true, std::memory_order_release);
            logger::info("Bridges: connected CalibreAPI v{} pre-crit modifier callback.", CALIBRE_API_VERSION);
        } else {
            g_calibreConnected.store(false, std::memory_order_release);
            logger::warn("Bridges: Calibre_RegisterPreCritModifier returned code {}.", res);
        }
    }

    void RegisterTrueHud()
    {
        // Request V2 first and fall back to V1 per ersh1/TrueHUD/src/TrueHUDAPI.h:157-353.
        auto* api = static_cast<TRUEHUD_API::IVTrueHUD1*>(
            TRUEHUD_API::RequestPluginAPI(TRUEHUD_API::InterfaceVersion::V2));
        if (!api) {
            api = static_cast<TRUEHUD_API::IVTrueHUD1*>(
                TRUEHUD_API::RequestPluginAPI(TRUEHUD_API::InterfaceVersion::V1));
        }
        if (!api) {
            g_trueHud.store(nullptr, std::memory_order_release);
            g_barState.store(Bridges::TrueHudBarState::kAbsent, std::memory_order_release);
            logger::info("Bridges: TrueHUD.dll not detected.");
            return;
        }

        g_trueHud.store(api, std::memory_order_release);

        const auto tuning = Settings::Snapshot();
        if (tuning.trueHudPoiseBar == 0) {
            g_barState.store(Bridges::TrueHudBarState::kDisabled, std::memory_order_release);
            logger::info("Bridges: TrueHUD connected (Special Bar disabled by INI; break flashes={}).",
                tuning.trueHudFlashOnBreak ? 1 : 0);
            return;
        }

        if (tuning.trueHudPoiseBar == 1 && ::GetModuleHandleW(L"ChocolatePoiseReforged.dll") != nullptr) {
            g_barState.store(Bridges::TrueHudBarState::kYielded, std::memory_order_release);
            logger::info("TrueHUD: special bar owned by external poise plugin; yielding special bar and keeping Stamina break flashes active");
            return;
        }

        const auto handle = SKSE::GetPluginHandle();
        const auto claim = api->RequestSpecialResourceBarsControl(handle);
        if (claim == TRUEHUD_API::APIResult::OK || claim == TRUEHUD_API::APIResult::AlreadyGiven) {
            const auto reg = api->RegisterSpecialResourceFunctions(
                handle,
                &GetCurrentSpecialResource,
                &GetMaxSpecialResource,
                true,
                true);
            if (reg == TRUEHUD_API::APIResult::OK) {
                g_barState.store(Bridges::TrueHudBarState::kOwned, std::memory_order_release);
                logger::info("Bridges: TrueHUD Special Resource Bar claimed for Poise recovery meter.");
            } else {
                api->ReleaseSpecialResourceBarControl(handle);
                g_barState.store(Bridges::TrueHudBarState::kYielded, std::memory_order_release);
                logger::warn("Bridges: TrueHUD RegisterSpecialResourceFunctions returned {}; releasing Special Bar.",
                    static_cast<int>(reg));
            }
        } else {
            g_barState.store(Bridges::TrueHudBarState::kYielded, std::memory_order_release);
            logger::info("TrueHUD: special bar owned by external poise plugin; yielding special bar and keeping Stamina break flashes active");
        }
    }

    void RegisterTdm()
    {
        // Request V1 (lowest version carrying GetTargetLockState) so older TDM builds still connect cleanly (ersh1/TrueDirectionalMovement/src/TrueDirectionalMovementAPI.h:16-23,88).
        auto* api = static_cast<TDM_API::IVTDM1*>(
            TDM_API::RequestPluginAPI(TDM_API::InterfaceVersion::V1));
        g_tdm.store(api, std::memory_order_release);
        if (api) {
            logger::info("Bridges: connected TrueDirectionalMovement API V1 for target-lock aim sway pause.");
        } else {
            logger::info("Bridges: TrueDirectionalMovement.dll not detected.");
        }
    }
}

namespace Bridges
{
    void Register()
    {
        RegisterCalibreApi();
        RegisterTrueHud();
        RegisterTdm();
    }

    void FlashStaminaOnBreak(RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.trueHudFlashOnBreak) {
            return;
        }
        if (auto* api = g_trueHud.load(std::memory_order_acquire)) {
            api->FlashActorValue(a_actor->GetHandle(), RE::ActorValue::kStamina, true);
        }
    }

    void FlashPoiseSpecialBar(RE::Actor* a_actor) noexcept
    {
        if (!a_actor || g_barState.load(std::memory_order_acquire) != TrueHudBarState::kOwned) {
            return;
        }
        if (auto* api = g_trueHud.load(std::memory_order_acquire)) {
            api->FlashActorSpecialBar(SKSE::GetPluginHandle(), a_actor->GetHandle(), true);
        }
    }

    bool CalibreApiConnected() noexcept
    {
        return g_calibreConnected.load(std::memory_order_acquire);
    }

    bool TrueHudAvailable() noexcept
    {
        return g_trueHud.load(std::memory_order_acquire) != nullptr;
    }

    TrueHudBarState GetTrueHudBarState() noexcept
    {
        return g_barState.load(std::memory_order_acquire);
    }

    const char* TrueHudBarStateLabel() noexcept
    {
        switch (g_barState.load(std::memory_order_acquire)) {
        case TrueHudBarState::kOwned:
            return "Owned";
        case TrueHudBarState::kYielded:
            return "Yielded";
        case TrueHudBarState::kDisabled:
            return "Disabled";
        default:
            return "Absent";
        }
    }

    bool TdmAvailable() noexcept
    {
        return g_tdm.load(std::memory_order_acquire) != nullptr;
    }

    bool IsTdmTargetLocked() noexcept
    {
        // GetTargetLockState reads TDM's game-thread lock state without atomics, so callers invoke this on the main game thread (ersh1/TrueDirectionalMovement/src/ModAPI.cpp:25-32).
        if (auto* api = g_tdm.load(std::memory_order_acquire)) {
            return api->GetTargetLockState();
        }
        return false;
    }
}
