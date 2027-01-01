#include "Platform.h"
#include "Localization.h"
#include "PathUtf8.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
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

fs::path executablePath() {
    std::vector<wchar_t> buf(260);
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) { buf.resize(n); break; }
        buf.resize(buf.size() * 2);
    }
    return fs::path(std::wstring(buf.begin(), buf.end()));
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
    const fs::path exe = executablePath();
    return exe.empty() ? std::string() : fbxp::pathToUtf8(exe.parent_path());
}

void showErrorDialog(const std::string& title, const std::string& message) {
    const std::wstring t = toWide(title);
    const std::wstring m = toWide(message);
    MessageBoxW(nullptr, m.c_str(), t.c_str(), MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

bool checkExecutableIntegrity(std::string& detail) {
    const fs::path exe = executablePath();
    if (exe.empty()) return true; // no image path to inspect: cannot judge
    std::ifstream in(exe, std::ios::binary);
    if (!in) {
        detail = "cannot open " + fbxp::pathToUtf8(exe);
        return false;
    }
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const size_t size = data.size();
    const unsigned char* p = reinterpret_cast<const unsigned char*>(data.data());
    auto u16 = [p, size](size_t off, uint16_t& v) {
        if (off > size || size - off < 2) return false;
        std::memcpy(&v, p + off, 2);
        return true;
    };
    auto u32 = [p, size](size_t off, uint32_t& v) {
        if (off > size || size - off < 4) return false;
        std::memcpy(&v, p + off, 4);
        return true;
    };

    if (size < 0x40 || p[0] != 'M' || p[1] != 'Z') {
        detail = "missing MZ header";
        return false;
    }
    uint32_t peOff = 0;
    if (!u32(0x3c, peOff) || peOff > size || size - peOff < 24) {
        detail = "PE header lies outside the file";
        return false;
    }
    if (std::memcmp(p + peOff, "PE\0\0", 4) != 0) {
        detail = "missing PE signature";
        return false;
    }
    uint16_t machine = 0, sections = 0, optSize = 0;
    u16(peOff + 4, machine);
    u16(peOff + 6, sections);
    u16(peOff + 20, optSize);
    // 64-bit only (enforced by a static_assert in main.cpp).
    const uint16_t expectedMachine =
#if defined(_M_ARM64)
        0xAA64u;
#else
        0x8664u;
#endif
    if (machine != expectedMachine) {
        detail = "PE machine type does not match this build (expected x64/arm64)";
        return false;
    }
    uint16_t optMagic = 0;
    if (optSize < 2 || !u16(peOff + 24, optMagic)) {
        detail = "truncated optional header";
        return false;
    }
    if (optMagic != 0x020B) {
        detail = "optional header is not PE32+ (64-bit)";
        return false;
    }
    const size_t table = static_cast<size_t>(peOff) + 24 + optSize;
    if (table > size || sections > (size - table) / 40) {
        detail = "section table is truncated";
        return false;
    }
    for (uint16_t i = 0; i < sections; ++i) {
        const size_t sec = table + static_cast<size_t>(i) * 40;
        uint32_t rawSize = 0, rawPtr = 0;
        if (!u32(sec + 16, rawSize) || !u32(sec + 20, rawPtr)) {
            detail = "truncated section table";
            return false;
        }
        if (rawSize != 0 && (rawPtr > size || rawSize > size - rawPtr)) {
            detail = "PE section " + std::to_string(i) + " extends past the end of the file";
            return false;
        }
    }
    return true;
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

#include <cstdio>
#include <cstdlib>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace fs = std::filesystem;

namespace {
fs::path executablePath() {
#ifdef __APPLE__
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buf(size + 1, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) == 0) return fs::path(buf.data());
#endif
    std::error_code ec;
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) return exe;
    return {};
}
} // namespace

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
    const fs::path exe = executablePath();
    return exe.empty() ? std::string() : fbxp::pathToUtf8(exe.parent_path());
}

void showErrorDialog(const std::string& title, const std::string& message) {
    std::fprintf(stderr, "%s: %s\n", title.c_str(), message.c_str());
    std::fflush(stderr);
#ifdef __APPLE__
    const auto make = [](const std::string& s) {
        return CFStringCreateWithBytes(kCFAllocatorDefault,
                                       reinterpret_cast<const UInt8*>(s.data()),
                                       static_cast<CFIndex>(s.size()), kCFStringEncodingUTF8, false);
    };
    CFStringRef t = make(title);
    CFStringRef m = make(message);
    CFOptionFlags response = 0;
    CFUserNotificationDisplayAlert(0, kCFUserNotificationStopAlertLevel, nullptr, nullptr, nullptr,
                                   t, m, nullptr, nullptr, nullptr, &response);
    if (t) CFRelease(t);
    if (m) CFRelease(m);
#else
    // Headless or minimal desktops have no dialog service; use zenity/kdialog
    // when available and always keep the stderr copy above for -debug runs.
    const auto quote = [](const std::string& s) {
        std::string q = "'";
        for (char c : s) {
            if (c == '\'') q += "'\\''";
            else q += c;
        }
        return q + "'";
    };
    const auto has = [](const char* tool) {
        const std::string probe = std::string("command -v ") + tool + " >/dev/null 2>&1";
        return std::system(probe.c_str()) == 0;
    };
    if (has("zenity")) {
        const std::string cmd = "zenity --error --no-markup --title " + quote(title) + " --text " +
                                quote(message) + " >/dev/null 2>&1";
        (void)std::system(cmd.c_str());
    } else if (has("kdialog")) {
        const std::string cmd = "kdialog --title " + quote(title) + " --error " + quote(message) +
                                " >/dev/null 2>&1";
        (void)std::system(cmd.c_str());
    }
#endif
}

bool checkExecutableIntegrity(std::string& detail) {
    const fs::path exe = executablePath();
    if (exe.empty()) return true; // no image path to inspect: cannot judge
    std::ifstream in(exe, std::ios::binary);
    if (!in) {
        detail = "cannot open " + fbxp::pathToUtf8(exe);
        return false;
    }
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const size_t size = data.size();
    const unsigned char* p = reinterpret_cast<const unsigned char*>(data.data());
    [[maybe_unused]] auto u16 = [p, size](size_t off, uint16_t& v) {
        if (off > size || size - off < 2) return false;
        std::memcpy(&v, p + off, 2);
        return true;
    };
    auto u32 = [p, size](size_t off, uint32_t& v) {
        if (off > size || size - off < 4) return false;
        std::memcpy(&v, p + off, 4);
        return true;
    };
    auto u64 = [p, size](size_t off, uint64_t& v) {
        if (off > size || size - off < 8) return false;
        std::memcpy(&v, p + off, 8);
        return true;
    };

#ifdef __APPLE__
    uint32_t magic = 0;
    if (size < 32 || !u32(0, magic) || magic != 0xFEEDFACFu) {
        detail = "not a 64-bit Mach-O executable";
        return false;
    }
    uint32_t ncmds = 0, sizeofcmds = 0;
    u32(16, ncmds);
    u32(20, sizeofcmds);
    if (sizeofcmds > size - 32) {
        detail = "load command table is truncated";
        return false;
    }
    size_t off = 32;
    for (uint32_t i = 0; i < ncmds; ++i) {
        uint32_t cmd = 0, cmdsize = 0;
        if (!u32(off, cmd) || !u32(off + 4, cmdsize) || cmdsize < 8 || cmdsize > size - off) {
            detail = "load command " + std::to_string(i) + " is truncated";
            return false;
        }
        if (cmd == 0x19u) { // LC_SEGMENT_64
            uint64_t fileoff = 0, filesize = 0;
            if (!u64(off + 40, fileoff) || !u64(off + 48, filesize)) {
                detail = "truncated LC_SEGMENT_64 command";
                return false;
            }
            if (filesize != 0 && (fileoff > size || filesize > size - fileoff)) {
                detail = "Mach-O segment " + std::to_string(i) + " extends past the end of the file";
                return false;
            }
        }
        off += cmdsize;
    }
    return true;
#else
    if (size < 64 || p[0] != 0x7F || p[1] != 'E' || p[2] != 'L' || p[3] != 'F') {
        detail = "not an ELF executable";
        return false;
    }
    if (p[4] != 2) {
        detail = "not a 64-bit ELF executable";
        return false;
    }
    uint16_t machine = 0;
    u16(18, machine);
#if defined(__x86_64__)
    const uint16_t expectedMachine = 62;   // EM_X86_64
#elif defined(__aarch64__)
    const uint16_t expectedMachine = 183;  // EM_AARCH64
#else
    const uint16_t expectedMachine = 0;    // unknown architecture: skip the check
#endif
    if (expectedMachine != 0 && machine != expectedMachine) {
        detail = "ELF machine type does not match this build";
        return false;
    }
    uint64_t phoff = 0;
    uint16_t phentsize = 0, phnum = 0;
    u64(32, phoff);
    u16(54, phentsize);
    u16(56, phnum);
    if (phnum != 0) {
        if (phentsize < 56 || phoff > size || static_cast<uint64_t>(phnum) * phentsize > size - phoff) {
            detail = "program header table is truncated";
            return false;
        }
        for (uint16_t i = 0; i < phnum; ++i) {
            const size_t base = static_cast<size_t>(phoff) + static_cast<size_t>(i) * phentsize;
            uint32_t type = 0;
            uint64_t offset = 0, filesz = 0;
            if (!u32(base, type) || !u64(base + 8, offset) || !u64(base + 32, filesz)) {
                detail = "truncated program header entry";
                return false;
            }
            if (type == 1 && filesz != 0 && (offset > size || filesz > size - offset)) { // PT_LOAD
                detail = "ELF segment " + std::to_string(i) + " extends past the end of the file";
                return false;
            }
        }
    }
    return true;
#endif
}

void enableDebugConsole() {} // Unix has no implicit console window to suppress

#endif
