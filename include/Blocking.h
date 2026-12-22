#pragma once

namespace Blocking
{
    // Installs H09 (PreDamageReduction), H10 (CombatHitBlock), H11 (VanillaBlockCostSuppress), H12 (AttackerBlockRecoil), and V01/V02 (ValueModifier/DualValueModifier) at kPostLoad.
    void InstallHooks();
}
