#pragma once
#include <optional>
#include <string>
#include <vector>

struct GLFWwindow;

// Native "Open file" dialog filtered to the given extensions (lowercase, no dot).
// Returns a UTF-8 path, or nothing if cancelled / unsupported on this platform.
std::optional<std::string> openModelFileDialog(GLFWwindow* owner, const std::vector<std::string>& extensions);

// Command-line arguments as UTF-8 (on Windows argv is in the ANSI code page,
// which breaks paths with non-ASCII characters).
std::vector<std::string> commandLineArgsUtf8(int argc, char** argv);
