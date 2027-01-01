#include "Platform.h"
#include "Localization.h"
#include "PathUtf8.h"

#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <cstdio>
#include <iostream>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

namespace fs = std::filesystem;

namespace {
std::string toUtf8(const wchar_t* wide) {
    int len = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return {};
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring toWide(const std::string& utf8) {
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (len <= 1) return {};
    std::wstring out(static_cast<size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, out.data(), len);
    return out;
}
} // namespace

std::optional<std::string> openModelFileDialog(GLFWwindow* owner, const std::vector<std::string>& extensions) {
    // "3D models\0*.fbx;*.glb;...\0FBX\0*.fbx\0...\0All files\0*.*\0\0"
    std::wstring patterns;
    for (const std::string& e : extensions) {
        if (!patterns.empty()) patterns += L';';
        patterns += L"*." + toWide(e);
    }
    std::wstring filter = toWide(fbxp::tr("app.dialog.filterModels"));
    filter.push_back(L'\0');
    filter += patterns;
    filter.push_back(L'\0');
    for (const wchar_t* common : {L"fbx", L"glb", L"gltf", L"obj"}) {
        filter += toWide(fbxp::tr("app.dialog.filterFormat", {{"ext", toUtf8(common)}}));
        filter.push_back(L'\0');
        filter += L"*." + std::wstring(common);
        filter.push_back(L'\0');
    }
    filter += toWide(fbxp::tr("app.dialog.filterAll"));
    filter.push_back(L'\0');
    filter += L"*.*";
    filter.push_back(L'\0');
    filter.push_back(L'\0');

    wchar_t buffer[4096] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner ? glfwGetWin32Window(owner) : nullptr;
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = buffer;
    ofn.nMaxFile = static_cast<DWORD>(sizeof(buffer) / sizeof(buffer[0]));
    const std::wstring title = toWide(fbxp::tr("app.dialog.title"));
    ofn.lpstrTitle = title.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return std::nullopt;
    return toUtf8(buffer);
}

std::vector<std::string> commandLineArgsUtf8(int argc, char** argv) {
    std::vector<std::string> args;
    int count = 0;
    if (LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 0; i < count; ++i) args.push_back(toUtf8(wargv[i]));
        LocalFree(wargv);
        return args;
    }
    if (argv) {
        for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);
    }
    return args;
}

std::string systemLocale() {
    wchar_t buf[LOCALE_NAME_MAX_LENGTH]{};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SNAME, buf, LOCALE_NAME_MAX_LENGTH))
        return toUtf8(buf);
    return {};
}

std::string executableDir() {
    std::vector<wchar_t> buf(260);
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) { buf.resize(n); break; }
        buf.resize(buf.size() * 2);
    }
    return fbxp::pathToUtf8(fs::path(std::wstring(buf.begin(), buf.end())).parent_path());
}

void enableDebugConsole() {
    // A GUI-subsystem process has no console. Reuse the parent's when started
    // from a shell, otherwise create one for this -debug run.
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) AllocConsole();
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
    FILE* stream = nullptr;
    freopen_s(&stream, "CONOUT$", "w", stdout);
    freopen_s(&stream, "CONOUT$", "w", stderr);
    freopen_s(&stream, "CONIN$", "r", stdin);
    std::cout.clear();
    std::cerr.clear();
    std::cin.clear();
}

#else // ---------------------------------------------------------------- non-Windows

#include <cstdlib>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <cstdint>
#endif

namespace fs = std::filesystem;

std::optional<std::string> openModelFileDialog(GLFWwindow*, const std::vector<std::string>&) { return std::nullopt; }

std::vector<std::string> commandLineArgsUtf8(int argc, char** argv) {
    return argv ? std::vector<std::string>(argv, argv + argc) : std::vector<std::string>{};
}

std::string systemLocale() {
    for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        if (const char* value = std::getenv(name)) {
            if (*value) return value;
        }
    }
    return {};
}

std::string executableDir() {
#ifdef __APPLE__
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buf(size + 1, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) == 0)
        return fbxp::pathToUtf8(fs::path(buf.data()).parent_path());
#endif
    std::error_code ec;
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) return fbxp::pathToUtf8(exe.parent_path());
    return {};
}

void enableDebugConsole() {} // Unix has no implicit console window to suppress

#endif
