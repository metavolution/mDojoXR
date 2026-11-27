#pragma once

// Startup/terminal diagnostic identity. It never enters canonical tracking or
// rules time; the Android host owns the exclusively claimed output directory.
#include <array>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace mdojo {

using QuestAutomationRunToken = std::array<char, 33>;

[[nodiscard]] constexpr bool isQuestAutomationRunToken(std::string_view token) noexcept {
    if (token.size() != 32) return false;
    for (const char c : token)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

[[nodiscard]] inline bool tryCopyQuestAutomationRunToken(
    std::string_view token, QuestAutomationRunToken& output) noexcept {
    if (!isQuestAutomationRunToken(token)) return false;
    for (std::size_t i = 0; i < 32; ++i) output[i] = token[i];
    output[32] = '\0';
    return true;
}

[[nodiscard]] inline std::string questAutomationRelativeDirectory(std::string_view token) {
    if (!isQuestAutomationRunToken(token))
        throw std::runtime_error("Quest automation requires a 32-lowercase-hex launch token");
    return "automation/" + std::string(token);
}

[[nodiscard]] inline std::filesystem::path claimQuestAutomationOutputDirectory(
    const std::filesystem::path& sessions, std::string_view token) {
    namespace fs = std::filesystem;
    const auto relative = questAutomationRelativeDirectory(token); // Before IO.
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(sessions, ec)) || ec)
        throw std::runtime_error("Quest automation requires an ordinary private session directory");
    const auto automation = sessions / "automation";
    fs::create_directory(automation, ec);
    if (ec || !fs::is_directory(fs::symlink_status(automation, ec)) || ec)
        throw std::runtime_error("cannot prepare Quest automation output base");
    const auto output = sessions / relative;
    if (!fs::create_directory(output, ec) || ec)
        throw std::runtime_error("Quest automation output namespace already exists or cannot be claimed");
    return output;
}

}  // namespace mdojo
