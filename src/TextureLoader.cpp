#include "TextureLoader.h"
#include "Localization.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <thread>

// Assimp bundles stb_image; STB_IMAGE_STATIC keeps our copy's symbols private.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_FAILURE_STRINGS
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <stb_image.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>
#endif

namespace fs = std::filesystem;

// GL constants for extensions not covered by the GL 3.3 core header.
#define GL_COMPRESSED_RGB_S3TC_DXT1_EXT 0x83F0
#define GL_COMPRESSED_RGBA_S3TC_DXT1_EXT 0x83F1
#define GL_COMPRESSED_RGBA_S3TC_DXT3_EXT 0x83F2
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT 0x8C4D
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT 0x8C4E
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT 0x8C4F
#define GL_COMPRESSED_RGBA_BPTC_UNORM 0x8E8C
#define GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM 0x8E8D
#define GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT 0x8E8E
#define GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT 0x8E8F
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY 0x84FF

namespace {

TextureCaps g_caps;

// ---------------------------------------------------------------------------
// Image analysis: alpha usage (none / cutout / translucent) and average color.
// ---------------------------------------------------------------------------
void analyzeRgba(DecodedImage& img) {
    const size_t count = static_cast<size_t>(img.width) * img.height;
    if (count == 0) return;
    const size_t step = std::max<size_t>(1, count / (1u << 20)); // look at ~1M pixels max
    double r = 0, g = 0, b = 0;
    size_t samples = 0, transparent = 0, semi = 0;
    for (size_t i = 0; i < count; i += step) {
        const unsigned char* p = &img.rgba[i * 4];
        r += p[0]; g += p[1]; b += p[2];
        if (p[3] < 250) {
            ++transparent;
            if (p[3] > 25 && p[3] < 230) ++semi;
        }
        ++samples;
    }
    img.averageColor = glm::vec3(float(r / samples), float(g / samples), float(b / samples)) / 255.0f;
    if (transparent == 0) img.alpha = AlphaUsage::None;
    else img.alpha = (semi > transparent / 2) ? AlphaUsage::Blend : AlphaUsage::Mask;
}

glm::vec3 rgb565(uint16_t c) {
    return {((c >> 11) & 31) / 31.0f, ((c >> 5) & 63) / 63.0f, (c & 31) / 31.0f};
}

// Rough analysis straight from BC1/2/3 block data (no full decode needed).
void analyzeBlocks(DecodedImage& img, int bc) {
    const std::vector<unsigned char>& d = img.levels[0];
    const size_t blockSize = bc == 1 ? 8 : 16;
    const size_t blocks = d.size() / blockSize;
    if (blocks == 0) return;
    const size_t step = std::max<size_t>(1, blocks / 65536);
    glm::dvec3 sum(0.0);
    size_t samples = 0, transparent = 0, semi = 0;
    for (size_t i = 0; i < blocks; i += step) {
        const unsigned char* blk = &d[i * blockSize];
        const unsigned char* color = bc == 1 ? blk : blk + 8;
        uint16_t c0 = static_cast<uint16_t>(color[0] | (color[1] << 8));
        uint16_t c1 = static_cast<uint16_t>(color[2] | (color[3] << 8));
        sum += glm::dvec3((rgb565(c0) + rgb565(c1)) * 0.5f);
        ++samples;
        if (bc == 1) {
            if (c0 <= c1) { // 3-color mode: index 3 = transparent
                uint32_t idx = static_cast<uint32_t>(color[4] | (color[5] << 8) | (color[6] << 16) | (color[7] << 24));
                for (int t = 0; t < 16; ++t)
                    if (((idx >> (2 * t)) & 3) == 3) { ++transparent; break; }
            }
        } else if (bc == 2) {
            bool anyT = false, anyS = false;
            for (int t = 0; t < 8; ++t) {
                for (int nib = 0; nib < 2; ++nib) {
                    int a = (blk[t] >> (4 * nib)) & 15;
                    if (a < 15) anyT = true;
                    if (a > 1 && a < 14) anyS = true;
                }
            }
            transparent += anyT; semi += anyS;
        } else { // BC3
            int a0 = blk[0], a1 = blk[1];
            int lo = std::min(a0, a1), hi = std::max(a0, a1);
            if (lo < 250) {
                ++transparent;
                if (lo > 25 && hi < 230) ++semi;
            }
        }
    }
    img.averageColor = glm::vec3(sum / double(samples));
    if (transparent == 0) img.alpha = AlphaUsage::None;
    else img.alpha = (semi > transparent / 2) ? AlphaUsage::Blend : AlphaUsage::Mask;
}

// ---------------------------------------------------------------------------
// DDS (BC1-BC7 kept compressed on the GPU, common uncompressed layouts)
// ---------------------------------------------------------------------------
uint32_t rd32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
constexpr uint32_t fourCC(char a, char b, char c, char d) {
    return uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 | uint32_t(uint8_t(d)) << 24;
}

int maskShift(uint32_t m) { int s = 0; if (!m) return 0; while (!(m & 1u)) { m >>= 1; ++s; } return s; }
int maskBits(uint32_t m) { int b = 0; while (m) { b += m & 1u; m >>= 1; } return b; }
unsigned char extract(uint32_t px, uint32_t mask) {
    if (!mask) return 255;
    uint32_t v = (px & mask) >> maskShift(mask);
    uint32_t maxV = (1u << maskBits(mask)) - 1u;
    return static_cast<unsigned char>(maxV ? (v * 255u + maxV / 2) / maxV : 0);
}

DecodedImage decodeDds(const unsigned char* data, size_t size) {
    DecodedImage img;
    if (size < 128) { img.error = fbxp::tr("app.texture.truncatedDds"); return img; }
    const unsigned char* h = data + 4;
    const uint32_t height = rd32(h + 8), width = rd32(h + 12);
    uint32_t mipCount = std::max<uint32_t>(1, rd32(h + 24));
    const unsigned char* pf = h + 72;
    const uint32_t pfFlags = rd32(pf + 4), cc = rd32(pf + 8), bitCount = rd32(pf + 12);
    const uint32_t rMask = rd32(pf + 16), gMask = rd32(pf + 20), bMask = rd32(pf + 24), aMask = rd32(pf + 28);
    size_t offset = 128;
    img.width = static_cast<int>(width);
    img.height = static_cast<int>(height);

    int bc = 0;          // 1..7, 0 = uncompressed
    bool bgra = false;   // uncompressed DX10 BGRA8
    bool rgba = false;   // uncompressed DX10 RGBA8
    if ((pfFlags & 0x4) && cc == fourCC('D', 'X', '1', '0')) {
        if (size < 148) { img.error = fbxp::tr("app.texture.truncatedDds"); return img; }
        const uint32_t dxgi = rd32(data + 128);
        offset = 148;
        switch (dxgi) {
        case 71: case 72: bc = 1; break;
        case 74: case 75: bc = 2; break;
        case 77: case 78: bc = 3; break;
        case 80: bc = 4; break;
        case 83: bc = 5; break;
        case 95: bc = 6; break;
        case 98: case 99: bc = 7; break;
        case 28: case 29: rgba = true; break;
        case 87: case 88: case 91: bgra = true; break;
        default: img.error = fbxp::tr("app.texture.unsupportedDxgi", {{"code", std::to_string(dxgi)}}); return img;
        }
    } else if (pfFlags & 0x4) {
        if (cc == fourCC('D', 'X', 'T', '1')) bc = 1;
        else if (cc == fourCC('D', 'X', 'T', '2') || cc == fourCC('D', 'X', 'T', '3')) bc = 2;
        else if (cc == fourCC('D', 'X', 'T', '4') || cc == fourCC('D', 'X', 'T', '5')) bc = 3;
        else if (cc == fourCC('A', 'T', 'I', '1') || cc == fourCC('B', 'C', '4', 'U')) bc = 4;
        else if (cc == fourCC('A', 'T', 'I', '2') || cc == fourCC('B', 'C', '5', 'U')) bc = 5;
        else { img.error = fbxp::tr("app.texture.unsupportedFourCC"); return img; }
    }

    if (bc) {
        static const char* names[] = {"", "BC1", "BC2", "BC3", "BC4", "BC5", "BC6H", "BC7"};
        img.format = std::string("DDS ") + names[bc];
        img.compressed = true;
        switch (bc) {
        case 1: img.glFormatLinear = GL_COMPRESSED_RGBA_S3TC_DXT1_EXT; img.glFormatSrgb = GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT; break;
        case 2: img.glFormatLinear = GL_COMPRESSED_RGBA_S3TC_DXT3_EXT; img.glFormatSrgb = GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT; break;
        case 3: img.glFormatLinear = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT; img.glFormatSrgb = GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT; break;
        case 4: img.glFormatLinear = img.glFormatSrgb = GL_COMPRESSED_RED_RGTC1; img.channels = 1; break;
        case 5: img.glFormatLinear = img.glFormatSrgb = GL_COMPRESSED_RG_RGTC2; img.channels = 2; break;
        case 6: img.glFormatLinear = img.glFormatSrgb = GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT; break;
        case 7: img.glFormatLinear = GL_COMPRESSED_RGBA_BPTC_UNORM; img.glFormatSrgb = GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM; break;
        }
        if (bc <= 3 && !g_caps.s3tc) { img.error = img.format + " not supported by this GPU"; return img; }
        if (bc >= 6 && !g_caps.bptc) { img.error = img.format + " not supported by this GPU"; return img; }

        const size_t blockBytes = (bc == 1 || bc == 4) ? 8 : 16;
        uint32_t w = width, hh = height;
        for (uint32_t level = 0; level < mipCount; ++level) {
            size_t bytes = size_t(std::max(1u, (w + 3) / 4)) * std::max(1u, (hh + 3) / 4) * blockBytes;
            if (offset + bytes > size) break; // keep what we have
            img.levels.emplace_back(data + offset, data + offset + bytes);
            offset += bytes;
            if (w == 1 && hh == 1) break;
            w = std::max(1u, w / 2);
            hh = std::max(1u, hh / 2);
        }
        if (img.levels.empty()) { img.error = fbxp::tr("app.texture.truncatedDds"); return img; }
        if (bc <= 3) analyzeBlocks(img, bc);
        else if (bc == 5) img.averageColor = {0.5f, 0.5f, 1.0f};
        img.ok = true;
        return img;
    }

    // Uncompressed: decode the top level to RGBA8.
    const uint32_t bpp = (rgba || bgra) ? 32 : bitCount;
    if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) { img.error = "unsupported DDS pixel layout"; return img; }
    const size_t bytesPP = bpp / 8;
    const size_t need = size_t(width) * height * bytesPP;
    if (offset + need > size) { img.error = fbxp::tr("app.texture.truncatedDds"); return img; }
    uint32_t mr = rMask, mg = gMask, mb = bMask, ma = (pfFlags & 0x1) ? aMask : 0;
    if (rgba) { mr = 0xFF; mg = 0xFF00; mb = 0xFF0000; ma = 0xFF000000; }
    if (bgra) { mr = 0xFF0000; mg = 0xFF00; mb = 0xFF; ma = 0xFF000000; }
    const bool luminance = (pfFlags & 0x20000) != 0;
    img.rgba.resize(size_t(width) * height * 4);
    for (size_t i = 0; i < size_t(width) * height; ++i) {
        const unsigned char* p = data + offset + i * bytesPP;
        uint32_t px = 0;
        for (size_t k = 0; k < bytesPP; ++k) px |= uint32_t(p[k]) << (8 * k);
        unsigned char* o = &img.rgba[i * 4];
        o[0] = extract(px, mr);
        o[1] = luminance ? o[0] : extract(px, mg);
        o[2] = luminance ? o[0] : extract(px, mb);
        o[3] = ma ? extract(px, ma) : 255;
    }
    img.format = fbxp::tr("app.texture.uncompressedDds");
    analyzeRgba(img);
    img.ok = true;
    return img;
}

// ---------------------------------------------------------------------------
// Windows Imaging Component: TIFF, WebP, JPEG-XR, HEIF, ICO... (fallback)
// ---------------------------------------------------------------------------
#ifdef _WIN32
const char* wicContainerName(const GUID& g) {
    if (g == GUID_ContainerFormatTiff) return "TIFF";
    if (g == GUID_ContainerFormatWmp) return "JPEG-XR";
    if (g == GUID_ContainerFormatPng) return "PNG";
    if (g == GUID_ContainerFormatJpeg) return "JPEG";
    if (g == GUID_ContainerFormatBmp) return "BMP";
    if (g == GUID_ContainerFormatGif) return "GIF";
    if (g == GUID_ContainerFormatIco) return "ICO";
    if (g == GUID_ContainerFormatDds) return "DDS";
    static const GUID webp = {0xe094b0e2, 0x67f2, 0x45b3, {0xb0, 0xea, 0x11, 0x53, 0x37, 0xca, 0x7c, 0xf3}};
    static const GUID heif = {0xe1e62521, 0x6787, 0x405b, {0xa3, 0x39, 0x50, 0x07, 0x15, 0xb5, 0x76, 0x3f}};
    if (g == webp) return "WebP";
    if (g == heif) return "HEIF";
    return "image (WIC)";
}

DecodedImage decodeWic(const unsigned char* data, size_t size) {
    using Microsoft::WRL::ComPtr;
    DecodedImage img;
    HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converter;
        UINT w = 0, h = 0;
        GUID container{};
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size))) &&
            SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
            SUCCEEDED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr,
                                            0.0, WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(converter->GetSize(&w, &h)) && w > 0 && h > 0) {
            img.rgba.resize(size_t(w) * h * 4);
            if (SUCCEEDED(converter->CopyPixels(nullptr, w * 4, static_cast<UINT>(img.rgba.size()), img.rgba.data()))) {
                img.width = static_cast<int>(w);
                img.height = static_cast<int>(h);
                decoder->GetContainerFormat(&container);
                img.format = wicContainerName(container);
                img.ok = true;
            }
        }
    }
    if (SUCCEEDED(init)) CoUninitialize();
    if (img.ok) analyzeRgba(img);
    else { img.rgba.clear(); img.error = fbxp::tr("app.texture.unsupportedOrCorrupt"); }
    return img;
}
#endif

const char* sniffFormat(const unsigned char* d, size_t n) {
    if (n >= 8 && !std::memcmp(d, "\x89PNG", 4)) return "PNG";
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8) return "JPEG";
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') return "BMP";
    if (n >= 4 && !std::memcmp(d, "8BPS", 4)) return "PSD";
    if (n >= 4 && !std::memcmp(d, "GIF8", 4)) return "GIF";
    if (n >= 2 && d[0] == '#' && d[1] == '?') return "HDR";
    return "TGA";
}

} // namespace

void initTextureCaps() {
    GLint n = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &n);
    for (GLint i = 0; i < n; ++i) {
        const char* ext = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
        if (!ext) continue;
        if (!std::strcmp(ext, "GL_EXT_texture_compression_s3tc")) g_caps.s3tc = true;
        else if (!std::strcmp(ext, "GL_ARB_texture_compression_bptc")) g_caps.bptc = true;
        else if (!std::strcmp(ext, "GL_EXT_texture_filter_anisotropic") || !std::strcmp(ext, "GL_ARB_texture_filter_anisotropic")) {
            GLfloat a = 1.0f;
            glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &a);
            g_caps.maxAnisotropy = std::min(a, 16.0f);
        }
    }
    GLint major = 0, minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (major > 4 || (major == 4 && minor >= 2)) g_caps.bptc = true;
    glGetError(); // clear anything raised by the queries
}

const TextureCaps& textureCaps() { return g_caps; }

DecodedImage decodeImageMemory(const unsigned char* data, size_t size) {
    if (!data || size < 4) {
        DecodedImage img;
        img.error = fbxp::tr("app.texture.emptyImageData");
        return img;
    }
    if (!std::memcmp(data, "DDS ", 4)) return decodeDds(data, size);

    DecodedImage img;
    int w = 0, h = 0, n = 0;
    if (stbi_uc* px = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &n, 4)) {
        img.width = w;
        img.height = h;
        img.rgba.assign(px, px + size_t(w) * h * 4);
        stbi_image_free(px);
        img.format = sniffFormat(data, size);
        analyzeRgba(img);
        img.ok = true;
        return img;
    }
#ifdef _WIN32
    return decodeWic(data, size);
#else
    img.error = fbxp::tr("app.texture.unsupportedImageFormat");
    return img;
#endif
}

DecodedImage decodeImageFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        DecodedImage img;
        img.error = fbxp::tr("app.texture.cannotOpenFile");
        return img;
    }
    std::vector<unsigned char> bytes(static_cast<size_t>(in.tellg()));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return decodeImageMemory(bytes.data(), bytes.size());
}

void decodeParallel(std::vector<DecodeJob>& jobs) {
    if (jobs.empty()) return;
    std::atomic<size_t> next{0};
    auto worker = [&] {
        for (size_t i = next++; i < jobs.size(); i = next++) {
            DecodeJob& job = jobs[i];
            job.result = job.memory ? decodeImageMemory(job.memory, job.memorySize) : decodeImageFile(job.file);
        }
    };
    const size_t threads = std::min<size_t>(jobs.size(), std::max(1u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (size_t t = 1; t < threads; ++t) pool.emplace_back(worker);
    worker();
    for (auto& t : pool) t.join();
}

GLuint uploadImage(const DecodedImage& img, bool srgb, GLenum wrapS, GLenum wrapT) {
    if (!img.ok) return 0;
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    bool mipmapped = true;
    if (img.compressed) {
        const GLenum fmt = srgb ? img.glFormatSrgb : img.glFormatLinear;
        int w = img.width, h = img.height;
        for (size_t level = 0; level < img.levels.size(); ++level) {
            glCompressedTexImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), fmt, w, h, 0,
                                   static_cast<GLsizei>(img.levels[level].size()), img.levels[level].data());
            w = std::max(1, w / 2);
            h = std::max(1, h / 2);
        }
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(img.levels.size() - 1));
        mipmapped = img.levels.size() > 1;
    } else {
        glTexImage2D(GL_TEXTURE_2D, 0, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, img.width, img.height, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, img.rgba.data());
        glGenerateMipmap(GL_TEXTURE_2D);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mipmapped ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, static_cast<GLint>(wrapS));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, static_cast<GLint>(wrapT));
    if (g_caps.maxAnisotropy > 1.0f) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, g_caps.maxAnisotropy);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}
