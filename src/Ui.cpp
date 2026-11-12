#include "Ui.h"
#include "GL.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>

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

void rightAligned(const std::string& text, const ImVec4* color = nullptr) {
    float w = ImGui::CalcTextSize(text.c_str()).x;
    float avail = ImGui::GetContentRegionAvail().x;
    if (avail > w) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - w);
    if (color) ImGui::TextColored(*color, "%s", text.c_str());
    else ImGui::TextUnformatted(text.c_str());
}

void statRow(const char* label, size_t value, bool indent = false, bool dimIfZero = false) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    if (indent) ImGui::Indent(12.0f * g_scale);
    if (indent || (dimIfZero && value == 0)) ImGui::TextColored(kMuted, "%s", label);
    else ImGui::TextUnformatted(label);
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
        statRow("Polygons", t.polygons());
        statRow("Triangles", t.triangles, true, true);
        statRow("Quads", t.quads, true, true);
        statRow("N-gons", t.ngons, true, true);
        statRow("Triangulated", t.renderTriangles);
        statRow("Vertices", t.vertices);
        statRow("Edges", t.edges);
        ImGui::EndTable();
    }
    if (t.polygons() > 0) {
        // Share of quads, the usual "topology quality" glance.
        float quadShare = float(t.quads) / float(t.polygons());
        char overlay[64];
        std::snprintf(overlay, sizeof(overlay), "%.0f%% quads  %.0f%% tris  %.0f%% n-gons", quadShare * 100.0f,
                      100.0f * t.triangles / t.polygons(), 100.0f * t.ngons / t.polygons());
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.35f, 0.55f, 0.85f, 1.0f));
        ImGui::ProgressBar(quadShare, ImVec2(-1.0f, 0.0f), overlay);
        ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Counted on the source polygons before triangulation.\n"
                          "glTF/GLB, STL and most game formats only store triangles.\n"
                          "GPU vertices (split on UV/normal seams): %s",
                          grouped(t.gpuVertices).c_str());
}

void drawSummary(const Model& model) {
    const ModelInfo& info = model.info();
    size_t used = model.materials().size();
    ImGui::Text("Objects %s   Meshes %s   Materials %s", grouped(model.instances().size()).c_str(),
                grouped(model.meshes().size()).c_str(), grouped(used).c_str());
    ImGui::Text("Textures %s", grouped(info.textures).c_str());
    if (info.missingTextures) {
        ImGui::SameLine();
        ImGui::TextColored(kError, "(%s missing)", grouped(info.missingTextures).c_str());
    }

    glm::vec3 size = model.boundsMax() - model.boundsMin();
    if (info.unitToMeters > 0.0f) {
        glm::vec3 m = size * info.unitToMeters;
        float maxDim = std::max({m.x, m.y, m.z});
        if (maxDim < 1.0f) ImGui::Text("Size %.1f x %.1f x %.1f cm", m.x * 100, m.y * 100, m.z * 100);
        else ImGui::Text("Size %.2f x %.2f x %.2f m", m.x, m.y, m.z);
    } else {
        ImGui::Text("Size %.3g x %.3g x %.3g units", size.x, size.y, size.z);
    }
    for (const std::string& w : info.warnings) ImGui::TextColored(kWarn, "! %s", w.c_str());
}

const char* alphaName(AlphaMode m) {
    return m == AlphaMode::Mask ? "cutout (mask)" : m == AlphaMode::Blend ? "translucent (blend)" : "opaque";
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
            ImGui::TextColored(kMuted, "%s, %s%s", m.shading.c_str(), alphaName(m.alphaMode),
                               m.doubleSided ? "" : ", single-sided");
            ImGui::TextColored(kMuted, "Color %.2f %.2f %.2f  a %.2f   Metal %.2f  Rough %.2f", m.baseColor.r,
                               m.baseColor.g, m.baseColor.b, m.baseColor.a, m.metallic, m.roughness);
            if (m.emissive != glm::vec3(0.0f))
                ImGui::TextColored(kMuted, "Emissive %.2f %.2f %.2f", m.emissive.r, m.emissive.g, m.emissive.b);

            bool anyTexture = false;
            for (int s = 0; s < SlotCount; ++s) {
                const TextureReport& r = m.report[s];
                if (r.reference.empty()) continue;
                anyTexture = true;
                ImGui::TextColored(kAccent, "%-10s", texSlotName(s));
                ImGui::SameLine(95.0f * g_scale);
                const std::string name = fileNameOf(r.reference);
                if (r.missing) {
                    ImGui::TextColored(kError, "MISSING %s", name.c_str());
                } else if (!r.note.empty() && r.width == 0) {
                    ImGui::TextColored(kMuted, "%s (%s)", name.c_str(), r.note.c_str());
                } else {
                    ImGui::TextUnformatted(name.c_str());
                    ImGui::SameLine();
                    ImGui::TextColored(kMuted, "%dx%d %s", r.width, r.height, r.format.c_str());
                    if (r.substituted) { ImGui::SameLine(); ImGui::TextColored(kWarn, "(substitute)"); }
                    if (!r.note.empty()) { ImGui::SameLine(); ImGui::TextColored(kMuted, "- %s", r.note.c_str()); }
                }
                if (ImGui::IsItemHovered() || ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
                    ImGui::BeginTooltip();
                    ImGui::Text("Referenced: %s", r.reference.c_str());
                    if (!r.resolved.empty()) ImGui::Text("Loaded from: %s", r.resolved.c_str());
                    if (!r.note.empty()) ImGui::Text("Note: %s", r.note.c_str());
                    ImGui::EndTooltip();
                }
            }
            if (!anyTexture) ImGui::TextColored(kMuted, "No textures");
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
    ImGui::TableSetupColumn("Object", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Polys");
    ImGui::TableSetupColumn("Tris");
    ImGui::TableSetupColumn("Quads");
    ImGui::TableSetupColumn("N-gons");
    ImGui::TableSetupColumn("Verts");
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
                ImGui::SetTooltip("Mesh: %s\nMaterial: %s\nGPU vertices: %s\nNormals %s  UV0 %s  UV1 %s  Colors %s",
                                  mesh.name.c_str(), mat.name.c_str(), grouped(s.gpuVertices).c_str(),
                                  mesh.hasNormals ? "yes" : "generated", mesh.hasUV0 ? "yes" : "no",
                                  mesh.hasUV1 ? "yes" : "no", mesh.hasColors ? "yes" : "no");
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
    if (ImGui::BeginCombo("Shading", shadingViewName(settings.view))) {
        for (int v = 0; v < static_cast<int>(ShadingView::Count); ++v) {
            if (ImGui::Selectable(shadingViewName(static_cast<ShadingView>(v)), v == view))
                settings.view = static_cast<ShadingView>(v);
            ImGui::SameLine(150.0f * g_scale);
            ImGui::TextColored(kMuted, "%d", (v + 1) % 10);
        }
        ImGui::EndCombo();
    }
    int wire = static_cast<int>(settings.wire);
    ImGui::TextUnformatted("Wireframe");
    ImGui::SameLine();
    ImGui::RadioButton("Off", &wire, 0); ImGui::SameLine();
    ImGui::RadioButton("Overlay", &wire, 1); ImGui::SameLine();
    ImGui::RadioButton("Only", &wire, 2);
    settings.wire = static_cast<WireMode>(wire);
    ImGui::Checkbox("Grid", &settings.showGrid);
    ImGui::SameLine();
    ImGui::Checkbox("Flip normal map Y (DirectX)", &settings.flipNormalY);
    ImGui::SetNextItemWidth(160.0f * g_scale);
    ImGui::SliderFloat("Exposure", &settings.exposure, 0.1f, 4.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    if (ImGui::Button("Frame (F)")) state.frameRequested = true;
    ImGui::SameLine();
    if (ImGui::Button("Open... (Ctrl+O)")) state.openRequested = true;
    ImGui::TextColored(kMuted, "LMB orbit  RMB/MMB pan  wheel zoom\n1-0 shading  W wire  G grid  H panel");
}

} // namespace

void uiInit(GLFWwindow* window) {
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
    std::error_code ec;
    const char* segoe = "C:\\Windows\\Fonts\\segoeui.ttf";
    if (std::filesystem::exists(segoe, ec)) {
        io.Fonts->AddFontFromFileTTF(segoe, fontSize);
    } else {
        ImFontConfig cfg;
        cfg.SizePixels = 13.0f * g_scale;
        io.Fonts->AddFontDefault(&cfg);
    }

    ImGui_ImplGlfw_InitForOpenGL(window, true); // chains to the callbacks installed before
    ImGui_ImplOpenGL3_Init("#version 330 core");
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
        ImGui::Begin("Model", &state.showPanel, ImGuiWindowFlags_AlwaysAutoResize);

        if (model.empty()) {
            ImGui::TextColored(kAccent, "No model loaded");
            ImGui::TextUnformatted("Drop a file on the window or press Ctrl+O.");
            if (ImGui::Button("Open...")) state.openRequested = true;
            ImGui::Spacing();
            ImGui::TextColored(kMuted, "Supported formats:");
            std::string list;
            for (const std::string& e : supportedModelExtensions()) list += e + "  ";
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 300.0f * g_scale);
            ImGui::TextColored(kMuted, "%s", list.c_str());
            ImGui::PopTextWrapPos();
        } else {
            const ModelInfo& info = model.info();
            ImGui::TextColored(kAccent, "%s", info.fileName.c_str());
            ImGui::TextColored(kMuted, "%s  |  %s  |  loaded in %.0f ms", info.format.c_str(),
                               humanBytes(info.fileSize).c_str(), info.loadMs);
            ImGui::Separator();
            drawPolycounts(model);
            ImGui::Separator();
            drawSummary(model);

            ImGui::Spacing();
            if (ImGui::CollapsingHeader("View", ImGuiTreeNodeFlags_DefaultOpen)) drawView(state, settings);
            char header[64];
            std::snprintf(header, sizeof(header), "Materials & textures (%zu)###mats", model.materials().size());
            if (ImGui::CollapsingHeader(header, info.missingTextures ? ImGuiTreeNodeFlags_DefaultOpen : 0))
                drawMaterials(model);
            std::snprintf(header, sizeof(header), "Objects (%zu)###objects", model.instances().size());
            if (ImGui::CollapsingHeader(header)) drawObjects(model, settings);
        }
        ImGui::End();
    }

    ImGui::Render();
    glDisable(GL_FRAMEBUFFER_SRGB); // ImGui colors are already sRGB
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    glEnable(GL_FRAMEBUFFER_SRGB);
}
