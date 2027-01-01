#pragma once
#include <string>
#include <unordered_map>

namespace fbxp {

using TrParams = std::unordered_map<std::string, std::string>;

// Load every langs/<locale>.json through GeTechG/i18ncpp, then pick the chain
// matching the system locale (or `localeOverride`, e.g. from -lang). English is
// always loaded as the fallback. Returns false when no langs folder was found.
bool initLocalization(const std::string& localeOverride = {}, bool debug = false);

// Resolve a key such as "app.ui.polygons" with i18ncpp and substitute the
// {name} placeholders used by the viewer.
std::string tr(const char* key, const TrParams& params = {});

// Like tr(), but uses `english` (with the same {name} substitution) when the
// key cannot be resolved. Startup error dialogs need this: when the language
// packs are what failed to load, tr() can only echo the key.
std::string trOrEnglish(const char* key, const char* english, const TrParams& params = {});

// Locale actually selected by initLocalization ("en" on failure).
const std::string& activeLocale();

// Directory holding the loaded language packs, UTF-8 (empty when not found).
// Used by the UI to derive the glyph set actually needed at runtime.
std::string localizationDir();

// Language reported by the OS, before normalization (diagnostics only).
const std::string& systemLocaleName();

} // namespace fbxp
