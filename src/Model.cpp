#include "Model.h"
#include "Localization.h"
#include "PathUtf8.h"
#include "TextureLoader.h"

#include <assimp/GltfMaterial.h>
#include <assimp/Importer.hpp>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <unordered_map>

namespace fs = std::filesystem;

std::string texSlotName(int slot) {
    static const char* keys[SlotCount] = {"app.slot.baseColor", "app.slot.metallic",
                                          "app.slot.roughness", "app.slot.normal",
                                          "app.slot.occlusion", "app.slot.emissive",
                                          "app.slot.opacity"};
    return slot >= 0 && slot < SlotCount ? fbxp::tr(keys[slot]) : fbxp::tr("app.slot.unknown");
}

const std::vector<std::string>& supportedModelExtensions() {
    static const std::vector<std::string> list = [] {
        std::vector<std::string> out;
        std::string all;
        Assimp::Importer().GetExtensionList(all); // "*.fbx;*.obj;..."
        size_t start = 0;
        while (start < all.size()) {
            size_t end = all.find(';', start);
            if (end == std::string::npos) end = all.size();
            std::string ext = all.substr(start, end - start);
            if (ext.rfind("*.", 0) == 0) ext = ext.substr(2);
            if (!ext.empty()) out.push_back(ext);
            start = end + 1;
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }();
    return list;
}

namespace {

struct Vertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec4 tangent; // xyz + handedness
    glm::vec2 uv0;
    glm::vec2 uv1;
    uint32_t color;    // RGBA8
};
static_assert(sizeof(Vertex) == 60, "Vertex must be tightly packed (hashed as raw bytes)");

glm::mat4 toGlm(const aiMatrix4x4& m) { return glm::transpose(glm::make_mat4(&m.a1)); }

std::string toLower(std::string s) {
    for (char& c : s) c = static_cast<char>((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
    return s;
}

std::string extLower(const fs::path& p) {
    std::string e = toLower(fbxp::pathToUtf8(p.extension()));
    return e.empty() ? e : e.substr(1);
}

uint64_t hashWords(const void* data, size_t bytes) {
    const uint32_t* w = static_cast<const uint32_t*>(data);
    uint64_t h = 0x9E3779B97F4A7C15ull;
    for (size_t i = 0; i < bytes / 4; ++i) {
        h ^= w[i];
        h *= 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
    }
    return h;
}

size_t tableSizeFor(size_t n) {
    size_t s = 16;
    while (s < n * 2) s <<= 1;
    return s;
}

// Open-addressing set of 64-bit keys (edge pairs).
class EdgeSet {
public:
    explicit EdgeSet(size_t expected) : table_(tableSizeFor(expected), kEmpty) {}
    bool insert(uint64_t key) {
        size_t mask = table_.size() - 1;
        size_t i = static_cast<size_t>(hashWords(&key, 8)) & mask;
        while (table_[i] != kEmpty) {
            if (table_[i] == key) return false;
            i = (i + 1) & mask;
        }
        table_[i] = key;
        return true;
    }

private:
    static constexpr uint64_t kEmpty = ~0ull;
    std::vector<uint64_t> table_;
};

// ---------------------------------------------------------------------------
// Texture file resolution. FBX/OBJ files often reference absolute paths from
// the author's machine or textures that were moved/renamed.
// ---------------------------------------------------------------------------
bool isImageExt(const std::string& e) {
    static const std::set<std::string> exts = {"png", "jpg",  "jpeg", "tga", "bmp", "psd", "gif", "hdr", "dds",
                                               "tif", "tiff", "webp", "jxr", "wdp", "hdp", "heic", "heif", "ico",
                                               "pic", "pnm", "ppm", "pgm", "exr", "ktx", "ktx2"};
    return exts.count(e) != 0;
}

int extPriority(const std::string& e) {
    static const char* order[] = {"png", "tga", "jpg", "jpeg", "dds", "tif", "tiff", "bmp", "psd", "webp"};
    for (int i = 0; i < 10; ++i)
        if (e == order[i]) return i;
    return 100;
}

std::string percentDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out.push_back(static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16)));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

class TextureResolver {
public:
    explicit TextureResolver(fs::path modelDir) : modelDir_(std::move(modelDir)) {}

    fs::path resolve(const std::string& reference, bool& substituted) {
        substituted = false;
        fs::path found = resolveExact(reference);
        if (found.empty() && reference.find('%') != std::string::npos) found = resolveExact(percentDecode(reference));
        if (!found.empty()) return found;

        // Same name, different extension (e.g. .tga referenced, .png shipped).
        buildIndex();
        fs::path ref = fs::u8path(reference);
        auto it = byStem_.find(toLower(fbxp::pathToUtf8(ref.stem())));
        if (it == byStem_.end()) return {};
        const std::vector<fs::path>& options = it->second;
        auto best = std::min_element(options.begin(), options.end(), [](const fs::path& a, const fs::path& b) {
            return extPriority(extLower(a)) < extPriority(extLower(b));
        });
        substituted = true;
        return *best;
    }

private:
    static bool isFile(const fs::path& p) {
        std::error_code ec;
        return fs::is_regular_file(p, ec);
    }

    fs::path resolveExact(const std::string& reference) {
        std::string cleaned = reference;
#ifndef _WIN32
        std::replace(cleaned.begin(), cleaned.end(), '\\', '/');
#endif
        fs::path ref = fs::u8path(cleaned);
        if (ref.is_absolute() && isFile(ref)) return ref;
        if (ref.is_relative() && isFile(modelDir_ / ref)) return modelDir_ / ref;
        if (ref.has_filename() && isFile(modelDir_ / ref.filename())) return modelDir_ / ref.filename();

        // Search the folders around the model by file name.
        buildIndex();
        auto it = byName_.find(toLower(fbxp::pathToUtf8(ref.filename())));
        return it != byName_.end() ? it->second : fs::path();
    }

    void buildIndex() {
        if (indexed_) return;
        indexed_ = true;
        scan(modelDir_, 4);
        if (modelDir_.has_parent_path() && modelDir_.parent_path() != modelDir_) scan(modelDir_.parent_path(), 3);
    }

    void scan(const fs::path& root, int maxDepth) {
        std::error_code ec;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        size_t visited = 0;
        for (; !ec && it != end && visited < 20000; it.increment(ec), ++visited) {
            if (it.depth() >= maxDepth) it.disable_recursion_pending();
            std::error_code ec2;
            if (!it->is_regular_file(ec2)) continue;
            const fs::path& p = it->path();
            if (!isImageExt(extLower(p))) continue;
            byName_.emplace(toLower(fbxp::pathToUtf8(p.filename())), p); // first (closest) wins
            byStem_[toLower(fbxp::pathToUtf8(p.stem()))].push_back(p);
        }
    }

    fs::path modelDir_;
    bool indexed_ = false;
    std::unordered_map<std::string, fs::path> byName_;
    std::unordered_map<std::string, std::vector<fs::path>> byStem_;
};

GLenum toGlWrap(aiTextureMapMode m) {
    switch (m) {
    case aiTextureMapMode_Clamp:
    case aiTextureMapMode_Decal: return GL_CLAMP_TO_EDGE;
    case aiTextureMapMode_Mirror: return GL_MIRRORED_REPEAT;
    default: return GL_REPEAT;
    }
}

struct TexRef {
    std::string path;
    int uv = 0;
    glm::vec2 scale{1.0f}, offset{0.0f};
    GLenum wrapS = GL_REPEAT, wrapT = GL_REPEAT;
};

bool findTexture(const aiMaterial* mat, std::initializer_list<aiTextureType> types, TexRef& out,
                 aiTextureType* foundType = nullptr) {
    for (aiTextureType type : types) {
        if (mat->GetTextureCount(type) == 0) continue;
        aiString path;
        unsigned uv = 0;
        aiTextureMapMode modes[3] = {aiTextureMapMode_Wrap, aiTextureMapMode_Wrap, aiTextureMapMode_Wrap};
        if (mat->GetTexture(type, 0, &path, nullptr, &uv, nullptr, nullptr, modes) != AI_SUCCESS) continue;
        if (path.length == 0) continue;
        out.path = path.C_Str();
        out.uv = uv <= 1 ? static_cast<int>(uv) : 0;
        out.wrapS = toGlWrap(modes[0]);
        out.wrapT = toGlWrap(modes[1]);
        aiUVTransform xf;
        if (mat->Get(AI_MATKEY_UVTRANSFORM(type, 0), xf) == AI_SUCCESS) {
            out.scale = {xf.mScaling.x, xf.mScaling.y};
            out.offset = {xf.mTranslation.x, xf.mTranslation.y};
        }
        if (foundType) *foundType = type;
        return true;
    }
    return false;
}

struct TextureSource {
    std::string reference;
    fs::path file;
    const aiTexture* embedded = nullptr;
    bool found = false;
    bool substituted = false;
    GLenum wrapS = GL_REPEAT, wrapT = GL_REPEAT;
    int job = -1;
};

struct SlotRequest {
    unsigned material;
    int slot;
    int source;
    bool srgb;
};

struct SourceMeshInfo {
    PolyStats counts;
    std::vector<uint32_t> edges; // pairs of vertex indices from the original polygons
    unsigned numVertices = 0;
};

uint32_t packColor(const aiColor4D& c) {
    auto u8 = [](float f) { return static_cast<uint32_t>(std::clamp(f, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return u8(c.r) | u8(c.g) << 8 | u8(c.b) << 16 | u8(c.a) << 24;
}

bool debugDumpEnabled() {
#ifdef _MSC_VER
    char* value = nullptr;
    size_t len = 0;
    const bool on = _dupenv_s(&value, &len, "FBXPREVIEW_DEBUG") == 0 && value != nullptr;
    std::free(value);
    return on;
#else
    return std::getenv("FBXPREVIEW_DEBUG") != nullptr;
#endif
}

bool looksLikeNormalMap(const DecodedImage& img, const std::string& reference) {
    if (img.channels == 2) return true;
    const glm::vec3 a = img.averageColor;
    if (a.b > 0.7f && std::abs(a.r - 0.5f) < 0.15f && std::abs(a.g - 0.5f) < 0.15f) return true;
    const std::string name = toLower(fbxp::pathToUtf8(fs::u8path(reference).filename()));
    return name.find("norm") != std::string::npos || name.find("nrm") != std::string::npos;
}

} // namespace

bool Model::load(const std::string& pathUtf8, std::string& error) {
    release();
    const auto t0 = std::chrono::steady_clock::now();
    const fs::path modelPath = fs::u8path(pathUtf8);
    const std::string ext = extLower(modelPath);
    const bool isGltf = ext == "gltf" || ext == "glb";

    Assimp::Importer importer;
    importer.SetPropertyBool(AI_CONFIG_IMPORT_FBX_PRESERVE_PIVOTS, false);

    // Pass 1: raw import, polygons untouched -> true tri/quad/n-gon counts.
    const aiScene* scene = importer.ReadFile(pathUtf8, 0);
    if (!scene || !scene->mRootNode) {
        error = importer.GetErrorString();
        if (error.empty()) error = fbxp::tr("app.error.unknownImport");
        return false;
    }
    if (scene->mNumMeshes == 0) {
        error = fbxp::tr("app.error.noMeshGeometry");
        return false;
    }

    std::vector<SourceMeshInfo> sourceInfo(scene->mNumMeshes);
    for (unsigned m = 0; m < scene->mNumMeshes; ++m) {
        const aiMesh* mesh = scene->mMeshes[m];
        SourceMeshInfo& si = sourceInfo[m];
        si.numVertices = mesh->mNumVertices;
        if (mesh->mNumFaces == 0) si.counts.linesPoints += mesh->mNumVertices; // bare point cloud
        for (unsigned f = 0; f < mesh->mNumFaces; ++f) {
            const aiFace& face = mesh->mFaces[f];
            const unsigned n = face.mNumIndices;
            if (n < 3) { ++si.counts.linesPoints; continue; }
            if (n == 3) ++si.counts.triangles;
            else if (n == 4) ++si.counts.quads;
            else ++si.counts.ngons;
            for (unsigned k = 0; k < n; ++k) {
                si.edges.push_back(face.mIndices[k]);
                si.edges.push_back(face.mIndices[(k + 1) % n]);
            }
        }
    }

    // Pass 2: triangulate + normals/tangents. These steps keep vertex indices
    // stable, so the polygon edges gathered above stay valid.
    scene = importer.ApplyPostProcessing(aiProcess_Triangulate | aiProcess_GenSmoothNormals | aiProcess_CalcTangentSpace);
    if (!scene) {
        error = importer.GetErrorString();
        return false;
    }

    info_ = {};
    info_.fileName = fbxp::pathToUtf8(modelPath.filename());
    info_.format = toLower(ext);
    for (char& c : info_.format) c = static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    std::error_code ec;
    info_.fileSize = fs::file_size(modelPath, ec);

    // ---------------------------------------------------------------- Materials
    const fs::path modelDir = modelPath.parent_path();
    TextureResolver resolver(modelDir);
    std::vector<TextureSource> sources;
    std::unordered_map<std::string, int> sourceIndex;
    std::vector<SlotRequest> requests;

    auto requestTexture = [&](unsigned matIndex, int slot, const TexRef& ref, bool srgb) {
        Material& M = materials_[matIndex];
        M.report[slot].reference = ref.path;
        M.tex[slot].uvIndex = ref.uv;
        M.tex[slot].uvScale = ref.scale;
        M.tex[slot].uvOffset = ref.offset;

        std::string key;
        const aiTexture* embedded = scene->GetEmbeddedTexture(ref.path.c_str());
        fs::path file;
        bool substituted = false;
        if (embedded) {
            key = "embedded:" + std::to_string(reinterpret_cast<uintptr_t>(embedded));
        } else {
            file = resolver.resolve(ref.path, substituted);
            key = file.empty() ? "missing:" + ref.path : "file:" + toLower(fbxp::pathToUtf8(file.lexically_normal()));
        }
        auto it = sourceIndex.find(key);
        int src;
        if (it == sourceIndex.end()) {
            TextureSource s;
            s.reference = ref.path;
            s.embedded = embedded;
            s.file = file;
            s.found = embedded || !file.empty();
            s.substituted = substituted;
            s.wrapS = ref.wrapS;
            s.wrapT = ref.wrapT;
            src = static_cast<int>(sources.size());
            sources.push_back(std::move(s));
            sourceIndex.emplace(key, src);
        } else {
            src = it->second;
        }
        requests.push_back({matIndex, slot, src, srgb});
    };

    materials_.resize(std::max(scene->mNumMaterials, 1u));
    std::vector<bool> heightAsNormal(materials_.size(), false);
    std::vector<bool> roughFromShininess(materials_.size(), false);
    std::vector<bool> glossiness(materials_.size(), false);
    std::vector<bool> hasMetalFactorFlags(materials_.size(), false);

    for (unsigned i = 0; i < scene->mNumMaterials; ++i) {
        const aiMaterial* src = scene->mMaterials[i];
        Material& M = materials_[i];
        M.useBaseTextureAlpha = isGltf; // FBX/OBJ: only when opacity is wired to the base texture

        aiString name;
        M.name = src->Get(AI_MATKEY_NAME, name) == AI_SUCCESS && name.length ? name.C_Str() : "material " + std::to_string(i);

        int shadingModel = 0;
        M.unlit = src->Get(AI_MATKEY_SHADING_MODEL, shadingModel) == AI_SUCCESS && shadingModel == aiShadingMode_Unlit;

        aiColor4D color;
        if (src->Get(AI_MATKEY_BASE_COLOR, color) == AI_SUCCESS)
            M.baseColor = {color.r, color.g, color.b, isGltf ? color.a : 1.0f};
        else if (src->Get(AI_MATKEY_COLOR_DIFFUSE, color) == AI_SUCCESS)
            M.baseColor = {color.r, color.g, color.b, 1.0f};

        float value = 0.0f;
        if (!isGltf && src->Get(AI_MATKEY_OPACITY, value) == AI_SUCCESS) {
            if (value > 0.001f) M.baseColor.a = std::min(value, 1.0f);
            else M.report[SlotOpacity].note = fbxp::tr("app.note.opacityIgnored");
        }

        const bool hasMetalFactor = src->Get(AI_MATKEY_METALLIC_FACTOR, value) == AI_SUCCESS;
        M.metallic = hasMetalFactor ? value : 0.0f;
        if (src->Get(AI_MATKEY_ROUGHNESS_FACTOR, value) == AI_SUCCESS) M.roughness = value;
        else if (src->Get(AI_MATKEY_GLOSSINESS_FACTOR, value) == AI_SUCCESS) M.roughness = 1.0f - value;
        else if (src->Get(AI_MATKEY_SHININESS, value) == AI_SUCCESS) M.roughness = 1.0f - std::sqrt(std::max(value, 0.0f)) / 10.0f;
        M.roughness = std::clamp(M.roughness, 0.0f, 1.0f);
        M.metallic = std::clamp(M.metallic, 0.0f, 1.0f);

        if (src->Get(AI_MATKEY_COLOR_EMISSIVE, color) == AI_SUCCESS) M.emissive = {color.r, color.g, color.b};
        if (src->Get(AI_MATKEY_EMISSIVE_INTENSITY, value) == AI_SUCCESS) M.emissive *= value;

        int twoSided = 0;
        if (src->Get(AI_MATKEY_TWOSIDED, twoSided) == AI_SUCCESS) M.doubleSided = twoSided != 0;

        if (isGltf) {
            aiString mode;
            if (src->Get(AI_MATKEY_GLTF_ALPHAMODE, mode) == AI_SUCCESS) {
                const std::string m = mode.C_Str();
                M.alphaMode = m == "MASK" ? AlphaMode::Mask : m == "BLEND" ? AlphaMode::Blend : AlphaMode::Opaque;
            }
            if (src->Get(AI_MATKEY_GLTF_ALPHACUTOFF, value) == AI_SUCCESS) M.alphaCutoff = value;
            if (src->Get("$tex.scale", aiTextureType_NORMALS, 0, value) == AI_SUCCESS) M.normalScale = value;
            if (src->Get("$tex.strength", aiTextureType_LIGHTMAP, 0, value) == AI_SUCCESS) M.occlusionStrength = value;
        }

        // --- Texture slots
        TexRef ref;
        aiTextureType foundType = aiTextureType_NONE;
        std::string basePath;
        if (findTexture(src, {aiTextureType_BASE_COLOR, aiTextureType_DIFFUSE}, ref)) {
            basePath = ref.path;
            requestTexture(i, SlotBaseColor, ref, true);
        }
        if (findTexture(src, {aiTextureType_METALNESS}, ref)) requestTexture(i, SlotMetallic, ref, false);
        hasMetalFactorFlags[i] = hasMetalFactor;
        if (findTexture(src, {aiTextureType_DIFFUSE_ROUGHNESS, aiTextureType_SHININESS}, ref, &foundType)) {
            requestTexture(i, SlotRoughness, ref, false);
            if (foundType == aiTextureType_SHININESS) {
                roughFromShininess[i] = true;
                int useGloss = 0;
                glossiness[i] = src->Get("$raw.3dsMax|main|useGlossiness", aiTextureType_NONE, 0, useGloss) == AI_SUCCESS &&
                                useGloss == 1;
            }
        }
        if (findTexture(src, {aiTextureType_NORMALS, aiTextureType_NORMAL_CAMERA, aiTextureType_HEIGHT}, ref, &foundType)) {
            heightAsNormal[i] = foundType == aiTextureType_HEIGHT;
            requestTexture(i, SlotNormal, ref, false);
        }
        if (findTexture(src, {aiTextureType_AMBIENT_OCCLUSION, aiTextureType_LIGHTMAP}, ref))
            requestTexture(i, SlotOcclusion, ref, false);
        if (findTexture(src, {aiTextureType_EMISSIVE, aiTextureType_EMISSION_COLOR}, ref))
            requestTexture(i, SlotEmissive, ref, true);
        if (findTexture(src, {aiTextureType_OPACITY}, ref)) {
            if (!basePath.empty() && ref.path == basePath) {
                M.report[SlotOpacity].reference = ref.path;
                M.report[SlotOpacity].note = fbxp::tr("app.note.usesBaseAlpha");
                M.report[SlotOpacity].resolved = fbxp::tr("app.note.baseColor");
                M.useBaseTextureAlpha = true; // alpha mode refined after decoding
            } else {
                requestTexture(i, SlotOpacity, ref, false);
            }
        }

        if (M.unlit) M.shading = fbxp::tr("app.material.unlit");
        else if (hasMetalFactor || M.report[SlotMetallic].reference.size() || isGltf)
            M.shading = fbxp::tr("app.material.pbr");
        else M.shading = fbxp::tr("app.material.phong");
        M.useVertexColor = isGltf || ext == "ply" || ext == "off" || ext == "obj";
    }

    // Decode every texture in parallel, then upload on this thread.
    std::vector<DecodeJob> jobs;
    for (TextureSource& s : sources) {
        if (!s.found) continue;
        DecodeJob job;
        if (s.embedded) {
            if (s.embedded->mHeight == 0) {
                job.memory = reinterpret_cast<const unsigned char*>(s.embedded->pcData);
                job.memorySize = s.embedded->mWidth;
            }
        } else {
            job.file = s.file;
        }
        s.job = static_cast<int>(jobs.size());
        jobs.push_back(std::move(job));
    }
    decodeParallel(jobs);

    // Raw (uncompressed) embedded textures: BGRA texels.
    for (TextureSource& s : sources) {
        if (s.job < 0 || !s.embedded || s.embedded->mHeight == 0) continue;
        DecodedImage& img = jobs[s.job].result;
        img = {};
        img.width = static_cast<int>(s.embedded->mWidth);
        img.height = static_cast<int>(s.embedded->mHeight);
        img.rgba.resize(size_t(img.width) * img.height * 4);
        for (size_t p = 0; p < size_t(img.width) * img.height; ++p) {
            const aiTexel& t = s.embedded->pcData[p];
            img.rgba[p * 4 + 0] = t.r; img.rgba[p * 4 + 1] = t.g; img.rgba[p * 4 + 2] = t.b; img.rgba[p * 4 + 3] = t.a;
        }
        img.format = "raw";
        img.ok = true;
    }

    std::map<std::pair<int, bool>, GLuint> uploaded;
    std::set<std::string> missing;
    for (size_t r = 0; r < requests.size(); ++r) {
        const SlotRequest& req = requests[r];
        const TextureSource& s = sources[req.source];
        Material& M = materials_[req.material];
        TextureReport& rep = M.report[req.slot];
        TextureBinding& bind = M.tex[req.slot];

        if (!s.found) {
            rep.missing = true;
            rep.note = fbxp::tr("app.note.fileNotFound");
            missing.insert(s.reference);
            continue;
        }
        const DecodedImage& img = jobs[s.job].result;
        rep.resolved = s.embedded ? fbxp::tr("app.note.embedded") : fbxp::pathToUtf8(s.file);
        rep.substituted = s.substituted;
        if (!img.ok) {
            rep.missing = true;
            rep.note = img.error;
            missing.insert(s.reference);
            continue;
        }
        rep.format = img.format;
        rep.width = img.width;
        rep.height = img.height;

        if (req.slot == SlotNormal && heightAsNormal[req.material] && !looksLikeNormalMap(img, s.reference)) {
            rep.note = fbxp::tr("app.note.heightBump");
            continue;
        }

        auto key = std::make_pair(req.source, req.srgb);
        auto it = uploaded.find(key);
        if (it == uploaded.end()) {
            GLuint tex = uploadImage(img, req.srgb, s.wrapS, s.wrapT);
            if (tex) textures_.push_back(tex);
            it = uploaded.emplace(key, tex).first;
        }
        bind.texture = it->second;

        switch (req.slot) {
        case SlotNormal: M.normalTwoChannel = img.channels == 2; break;
        case SlotOcclusion: bind.channel = 0; break;
        case SlotOpacity: bind.channel = img.alpha != AlphaUsage::None ? 3 : 0; break;
        case SlotRoughness:
            if (glossiness[req.material]) { bind.invert = true; rep.note = "glossiness (inverted)"; }
            else if (roughFromShininess[req.material]) rep.note = "from shininess slot";
            break;
        default: break;
        }
        if (req.slot == SlotBaseColor && !isGltf && M.report[SlotOpacity].resolved == "(base color)")
            M.alphaMode = img.alpha == AlphaUsage::Blend  ? AlphaMode::Blend
                          : img.alpha == AlphaUsage::Mask ? AlphaMode::Mask
                                                          : AlphaMode::Opaque;
        if (req.slot == SlotOpacity && !isGltf)
            M.alphaMode = img.alpha == AlphaUsage::Mask ? AlphaMode::Mask : AlphaMode::Blend;
    }

    for (size_t i = 0; i < materials_.size(); ++i) {
        Material& M = materials_[i];
        // FBX/OBJ semantics: a texture that actually loaded replaces the color/factor.
        // (glTF multiplies factor x texture, so its factors are kept as-is.)
        if (!isGltf) {
            if (M.tex[SlotBaseColor].texture) M.baseColor = glm::vec4(1.0f, 1.0f, 1.0f, M.baseColor.a);
            if (M.tex[SlotMetallic].texture && !hasMetalFactorFlags[i]) M.metallic = 1.0f;
            if (M.tex[SlotRoughness].texture) M.roughness = 1.0f;
            if (M.tex[SlotEmissive].texture && M.emissive == glm::vec3(0.0f)) M.emissive = glm::vec3(1.0f);
        }

        // Packed metal/roughness (glTF convention, ORM maps): metal = B, rough = G.
        TextureBinding& metal = M.tex[SlotMetallic];
        TextureBinding& rough = M.tex[SlotRoughness];
        const bool packed = metal.texture && metal.texture == rough.texture;
        if (packed || (isGltf && metal.texture)) metal.channel = 2;
        if (packed || (isGltf && rough.texture)) rough.channel = 1;
        if (!isGltf && M.alphaMode == AlphaMode::Opaque && M.baseColor.a < 0.999f) M.alphaMode = AlphaMode::Blend;
    }
    info_.textures = textures_.size();
    info_.missingTextures = missing.size();

    if (debugDumpEnabled()) { // developer aid: FBXPREVIEW_DEBUG=1 dumps the resolved materials
        for (const Material& M : materials_) {
            std::printf("[material] %s | %s | base %.2f %.2f %.2f %.2f | metal %.2f rough %.2f | emissive %.2f %.2f %.2f | alpha %d\n",
                        M.name.c_str(), M.shading.c_str(), M.baseColor.r, M.baseColor.g, M.baseColor.b, M.baseColor.a,
                        M.metallic, M.roughness, M.emissive.r, M.emissive.g, M.emissive.b, static_cast<int>(M.alphaMode));
            for (int s = 0; s < SlotCount; ++s)
                if (!M.report[s].reference.empty())
                    std::printf("    %-10s %s -> %s %s\n", texSlotName(s).c_str(), M.report[s].reference.c_str(),
                                M.tex[s].texture ? "OK" : "not bound", M.report[s].note.c_str());
        }
    }

    // ------------------------------------------------------------------- Meshes
    std::vector<int> meshRemap(scene->mNumMeshes, -1);
    for (unsigned m = 0; m < scene->mNumMeshes; ++m) {
        const aiMesh* src = scene->mMeshes[m];
        SourceMeshInfo& si = sourceInfo[m];
        info_.totals.linesPoints += si.counts.linesPoints;
        const unsigned nv = src->mNumVertices;
        if (nv == 0 || si.counts.polygons() == 0) continue;
        const bool edgesValid = nv == si.numVertices;

        // Unique positions (DCC vertex count + edge identity across UV/normal seams).
        std::vector<uint32_t> posId(nv);
        uint32_t uniquePositions = 0;
        {
            const size_t size = tableSizeFor(nv);
            std::vector<uint32_t> table(size, UINT32_MAX);
            for (unsigned v = 0; v < nv; ++v) {
                const aiVector3D& p = src->mVertices[v];
                size_t slot = static_cast<size_t>(hashWords(&p, sizeof(float) * 3)) & (size - 1);
                for (;;) {
                    uint32_t rep = table[slot];
                    if (rep == UINT32_MAX) { table[slot] = v; posId[v] = uniquePositions++; break; }
                    if (!std::memcmp(&src->mVertices[rep], &p, sizeof(float) * 3)) { posId[v] = posId[rep]; break; }
                    slot = (slot + 1) & (size - 1);
                }
            }
        }

        // Build + deduplicate GPU vertices.
        std::vector<Vertex> vertices;
        vertices.reserve(nv);
        std::vector<uint32_t> remap(nv);
        {
            const size_t size = tableSizeFor(nv);
            std::vector<uint32_t> table(size, UINT32_MAX);
            const bool hasN = src->HasNormals(), hasT = src->HasTangentsAndBitangents();
            const bool hasUV0 = src->HasTextureCoords(0), hasUV1 = src->HasTextureCoords(1), hasC = src->HasVertexColors(0);
            for (unsigned v = 0; v < nv; ++v) {
                Vertex vx;
                std::memset(&vx, 0, sizeof(vx));
                vx.position = {src->mVertices[v].x, src->mVertices[v].y, src->mVertices[v].z};
                vx.normal = hasN ? glm::vec3(src->mNormals[v].x, src->mNormals[v].y, src->mNormals[v].z) : glm::vec3(0, 1, 0);
                if (hasT) {
                    glm::vec3 t(src->mTangents[v].x, src->mTangents[v].y, src->mTangents[v].z);
                    glm::vec3 b(src->mBitangents[v].x, src->mBitangents[v].y, src->mBitangents[v].z);
                    float w = glm::dot(glm::cross(vx.normal, t), b) < 0.0f ? -1.0f : 1.0f;
                    if (!std::isfinite(t.x) || !std::isfinite(t.y) || !std::isfinite(t.z)) t = glm::vec3(0.0f);
                    vx.tangent = glm::vec4(t, w);
                }
                if (hasUV0) vx.uv0 = {src->mTextureCoords[0][v].x, src->mTextureCoords[0][v].y};
                if (hasUV1) vx.uv1 = {src->mTextureCoords[1][v].x, src->mTextureCoords[1][v].y};
                vx.color = hasC ? packColor(src->mColors[0][v]) : 0xFFFFFFFFu;

                size_t slot = static_cast<size_t>(hashWords(&vx, sizeof(Vertex))) & (size - 1);
                for (;;) {
                    uint32_t idx = table[slot];
                    if (idx == UINT32_MAX) {
                        table[slot] = remap[v] = static_cast<uint32_t>(vertices.size());
                        vertices.push_back(vx);
                        break;
                    }
                    if (!std::memcmp(&vertices[idx], &vx, sizeof(Vertex))) { remap[v] = idx; break; }
                    slot = (slot + 1) & (size - 1);
                }
            }
        }

        std::vector<uint32_t> indices;
        indices.reserve(static_cast<size_t>(src->mNumFaces) * 3);
        for (unsigned f = 0; f < src->mNumFaces; ++f) {
            const aiFace& face = src->mFaces[f];
            if (face.mNumIndices != 3) continue;
            for (int k = 0; k < 3; ++k) indices.push_back(remap[face.mIndices[k]]);
        }
        if (indices.empty()) continue;
        const size_t triangleIndexCount = indices.size();

        // Wireframe edges: real polygon edges (quads show as quads), deduplicated.
        {
            std::vector<uint32_t> fallback;
            const std::vector<uint32_t>* pairs = &si.edges;
            if (!edgesValid) {
                for (unsigned f = 0; f < src->mNumFaces; ++f) {
                    const aiFace& face = src->mFaces[f];
                    if (face.mNumIndices != 3) continue;
                    for (int k = 0; k < 3; ++k) {
                        fallback.push_back(face.mIndices[k]);
                        fallback.push_back(face.mIndices[(k + 1) % 3]);
                    }
                }
                pairs = &fallback;
            }
            EdgeSet seen(pairs->size() / 2);
            for (size_t e = 0; e + 1 < pairs->size(); e += 2) {
                uint32_t a = (*pairs)[e], b = (*pairs)[e + 1];
                if (a >= nv || b >= nv) continue;
                uint32_t pa = posId[a], pb = posId[b];
                if (pa == pb) continue;
                uint64_t key = (uint64_t(std::min(pa, pb)) << 32) | std::max(pa, pb);
                if (!seen.insert(key)) continue;
                indices.push_back(remap[a]);
                indices.push_back(remap[b]);
            }
        }

        GpuMesh gpu;
        gpu.name = src->mName.length ? src->mName.C_Str() : "mesh " + std::to_string(m);
        gpu.triangleIndexCount = static_cast<GLsizei>(triangleIndexCount);
        gpu.edgeIndexCount = static_cast<GLsizei>(indices.size() - triangleIndexCount);
        gpu.materialIndex = src->mMaterialIndex < materials_.size() ? src->mMaterialIndex : 0;
        gpu.hasNormals = src->HasNormals();
        gpu.hasTangents = src->HasTangentsAndBitangents();
        gpu.hasUV0 = src->HasTextureCoords(0);
        gpu.hasUV1 = src->HasTextureCoords(1);
        gpu.hasColors = src->HasVertexColors(0);
        gpu.stats = si.counts;
        gpu.stats.renderTriangles = triangleIndexCount / 3;
        gpu.stats.vertices = uniquePositions;
        gpu.stats.edges = static_cast<size_t>(gpu.edgeIndexCount) / 2;
        gpu.stats.gpuVertices = vertices.size();
        gpu.stats.linesPoints = 0;

        gpu.localMin = glm::vec3(std::numeric_limits<float>::max());
        gpu.localMax = glm::vec3(-std::numeric_limits<float>::max());
        for (const Vertex& v : vertices) {
            gpu.localMin = glm::min(gpu.localMin, v.position);
            gpu.localMax = glm::max(gpu.localMax, v.position);
        }

        glGenVertexArrays(1, &gpu.vao);
        glGenBuffers(1, &gpu.vbo);
        glGenBuffers(1, &gpu.ebo);
        glBindVertexArray(gpu.vao);
        glBindBuffer(GL_ARRAY_BUFFER, gpu.vbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(Vertex)), vertices.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gpu.ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(uint32_t)), indices.data(), GL_STATIC_DRAW);
        auto attrib = [](GLuint loc, GLint n, GLenum type, GLboolean norm, size_t offset) {
            glEnableVertexAttribArray(loc);
            glVertexAttribPointer(loc, n, type, norm, sizeof(Vertex), reinterpret_cast<void*>(offset));
        };
        attrib(0, 3, GL_FLOAT, GL_FALSE, offsetof(Vertex, position));
        attrib(1, 3, GL_FLOAT, GL_FALSE, offsetof(Vertex, normal));
        attrib(2, 4, GL_FLOAT, GL_FALSE, offsetof(Vertex, tangent));
        attrib(3, 2, GL_FLOAT, GL_FALSE, offsetof(Vertex, uv0));
        attrib(4, 2, GL_FLOAT, GL_FALSE, offsetof(Vertex, uv1));
        attrib(5, 4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(Vertex, color));
        glBindVertexArray(0);

        meshRemap[m] = static_cast<int>(meshes_.size());
        meshes_.push_back(std::move(gpu));
        std::vector<uint32_t>().swap(si.edges); // free early
    }

    // ------------------------------------------------- Scene graph -> instances
    struct Walker {
        const std::vector<int>& remap;
        const std::vector<GpuMesh>& meshes;
        std::vector<MeshInstance>& out;
        void walk(const aiNode* node, const glm::mat4& parent) {
            const glm::mat4 world = parent * toGlm(node->mTransformation);
            for (unsigned i = 0; i < node->mNumMeshes; ++i) {
                int idx = remap[node->mMeshes[i]];
                if (idx < 0) continue;
                MeshInstance inst;
                inst.meshIndex = static_cast<unsigned>(idx);
                inst.nodeName = node->mName.length ? node->mName.C_Str() : meshes[idx].name;
                inst.world = world;
                inst.normalMatrix = glm::transpose(glm::inverse(glm::mat3(world)));
                out.push_back(std::move(inst));
            }
            for (unsigned c = 0; c < node->mNumChildren; ++c) walk(node->mChildren[c], world);
        }
    };
    Walker{meshRemap, meshes_, instances_}.walk(scene->mRootNode, glm::mat4(1.0f));

    if (instances_.empty()) {
        error = info_.totals.linesPoints ? fbxp::tr("app.error.pointsLines")
                                         : fbxp::tr("app.error.noPolygons");
        release();
        return false;
    }

    // ------------------------------------------------------- Bounds & totals
    boundsMin_ = glm::vec3(std::numeric_limits<float>::max());
    boundsMax_ = glm::vec3(-std::numeric_limits<float>::max());
    for (const MeshInstance& inst : instances_) {
        const GpuMesh& mesh = meshes_[inst.meshIndex];
        for (int corner = 0; corner < 8; ++corner) {
            glm::vec3 p((corner & 1) ? mesh.localMax.x : mesh.localMin.x, (corner & 2) ? mesh.localMax.y : mesh.localMin.y,
                        (corner & 4) ? mesh.localMax.z : mesh.localMin.z);
            glm::vec3 w = glm::vec3(inst.world * glm::vec4(p, 1.0f));
            boundsMin_ = glm::min(boundsMin_, w);
            boundsMax_ = glm::max(boundsMax_, w);
        }
        info_.totals.add(mesh.stats);
    }

    if (isGltf) {
        info_.unitToMeters = 1.0f;
    } else if (ext == "fbx" && scene->mMetaData) {
        float f = 0.0f;
        double d = 0.0;
        if (scene->mMetaData->Get("UnitScaleFactor", f) && f > 0.0f) info_.unitToMeters = f / 100.0f;
        else if (scene->mMetaData->Get("UnitScaleFactor", d) && d > 0.0) info_.unitToMeters = static_cast<float>(d / 100.0);
    }

    if (info_.totals.linesPoints)
        info_.warnings.push_back(std::to_string(info_.totals.linesPoints) + " line/point primitives not displayed");
    if (info_.missingTextures)
        info_.warnings.push_back(std::to_string(info_.missingTextures) + " texture(s) missing or unreadable");

    info_.loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

void Model::release() {
    for (GpuMesh& m : meshes_) {
        glDeleteBuffers(1, &m.vbo);
        glDeleteBuffers(1, &m.ebo);
        glDeleteVertexArrays(1, &m.vao);
    }
    if (!textures_.empty()) glDeleteTextures(static_cast<GLsizei>(textures_.size()), textures_.data());
    meshes_.clear();
    instances_.clear();
    materials_.clear();
    textures_.clear();
    info_ = {};
    boundsMin_ = glm::vec3(-1.0f);
    boundsMax_ = glm::vec3(1.0f);
}
