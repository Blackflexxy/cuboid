#pragma once
#include <filesystem>
#include <string>
#include <string_view>
namespace cuboid {
// Text is UTF-8 everywhere. On Windows std::filesystem::path takes and gives char strings in the system's code page
// instead, so paths and strings only meet here.
inline std::string utf8(const std::filesystem::path& p) { const auto s = p.u8string(); return {s.begin(), s.end()}; }
inline std::filesystem::path fromUtf8(std::string_view s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
}
