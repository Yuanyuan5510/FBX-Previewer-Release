#include "Localization.h"
#include "PathUtf8.h"
#include "Platform.h"

// GeTechG/i18ncpp: loads one JSON file per locale, flattens nested objects into
// dotted keys ("app" -> "ui" -> "polygons" becomes "app.ui.polygons") and
// resolves them with locale ancestry + fallback. header: <i18ncpp.h>.
#include <i18ncpp.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace fbxp {
namespace {

// i18ncpp::I18N is explicitly documented as NOT thread-safe. The viewer uses
// it from the main/UI thread only.
i18n::I18N g_i18n;
std::string g_activeLocale = "en";
std::string g_systemLocale;

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// "zh_CN.UTF-8", "de_DE@euro", "en-US" -> "zh-CN", "de-DE", "en-US".
std::string normalizeLocale(std::string s) {
    std::replace(s.begin(), s.end(), '_', '-');
    if (const size_t cut = s.find_first_of(".@"); cut != std::string::npos) s.erase(cut);
    if (s.empty() || s == "C" || s == "POSIX") return {};
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= s.size()) {
        const size_t end = s.find('-', start);
        parts.push_back(s.substr(start, end == std::string::npos ? end : end - start));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    if (parts.empty()) return {};
    std::string out = lower(parts[0]);
    for (size_t i = 1; i < parts.size(); ++i) {
        std::string p = lower(parts[i]);
        if (p.size() == 2) p = upper(p);          // region
        else if (p.size() == 4) p[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(p[0]))); // script
        out += "-" + p;
    }
    return out;
}

// Language packs are named after KAERIS language codes: "zh" (Simplified) and
// "zh-Hant" (Traditional) are the two Chinese files produced by CI.
std::vector<std::string> localeCandidates(const std::string& raw) {
    std::vector<std::string> out;
    auto add = [&out](std::string s) {
        if (!s.empty() && std::find(out.begin(), out.end(), s) == out.end()) out.push_back(std::move(s));
    };
    const std::string normalized = normalizeLocale(raw);
    const std::string language = normalized.substr(0, normalized.find('-'));
    if (language == "zh") {
        const bool traditional = normalized.find("Hant") != std::string::npos ||
                                 normalized.find("-TW") != std::string::npos ||
                                 normalized.find("-HK") != std::string::npos ||
                                 normalized.find("-MO") != std::string::npos;
        add(traditional ? "zh-Hant" : "zh"); // KAERIS code for the Chinese pack
        add(normalized);                     // e.g. zh-CN, if such a pack is shipped
        add("zh");
        add("zh-Hant");
    } else {
        add(normalized);
        add(language);
    }
    add("en");
    return out;
}

fs::path findLangsDir() {
    std::vector<fs::path> bases;
    const fs::path exe = fs::u8path(executableDir()); // Platform returns UTF-8
    if (!exe.empty()) {
        bases.push_back(exe);                                      // <exe>/langs (CI / installed)
        bases.push_back(exe.parent_path() / "share" / "fbx_preview"); // Unix prefix installs
        bases.push_back(exe.parent_path());                        // one level up
    }
    bases.push_back(fs::current_path());
    bases.push_back(fs::current_path() / "..");
    std::error_code ec;
    for (const fs::path& base : bases) {
        const fs::path langs = base / "langs";
        if (fs::exists(langs / "en.json", ec)) return langs;
    }
    return {};
}

// i18ncpp derives the locale from the file name (the stem), so en.json -> "en".
std::vector<std::string> loadLocales(const fs::path& dir) {
    std::vector<std::string> loaded;
    if (dir.empty()) return loaded;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& file = it->path();
        if (file.extension() != ".json") continue;
        try {
            g_i18n.loadLocaleFromFile(file.string());
            loaded.push_back(file.stem().string());
        } catch (const std::exception& e) {
            std::cerr << "Failed to load " << file.string() << ": " << e.what() << "\n";
        }
    }
    std::sort(loaded.begin(), loaded.end());
    return loaded;
}

std::string applyParams(const std::string& text, const TrParams& params) {
    std::string out;
    out.reserve(text.size());
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t open = text.find('{', pos);
        if (open == std::string::npos) { out.append(text, pos, text.size() - pos); break; }
        const size_t close = text.find('}', open + 1);
        if (close == std::string::npos) { out.append(text, pos, text.size() - pos); break; }
        out.append(text, pos, open - pos);
        const std::string name = text.substr(open + 1, close - open - 1);
        if (const auto it = params.find(name); it != params.end()) out += it->second;
        else out.append(text, open, close - open + 1); // keep unknown placeholders intact
        pos = close + 1;
    }
    return out;
}

} // namespace

bool initLocalization(const std::string& localeOverride, bool debug) {
    g_systemLocale = systemLocale();
    g_activeLocale = "en";
    g_i18n.reset();
    g_i18n.setFallbackLocale("en");

    const fs::path dir = findLangsDir();
    const std::vector<std::string> loaded = loadLocales(dir);
    const bool enOk = std::find(loaded.begin(), loaded.end(), "en") != loaded.end();

    const std::string requested = localeOverride.empty() ? g_systemLocale : localeOverride;
    std::vector<std::string> chain;
    for (const std::string& candidate : localeCandidates(requested)) {
        if (std::find(loaded.begin(), loaded.end(), candidate) != loaded.end()) chain.push_back(candidate);
    }
    if (chain.empty()) chain.push_back("en");
    // setLocale(vector) plus setFallbackLocale("en") is i18ncpp's locale chain:
    // tr() walks the ancestry of each entry before falling back to English.
    g_i18n.setLocale(chain);
    g_activeLocale = chain.front();

    if (debug) {
        std::cout << tr("app.console.localeDetected",
                        {{"system", g_systemLocale.empty() ? "?" : g_systemLocale},
                         {"locale", g_activeLocale}}) << "\n";
        std::cout << "i18ncpp loaded: ";
        for (const std::string& l : loaded) std::cout << l << " ";
        std::cout << "\n";
    }
    return !dir.empty() && enOk;
}

std::string tr(const char* key, const TrParams& params) {
    // i18ncpp resolves the dotted key (flattened from JSON), applies its own
    // {} interpolation (unused here) and falls back to English when needed.
    std::string text = g_i18n.tr(key);
    // i18ncpp returns the key itself when it is missing; do not substitute then.
    if (params.empty() || text == key) return text;
    return applyParams(text, params);
}

std::string trOrEnglish(const char* key, const char* english, const TrParams& params) {
    std::string text = g_i18n.tr(key);
    if (text.empty() || text == key) text = english ? english : key;
    if (params.empty()) return text;
    return applyParams(text, params);
}

const std::string& activeLocale() { return g_activeLocale; }
const std::string& systemLocaleName() { return g_systemLocale; }

std::string localizationDir() { return fbxp::pathToUtf8(findLangsDir()); }

} // namespace fbxp
