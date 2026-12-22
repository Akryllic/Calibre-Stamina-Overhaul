#include "PCH.h"
#include "AimSway.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>

#include "Bridges.h"
#include "Settings.h"
#include "Util.h"

namespace
{
    constexpr float PI = std::numbers::pi_v<float>;
    constexpr float TWO_PI = 2.0f * PI;
    constexpr float DEG_TO_RAD = PI / 180.0f;
    constexpr float MAX_LOOK_PITCH_RAD = 89.0f * DEG_TO_RAD;
    constexpr float MAX_SWAY_DT = 0.10f;
    constexpr float BOW_SETTLE_DURATION_SEC = 0.35f;
    constexpr float FATIGUE_START_SP_RATIO = 0.60f;
    constexpr float ARCHERY_MIN_SKILL = 5.0f;
    constexpr float ARCHERY_SKILL_SPAN = 95.0f;
    constexpr float ARCHERY_CURVE_EXP = 0.85f;
    constexpr float GOLDEN_ANGLE_RAD = 2.39996323f;

    // Incommensurate dual-harmonic Lissajous ratios keep every accumulator 2*pi-periodic while avoiding a repeating mechanical loop.
    constexpr float PITCH_RATIO_1 = 1.000000f;
    constexpr float PITCH_RATIO_2 = 1.618034f;
    constexpr float YAW_RATIO_1 = 0.754878f;
    constexpr float YAW_RATIO_2 = 1.324718f;

    constexpr float PITCH_WEIGHT_1 = 0.74f;
    constexpr float PITCH_WEIGHT_2 = 0.26f;
    constexpr float YAW_WEIGHT_1 = 0.72f;
    constexpr float YAW_WEIGHT_2 = 0.28f;
    constexpr float YAW_AXIS_SCALE = 0.85f;

    std::atomic_bool g_swaying{ false };
    std::atomic<float> g_phasePitch1{ 0.0f };
    std::atomic<float> g_phasePitch2{ 0.0f };
    std::atomic<float> g_phaseYaw1{ 0.0f };
    std::atomic<float> g_phaseYaw2{ 0.0f };
    std::atomic<float> g_bowSettledSec{ 0.0f };
    std::atomic<float> g_drawSeedPhase{ 0.0f };

    [[nodiscard]] float WrapTwoPi(float a_rad) noexcept
    {
        float wrapped = std::fmod(a_rad, TWO_PI);
        if (wrapped < 0.0f) {
            wrapped += TWO_PI;
        }
        return wrapped;
    }

    [[nodiscard]] float WrapSignedPi(float a_rad) noexcept
    {
        float wrapped = std::fmod(a_rad + PI, TWO_PI);
        if (wrapped < 0.0f) {
            wrapped += TWO_PI;
        }
        return wrapped - PI;
    }

    void EndDrawSwayIfActive() noexcept
    {
        if (!g_swaying.load(std::memory_order_relaxed)) {
            return;
        }
        g_swaying.store(false, std::memory_order_relaxed);
        g_bowSettledSec.store(0.0f, std::memory_order_relaxed);
    }

    void SeedNewDrawPhases() noexcept
    {
        const float seed = WrapTwoPi(g_drawSeedPhase.load(std::memory_order_relaxed) + GOLDEN_ANGLE_RAD);
        g_drawSeedPhase.store(seed, std::memory_order_relaxed);
        g_phasePitch1.store(seed, std::memory_order_relaxed);
        g_phasePitch2.store(WrapTwoPi(seed + (PI / 3.0f)), std::memory_order_relaxed);
        g_phaseYaw1.store(WrapTwoPi(seed + (PI * 0.5f)), std::memory_order_relaxed);
        g_phaseYaw2.store(WrapTwoPi(seed + (PI * 0.2f)), std::memory_order_relaxed);
        g_bowSettledSec.store(0.0f, std::memory_order_relaxed);
    }

    [[nodiscard]] float PitchUnitWave(float a_p1, float a_p2) noexcept
    {
        return PITCH_WEIGHT_1 * std::sin(a_p1) + PITCH_WEIGHT_2 * std::sin(a_p2);
    }

    [[nodiscard]] float YawUnitWave(float a_y1, float a_y2) noexcept
    {
        return YAW_WEIGHT_1 * std::sin(a_y1) + YAW_WEIGHT_2 * std::sin(a_y2);
    }

    // Applies incremental pitch and yaw deltas before Actor::Update and PlayerCamera::Update inside PlayerCharacter::Update (39375/40447).
    // Actor::SetLooking (36602/37610) updates data.angle.x and currentProcess pitch, while Actor::SetHeading (36248/37230) wraps data.angle.z in [0, 2*pi] without triggering TDM freeRotation foot-shuffling (CommonLibSSE-NG/include/RE/A/Actor.h:770-773, ersh1/TrueDirectionalMovement/src/DirectionalMovementHandler.cpp:610-618,2510-2514).
    void ApplyAngularVelocityDelta(
        RE::Actor* a_player,
        const RE::ActorState* a_state,
        RE::PlayerCamera* a_camera,
        float a_deltaPitchRad,
        float a_deltaYawRad) noexcept
    {
        const float nextPitch = std::clamp(
            a_player->data.angle.x + a_deltaPitchRad,
            -MAX_LOOK_PITCH_RAD,
            MAX_LOOK_PITCH_RAD);
        a_player->SetLooking(nextPitch);

        if (a_camera && a_camera->currentState) {
            auto* camState = a_camera->currentState.get();
            // Mounted HorseCameraState and DragonCameraState store rider aim yaw relative to the mount in ThirdPersonState::freeRotation.x (+0xD4, CommonLibSSE-NG/include/RE/P/PlayerCamera.h:159-165, CommonLibSSE-NG/include/RE/T/ThirdPersonState.h:84).
            if (a_camera->IsCurrentState(RE::CameraState::kMount, RE::CameraState::kVRMount) ||
                a_camera->IsCurrentState(RE::CameraState::kDragon, RE::CameraState::kVRDragon)) {
                auto* mountState = static_cast<RE::ThirdPersonState*>(camState);
                mountState->freeRotation.x = WrapSignedPi(mountState->freeRotation.x + a_deltaYawRad);
                return;
            }
            // Seated 1st-person look stores horizontal offset in FirstPersonState::sittingRotation (+0x68, CommonLibSSE-NG/include/RE/F/FirstPersonState.h:75).
            if (a_state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal &&
                a_camera->IsCurrentState(RE::CameraState::kFirstPerson, RE::CameraState::kFirstPerson)) {
                auto* fpState = static_cast<RE::FirstPersonState*>(camState);
                fpState->sittingRotation += a_deltaYawRad;
                return;
            }
        }

        // Seated or mounted camera transitions (such as kPCTransition or kTween) must not fall through to SetHeading, which rotates world data.angle.z away from the saddle or chair (CommonLibSSE-NG/include/RE/A/ActorState.h:75-76).
        if (a_state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal) {
            return;
        }

        a_player->SetHeading(a_player->data.angle.z + a_deltaYawRad);
    }
}

namespace AimSway
{
    void UpdatePlayerFromRegenTick(
        RE::Actor* a_player,
        float a_delta,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_player || !a_tuning.aimSway || a_tuning.aimSwayMaxDegrees <= 0.0f) {
            EndDrawSwayIfActive();
            return;
        }

        const auto* state = a_player->AsActorState();
        if (!state) {
            EndDrawSwayIfActive();
            return;
        }

        // Fast idle short-circuit: 99%+ of frames are outside bow/crossbow draw states 8..10 (CommonLibSSE-NG/include/RE/A/ActorState.h:33-35).
        const auto atk = state->GetAttackState();
        if (atk != RE::ATTACK_STATE_ENUM::kBowDraw &&
            atk != RE::ATTACK_STATE_ENUM::kBowAttached &&
            atk != RE::ATTACK_STATE_ENUM::kBowDrawn) {
            EndDrawSwayIfActive();
            return;
        }

        if (!Settings::IsActive() || !std::isfinite(a_delta) || a_delta <= 0.0f ||
            a_player->IsDead() || !a_player->Is3DLoaded() || !state->IsWeaponDrawn() ||
            state->IsStaggered() || a_player->IsInKillMove() ||
            a_player->IsInRagdollState() || a_player->IsAnimationDriven()) {
            EndDrawSwayIfActive();
            return;
        }

        auto* ui = RE::UI::GetSingleton();
        if (!ui || ui->GameIsPaused()) {
            return;
        }
        auto* controlMap = RE::ControlMap::GetSingleton();
        if (!controlMap || !controlMap->IsLookingControlsEnabled() || !controlMap->IsFightingControlsEnabled()) {
            return;
        }
        if (const auto* vats = RE::VATS::GetSingleton(); vats && vats->mode != RE::VATS::VATS_MODE::kNone) {
            return;
        }

        if (Bridges::IsTdmTargetLocked()) {
            return;
        }

        const auto* rightForm = a_player->GetEquippedObject(false);
        const auto* weapon = rightForm ? rightForm->As<RE::TESObjectWEAP>() : nullptr;
        if (!weapon) {
            EndDrawSwayIfActive();
            return;
        }

        auto* camera = RE::PlayerCamera::GetSingleton();
        const bool bowZoomed = camera && camera->GetRuntimeData2().bowZoomedIn;
        const float dt = std::min(a_delta, MAX_SWAY_DT);

        float weaponMult = 1.0f;
        if (weapon->IsBow()) {
            if (!g_swaying.load(std::memory_order_relaxed)) {
                SeedNewDrawPhases();
                g_swaying.store(true, std::memory_order_relaxed);
            }
            if (atk == RE::ATTACK_STATE_ENUM::kBowDrawn) {
                const float settled = std::min(
                    g_bowSettledSec.load(std::memory_order_relaxed) + dt,
                    BOW_SETTLE_DURATION_SEC);
                g_bowSettledSec.store(settled, std::memory_order_relaxed);
                const float t = settled / BOW_SETTLE_DURATION_SEC;
                const float smooth = t * t * (3.0f - 2.0f * t);
                weaponMult = a_tuning.aimSwayDrawUnsettledMult + (1.0f - a_tuning.aimSwayDrawUnsettledMult) * smooth;
            } else {
                g_bowSettledSec.store(0.0f, std::memory_order_relaxed);
                weaponMult = a_tuning.aimSwayDrawUnsettledMult;
            }
        } else if (weapon->IsCrossbow()) {
            // Crossbows have 0.0 sway when loaded at hip/idle or reloading (kBowDraw), swaying only while loaded and actively aimed or zoomed.
            const bool loadedReady = (atk == RE::ATTACK_STATE_ENUM::kBowAttached ||
                                      atk == RE::ATTACK_STATE_ENUM::kBowDrawn);
            const bool activelyAiming = bowZoomed || a_player->IsBlocking() || state->actorState2.wantBlocking != 0;
            if (!loadedReady || !activelyAiming || a_tuning.aimSwayCrossbowMult <= 0.0f) {
                EndDrawSwayIfActive();
                return;
            }
            if (!g_swaying.load(std::memory_order_relaxed)) {
                SeedNewDrawPhases();
                g_swaying.store(true, std::memory_order_relaxed);
            }
            weaponMult = a_tuning.aimSwayCrossbowMult;
        } else {
            EndDrawSwayIfActive();
            return;
        }

        const float archery = Util::GetActorValueSafe(a_player, RE::ActorValue::kArchery);
        const float skillNorm = std::clamp((archery - ARCHERY_MIN_SKILL) / ARCHERY_SKILL_SPAN, 0.0f, 1.0f);
        const float skillMult = 1.0f + (a_tuning.aimSwayMinSkillMult - 1.0f) * std::pow(skillNorm, ARCHERY_CURVE_EXP);

        const float spRatio = Util::GetStaminaRatio(a_player);
        float fatigueAmpMult = 1.0f;
        float fatigueFreqMult = 1.0f;
        if (spRatio < FATIGUE_START_SP_RATIO) {
            const float u = std::clamp((FATIGUE_START_SP_RATIO - spRatio) / FATIGUE_START_SP_RATIO, 0.0f, 1.0f);
            const float u2 = u * u;
            fatigueAmpMult = 1.0f + (a_tuning.aimSwayExhaustedMult - 1.0f) * u2;
            fatigueFreqMult = 1.0f + (a_tuning.aimSwayExhaustedFreqMult - 1.0f) * u2;
        }

        const float sneakMult = a_player->IsSneaking() ? a_tuning.aimSwaySneakMult : 1.0f;
        const float zoomMult = bowZoomed ? a_tuning.aimSwayZoomMult : 1.0f;

        const float activeDegrees =
            a_tuning.aimSwayMaxDegrees * skillMult * fatigueAmpMult * weaponMult * sneakMult * zoomMult;
        const float activeFreqHz = a_tuning.aimSwayBaseFreqHz * fatigueFreqMult;
        const float ampRad = activeDegrees * DEG_TO_RAD;
        const float baseStepRad = TWO_PI * activeFreqHz * dt;

        const float p1 = g_phasePitch1.load(std::memory_order_relaxed);
        const float p2 = g_phasePitch2.load(std::memory_order_relaxed);
        const float y1 = g_phaseYaw1.load(std::memory_order_relaxed);
        const float y2 = g_phaseYaw2.load(std::memory_order_relaxed);

        const float nextP1 = p1 + PITCH_RATIO_1 * baseStepRad;
        const float nextP2 = p2 + PITCH_RATIO_2 * baseStepRad;
        const float nextY1 = y1 + YAW_RATIO_1 * baseStepRad;
        const float nextY2 = y2 + YAW_RATIO_2 * baseStepRad;

        const float deltaPitchRad = ampRad * (PitchUnitWave(nextP1, nextP2) - PitchUnitWave(p1, p2));
        const float deltaYawRad = (ampRad * YAW_AXIS_SCALE) * (YawUnitWave(nextY1, nextY2) - YawUnitWave(y1, y2));

        g_phasePitch1.store(WrapTwoPi(nextP1), std::memory_order_relaxed);
        g_phasePitch2.store(WrapTwoPi(nextP2), std::memory_order_relaxed);
        g_phaseYaw1.store(WrapTwoPi(nextY1), std::memory_order_relaxed);
        g_phaseYaw2.store(WrapTwoPi(nextY2), std::memory_order_relaxed);

        ApplyAngularVelocityDelta(a_player, state, camera, deltaPitchRad, deltaYawRad);
    }

    void ClearActiveSway() noexcept
    {
        EndDrawSwayIfActive();
    }

    void ResetTransientState() noexcept
    {
        g_swaying.store(false, std::memory_order_relaxed);
        g_phasePitch1.store(0.0f, std::memory_order_relaxed);
        g_phasePitch2.store(0.0f, std::memory_order_relaxed);
        g_phaseYaw1.store(0.0f, std::memory_order_relaxed);
        g_phaseYaw2.store(0.0f, std::memory_order_relaxed);
        g_bowSettledSec.store(0.0f, std::memory_order_relaxed);
        g_drawSeedPhase.store(0.0f, std::memory_order_relaxed);
    }
}
