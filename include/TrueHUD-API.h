#pragma once

// Minimal TrueHUD API V1/V2 subset matching ersh1/TrueHUD/src/TrueHUDAPI.h:9-353 and :386-402 with Unicode-safe module lookup.
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>

#pragma warning(push)
#pragma warning(disable : 4100)

namespace TRUEHUD_API
{
    constexpr const auto TrueHUDPluginName = "TrueHUD";

    enum class InterfaceVersion : std::uint8_t
    {
        V1,
        V2,
        V3,
        V4
    };

    enum class APIResult : std::uint8_t
    {
        OK,
        NotOwner,
        MustKeep,
        AlreadyGiven,
        AlreadyTaken,
        WidgetFailedToLoad,
        BadThread,
    };

    enum class WidgetRemovalMode : std::uint8_t
    {
        Immediate,
        Normal,
        Delayed
    };

    enum class PlayerWidgetBarType : std::uint8_t
    {
        HealthBar,
        MagickaBar,
        StaminaBar,
        SpecialBar
    };

    enum class BarColorType : std::uint8_t
    {
        BarColor,
        PhantomColor,
        BackgroundColor,
        PenaltyColor,
        FlashColor
    };

    using SpecialResourceCallback = std::function<float(RE::Actor* a_actor)>;
    using APIResultCallback = std::function<void(APIResult)>;

    class WidgetBase;

    class IVTrueHUD1
    {
    public:
        [[nodiscard]] virtual unsigned long GetTrueHUDThreadId() const noexcept = 0;
        [[nodiscard]] virtual APIResult RequestTargetControl(SKSE::PluginHandle a_myPluginHandle) noexcept = 0;
        [[nodiscard]] virtual APIResult RequestSpecialResourceBarsControl(SKSE::PluginHandle a_myPluginHandle) noexcept = 0;
        virtual APIResult SetTarget(SKSE::PluginHandle a_myPluginHandle, RE::ActorHandle a_actorHandle) noexcept = 0;
        virtual APIResult SetSoftTarget(SKSE::PluginHandle a_myPluginHandle, RE::ActorHandle a_actorHandle) noexcept = 0;
        virtual void AddActorInfoBar(RE::ActorHandle a_actorHandle) noexcept = 0;
        virtual void RemoveActorInfoBar(RE::ActorHandle a_actorHandle, WidgetRemovalMode a_removalMode) noexcept = 0;
        virtual void AddBoss(RE::ActorHandle a_actorHandle) noexcept = 0;
        virtual void RemoveBoss(RE::ActorHandle a_actorHandle, WidgetRemovalMode a_removalMode) noexcept = 0;
        virtual void FlashActorValue(RE::ActorHandle a_actorHandle, RE::ActorValue a_actorValue, bool a_bLong) noexcept = 0;
        virtual APIResult FlashActorSpecialBar(SKSE::PluginHandle a_myPluginHandle, RE::ActorHandle a_actorHandle, bool a_bLong) noexcept = 0;
        virtual APIResult RegisterSpecialResourceFunctions(
            SKSE::PluginHandle a_myPluginHandle,
            SpecialResourceCallback&& a_getCurrentSpecialResource,
            SpecialResourceCallback&& a_getMaxSpecialResource,
            bool a_bSpecialMode,
            bool a_bDisplaySpecialForPlayer = true) noexcept = 0;
        virtual void LoadCustomWidgets(SKSE::PluginHandle a_myPluginHandle, std::string_view a_filePath, APIResultCallback&& a_successCallback) noexcept = 0;
        virtual void RegisterNewWidgetType(SKSE::PluginHandle a_myPluginHandle, std::uint32_t a_widgetType) noexcept = 0;
        virtual void AddWidget(SKSE::PluginHandle a_myPluginHandle, std::uint32_t a_widgetType, std::uint32_t a_widgetID, std::string_view a_symbolIdentifier, std::shared_ptr<WidgetBase> a_widget) noexcept = 0;
        virtual void RemoveWidget(SKSE::PluginHandle a_myPluginHandle, std::uint32_t a_widgetType, std::uint32_t a_widgetID, WidgetRemovalMode a_removalMode) noexcept = 0;
        virtual SKSE::PluginHandle GetTargetControlOwner() const noexcept = 0;
        virtual SKSE::PluginHandle GetPlayerWidgetBarColorsControlOwner() const noexcept = 0;
        virtual SKSE::PluginHandle GetSpecialResourceBarControlOwner() const noexcept = 0;
        virtual APIResult ReleaseTargetControl(SKSE::PluginHandle a_myPluginHandle) noexcept = 0;
        virtual APIResult ReleaseSpecialResourceBarControl(SKSE::PluginHandle a_myPluginHandle) noexcept = 0;
    };

    class IVTrueHUD2 : public IVTrueHUD1
    {
    public:
        virtual void OverrideBarColor(RE::ActorHandle a_actorHandle, RE::ActorValue a_actorValue, BarColorType a_colorType, std::uint32_t a_color) noexcept = 0;
        virtual void OverrideSpecialBarColor(RE::ActorHandle a_actorHandle, BarColorType a_colorType, std::uint32_t a_color) noexcept = 0;
        virtual void RevertBarColor(RE::ActorHandle a_actorHandle, RE::ActorValue a_actorValue, BarColorType a_colorType) noexcept = 0;
        virtual void RevertSpecialBarColor(RE::ActorHandle a_actorHandle, BarColorType a_colorType) noexcept = 0;
    };

    using _RequestPluginAPI = void* (*)(InterfaceVersion interfaceVersion);

    [[nodiscard]] inline void* RequestPluginAPI(const InterfaceVersion a_interfaceVersion = InterfaceVersion::V2) noexcept
    {
        const auto pluginHandle = ::GetModuleHandleW(L"TrueHUD.dll");
        if (!pluginHandle) {
            return nullptr;
        }
        const auto requestAPIFunction = reinterpret_cast<_RequestPluginAPI>(
            ::GetProcAddress(pluginHandle, "RequestPluginAPI"));
        return requestAPIFunction ? requestAPIFunction(a_interfaceVersion) : nullptr;
    }
}

#pragma warning(pop)
