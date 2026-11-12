#include "Platform.h"

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

namespace {
std::string toUtf8(const wchar_t* wide) {
    int len = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return {};
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), len, nullptr, nullptr);
    return out;
}
} // namespace

std::optional<std::string> openModelFileDialog(GLFWwindow* owner, const std::vector<std::string>& extensions) {
    // "3D models\0*.fbx;*.glb;...\0FBX\0*.fbx\0...\0All files\0*.*\0\0"
    std::wstring patterns;
    for (const std::string& e : extensions) {
        if (!patterns.empty()) patterns += L';';
        patterns += L"*." + std::wstring(e.begin(), e.end());
    }
    std::wstring filter = L"3D models";
    filter.push_back(L'\0');
    filter += patterns;
    filter.push_back(L'\0');
    for (const wchar_t* common : {L"fbx", L"glb", L"gltf", L"obj"}) {
        filter += std::wstring(common) + L" files";
        filter.push_back(L'\0');
        filter += L"*." + std::wstring(common);
        filter.push_back(L'\0');
    }
    filter += L"All files";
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
    ofn.lpstrTitle = L"Open 3D model";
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
    for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);
    return args;
}

#else

std::optional<std::string> openModelFileDialog(GLFWwindow*, const std::vector<std::string>&) { return std::nullopt; }

std::vector<std::string> commandLineArgsUtf8(int argc, char** argv) {
    return std::vector<std::string>(argv, argv + argc);
}

#endif
