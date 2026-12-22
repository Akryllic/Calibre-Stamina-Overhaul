#pragma once

#include <stdint.h>

#if defined(__cplusplus)
namespace RE
{
    class Actor;
}
typedef RE::Actor* CalibreStaminaActorPtr;
#    define CALIBRE_STAMINA_NOEXCEPT noexcept
#else
#    include <stdbool.h>
typedef struct CalibreStaminaOpaqueActor* CalibreStaminaActorPtr;
#    define CALIBRE_STAMINA_NOEXCEPT
#endif

#if defined(CALIBRE_STAMINA_API_EXPORTS)
#    if defined(__cplusplus)
#        define CALIBRE_STAMINA_API extern "C" __declspec(dllexport)
#    else
#        define CALIBRE_STAMINA_API __declspec(dllexport)
#    endif
#else
#    if defined(__cplusplus)
#        define CALIBRE_STAMINA_API extern "C"
#    else
#        define CALIBRE_STAMINA_API
#    endif
#endif

// Drop-in C11/C++23 C-ABI header for CalibreStaminaOverhaul.dll with zero link-time coupling.
// Consumers resolve exports at runtime via GetModuleHandleW(L"CalibreStaminaOverhaul.dll") and GetProcAddress.
#if defined(__cplusplus)
inline constexpr uint32_t CALIBRE_STAMINA_API_VERSION = 1u;
inline constexpr uint32_t CALIBRE_STAMINA_API_MAX_LISTENERS = 8u;
#else
#    define CALIBRE_STAMINA_API_VERSION 1u
#    define CALIBRE_STAMINA_API_MAX_LISTENERS 8u
#endif

typedef int32_t CalibreStaminaApiResult;
enum
{
    kCalibreStaminaApi_OK = 0,
    kCalibreStaminaApi_VersionMismatch = 1,
    kCalibreStaminaApi_InvalidArg = 2,
    kCalibreStaminaApi_AlreadyRegistered = 3,
    kCalibreStaminaApi_TableFull = 4
};

typedef uint8_t CalibreComposureBand;
enum
{
    kCalibreComposure_Exhausted = 0,
    kCalibreComposure_Composed = 1,
    kCalibreComposure_Fresh = 2
};

typedef uint8_t CalibrePostureEventKind;
enum
{
    kCalibrePostureEvent_GuardBreak = 0,
    kCalibrePostureEvent_FrostBreak = 1,
    kCalibrePostureEvent_WindUpInterrupt = 2,
    kCalibrePostureEvent_PoiseImmunityStart = 3
};

// Read-only snapshot of an actor's live stamina, composure, punish-window, and poise-recovery state.
typedef struct CalibreActorStaminaState
{
    uint32_t apiVersion;               // Written as CALIBRE_STAMINA_API_VERSION on success.
    bool systemActive;                 // True when Calibre Stamina Overhaul is enabled.
    uint8_t composureBand;             // CalibreComposureBand for the queried actor.
    bool regenPausedByAction;          // True while blocking, mid-swing, drawing bow, aiming crossbow, or staggered.
    bool poiseImmune;                  // True while inside a post-chain poise recovery window.
    bool punishWindowActive;           // True while exposed by a Guard-Break or Frost-Break punish window.
    uint8_t currentStaggerChain;       // Consecutive stagger count within the active rolling reset window.
    uint8_t maxStaggerChain;           // Chain threshold (Player 3, NPC 3, Boss/Massive 2) before poise recovery fires.
    uint8_t reserved;                  // Zeroed alignment padding.
    float poiseRemainingSec;           // Remaining seconds of active poise immunity (0.0f when not immune).
    float punishRemainingSec;          // Remaining seconds of active Guard-Break or Frost-Break vulnerability.
    float effectiveCombatRegenMult;    // Active neutral combat Stamina regen multiplier including armor conditioning.
    uint32_t reservedTail;             // Zeroed alignment padding.
    uint32_t reservedPad;              // Zeroed alignment padding preserving 0x20 byte ABI layout.
} CalibreActorStaminaState;

// Read-only event block dispatched synchronously on the combat or magic thread when a posture transition occurs.
// Pointers borrow engine actors for the synchronous duration of the callback only and must never be retained.
typedef struct CalibrePostureEvent
{
    uint32_t apiVersion;               // Initialized to CALIBRE_STAMINA_API_VERSION before dispatch.
    uint8_t kind;                      // CalibrePostureEventKind describing the transition.
    uint8_t reserved8;                 // Zeroed alignment padding.
    uint16_t reserved16;               // Zeroed alignment padding.
    CalibreStaminaActorPtr target;     // Non-null actor whose guard broke, wind-up was interrupted, or poise activated.
    CalibreStaminaActorPtr aggressor;  // Attacking or casting actor; may be null on environmental staggers.
    float windowDurationSec;           // Duration of the resulting punish or poise-immunity window in seconds.
    float magnitude;                   // Applied stagger magnitude or bonus critical chance percentage.
} CalibrePostureEvent;

#if defined(__cplusplus)
static_assert(sizeof(CalibreActorStaminaState) == 0x20);
static_assert(sizeof(CalibrePostureEvent) == 0x20);
#endif

typedef void(__cdecl* CalibrePostureEventCallback)(const CalibrePostureEvent* a_event);

// Queries an actor's live composure band, regen pause state, active punish window, and poise-chain status.
// Lock-free and safe to read on the main game thread; off-thread UI renderers must dispatch via SKSE TaskInterface.
// Passing a_apiVersion != CALIBRE_STAMINA_API_VERSION returns kCalibreStaminaApi_VersionMismatch; null arguments return kCalibreStaminaApi_InvalidArg.
CALIBRE_STAMINA_API CalibreStaminaApiResult __cdecl CalibreStamina_QueryActorState(
    uint32_t a_apiVersion,
    CalibreStaminaActorPtr a_actor,
    CalibreActorStaminaState* a_outState) CALIBRE_STAMINA_NOEXCEPT;

// Registers a lock-free posture event listener (capacity CALIBRE_STAMINA_API_MAX_LISTENERS, never unregistered).
// Call during SKSE kPostLoad or kDataLoaded; the callback itself must be allocation-free, lock-free, and non-throwing.
// Passing a_apiVersion != CALIBRE_STAMINA_API_VERSION returns kCalibreStaminaApi_VersionMismatch; null a_callback returns kCalibreStaminaApi_InvalidArg.
CALIBRE_STAMINA_API CalibreStaminaApiResult __cdecl CalibreStamina_RegisterPostureCallback(
    uint32_t a_apiVersion,
    CalibrePostureEventCallback a_callback) CALIBRE_STAMINA_NOEXCEPT;

// Grants or refreshes a temporary stagger-immunity poise window on a_actor for cross-mod abilities.
// Passing a_durationSec <= 0.0f or null a_actor returns kCalibreStaminaApi_InvalidArg.
CALIBRE_STAMINA_API CalibreStaminaApiResult __cdecl CalibreStamina_GrantPoiseImmunity(
    uint32_t a_apiVersion,
    CalibreStaminaActorPtr a_actor,
    float a_durationSec) CALIBRE_STAMINA_NOEXCEPT;

#if defined(__cplusplus) && defined(_WIN32)
#    if !defined(_WINDOWS_)
#        ifndef WIN32_LEAN_AND_MEAN
#            define WIN32_LEAN_AND_MEAN
#        endif
#        ifndef NOMINMAX
#            define NOMINMAX
#        endif
#        include <Windows.h>
#    endif

namespace CalibreStaminaAPI
{
    inline constexpr const wchar_t* DLL_NAME = L"CalibreStaminaOverhaul.dll";

    using QueryActorStateFn = decltype(&CalibreStamina_QueryActorState);
    using RegisterPostureCallbackFn = decltype(&CalibreStamina_RegisterPostureCallback);
    using GrantPoiseImmunityFn = decltype(&CalibreStamina_GrantPoiseImmunity);

    // Optional runtime loader table for SKSE consumers.
    // Call Resolve() at SKSE kPostLoad or kDataLoaded; returns an unpopulated table when Calibre Stamina Overhaul is absent.
    struct Endpoints
    {
        QueryActorStateFn queryActorState{ nullptr };
        RegisterPostureCallbackFn registerPostureCallback{ nullptr };
        GrantPoiseImmunityFn grantPoiseImmunity{ nullptr };

        [[nodiscard]] bool Available() const noexcept
        {
            return queryActorState != nullptr &&
                   registerPostureCallback != nullptr &&
                   grantPoiseImmunity != nullptr;
        }

        [[nodiscard]] static Endpoints Resolve() noexcept
        {
            Endpoints out{};
            const HMODULE mod = ::GetModuleHandleW(DLL_NAME);
            if (!mod) {
                return out;
            }
            out.queryActorState = reinterpret_cast<QueryActorStateFn>(
                ::GetProcAddress(mod, "CalibreStamina_QueryActorState"));
            out.registerPostureCallback = reinterpret_cast<RegisterPostureCallbackFn>(
                ::GetProcAddress(mod, "CalibreStamina_RegisterPostureCallback"));
            out.grantPoiseImmunity = reinterpret_cast<GrantPoiseImmunityFn>(
                ::GetProcAddress(mod, "CalibreStamina_GrantPoiseImmunity"));
            return out;
        }
    };
}
#endif
