#pragma once

// Minimal True Directional Movement API V1 subset matching ersh1/TrueDirectionalMovement/src/TrueDirectionalMovementAPI.h:8-137 and :218-235 with Unicode-safe module lookup.
#include <cstdint>

#pragma warning(push)
#pragma warning(disable : 4100)

namespace TDM_API
{
    constexpr const auto TDMPluginName = "TrueDirectionalMovement";

    enum class InterfaceVersion : std::uint8_t
    {
        V1,
        V2,
        V3,
        V4,
        V5
    };

    enum class APIResult : std::uint8_t
    {
        OK,
        NotOwner,
        MustKeep,
        AlreadyGiven,
        AlreadyTaken,
        BadThread
    };

    enum class DirectionalMovementMode : std::uint8_t
    {
        kDisabled,
        kVanillaStyle,
        kDirectional,
        kTargetLock
    };

    class IVTDM1
    {
    public:
        [[nodiscard]] virtual unsigned long GetTDMThreadId() const noexcept = 0;
        [[nodiscard]] virtual bool GetDirectionalMovementState() const noexcept = 0;
        [[nodiscard]] virtual bool GetTargetLockState() const noexcept = 0;
        [[nodiscard]] virtual RE::ActorHandle GetCurrentTarget() const noexcept = 0;
        [[nodiscard]] virtual APIResult RequestDisableDirectionalMovement(SKSE::PluginHandle a_myPluginHandle) noexcept = 0;
        [[nodiscard]] virtual APIResult RequestDisableHeadtracking(SKSE::PluginHandle a_myPluginHandle) noexcept = 0;
        virtual SKSE::PluginHandle GetDisableDirectionalMovementOwner() const noexcept = 0;
        virtual SKSE::PluginHandle GetDisableHeadtrackingOwner() const noexcept = 0;
        virtual APIResult ReleaseDisableDirectionalMovement(SKSE::PluginHandle a_myPluginHandle) noexcept = 0;
        virtual APIResult ReleaseDisableHeadtracking(SKSE::PluginHandle a_myPluginHandle) noexcept = 0;
    };

    using _RequestPluginAPI = void* (*)(InterfaceVersion interfaceVersion);

    [[nodiscard]] inline void* RequestPluginAPI(const InterfaceVersion a_interfaceVersion = InterfaceVersion::V1) noexcept
    {
        const auto pluginHandle = ::GetModuleHandleW(L"TrueDirectionalMovement.dll");
        if (!pluginHandle) {
            return nullptr;
        }
        const auto requestAPIFunction = reinterpret_cast<_RequestPluginAPI>(
            ::GetProcAddress(pluginHandle, "RequestPluginAPI"));
        return requestAPIFunction ? requestAPIFunction(a_interfaceVersion) : nullptr;
    }
}

#pragma warning(pop)
