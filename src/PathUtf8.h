#pragma once
#include <filesystem>
#include <string>

namespace fbxp {

// Since C++20 std::filesystem::path::u8string() returns std::u8string
// (char8_t). The viewer keeps all text in UTF-8 std::string, so convert the
// char8_t range explicitly; path.string() is not an option because on Windows
// it uses the ANSI code page and would mangle non-ASCII paths.
inline std::string pathToUtf8(const std::filesystem::path& path) {
    const auto u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
}

} // namespace fbxp
