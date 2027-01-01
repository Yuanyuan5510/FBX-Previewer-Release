#pragma once
#include <optional>
#include <string>
#include <vector>

struct GLFWwindow;

// Native "Open file" dialog filtered to the given extensions (lowercase, no dot).
// Returns a UTF-8 path, or nothing if cancelled / unsupported on this platform.
std::optional<std::string> openModelFileDialog(GLFWwindow* owner, const std::vector<std::string>& extensions);

// Command-line arguments as UTF-8 (on Windows argv is in the ANSI code page,
// which breaks paths with non-ASCII characters). The Windows implementation
// uses GetCommandLineW, so argc/argv may be 0/nullptr (WinMain has no UTF-8 argv).
std::vector<std::string> commandLineArgsUtf8(int argc, char** argv);

// OS language as a locale-ish string ("zh-CN" on Windows, "zh_CN.UTF-8" on Linux).
// Empty when it cannot be determined.
std::string systemLocale();

// Directory containing the running executable, UTF-8 (empty when unknown).
std::string executableDir();

// Attach (or allocate) a console for -debug. No-op on non-Windows platforms,
// where a terminal is never spawned by the application itself.
void enableDebugConsole();

// Show a blocking native error dialog. Used for fatal startup failures before
// any window exists (GUI builds have no console, so stderr alone is invisible).
void showErrorDialog(const std::string& title, const std::string& message);

// Verify that the executable on disk is complete: PE/ELF/Mach-O headers and
// every section/segment must lie inside the file and match the running
// architecture. Returns false with a short reason in `detail` when the
// executable looks damaged or truncated. Succeeds when the path cannot be
// determined at all.
bool checkExecutableIntegrity(std::string& detail);
