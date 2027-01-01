#include "Renderer.h"
#include "Localization.h"
#include "Shader.h"

#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

std::string shadingViewName(ShadingView v) {
    static const char* keys[] = {"app.shading.lit",       "app.shading.clay",
                                 "app.shading.baseColor", "app.shading.metallic",
                                 "app.shading.roughness", "app.shading.normals",
                                 "app.shading.occlusion", "app.shading.emissive",
                                 "app.shading.uvs",       "app.shading.vertexColor"};
    const int i = static_cast<int>(v);
    return fbxp::tr(i >= 0 && i < static_cast<int>(ShadingView::Count) ? keys[i] : "app.shading.unknown");
}

namespace {

const char* kMeshVS = R"(#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 aTangent;
layout(location = 3) in vec2 aUV0;
layout(location = 4) in vec2 aUV1;
layout(location = 5) in vec4 aColor;

uniform mat4 uViewProj;
uniform mat4 uModel;
uniform mat3 uNormalMat;

out vec3 vWorldPos;
out vec3 vNormal;
out vec4 vTangent;
out vec2 vUV0;
out vec2 vUV1;
out vec4 vColor;

void main() {
    vec4 world = uModel * vec4(aPosition, 1.0);
    vWorldPos = world.xyz;
    vNormal = uNormalMat * aNormal;
    float mirror = determinant(mat3(uModel)) < 0.0 ? -1.0 : 1.0;
    vTangent = vec4(mat3(uModel) * aTangent.xyz, aTangent.w * mirror);
    vUV0 = aUV0;
    vUV1 = aUV1;
    vColor = aColor;
    gl_Position = uViewProj * world;
}
)";

const char* kMeshFS = R"(#version 330 core
in vec3 vWorldPos;
in vec3 vNormal;
in vec4 vTangent;
in vec2 vUV0;
in vec2 vUV1;
in vec4 vColor;

// Texture units: 0 base, 1 metal, 2 rough, 3 normal, 4 occlusion, 5 emissive, 6 opacity
uniform sampler2D uTex0, uTex1, uTex2, uTex3, uTex4, uTex5, uTex6;
uniform int uTexFlags[7];   // bit0 bound, bit1 uses UV1, bit2 invert
uniform int uTexChannel[7]; // channel for scalar maps
uniform vec4 uTexXform[7];  // uv * xy + zw

uniform vec4 uBaseColor;
uniform float uMetallic;
uniform float uRoughness;
uniform vec3 uEmissive;
uniform float uNormalScale;
uniform float uOccStrength;
uniform int uAlphaMode; // 0 opaque, 1 mask, 2 blend
uniform float uAlphaCutoff;
uniform int uUnlit;
uniform int uUseVertexColor;
uniform int uUseBaseAlpha;
uniform int uNormalTwoChannel;
uniform int uHighlight;

uniform vec3 uCamPos;
uniform vec3 uKeyDir;
uniform vec3 uFillDir;
uniform int uViewMode;
uniform int uFlipNormalY;
uniform float uExposure;

out vec4 fragColor;
const float PI = 3.14159265;

bool hasTex(int i) { return (uTexFlags[i] & 1) != 0; }
vec2 rawUV(int i) {
    vec2 uv = (uTexFlags[i] & 2) != 0 ? vUV1 : vUV0;
    return uv * uTexXform[i].xy + uTexXform[i].zw;
}
vec2 texUV(int i) { vec2 uv = rawUV(i); return vec2(uv.x, 1.0 - uv.y); } // images are stored top row first
float pick(vec4 t, int c) { return c == 0 ? t.r : c == 1 ? t.g : c == 2 ? t.b : t.a; }
float scalarTex(sampler2D s, int i) {
    float v = pick(texture(s, texUV(i)), uTexChannel[i]);
    return (uTexFlags[i] & 4) != 0 ? 1.0 - v : v;
}

// --- Procedural studio environment (no HDRI needed) -------------------------
const vec3 kBoxDir = vec3(0.32, 0.88, 0.35);
vec3 environment(vec3 d, float rough) {
    float w = mix(0.05, 1.0, rough);
    vec3 zenith = vec3(0.50, 0.56, 0.66), horizon = vec3(0.62, 0.62, 0.64), ground = vec3(0.13, 0.12, 0.11);
    vec3 c = d.y >= 0.0 ? mix(horizon, zenith, smoothstep(0.0, w + 0.35, d.y))
                        : mix(horizon, ground, smoothstep(0.0, w * 0.5 + 0.03, -d.y));
    float box = smoothstep(mix(0.985, 0.35, rough), 1.0, dot(d, normalize(kBoxDir)));
    return c + box * mix(3.0, 0.35, rough);
}
vec3 irradiance(vec3 n) {
    vec3 c = mix(vec3(0.15, 0.14, 0.13), vec3(0.58, 0.62, 0.70), 0.5 + 0.5 * n.y);
    return c + max(dot(n, normalize(kBoxDir)), 0.0) * 0.25;
}

// --- BRDF ---------------------------------------------------------------------
float D_GGX(float NoH, float a) {
    float a2 = a * a;
    float d = NoH * NoH * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d);
}
float V_SmithCorrelated(float NoV, float NoL, float a) {
    float a2 = a * a;
    float gv = NoL * sqrt(NoV * NoV * (1.0 - a2) + a2);
    float gl = NoV * sqrt(NoL * NoL * (1.0 - a2) + a2);
    return 0.5 / max(gv + gl, 1e-5);
}
vec3 F_Schlick(vec3 f0, float VoH) { return f0 + (1.0 - f0) * pow(1.0 - VoH, 5.0); }
vec3 envBRDFApprox(vec3 f0, float rough, float NoV) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = rough * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    vec2 AB = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * AB.x + AB.y;
}
vec3 directLight(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 f0, vec3 diffuse, float a) {
    float NoL = max(dot(N, L), 0.0);
    if (NoL <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    float NoV = max(dot(N, V), 1e-4), NoH = max(dot(N, H), 0.0), VoH = max(dot(V, H), 0.0);
    vec3 F = F_Schlick(f0, VoH);
    vec3 spec = D_GGX(NoH, a) * V_SmithCorrelated(NoV, NoL, a) * F;
    vec3 diff = (1.0 - F) * diffuse / PI;
    return (diff + spec) * radiance * NoL;
}
vec3 acesFitted(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}
vec4 showData(vec3 v) { return vec4(pow(clamp(v, 0.0, 1.0), vec3(2.2)), 1.0); } // displayed value == raw value

void main() {
    // --- Material inputs
    vec4 base = uBaseColor;
    if (hasTex(0)) {
        vec4 t = texture(uTex0, texUV(0));
        if (uUseBaseAlpha == 0) t.a = 1.0;
        base *= t;
    }
    if (uUseVertexColor == 1) base *= vColor;

    float alpha = base.a;
    if (hasTex(6)) alpha *= scalarTex(uTex6, 6);
    if (uAlphaMode == 1 && alpha < uAlphaCutoff) discard;
    if (uAlphaMode != 2) alpha = 1.0;

    float metal = uMetallic;
    if (hasTex(1)) metal *= scalarTex(uTex1, 1);
    float rough = uRoughness;
    if (hasTex(2)) rough *= scalarTex(uTex2, 2);
    float ao = 1.0;
    if (hasTex(4)) ao = 1.0 + uOccStrength * (scalarTex(uTex4, 4) - 1.0);
    vec3 emissive = uEmissive;
    if (hasTex(5)) emissive *= texture(uTex5, texUV(5)).rgb;

    // --- Normal
    vec3 N = vNormal;
    float nlen = length(N);
    N = nlen > 1e-8 ? N / nlen : vec3(0.0, 1.0, 0.0);
    if (!gl_FrontFacing) N = -N; // two-sided
    bool clay = uViewMode == 1;
    if (hasTex(3) && !clay) {
        vec3 tn = texture(uTex3, texUV(3)).xyz * 2.0 - 1.0;
        if (uNormalTwoChannel == 1) tn.z = sqrt(max(1.0 - dot(tn.xy, tn.xy), 0.0));
        if (uFlipNormalY == 1) tn.y = -tn.y;
        tn.xy *= uNormalScale;
        vec3 T, B;
        if (dot(vTangent.xyz, vTangent.xyz) > 1e-10) {
            T = normalize(vTangent.xyz - N * dot(N, vTangent.xyz));
            B = cross(N, T) * (vTangent.w < 0.0 ? -1.0 : 1.0);
        } else { // no tangents: derive the frame from screen-space derivatives
            vec2 uv = rawUV(3);
            vec3 dp1 = dFdx(vWorldPos), dp2 = dFdy(vWorldPos);
            vec2 duv1 = dFdx(uv), duv2 = dFdy(uv);
            vec3 dp2perp = cross(dp2, N), dp1perp = cross(N, dp1);
            T = dp2perp * duv1.x + dp1perp * duv2.x;
            B = dp2perp * duv1.y + dp1perp * duv2.y;
            float m = max(dot(T, T), dot(B, B));
            float inv = m > 0.0 ? inversesqrt(m) : 0.0;
            T *= inv; B *= inv;
        }
        vec3 mapped = T * tn.x + B * tn.y + N * tn.z;
        if (dot(mapped, mapped) > 1e-10) N = normalize(mapped);
    }
    if (clay) { base = vec4(0.72, 0.72, 0.72, 1.0); metal = 0.0; rough = 0.55; ao = 1.0; emissive = vec3(0.0); }

    // --- Inspection views
    if (uViewMode == 2) { fragColor = vec4(base.rgb, 1.0); return; }
    if (uViewMode == 3) { fragColor = showData(vec3(metal)); return; }
    if (uViewMode == 4) { fragColor = showData(vec3(rough)); return; }
    if (uViewMode == 5) { fragColor = showData(N * 0.5 + 0.5); return; }
    if (uViewMode == 6) { fragColor = showData(vec3(ao)); return; }
    if (uViewMode == 7) { fragColor = vec4(emissive, 1.0); return; }
    if (uViewMode == 8) {
        vec2 uv = vUV0 * 8.0;
        float c = mod(floor(uv.x) + floor(uv.y), 2.0);
        vec3 tint = vec3(fract(vUV0), 1.0);
        fragColor = vec4(mix(vec3(0.08), vec3(0.85), c) * mix(vec3(1.0), tint, 0.6), 1.0);
        return;
    }
    if (uViewMode == 9) { fragColor = vec4(vColor.rgb, 1.0); return; }

    // --- Shading
    vec3 color;
    if (uUnlit == 1) {
        color = base.rgb;
    } else {
        vec3 V = normalize(uCamPos - vWorldPos);
        float a = max(rough * rough, 0.0025);
        vec3 f0 = mix(vec3(0.04), base.rgb, metal);
        vec3 diffuse = base.rgb * (1.0 - metal);
        float NoV = max(dot(N, V), 1e-4);
        vec3 Lo = directLight(N, V, uKeyDir, vec3(2.6, 2.5, 2.35), f0, diffuse, a)
                + directLight(N, V, uFillDir, vec3(0.45, 0.5, 0.6), f0, diffuse, a);
        vec3 R = reflect(-V, N);
        vec3 ambient = diffuse * irradiance(N) + envBRDFApprox(f0, rough, NoV) * environment(R, rough);
        color = acesFitted((Lo + ambient * ao + emissive) * uExposure);
    }
    if (uHighlight == 1) color = mix(color, vec3(1.0, 0.55, 0.1), 0.35);
    fragColor = vec4(color, alpha);
}
)";

const char* kEdgeVS = R"(#version 330 core
layout(location = 0) in vec3 aPosition;
uniform mat4 uViewProj;
uniform mat4 uModel;
void main() { gl_Position = uViewProj * uModel * vec4(aPosition, 1.0); }
)";

const char* kEdgeFS = R"(#version 330 core
uniform vec4 uColor;
out vec4 fragColor;
void main() { fragColor = uColor; }
)";

const char* kGridVS = R"(#version 330 core
layout(location = 0) in vec2 aPos; // grid-local XZ, in cells
uniform mat4 uMvp;
out vec2 vLocal;
void main() {
    vLocal = aPos;
    gl_Position = uMvp * vec4(aPos.x, 0.0, aPos.y, 1.0);
}
)";

const char* kGridFS = R"(#version 330 core
in vec2 vLocal;
uniform vec4 uColor;
uniform float uExtent;
out vec4 fragColor;
void main() {
    float fade = 1.0 - clamp(length(vLocal) / uExtent, 0.0, 1.0);
    fragColor = vec4(uColor.rgb, uColor.a * fade * fade);
}
)";

} // namespace

bool Renderer::init(std::string& error) {
    meshProgram_ = createProgram(kMeshVS, kMeshFS, error);
    edgeProgram_ = createProgram(kEdgeVS, kEdgeFS, error);
    gridProgram_ = createProgram(kGridVS, kGridFS, error);
    if (!meshProgram_ || !edgeProgram_ || !gridProgram_) return false;

    auto loc = [&](const char* name) { return glGetUniformLocation(meshProgram_, name); };
    u_.viewProj = loc("uViewProj");
    u_.model = loc("uModel");
    u_.normalMat = loc("uNormalMat");
    u_.camPos = loc("uCamPos");
    u_.keyDir = loc("uKeyDir");
    u_.fillDir = loc("uFillDir");
    u_.viewMode = loc("uViewMode");
    u_.flipNormalY = loc("uFlipNormalY");
    u_.exposure = loc("uExposure");
    u_.baseColor = loc("uBaseColor");
    u_.metallic = loc("uMetallic");
    u_.roughness = loc("uRoughness");
    u_.emissive = loc("uEmissive");
    u_.normalScale = loc("uNormalScale");
    u_.occStrength = loc("uOccStrength");
    u_.alphaMode = loc("uAlphaMode");
    u_.alphaCutoff = loc("uAlphaCutoff");
    u_.unlit = loc("uUnlit");
    u_.useVertexColor = loc("uUseVertexColor");
    u_.useBaseAlpha = loc("uUseBaseAlpha");
    u_.normalTwoChannel = loc("uNormalTwoChannel");
    u_.highlight = loc("uHighlight");
    u_.texFlags = loc("uTexFlags");
    u_.texChannel = loc("uTexChannel");
    u_.texXform = loc("uTexXform");

    glUseProgram(meshProgram_);
    for (int i = 0; i < SlotCount; ++i) {
        std::string name = "uTex" + std::to_string(i);
        glUniform1i(loc(name.c_str()), i);
    }
    glUseProgram(0);

    uEdgeViewProj_ = glGetUniformLocation(edgeProgram_, "uViewProj");
    uEdgeModel_ = glGetUniformLocation(edgeProgram_, "uModel");
    uEdgeColor_ = glGetUniformLocation(edgeProgram_, "uColor");

    uGridMvp_ = glGetUniformLocation(gridProgram_, "uMvp");
    uGridColor_ = glGetUniformLocation(gridProgram_, "uColor");
    uGridExtent_ = glGetUniformLocation(gridProgram_, "uExtent");

    std::vector<glm::vec2> lines;
    const float n = static_cast<float>(kGridHalfCells);
    for (int i = -kGridHalfCells; i <= kGridHalfCells; ++i) {
        float f = static_cast<float>(i);
        lines.push_back({f, -n});
        lines.push_back({f, n});
        lines.push_back({-n, f});
        lines.push_back({n, f});
    }
    gridVertexCount_ = static_cast<GLsizei>(lines.size());
    glGenVertexArrays(1, &gridVao_);
    glGenBuffers(1, &gridVbo_);
    glBindVertexArray(gridVao_);
    glBindBuffer(GL_ARRAY_BUFFER, gridVbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(lines.size() * sizeof(glm::vec2)), lines.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(glm::vec2), nullptr);
    glBindVertexArray(0);

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_MULTISAMPLE);
    glEnable(GL_FRAMEBUFFER_SRGB); // linear shading -> sRGB output
    glDisable(GL_CULL_FACE);       // many assets have inconsistent winding
    return true;
}

void Renderer::shutdown() {
    if (gridVbo_) glDeleteBuffers(1, &gridVbo_);
    if (gridVao_) glDeleteVertexArrays(1, &gridVao_);
    if (meshProgram_) glDeleteProgram(meshProgram_);
    if (edgeProgram_) glDeleteProgram(edgeProgram_);
    if (gridProgram_) glDeleteProgram(gridProgram_);
    gridVbo_ = gridVao_ = meshProgram_ = edgeProgram_ = gridProgram_ = 0;
}

void Renderer::drawMesh(const Model& model, const MeshInstance& inst, bool highlight) {
    const GpuMesh& mesh = model.meshes()[inst.meshIndex];
    const Material& mat = model.materials()[mesh.materialIndex];

    glUniformMatrix4fv(u_.model, 1, GL_FALSE, glm::value_ptr(inst.world));
    glUniformMatrix3fv(u_.normalMat, 1, GL_FALSE, glm::value_ptr(inst.normalMatrix));
    glUniform4fv(u_.baseColor, 1, glm::value_ptr(mat.baseColor));
    glUniform1f(u_.metallic, mat.metallic);
    glUniform1f(u_.roughness, mat.roughness);
    glUniform3fv(u_.emissive, 1, glm::value_ptr(mat.emissive));
    glUniform1f(u_.normalScale, mat.normalScale);
    glUniform1f(u_.occStrength, mat.occlusionStrength);
    glUniform1i(u_.alphaMode, static_cast<int>(mat.alphaMode));
    glUniform1f(u_.alphaCutoff, mat.alphaCutoff);
    glUniform1i(u_.unlit, mat.unlit ? 1 : 0);
    glUniform1i(u_.useVertexColor, mat.useVertexColor && mesh.hasColors ? 1 : 0);
    glUniform1i(u_.useBaseAlpha, mat.useBaseTextureAlpha ? 1 : 0);
    glUniform1i(u_.normalTwoChannel, mat.normalTwoChannel ? 1 : 0);
    glUniform1i(u_.highlight, highlight ? 1 : 0);

    GLint flags[SlotCount], channels[SlotCount];
    glm::vec4 xforms[SlotCount];
    for (int s = 0; s < SlotCount; ++s) {
        const TextureBinding& t = mat.tex[s];
        flags[s] = (t.texture ? 1 : 0) | (t.uvIndex == 1 ? 2 : 0) | (t.invert ? 4 : 0);
        channels[s] = t.channel;
        xforms[s] = glm::vec4(t.uvScale, t.uvOffset);
        glActiveTexture(GL_TEXTURE0 + s);
        glBindTexture(GL_TEXTURE_2D, t.texture);
    }
    glUniform1iv(u_.texFlags, SlotCount, flags);
    glUniform1iv(u_.texChannel, SlotCount, channels);
    glUniform4fv(u_.texXform, SlotCount, glm::value_ptr(xforms[0]));

    glBindVertexArray(mesh.vao);
    glDrawElements(GL_TRIANGLES, mesh.triangleIndexCount, GL_UNSIGNED_INT, nullptr);
}

void Renderer::draw(const Model& model, const OrbitCamera& camera, int fbWidth, int fbHeight, const ViewSettings& settings) {
    glViewport(0, 0, fbWidth, fbHeight);
    glClearColor(0.035f, 0.038f, 0.045f, 1.0f); // linear; dark slate once sRGB-encoded
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (fbWidth <= 0 || fbHeight <= 0) return;

    const float aspect = static_cast<float>(fbWidth) / static_cast<float>(fbHeight);
    const glm::mat4 view = camera.view();
    const glm::mat4 viewProj = camera.projection(aspect) * view;
    const glm::vec3 eye = camera.eye();

    // Lights follow the camera so the visible side is always readable.
    const glm::vec3 back = camera.forwardToEye();
    const glm::vec3 right = glm::normalize(glm::cross(glm::vec3(0, 1, 0), back));
    const glm::vec3 up = glm::cross(back, right);
    const glm::vec3 keyDir = glm::normalize(-0.45f * right + 0.75f * up + 0.55f * back);
    const glm::vec3 fillDir = glm::normalize(0.7f * right - 0.2f * up + 0.4f * back);

    const auto& instances = model.instances();
    const bool drawSolid = settings.wire != WireMode::Only;

    if (!model.empty() && drawSolid) {
        glUseProgram(meshProgram_);
        glUniformMatrix4fv(u_.viewProj, 1, GL_FALSE, glm::value_ptr(viewProj));
        glUniform3fv(u_.camPos, 1, glm::value_ptr(eye));
        glUniform3fv(u_.keyDir, 1, glm::value_ptr(keyDir));
        glUniform3fv(u_.fillDir, 1, glm::value_ptr(fillDir));
        glUniform1i(u_.viewMode, static_cast<int>(settings.view));
        glUniform1i(u_.flipNormalY, settings.flipNormalY ? 1 : 0);
        glUniform1f(u_.exposure, settings.exposure);

        if (settings.wire == WireMode::Overlay) {
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(1.0f, 1.0f);
        }

        // Opaque + alpha-tested first.
        std::vector<std::pair<float, int>> blended;
        for (int i = 0; i < static_cast<int>(instances.size()); ++i) {
            const MeshInstance& inst = instances[i];
            const GpuMesh& mesh = model.meshes()[inst.meshIndex];
            if (model.materials()[mesh.materialIndex].alphaMode == AlphaMode::Blend &&
                settings.view == ShadingView::Lit) {
                glm::vec3 c = glm::vec3(inst.world * glm::vec4((mesh.localMin + mesh.localMax) * 0.5f, 1.0f));
                blended.emplace_back(glm::dot(c - eye, c - eye), i);
                continue;
            }
            drawMesh(model, inst, i == settings.selectedInstance);
        }

        if (settings.showGrid) {
            drawGrid(model, viewProj);
            glUseProgram(meshProgram_);
        }

        // Then translucent, back to front.
        if (!blended.empty()) {
            std::sort(blended.begin(), blended.end(), [](auto& a, auto& b) { return a.first > b.first; });
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
            for (auto& b : blended) drawMesh(model, instances[b.second], b.second == settings.selectedInstance);
            glDepthMask(GL_TRUE);
            glDisable(GL_BLEND);
        }
        glDisable(GL_POLYGON_OFFSET_FILL);
        glBindVertexArray(0);
        for (int s = SlotCount - 1; s >= 0; --s) {
            glActiveTexture(GL_TEXTURE0 + s);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
    } else if (settings.showGrid) {
        drawGrid(model, viewProj);
    }

    if (!model.empty() && settings.wire != WireMode::Off) {
        const bool overlay = settings.wire == WireMode::Overlay;
        glUseProgram(edgeProgram_);
        glUniformMatrix4fv(uEdgeViewProj_, 1, GL_FALSE, glm::value_ptr(viewProj));
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthFunc(GL_LEQUAL);
        if (overlay) glDepthMask(GL_FALSE);
        for (int i = 0; i < static_cast<int>(instances.size()); ++i) {
            const MeshInstance& inst = instances[i];
            const GpuMesh& mesh = model.meshes()[inst.meshIndex];
            if (mesh.edgeIndexCount == 0) continue;
            const bool selected = i == settings.selectedInstance;
            glm::vec4 color = selected  ? glm::vec4(1.0f, 0.6f, 0.15f, 1.0f)
                              : overlay ? glm::vec4(0.02f, 0.02f, 0.03f, 0.55f)
                                        : glm::vec4(0.62f, 0.68f, 0.78f, 0.9f);
            glUniform4fv(uEdgeColor_, 1, glm::value_ptr(color));
            glUniformMatrix4fv(uEdgeModel_, 1, GL_FALSE, glm::value_ptr(inst.world));
            glBindVertexArray(mesh.vao);
            glDrawElements(GL_LINES, mesh.edgeIndexCount, GL_UNSIGNED_INT,
                           reinterpret_cast<void*>(static_cast<size_t>(mesh.triangleIndexCount) * sizeof(uint32_t)));
        }
        glBindVertexArray(0);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LESS);
        glDisable(GL_BLEND);
    }
}

void Renderer::drawGrid(const Model& model, const glm::mat4& viewProj) {
    // Pick a power-of-ten cell size so the grid always covers the model.
    const float radius = std::max(model.radius(), 1e-4f);
    const float cell = std::pow(10.0f, std::floor(std::log10(radius)));
    const glm::vec3 c = model.center();
    glm::mat4 gridModel = glm::translate(glm::mat4(1.0f), glm::vec3(c.x, model.boundsMin().y, c.z));
    gridModel = glm::scale(gridModel, glm::vec3(cell));
    const glm::mat4 mvp = viewProj * gridModel;

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glUseProgram(gridProgram_);
    glUniformMatrix4fv(uGridMvp_, 1, GL_FALSE, glm::value_ptr(mvp));
    glUniform4f(uGridColor_, 0.45f, 0.48f, 0.55f, 0.6f);
    glUniform1f(uGridExtent_, static_cast<float>(kGridHalfCells));
    glBindVertexArray(gridVao_);
    glDrawArrays(GL_LINES, 0, gridVertexCount_);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}
