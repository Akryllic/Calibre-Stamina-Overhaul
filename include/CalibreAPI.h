#pragma once

#include <stdint.h>

#if defined(__cplusplus)
namespace RE
{
    class Actor;
    class TESForm;
}
typedef RE::Actor* CalibreActorPtr;
typedef RE::TESForm* CalibreFormPtr;
#    define CALIBRE_NOEXCEPT noexcept
#else
#    include <stdbool.h>
typedef struct CalibreOpaqueActor* CalibreActorPtr;
typedef struct CalibreOpaqueForm* CalibreFormPtr;
#    define CALIBRE_NOEXCEPT
#endif

#if defined(CALIBRE_API_EXPORTS)
#    if defined(__cplusplus)
#        define CALIBRE_API extern "C" __declspec(dllexport)
#    else
#        define CALIBRE_API __declspec(dllexport)
#    endif
#else
#    if defined(__cplusplus)
#        define CALIBRE_API extern "C"
#    else
#        define CALIBRE_API
#    endif
#endif

// Drop-in C11/C++23 C-ABI header for CalibreCriticalOverhaul.dll with zero link-time coupling.
// Consumers resolve exports at runtime via GetModuleHandleW(L"CalibreCriticalOverhaul.dll") and GetProcAddress.
#if defined(__cplusplus)
inline constexpr uint32_t CALIBRE_API_VERSION = 1u;
inline constexpr uint32_t CALIBRE_API_MAX_LISTENERS = 8u;
#else
#    define CALIBRE_API_VERSION 1u
#    define CALIBRE_API_MAX_LISTENERS 8u
#endif

typedef int32_t CalibreApiResult;
enum
{
    kCalibreApi_OK = 0,
    kCalibreApi_VersionMismatch = 1,
    kCalibreApi_InvalidArg = 2,
    kCalibreApi_AlreadyRegistered = 3,
    kCalibreApi_TableFull = 4
};

// Matches Locational::Part numeric values one-for-one.
typedef uint8_t CalibreHitPart;
enum
{
    kCalibreHitPart_Unknown = 0,
    kCalibreHitPart_Head = 1,
    kCalibreHitPart_Torso = 2,
    kCalibreHitPart_Limb = 3
};

// Mutable pre-roll modifier block passed on the active combat or spell-evaluation thread before Calibre rolls.
// Pointers borrow engine forms for the synchronous duration of the callback only and must never be retained.
// Multiple listeners compose in registration order: additive fields sum, multipliers chain, and booleans OR together.
typedef struct CalibrePreCritContext
{
    uint32_t apiVersion;             // Initialized to CALIBRE_API_VERSION by Calibre before dispatch.
    uint8_t hitPart;                 // CalibreHitPart struck on target; Unknown on spells or without Precision.
    bool isMagic;                    // False on weapon or unarmed HitData, true on fire-and-forget spell casts.
    bool allowSpellCritOverride;     // Set true on a magic cast to roll LimitChance(MagicCritChance + addFlatChancePct) even when global MagicCrits == 0.
    bool forceCrit;                  // Set true to guarantee a critical hit without rolling or ChanceLimit clipping.
    CalibreActorPtr attacker;        // Non-null attacking or casting actor.
    CalibreActorPtr target;          // Target actor; may be null on untargeted spell magnitude evaluation.
    CalibreFormPtr sourceForm;       // Non-null TESObjectWEAP* on weapon or unarmed hits, MagicItem* on spell casts.
    float addFlatChancePct;          // Additive percentage points applied before locational scaling and ChanceLimit (init 0.0f).
    float mulCritDamage;             // Multiplicative scalar applied to Calibre's added critical bonus (init 1.0f).
    float addArmorBypassShare;       // [0.0f, 1.0f] share of (physicalDamage - landedDamage) restored into weapon crit base (init 0.0f).
    float mulIncomingCritResist;     // Multiplicative scalar on target incoming critical damage multiplier (init 1.0f).
} CalibrePreCritContext;

// Read-only notification block passed on the active hit thread immediately after a Calibre critical lands.
// Pointers borrow engine forms for the synchronous duration of the callback only and must never be retained.
typedef struct CalibrePostCritEvent
{
    uint32_t apiVersion;             // Initialized to CALIBRE_API_VERSION by Calibre before dispatch.
    uint8_t hitPart;                 // CalibreHitPart struck on target; Unknown on spells or without Precision.
    bool isMagic;                    // False on weapon or unarmed HitData, true on fire-and-forget spell casts.
    uint16_t reserved;               // Zeroed alignment padding.
    CalibreActorPtr attacker;        // Non-null attacking or casting actor.
    CalibreActorPtr target;          // Target actor; may be null on untargeted spell magnitude evaluation.
    CalibreFormPtr sourceForm;       // Non-null TESObjectWEAP* on weapon or unarmed hits, MagicItem* on spell casts.
    float landedDamageBeforeCrit;    // Post-armor HitData::totalDamage or pre-crit spell magnitude before Calibre added bonus.
    float addedCritDamage;           // Net critical damage added by Calibre after all multipliers and resistance.
} CalibrePostCritEvent;

// Read-only snapshot of an actor's live Calibre critical figures for UI cards.
typedef struct CalibreActorCritStats
{
    uint32_t apiVersion;                  // Written as CALIBRE_API_VERSION on success.
    bool critSystemEnabled;               // True when INI Enabled != 0.
    bool spellCritsEnabled;               // True when INI MagicCrits != 0.
    uint16_t reserved;                    // Zeroed alignment padding.
    float effectiveCritChancePct;         // Equipped weapon or unarmed base + EP 1 perks, post-ChanceLimit.
    float effectiveCritDamageShare;       // Fraction of landed damage added on crit (CritDamage * TypeShare * multiplicative EP 2).
    float incomingCritResistMult;         // Actor's incoming crit damage multiplier [CritResistFloor, 1.0f]; 1.0f means unreduced.
    float effectiveSpellCritChancePct;    // Post-ChanceLimit MagicCritChance when spellCritsEnabled, else 0.0f.
    float effectiveSpellCritDamageShare;  // Fraction of spell magnitude added when a spell crit lands (CritDamage * MagicCritShare).
    uint32_t reservedTail;                // Zeroed alignment padding.
} CalibreActorCritStats;

#if defined(__cplusplus)
static_assert(sizeof(CalibrePreCritContext) == 0x30);
static_assert(sizeof(CalibrePostCritEvent) == 0x28);
static_assert(sizeof(CalibreActorCritStats) == 0x20);
#endif

typedef void(__cdecl* CalibrePreCritCallback)(CalibrePreCritContext* a_context);
typedef void(__cdecl* CalibrePostCritCallback)(const CalibrePostCritEvent* a_event);

// Registers a lock-free pre-crit modifier callback (capacity CALIBRE_API_MAX_LISTENERS, never unregistered).
// Call during SKSE kPostLoad or kDataLoaded; the callback itself must be allocation-free, lock-free, and non-throwing.
// Passing a_apiVersion != CALIBRE_API_VERSION returns kCalibreApi_VersionMismatch; null a_callback returns kCalibreApi_InvalidArg.
CALIBRE_API CalibreApiResult __cdecl Calibre_RegisterPreCritModifier(
    uint32_t a_apiVersion,
    CalibrePreCritCallback a_callback) CALIBRE_NOEXCEPT;

// Registers a lock-free post-crit listener invoked synchronously on the hit thread right after a Calibre critical lands.
// Call during SKSE kPostLoad or kDataLoaded; the callback itself must be allocation-free, lock-free, and non-throwing.
// Passing a_apiVersion != CALIBRE_API_VERSION returns kCalibreApi_VersionMismatch; null a_callback returns kCalibreApi_InvalidArg.
CALIBRE_API CalibreApiResult __cdecl Calibre_RegisterPostCritCallback(
    uint32_t a_apiVersion,
    CalibrePostCritCallback a_callback) CALIBRE_NOEXCEPT;

// Snapshots an actor's live equipped weapon/unarmed critical chance, critical damage share, incoming resistance, and spell-crit settings.
// Evaluates Skyrim perk entry points and must be invoked on the main game thread; off-thread UI renderers must dispatch via SKSE TaskInterface.
// Passing null a_actor or null a_outStats returns kCalibreApi_InvalidArg without touching game state.
CALIBRE_API CalibreApiResult __cdecl Calibre_QueryActorCritStats(
    uint32_t a_apiVersion,
    CalibreActorPtr a_actor,
    CalibreActorCritStats* a_outStats) CALIBRE_NOEXCEPT;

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

namespace CalibreAPI
{
    inline constexpr const wchar_t* DLL_NAME = L"CalibreCriticalOverhaul.dll";

    using RegisterPreCritModifierFn = decltype(&Calibre_RegisterPreCritModifier);
    using RegisterPostCritCallbackFn = decltype(&Calibre_RegisterPostCritCallback);
    using QueryActorCritStatsFn = decltype(&Calibre_QueryActorCritStats);

    // Optional runtime loader table for SKSE consumers such as Auspice.dll and Provenance.dll.
    // Call Resolve() at SKSE kPostLoad or kDataLoaded; returns an unpopulated table when Calibre is not installed.
    struct Endpoints
    {
        RegisterPreCritModifierFn registerPreCritModifier{ nullptr };
        RegisterPostCritCallbackFn registerPostCritCallback{ nullptr };
        QueryActorCritStatsFn queryActorCritStats{ nullptr };

        [[nodiscard]] bool Available() const noexcept
        {
            return registerPreCritModifier != nullptr &&
                   registerPostCritCallback != nullptr &&
                   queryActorCritStats != nullptr;
        }

        [[nodiscard]] static Endpoints Resolve() noexcept
        {
            Endpoints out{};
            const HMODULE mod = ::GetModuleHandleW(DLL_NAME);
            if (!mod) {
                return out;
            }
            out.registerPreCritModifier = reinterpret_cast<RegisterPreCritModifierFn>(
                ::GetProcAddress(mod, "Calibre_RegisterPreCritModifier"));
            out.registerPostCritCallback = reinterpret_cast<RegisterPostCritCallbackFn>(
                ::GetProcAddress(mod, "Calibre_RegisterPostCritCallback"));
            out.queryActorCritStats = reinterpret_cast<QueryActorCritStatsFn>(
                ::GetProcAddress(mod, "Calibre_QueryActorCritStats"));
            return out;
        }
    };
}
#endif
