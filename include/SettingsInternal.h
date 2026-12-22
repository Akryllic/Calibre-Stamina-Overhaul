#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Settings::Detail
{
    inline constexpr auto INI_PATH = "Data/SKSE/Plugins/CalibreStaminaOverhaul.ini";

    [[nodiscard]] std::string MakeKey(std::string_view a_section, std::string_view a_key);

    // Parses Data/SKSE/Plugins/CalibreStaminaOverhaul.ini into a_outMap; returns false if the file does not exist.
    [[nodiscard]] bool ParseIniFileLocked(std::unordered_map<std::string, float>& a_outMap);

    // Updates or appends a single [a_section] a_key line while preserving comments and surrounding sections.
    void WriteKeyLocked(std::string_view a_section, std::string_view a_key, const std::string& a_formatted);

    // Rewrites every shipping key to its factory default in a_outMap and flushes the comment-preserving INI file; returns count written.
    std::size_t ApplyDefaultsLocked(std::unordered_map<std::string, float>& a_outMap);
}
