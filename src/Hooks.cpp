#include "PCH.h"
#include "Hooks.h"

#include "Actions.h"
#include "Blocking.h"
#include "Regen.h"
#include "StaggerBreak.h"
#include "logger.h"

namespace Hooks
{
    void Install()
    {
        logger::info("Hooks: installing 14 call-site hooks (H01-H14) and 2 vtable hooks (V01-V02) at kPostLoad.");
        Actions::InstallHooks();
        Regen::InstallHooks();
        Blocking::InstallHooks();
        StaggerBreak::InstallHooks();
        logger::info("Hooks: installation pass complete.");
    }
}
