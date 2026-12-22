#pragma once

namespace Menu
{
    // Connects FLICK (FUCK.dll) soft-dependency and registers the "Stamina Overhaul" page under the shared "Calibre" group.
    void Register();

    // Flags UI state to re-sync from Settings on the next FLICK draw call.
    void MarkSettingsDirty() noexcept;
}
