#include "PCH.h"

#include "Actions.h"
#include "ActorScope.h"
#include "AimSway.h"
#include "Bridges.h"
#include "Composure.h"
#include "Hooks.h"
#include "Menu.h"
#include "Regen.h"
#include "Settings.h"
#include "logger.h"

namespace
{
    void ResetAllTransientState() noexcept
    {
        Composure::BumpLoadGeneration();
        Composure::ResetTransientState();
        Actions::ResetTransientState();
        Regen::ResetTransientState();
        AimSway::ResetTransientState();
    }

    void OnMessage(SKSE::MessagingInterface::Message* a_message)
    {
        if (!a_message) {
            return;
        }

        switch (a_message->type) {
        // Install at kPostLoad so H10 nests strictly inside CalibreCriticalOverhaul's kDataLoaded CombatHitHook.
        case SKSE::MessagingInterface::kPostLoad:
            Hooks::Install();
            break;

        case SKSE::MessagingInterface::kDataLoaded:
            Settings::Load();
            Settings::OnDataLoaded();
            ActorScope::LoadForms();
            Bridges::Register();
            Menu::Register();
            logger::info("CalibreStaminaOverhaul startup complete (active={}).", Settings::IsActive() ? 1 : 0);
            break;

        case SKSE::MessagingInterface::kPreLoadGame:
            ResetAllTransientState();
            break;

        case SKSE::MessagingInterface::kNewGame:
            ResetAllTransientState();
            Settings::OnNewGame();
            Menu::MarkSettingsDirty();
            break;

        case SKSE::MessagingInterface::kPostLoadGame:
            AimSway::ResetTransientState();
            if (a_message->data != nullptr) {
                Settings::OnPostLoadGame();
                Menu::MarkSettingsDirty();
            }
            break;

        default:
            break;
        }
    }
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    SetupLog();
    logger::info("CalibreStaminaOverhaul v1.0.0.0 loaded (CommonLibSSE-NG 22.1.0).");

    // Reserve 256 bytes for 14 5-byte call-site hooks (196 B required) while keeping SetupLog's sink intact (CommonLibSSE-NG/include/SKSE/API.h:28, CommonLibSSE-NG/src/SKSE/API.cpp:96,120).
    SKSE::Init(a_skse, { .log = false, .trampoline = true, .trampolineSize = 256 });

    const auto* messaging = SKSE::GetMessagingInterface();
    if (!messaging || !messaging->RegisterListener(OnMessage)) {
        logger::critical("Failed to register SKSE messaging listener.");
        return false;
    }

    return true;
}
