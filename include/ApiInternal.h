#pragma once

#include "CalibreStaminaAPI.h"

namespace Api
{
    // Dispatches a posture event synchronously to registered C-ABI listeners and emits the matching SKSE ModCallbackEvent.
    void DispatchPostureEvent(const CalibrePostureEvent& a_event, const char* a_strArg) noexcept;
}
