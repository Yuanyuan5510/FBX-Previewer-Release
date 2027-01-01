#include "Ui.h"
#include "GL.h"
#include "Localization.h"
#include "PathUtf8.h"
#include "Platform.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using fbxp::tr;

namespace {

float g_scale = 1.0f;

const ImVec4 kAccent(0.55f, 0.75f, 1.0f, 1.0f);
const ImVec4 kMuted(0.6f, 0.62f, 0.66f, 1.0f);
const ImVec4 kWarn(1.0f, 0.72f, 0.3f, 1.0f);
const ImVec4 kError(1.0f, 0.38f, 0.35f, 1.0f);
const ImVec4 kOk(0.5f, 0.85f, 0.55f, 1.0f);

std::string grouped(size_t n) {
    std::string s = std::to_string(n);
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<size_t>(i), ",");
    return s;
}

std::string fmtFloat(const char* fmt, float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), fmt, v);
    return buf;
}

std::string humanBytes(uintmax_t b) {
    char buf[32];
    if (b >= (1ull << 30)) std::snprintf(buf, sizeof(buf), "%.2f GB", b / double(1ull << 30));
    else if (b >= (1ull << 20)) std::snprintf(buf, sizeof(buf), "%.1f MB", b / double(1ull << 20));
    else if (b >= (1ull << 10)) std::snprintf(buf, sizeof(buf), "%.0f KB", b / double(1ull << 10));
    else std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(b));
    return buf;
}

std::string fileNameOf(const std::string& path) {
    size_t p = path.find_last_of("/\\");
    return p == std::string::npos ? path : path.substr(p + 1);
}

// ---------------------------------------------------------------------------
// Fonts
// ---------------------------------------------------------------------------
// ImGui's default font only covers Latin, so translated CJK/Cyrillic strings
// would be drawn as '?'. The viewer therefore ships its own faces in Font/
// (copied next to the executable at build time) and loads ONLY those:
//
//   Font/zh/       Simplified Chinese UI      (active locale zh*, zh-CN, ...)
//   Font/zh-Hant/  Traditional Chinese UI     (active locale zh-Hant, zh-TW, ...)
//   Font/ja/       Japanese UI                (active locale ja*)
//   Font/other/    Latin/Cyrillic UI          (every other locale, incl. en)
//
// Font/other (Inter) is the Latin/Cyrillic base face for every locale; the
// active locale's CJK face is merged on top so its glyphs fill the gaps. No
// system font is scanned for CJK coverage, and there is no silent fallback:
// bundledFontProblem() validates the required faces before the window opens,
// and uiInit() refuses to run without them. Bundled files are TrueType
// outlines (.ttf/.ttc); stb_truetype cannot parse CFF-only .otf faces.

std::filesystem::path findFontDir() {
    std::vector<std::filesystem::path> bases;
    const std::filesystem::path exe = std::filesystem::u8path(executableDir());
    if (!exe.empty()) {
        bases.push_back(exe);                                         // <exe>/Font (CI / installed)
        bases.push_back(exe.parent_path() / "share" / "fbx_preview"); // Unix prefix installs
        bases.push_back(exe.parent_path());                           // one level up
    }
    bases.push_back(std::filesystem::current_path());
    bases.push_back(std::filesystem::current_path() / "..");
    std::error_code ec;
    for (const std::filesystem::path& base : bases) {
        const std::filesystem::path dir = base / "Font";
        if (std::filesystem::is_directory(dir, ec)) return dir;
    }
    return {};
}

std::string lowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Map a locale code ("zh-CN", "zh-Hant", "ja", "ru", "en", ...) to a Font/
// subfolder. Anything without a dedicated face uses "other".
std::string bundledFontGroup(const std::string& locale) {
    const std::string l = lowerAscii(locale);
    if (l == "zh" || l.rfind("zh-", 0) == 0) {
        if (l.find("hant") != std::string::npos || l.find("-tw") != std::string::npos ||
            l.find("-hk") != std::string::npos || l.find("-mo") != std::string::npos)
            return "zh-Hant";
        return "zh";
    }
    if (l == "ja" || l.rfind("ja-", 0) == 0) return "ja";
    return "other";
}

bool isFontFile(const std::filesystem::path& file) {
    const std::string ext = lowerAscii(fbxp::pathToUtf8(file.extension()));
    return ext == ".ttf" || ext == ".ttc";
}

// Italic/oblique faces share a folder with the upright one (e.g. Inter ships
// Inter-VariableFont and Inter-Italic-VariableFont). They must never become
// the base UI face just because their file name sorts first.
bool isSlantedFont(const std::string& path) {
    const std::string l = lowerAscii(path);
    return l.find("italic") != std::string::npos || l.find("oblique") != std::string::npos;
}

void appendFontsFromDir(const std::filesystem::path& dir, std::vector<std::string>& out) {
    if (dir.empty()) return;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return;
    std::vector<std::string> files;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec) && isFontFile(it->path()))
            files.push_back(fbxp::pathToUtf8(it->path()));
    }
    std::sort(files.begin(), files.end());
    out.insert(out.end(), files.begin(), files.end());
}

// Bundled faces in load order: Font/other (Inter: Latin/Cyrillic, also used
// alone for en/ru/...) is the base face, then the active locale's CJK face is
// merged on top so it fills in the characters Inter lacks. Empty when Font/
// is unavailable.
std::vector<std::string> bundledFontCandidates() {
    std::vector<std::string> out;
    const std::filesystem::path root = findFontDir();
    if (root.empty()) return out;
    const std::string group = bundledFontGroup(fbxp::activeLocale());
    appendFontsFromDir(root / "other", out);
    if (group != "other") appendFontsFromDir(root / group, out);
    // Keep only upright faces when the folder has at least one.
    std::vector<std::string> upright;
    for (const std::string& font : out)
        if (!isSlantedFont(font)) upright.push_back(font);
    if (!upright.empty()) out = std::move(upright);
    return out;
}

// Quick sanity check of a font file without building an ImGui atlas: read the
// sfnt header (stb_truetype needs TrueType outlines; OTTO/CFF is unreadable).
bool fontFileProblem(const std::string& path, std::string& why) {
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(std::filesystem::u8path(path), ec);
    if (ec) { why = "cannot read the file"; return true; }
    if (size < 12) { why = "file is empty or truncated"; return true; }
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    unsigned char head[4] = {0, 0, 0, 0};
    if (!in || !in.read(reinterpret_cast<char*>(head), 4)) { why = "cannot read the file"; return true; }
    const bool ttf = head[0] == 0x00 && head[1] == 0x01 && head[2] == 0x00 && head[3] == 0x00;
    const bool trueTag = head[0] == 't' && head[1] == 'r' && head[2] == 'u' && head[3] == 'e';
    const bool collection = head[0] == 't' && head[1] == 't' && head[2] == 'c' && head[3] == 'f';
    if (ttf || trueTag || collection) return false;
    if (head[0] == 'O' && head[1] == 'T' && head[2] == 'T' && head[3] == 'O')
        why = "CFF/OpenType outlines are not supported, use a TrueType .ttf";
    else
        why = "not a font file (unexpected header)";
    return true;
}

// Faces required for a Font/ subfolder: upright candidates, falling back to
// every font file in it when only slanted faces exist.
std::vector<std::string> facesInGroup(const std::filesystem::path& root, const std::string& group) {
    std::vector<std::string> all;
    appendFontsFromDir(root / group, all);
    std::vector<std::string> upright;
    for (const std::string& font : all)
        if (!isSlantedFont(font)) upright.push_back(font);
    return upright.empty() ? all : upright;
}

// Add every codepoint used by a language file, including JSON \uXXXX escapes.
void addLocaleGlyphs(ImFontGlyphRangesBuilder& builder, const std::string& text) {
    builder.AddText(text.c_str(), text.c_str() + text.size());
    for (size_t i = 0; i + 5 < text.size(); ++i) {
        if (text[i] != '\\' || text[i + 1] != 'u') continue;
        unsigned cp = 0;
        bool ok = true;
        for (int k = 0; k < 4; ++k) {
            const char ch = text[i + 2 + k];
            const unsigned d = ch >= '0' && ch <= '9' ? static_cast<unsigned>(ch - '0')
                             : ch >= 'a' && ch <= 'f' ? static_cast<unsigned>(ch - 'a' + 10)
                             : ch >= 'A' && ch <= 'F' ? static_cast<unsigned>(ch - 'A' + 10) : 16u;
            if (d == 16u) { ok = false; break; }
            cp = cp * 16 + d;
        }
        if (ok && cp > 0x20 && cp <= 0xFFFF) builder.AddChar(static_cast<ImWchar>(cp));
    }
}

// ImGui builds a static font atlas: only codepoints in the atlas can render.
// Derive the glyph set from the shipped language packs, plus a safety net of
// common Chinese characters for user-supplied model/material/file names.
ImVector<ImWchar> glyphRangesForLocales(ImFontAtlas* atlas) {
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(atlas->GetGlyphRangesDefault());
    builder.AddRanges(atlas->GetGlyphRangesCyrillic());
    builder.AddRanges(atlas->GetGlyphRangesChineseSimplifiedCommon());

    std::error_code ec;
    const std::string dir = fbxp::localizationDir();
    if (!dir.empty()) {
        const std::filesystem::path langs = std::filesystem::u8path(dir);
        for (std::filesystem::directory_iterator it(langs, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().extension() != ".json") continue;
            std::ifstream in(it->path(), std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            addLocaleGlyphs(builder, text);
        }
    }
    ImVector<ImWchar> ranges;
    builder.BuildRanges(&ranges);
    return ranges;
}

void rightAligned(const std::string& text, const ImVec4* color = nullptr) {
    float w = ImGui::CalcTextSize(text.c_str()).x;
    float avail = ImGui::GetContentRegionAvail().x;
    if (avail > w) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - w);
    if (color) ImGui::TextColored(*color, "%s", text.c_str());
    else ImGui::TextUnformatted(text.c_str());
}

void statRow(const std::string& label, size_t value, bool indent = false, bool dimIfZero = false) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    if (indent) ImGui::Indent(12.0f * g_scale);
    if (indent || (dimIfZero && value == 0)) ImGui::TextColored(kMuted, "%s", label.c_str());
    else ImGui::TextUnformatted(label.c_str());
    if (indent) ImGui::Unindent(12.0f * g_scale);
    ImGui::TableNextColumn();
    rightAligned(grouped(value), (dimIfZero && value == 0) ? &kMuted : nullptr);
}

void drawPolycounts(const Model& model) {
    const ModelInfo& info = model.info();
    const PolyStats& t = info.totals;

    if (ImGui::BeginTable("##counts", 2, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        statRow(tr("app.ui.polygons"), t.polygons());
        statRow(tr("app.ui.triangles"), t.triangles, true, true);
        statRow(tr("app.ui.quads"), t.quads, true, true);
        statRow(tr("app.ui.ngons"), t.ngons, true, true);
        statRow(tr("app.ui.triangulated"), t.renderTriangles);
        statRow(tr("app.ui.vertices"), t.vertices);
        statRow(tr("app.ui.edges"), t.edges);
        ImGui::EndTable();
    }
    if (t.polygons() > 0) {
        // Share of quads, the usual "topology quality" glance.
        float quadShare = float(t.quads) / float(t.polygons());
        char overlay[64];
        std::snprintf(overlay, sizeof(overlay), "%s",
                      tr("app.ui.quadShare",
                         {{"quads", std::to_string(static_cast<int>(quadShare * 100.0f + 0.5f))},
                          {"tris", std::to_string(static_cast<int>(100.0f * t.triangles / t.polygons() + 0.5f))},
                          {"ngons", std::to_string(static_cast<int>(100.0f * t.ngons / t.polygons() + 0.5f))}}).c_str());
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.35f, 0.55f, 0.85f, 1.0f));
        ImGui::ProgressBar(quadShare, ImVec2(-1.0f, 0.0f), overlay);
        ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", tr("app.ui.polyTooltip", {{"gpu", grouped(t.gpuVertices)}}).c_str());
}

void drawSummary(const Model& model) {
    const ModelInfo& info = model.info();
    size_t used = model.materials().size();
    ImGui::Text("%s", tr("app.ui.summaryObjects",
                         {{"objects", grouped(model.instances().size())},
                          {"meshes", grouped(model.meshes().size())},
                          {"materials", grouped(used)}}).c_str());
    ImGui::Text("%s", tr("app.ui.summaryTextures", {{"textures", grouped(info.textures)}}).c_str());
    if (info.missingTextures) {
        ImGui::SameLine();
        ImGui::TextColored(kError, "%s",
                           tr("app.ui.summaryMissing", {{"count", grouped(info.missingTextures)}}).c_str());
    }

    glm::vec3 size = model.boundsMax() - model.boundsMin();
    if (info.unitToMeters > 0.0f) {
        glm::vec3 m = size * info.unitToMeters;
        float maxDim = std::max({m.x, m.y, m.z});
        if (maxDim < 1.0f)
            ImGui::Text("%s", tr("app.ui.summarySizeCm",
                                 {{"x", fmtFloat("%.1f", m.x * 100)},
                                  {"y", fmtFloat("%.1f", m.y * 100)},
                                  {"z", fmtFloat("%.1f", m.z * 100)}}).c_str());
        else
            ImGui::Text("%s", tr("app.ui.summarySizeM",
                                 {{"x", fmtFloat("%.2f", m.x)},
                                  {"y", fmtFloat("%.2f", m.y)},
                                  {"z", fmtFloat("%.2f", m.z)}}).c_str());
    } else {
        ImGui::Text("%s", tr("app.ui.summarySizeUnits",
                             {{"x", fmtFloat("%.3g", size.x)},
                              {"y", fmtFloat("%.3g", size.y)},
                              {"z", fmtFloat("%.3g", size.z)}}).c_str());
    }
    for (const std::string& w : info.warnings)
        ImGui::TextColored(kWarn, "%s", tr("app.ui.warning", {{"text", w}}).c_str());
}

std::string alphaName(AlphaMode m) {
    return m == AlphaMode::Mask ? tr("app.ui.alphaMask")
         : m == AlphaMode::Blend ? tr("app.ui.alphaBlend")
                                 : tr("app.ui.alphaOpaque");
}

void drawMaterials(const Model& model) {
    const auto& mats = model.materials();
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(FLT_MAX, 340.0f * g_scale));
    ImGui::BeginChild("##mats", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
    for (size_t i = 0; i < mats.size(); ++i) {
        const Material& m = mats[i];
        ImGui::PushID(static_cast<int>(i));
        bool anyMissing = false;
        for (const TextureReport& r : m.report) anyMissing |= r.missing;

        ImGui::ColorButton("##c", ImVec4(m.baseColor.r, m.baseColor.g, m.baseColor.b, 1.0f),
                           ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop,
                           ImVec2(ImGui::GetFontSize(), ImGui::GetFontSize()));
        ImGui::SameLine();
        if (anyMissing) ImGui::PushStyleColor(ImGuiCol_Text, kError);
        bool open = ImGui::TreeNodeEx(m.name.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
        if (anyMissing) ImGui::PopStyleColor();
        if (open) {
            ImGui::TextColored(kMuted, "%s",
                               tr("app.ui.matShadingLine",
                                  {{"shading", m.shading},
                                   {"alpha", alphaName(m.alphaMode)},
                                   {"sided", m.doubleSided ? std::string() : tr("app.ui.matSingleSided")}}).c_str());
            ImGui::TextColored(kMuted, "%s",
                               tr("app.ui.matColorLine",
                                  {{"r", fmtFloat("%.2f", m.baseColor.r)},
                                   {"g", fmtFloat("%.2f", m.baseColor.g)},
                                   {"b", fmtFloat("%.2f", m.baseColor.b)},
                                   {"a", fmtFloat("%.2f", m.baseColor.a)},
                                   {"metal", fmtFloat("%.2f", m.metallic)},
                                   {"rough", fmtFloat("%.2f", m.roughness)}}).c_str());
            if (m.emissive != glm::vec3(0.0f))
                ImGui::TextColored(kMuted, "%s",
                                   tr("app.ui.matEmissiveLine",
                                      {{"r", fmtFloat("%.2f", m.emissive.r)},
                                       {"g", fmtFloat("%.2f", m.emissive.g)},
                                       {"b", fmtFloat("%.2f", m.emissive.b)}}).c_str());

            bool anyTexture = false;
            for (int s = 0; s < SlotCount; ++s) {
                const TextureReport& r = m.report[s];
                if (r.reference.empty()) continue;
                anyTexture = true;
                ImGui::TextColored(kAccent, "%-10s", texSlotName(s).c_str());
                ImGui::SameLine(95.0f * g_scale);
                const std::string name = fileNameOf(r.reference);
                if (r.missing) {
                    ImGui::TextColored(kError, "%s", tr("app.ui.missing", {{"name", name}}).c_str());
                } else if (!r.note.empty() && r.width == 0) {
                    ImGui::TextColored(kMuted, "%s",
                                       tr("app.ui.nameNote", {{"name", name}, {"note", r.note}}).c_str());
                } else {
                    ImGui::TextUnformatted(name.c_str());
                    ImGui::SameLine();
                    ImGui::TextColored(kMuted, "%dx%d %s", r.width, r.height, r.format.c_str());
                    if (r.substituted) { ImGui::SameLine(); ImGui::TextColored(kWarn, "%s", tr("app.ui.substitute").c_str()); }
                    if (!r.note.empty()) { ImGui::SameLine(); ImGui::TextColored(kMuted, "%s", tr("app.ui.noteDash", {{"note", r.note}}).c_str()); }
                }
                if (ImGui::IsItemHovered() || ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
                    ImGui::BeginTooltip();
                    ImGui::Text("%s", tr("app.ui.tooltipReferenced", {{"path", r.reference}}).c_str());
                    if (!r.resolved.empty()) ImGui::Text("%s", tr("app.ui.tooltipLoadedFrom", {{"path", r.resolved}}).c_str());
                    if (!r.note.empty()) ImGui::Text("%s", tr("app.ui.tooltipNote", {{"note", r.note}}).c_str());
                    ImGui::EndTooltip();
                }
            }
            if (!anyTexture) ImGui::TextColored(kMuted, "%s", tr("app.ui.noTextures").c_str());
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void drawObjects(const Model& model, ViewSettings& settings) {
    const auto& instances = model.instances();
    const float rowH = ImGui::GetTextLineHeightWithSpacing();
    const float height = std::min<float>(static_cast<float>(instances.size()) + 1.5f, 12.0f) * rowH;
    const ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                  ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Resizable;
    const float width = std::max(ImGui::GetContentRegionAvail().x, 460.0f * g_scale);
    if (!ImGui::BeginTable("##objects", 6, flags, ImVec2(width, height))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("app.ui.objectColumn").c_str(), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(tr("app.ui.polysColumn").c_str());
    ImGui::TableSetupColumn(tr("app.ui.trisColumn").c_str());
    ImGui::TableSetupColumn(tr("app.ui.quadsColumn").c_str());
    ImGui::TableSetupColumn(tr("app.ui.ngonsColumn").c_str());
    ImGui::TableSetupColumn(tr("app.ui.vertsColumn").c_str());
    ImGui::TableHeadersRow();

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(instances.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const MeshInstance& inst = instances[i];
            const GpuMesh& mesh = model.meshes()[inst.meshIndex];
            const PolyStats& s = mesh.stats;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(i);
            bool selected = settings.selectedInstance == i;
            if (ImGui::Selectable(inst.nodeName.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns))
                settings.selectedInstance = selected ? -1 : i;
            if (ImGui::IsItemHovered()) {
                const Material& mat = model.materials()[mesh.materialIndex];
                ImGui::SetTooltip("%s",
                    tr("app.ui.objectTooltip",
                       {{"mesh", mesh.name},
                        {"material", mat.name},
                        {"gpu", grouped(s.gpuVertices)},
                        {"normals", mesh.hasNormals ? tr("app.ui.yes") : tr("app.ui.generated")},
                        {"uv0", mesh.hasUV0 ? tr("app.ui.yes") : tr("app.ui.no")},
                        {"uv1", mesh.hasUV1 ? tr("app.ui.yes") : tr("app.ui.no")},
                        {"colors", mesh.hasColors ? tr("app.ui.yes") : tr("app.ui.no")}}).c_str());
            }
            ImGui::PopID();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(grouped(s.polygons()).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(grouped(s.triangles).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(grouped(s.quads).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(grouped(s.ngons).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(grouped(s.vertices).c_str());
        }
    }
    ImGui::EndTable();
}

void drawView(UiState& state, ViewSettings& settings) {
    int view = static_cast<int>(settings.view);
    ImGui::SetNextItemWidth(160.0f * g_scale);
    if (ImGui::BeginCombo(tr("app.ui.shadingLabel").c_str(), shadingViewName(settings.view).c_str())) {
        for (int v = 0; v < static_cast<int>(ShadingView::Count); ++v) {
            if (ImGui::Selectable(shadingViewName(static_cast<ShadingView>(v)).c_str(), v == view))
                settings.view = static_cast<ShadingView>(v);
            ImGui::SameLine(150.0f * g_scale);
            ImGui::TextColored(kMuted, "%d", (v + 1) % 10);
        }
        ImGui::EndCombo();
    }
    int wire = static_cast<int>(settings.wire);
    ImGui::TextUnformatted(tr("app.ui.wireframe").c_str());
    ImGui::SameLine();
    ImGui::RadioButton(tr("app.ui.off").c_str(), &wire, 0); ImGui::SameLine();
    ImGui::RadioButton(tr("app.ui.overlay").c_str(), &wire, 1); ImGui::SameLine();
    ImGui::RadioButton(tr("app.ui.only").c_str(), &wire, 2);
    settings.wire = static_cast<WireMode>(wire);
    ImGui::Checkbox(tr("app.ui.grid").c_str(), &settings.showGrid);
    ImGui::SameLine();
    ImGui::Checkbox(tr("app.ui.flipNormalY").c_str(), &settings.flipNormalY);
    ImGui::SetNextItemWidth(160.0f * g_scale);
    ImGui::SliderFloat(tr("app.ui.exposure").c_str(), &settings.exposure, 0.1f, 4.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    if (ImGui::Button(tr("app.ui.frameButton").c_str())) state.frameRequested = true;
    ImGui::SameLine();
    if (ImGui::Button(tr("app.ui.openButton").c_str())) state.openRequested = true;
    ImGui::TextColored(kMuted, "%s", tr("app.ui.controlsHint").c_str());
}

} // namespace

std::string bundledFontProblem() {
    namespace fs = std::filesystem;
    const fs::path root = findFontDir();
    if (root.empty()) return "Font/ folder was not found next to the executable";
    const std::string group = bundledFontGroup(fbxp::activeLocale());
    const auto checkGroup = [&](const std::string& name) -> std::string {
        const std::vector<std::string> faces = facesInGroup(root, name);
        if (faces.empty()) return "Font/" + name + "/: no .ttf font file";
        std::string why;
        for (const std::string& face : faces)
            if (!fontFileProblem(face, why)) return {};
        return "Font/" + name + "/" + fileNameOf(faces.front()) + ": " + why;
    };
    std::string problem = checkGroup("other");
    if (!problem.empty()) return problem;
    if (group != "other") problem = checkGroup(group);
    return problem;
}

bool uiInit(GLFWwindow* window) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // no imgui.ini next to the user's files

    float xs = 1.0f, ys = 1.0f;
    glfwGetWindowContentScale(window, &xs, &ys);
    g_scale = std::max(1.0f, xs);

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.ChildRounding = 4.0f;
    style.GrabRounding = 4.0f;
    style.WindowBorderSize = 0.0f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.09f, 0.10f, 0.12f, 0.92f);
    style.ScaleAllSizes(g_scale);

    const float fontSize = 15.0f * g_scale;

    // Glyph set: every codepoint used by the shipped language packs, plus
    // Cyrillic and common Chinese characters as a safety net for user-supplied
    // model/material/file names. Applied only to the bundled faces.
    //
    // ImGui does NOT copy the range array: ImFontConfig only stores the
    // pointer and reads it when the atlas is built (first frame, after uiInit
    // has returned). Keeping it in a local ImVector freed the buffer early,
    // so the atlas read heap garbage - random missing glyphs ('?'/tofu) and
    // occasional startup crashes. Static storage keeps it alive for good.
    static ImVector<ImWchar> ranges;
    ranges = glyphRangesForLocales(io.Fonts);
    const ImWchar* glyphRanges = ranges.Size > 1 ? ranges.Data : nullptr;

    // Load the bundled Font/ faces only: Font/other (Inter) as base, then the
    // active locale's face merged into it. With MergeMode ImGui keeps already
    // loaded glyphs, so the merged face only fills in what the base lacks.
    int bundled = 0;
    for (const std::string& font : bundledFontCandidates()) {
        if (bundled >= 2) break;
        ImFontConfig cfg;
        if (bundled > 0) {
            cfg.MergeMode = true;
            cfg.PixelSnapH = true;
        }
        if (io.Fonts->AddFontFromFileTTF(font.c_str(), fontSize, &cfg, glyphRanges)) ++bundled;
    }

    if (bundled == 0) {
        // Never fall back to a system font: the caller reports the failure and
        // exits instead of opening a window full of '?' placeholders.
        ImGui::DestroyContext();
        return false;
    }

    ImGui_ImplGlfw_InitForOpenGL(window, true); // chains to the callbacks installed before
    ImGui_ImplOpenGL3_Init("#version 330 core");
    return true;
}

void uiShutdown() {
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
}

bool uiWantsMouse() { return ImGui::GetIO().WantCaptureMouse; }
bool uiWantsKeyboard() { return ImGui::GetIO().WantCaptureKeyboard; }

void uiDraw(UiState& state, const Model& model, ViewSettings& settings) {
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();

    if (state.showPanel) {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 12.0f * g_scale, vp->WorkPos.y + 12.0f * g_scale), ImGuiCond_Once);
        ImGui::SetNextWindowSizeConstraints(ImVec2(320.0f * g_scale, 0.0f),
                                            ImVec2(560.0f * g_scale, vp->WorkSize.y - 24.0f * g_scale));
        ImGui::Begin(tr("app.ui.panelTitle").c_str(), &state.showPanel, ImGuiWindowFlags_AlwaysAutoResize);

        if (model.empty()) {
            ImGui::TextColored(kAccent, "%s", tr("app.ui.noModel").c_str());
            ImGui::TextUnformatted(tr("app.ui.dropHint").c_str());
            if (ImGui::Button(tr("app.ui.openShort").c_str())) state.openRequested = true;
            ImGui::Spacing();
            ImGui::TextColored(kMuted, "%s", tr("app.ui.supportedFormats").c_str());
            std::string list;
            for (const std::string& e : supportedModelExtensions()) list += e + "  ";
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 300.0f * g_scale);
            ImGui::TextColored(kMuted, "%s", list.c_str());
            ImGui::PopTextWrapPos();
        } else {
            const ModelInfo& info = model.info();
            ImGui::TextColored(kAccent, "%s", info.fileName.c_str());
            ImGui::TextColored(kMuted, "%s",
                tr("app.ui.fileInfo", {{"format", info.format},
                                       {"size", humanBytes(info.fileSize)},
                                       {"ms", fmtFloat("%.0f", info.loadMs)}}).c_str());
            ImGui::Separator();
            drawPolycounts(model);
            ImGui::Separator();
            drawSummary(model);

            ImGui::Spacing();
            if (ImGui::CollapsingHeader(tr("app.ui.viewHeader").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
                drawView(state, settings);
            const std::string materialsHeader =
                tr("app.ui.materialsHeader", {{"count", std::to_string(model.materials().size())}});
            if (ImGui::CollapsingHeader(materialsHeader.c_str(), info.missingTextures ? ImGuiTreeNodeFlags_DefaultOpen : 0))
                drawMaterials(model);
            const std::string objectsHeader =
                tr("app.ui.objectsHeader", {{"count", std::to_string(model.instances().size())}});
            if (ImGui::CollapsingHeader(objectsHeader.c_str())) drawObjects(model, settings);
        }
        ImGui::End();
    }

    ImGui::Render();
    glDisable(GL_FRAMEBUFFER_SRGB); // ImGui colors are already sRGB
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    glEnable(GL_FRAMEBUFFER_SRGB);
}
