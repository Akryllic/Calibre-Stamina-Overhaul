#pragma once

namespace Hooks
{
    // Installs all 14 verified 5-byte call-site hooks (H01-H14) and 2 vtable hooks (V01-V02) on SKSE kPostLoad.
    void Install();
}
