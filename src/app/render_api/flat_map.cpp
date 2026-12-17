// fvr_flat_map (include/foreverviewer/render.h): a map's world as coloured
// triangles, built on the CPU from the same scene and images the renderer
// draws, for a host's simplified view.

#include <foreverviewer/render.h>

#include <algorithm>
#include <cctype>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "app/assets/game_files.h"
#include "app/embed/embed_internal.h"
#include "app/render_api/render_api_internal.h"
#include "engine/rendering/plug_material.h"
#include "format/materials/encoded_texture.h"
#include "format/replay/replay_file.h"
#include "scene/map_scene_loader.h"

namespace fa = foreverviewer::assets;
namespace fd = foreverviewer::embed::detail;
namespace fe = foreverviewer::embed;
namespace fv = forevervalidator;
namespace sandbox = forevervalidator::experimental;

using namespace foreverviewer::render_api;

struct fvr_flat_map_t {
    struct Mesh {
        std::uint32_t flags = 0u;
        std::vector<fvr_flat_vertex> vertices;
    };
    std::vector<Mesh> meshes;
};

namespace {

// Triangles a mesh holds at most (hosts' vertex buffers stay moderate).
constexpr std::size_t kMeshVertexLimit = 3u * 1000000u;

// A material's colour image: the sampler that holds its surface's colour
// (the diffuse first; never normals, lighting, masks or reflections).
// Negative: not a colour.
int ColorPriority(const std::string &sampler) {
    if (sampler.find("Diffuse") != std::string::npos) return 600;
    if (sampler.find("Base") != std::string::npos) return 500;
    if (sampler == "BlendI" || sampler.find("Mask") != std::string::npos) return -1;
    if (sampler.find("Blend") != std::string::npos) return 450;   // terrain layers (Blend1: grass)
    if (sampler.find("Color") != std::string::npos) return 400;
    if (sampler.rfind("Fence", 0) == 0) return 380;
    if (sampler == "Advert") return 300;
    if (sampler.find("Detail") != std::string::npos) return 250;
    if (sampler == "Glow") return 100;
    return -1;
}

// An image's texels as texture coordinates read them (v 0: the top row),
// with a mip chain: a DDS's own levels sampled in place, else levels
// decoded once and box-filtered down to 1x1.
struct Image {
    std::vector<std::uint8_t> bytes;
    std::optional<EncodedTexture::Detail::DdsLayout> dds;
    struct Level {
        std::uint32_t width = 0u, height = 0u;
        std::vector<std::uint8_t> rgba;
    };
    std::vector<Level> levels;

    // A file's own smallest levels can be junk the game never samples
    // (black, say): the last level used is the first at most 16 texels a
    // side; smaller ones are its average (Average).
    std::size_t trusted = 0u;
    std::array<std::uint8_t, 4> average{};
    // the same weighted by alpha (see-through materials' colour)
    std::array<std::uint8_t, 3> coveredAverage{};

    std::size_t LevelCount() const { return dds ? dds->levels.size() : levels.size(); }
    std::uint32_t Width(std::size_t level) const { return dds ? dds->levels[level].width : levels[level].width; }
    std::uint32_t Height(std::size_t level) const { return dds ? dds->levels[level].height : levels[level].height; }
    std::array<std::uint8_t, 4> Texel(std::size_t level, std::uint32_t x, std::uint32_t y) const {
        if (dds) {
            const std::uint32_t t = EncodedTexture::DdsTexel(*dds, bytes.data(), level, x, y);
            return {static_cast<std::uint8_t>(t), static_cast<std::uint8_t>(t >> 8u), static_cast<std::uint8_t>(t >> 16u),
                    static_cast<std::uint8_t>(t >> 24u)};
        }
        const std::uint8_t *p = levels[level].rgba.data() + (static_cast<std::size_t>(y) * levels[level].width + x) * 4u;
        return {p[0], p[1], p[2], p[3]};
    }
};

// Box-filters level 0 down to 1x1.
void BuildMips(Image &image) {
    while (image.levels.back().width > 1u || image.levels.back().height > 1u) {
        const Image::Level &from = image.levels.back();
        Image::Level to;
        to.width = std::max(1u, from.width / 2u);
        to.height = std::max(1u, from.height / 2u);
        to.rgba.resize(static_cast<std::size_t>(to.width) * to.height * 4u);
        for (std::uint32_t y = 0u; y < to.height; ++y)
            for (std::uint32_t x = 0u; x < to.width; ++x)
                for (int c = 0; c < 4; ++c) {
                    unsigned sum = 0u, count = 0u;
                    for (std::uint32_t dy = 0u; dy < 2u; ++dy)
                        for (std::uint32_t dx = 0u; dx < 2u; ++dx) {
                            const std::uint32_t sx = std::min(from.width - 1u, x * 2u + dx);
                            const std::uint32_t sy = std::min(from.height - 1u, y * 2u + dy);
                            sum += from.rgba[(static_cast<std::size_t>(sy) * from.width + sx) * 4u + c];
                            ++count;
                        }
                    to.rgba[(static_cast<std::size_t>(y) * to.width + x) * 4u + c] =
                            static_cast<std::uint8_t>((sum + count / 2u) / count);
                }
        image.levels.push_back(std::move(to));
    }
}

// The trusted level and its average (Image::trusted).
void Settle(Image &image) {
    image.trusted = 0u;
    while (image.trusted + 1u < image.LevelCount() &&
           std::max(image.Width(image.trusted), image.Height(image.trusted)) > 16u) {
        ++image.trusted;
    }
    double sum[4] = {0.0, 0.0, 0.0, 0.0}, covered[3] = {0.0, 0.0, 0.0}, coverage = 0.0;
    const std::uint32_t width = image.Width(image.trusted), height = image.Height(image.trusted);
    for (std::uint32_t y = 0u; y < height; ++y)
        for (std::uint32_t x = 0u; x < width; ++x) {
            const auto texel = image.Texel(image.trusted, x, y);
            for (int c = 0; c < 4; ++c) sum[c] += texel[c];
            for (int c = 0; c < 3; ++c) covered[c] += texel[c] * (texel[3] / 255.0);
            coverage += texel[3] / 255.0;
        }
    for (int c = 0; c < 4; ++c)
        image.average[c] = static_cast<std::uint8_t>(std::lround(sum[c] / (static_cast<double>(width) * height)));
    for (int c = 0; c < 3; ++c)
        image.coveredAverage[c] = coverage > 0.0 ? static_cast<std::uint8_t>(std::lround(covered[c] / coverage)) : 0u;
}

std::optional<Image> DecodeImageLevels(std::vector<std::uint8_t> bytes);

std::optional<Image> DecodeImage(std::vector<std::uint8_t> bytes) {
    std::optional<Image> image = DecodeImageLevels(std::move(bytes));
    if (image) Settle(*image);
    return image;
}

std::optional<Image> DecodeImageLevels(std::vector<std::uint8_t> bytes) {
    Image image;
    if (auto layout = EncodedTexture::Detail::Dds(bytes.data(), bytes.size())) {
        if (layout->levels.empty()) return std::nullopt;
        image.bytes = std::move(bytes);
        const auto &base = layout->levels.front();
        if (layout->levels.size() > 1u || (base.width <= 1u && base.height <= 1u)) {
            image.dds = std::move(*layout);
            return image;
        }
        // no mips of its own
        Image::Level level;
        level.width = base.width;
        level.height = base.height;
        level.rgba.resize(static_cast<std::size_t>(base.width) * base.height * 4u);
        for (std::uint32_t y = 0u; y < base.height; ++y)
            for (std::uint32_t x = 0u; x < base.width; ++x) {
                const std::uint32_t t = EncodedTexture::DdsTexel(*layout, image.bytes.data(), 0u, x, y);
                std::memcpy(level.rgba.data() + (static_cast<std::size_t>(y) * base.width + x) * 4u, &t, 4u);
            }
        image.bytes.clear();
        image.levels.push_back(std::move(level));
        BuildMips(image);
        return image;
    }
    if (auto tga = TgaFormat::DecodeRgba(bytes.data(), bytes.size())) {
        // (its rows bottom-to-top: flipped to the texture coordinates' order)
        Image::Level level;
        level.width = tga->width;
        level.height = tga->height;
        level.rgba.resize(tga->pixels.size());
        const std::size_t row = static_cast<std::size_t>(tga->width) * 4u;
        for (std::uint32_t y = 0u; y < tga->height; ++y)
            std::memcpy(level.rgba.data() + y * row, tga->pixels.data() + (tga->height - 1u - y) * row, row);
        image.levels.push_back(std::move(level));
        BuildMips(image);
        return image;
    }
    return std::nullopt;
}

// A material's colour source: its colour image (null: none, a plain grey),
// its occlusion image (the game's baked shading of the surface, multiplied
// in; null: none), and whether the colour image's alpha is coverage
// (see-through materials; elsewhere alpha holds other data, such as gloss).
struct Source {
    const Image *image = nullptr;
    const Image *occlusion = nullptr;
    bool alphaIsCoverage = false;
    // water: no texture shows its colour
    bool water = false;
};

const Image *ReadImage(const sandbox::PhysicsSandboxMaterialBitmap &bitmap, const fa::Provider &files,
                       std::map<std::string, std::optional<Image>> &images) {
    const fa::GameFile file = bitmap.replacementImage ? fa::GameFile::FromText(files, bitmap.replacementImage->path)
                                                      : fa::GameFile(files, fa::Area::GameData, bitmap.imageSourcePath);
    const std::string key = file.Text() + (bitmap.replacementImage ? "#" + bitmap.replacementImage->archiveEntry : "");
    auto found = images.find(key);
    if (found == images.end()) {
        std::optional<Image> image;
        std::vector<std::uint8_t> bytes;
        if (file.Read(&bytes)) {
            if (bitmap.replacementImage && !bitmap.replacementImage->archiveEntry.empty()) {
                std::vector<std::uint8_t> entry;
                if (fa::ExtractZipEntry(bytes, bitmap.replacementImage->archiveEntry, &entry))
                    bytes = std::move(entry);
                else
                    bytes.clear();
            }
            if (!bytes.empty()) image = DecodeImage(std::move(bytes));
        }
        found = images.emplace(key, std::move(image)).first;
    }
    return found->second ? &*found->second : nullptr;
}

Source MaterialSource(const sandbox::PhysicsSandboxRenderMaterial &material, const fa::Provider &files,
                      std::map<std::string, std::optional<Image>> &images, bool debug) {
    Source source;
    source.alphaIsCoverage = material.transparent;
    source.water = material.water;
    const sandbox::PhysicsSandboxMaterialBitmap *chosen = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *occlusion = nullptr;
    int best = -1;
    for (const auto &bitmap : material.bitmaps) {
        if (bitmap.imageSourcePath.empty() && !bitmap.replacementImage) continue;
        if (bitmap.samplerName.find("Occlusion") != std::string::npos) occlusion = &bitmap;
        const int priority = ColorPriority(bitmap.samplerName);
        if (priority > best) {
            best = priority;
            chosen = &bitmap;
        }
    }
    if (chosen != nullptr && !source.water) source.image = ReadImage(*chosen, files, images);
    if (occlusion != nullptr && source.image != nullptr) source.occlusion = ReadImage(*occlusion, files, images);
    if (debug) {
        std::fprintf(stderr, "flat map: material %s: %s %s%s%s%s%s\n", material.sourcePath.c_str(),
                     chosen ? chosen->samplerName.c_str() : "-",
                     chosen ? (chosen->replacementImage ? chosen->replacementImage->path.c_str()
                                                        : chosen->imageSourcePath.c_str())
                            : "-",
                     source.image ? "" : " (no image)", source.occlusion ? " +occlusion" : "",
                     material.transparent ? " transparent" : "", material.water ? " water" : "");
    }
    return source;
}

// The average of an image's texels over the part of it a triangle covers:
// sampled on the mip level where the triangle spans about one texel (at
// most the image's trusted level), at points spread over the triangle; a
// triangle covering the whole image or more (tiled) takes its average.
// alphaIsCoverage: colour weighted by alpha, alpha the coverage (else 1).
std::array<float, 4> RegionColor(const Image &image, const sandbox::PhysicsSandboxRenderVertex *corners[3], bool hasUv,
                                 bool alphaIsCoverage) {
    const auto wholeImage = [&]() -> std::array<float, 4> {
        const auto &a = image.average;
        if (alphaIsCoverage) {
            const auto &c = image.coveredAverage;
            return {c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, a[3] / 255.0f};
        }
        return {a[0] / 255.0f, a[1] / 255.0f, a[2] / 255.0f, 1.0f};
    };
    if (!hasUv) return wholeImage();
    const auto &a = corners[0]->uv0, &b = corners[1]->uv0, &c = corners[2]->uv0;
    const double area = 0.5 * std::fabs(static_cast<double>(b.x - a.x) * (c.y - a.y) -
                                        static_cast<double>(c.x - a.x) * (b.y - a.y));
    if (area >= 1.0) return wholeImage();
    const double texels = area * image.Width(0) * image.Height(0);
    const std::size_t level = texels <= 1.0
            ? 0u
            : std::min<std::size_t>(image.trusted, static_cast<std::size_t>(std::lround(0.5 * std::log2(texels))));
    const std::uint32_t width = image.Width(level), height = image.Height(level);
    double r = 0.0, g = 0.0, bl = 0.0, weight = 0.0, coverage = 0.0;
    int samples = 0;
    // points over the triangle: barycentric (i, j, k) / 6 inside it
    for (int i = 1; i <= 4; ++i)
        for (int j = 1; i + j <= 5; ++j) {
            const int k = 6 - i - j;
            float u = (i * a.x + j * b.x + k * c.x) / 6.0f;
            float v = (i * a.y + j * b.y + k * c.y) / 6.0f;
            u -= std::floor(u);
            v -= std::floor(v);
            // (the scene's v runs up the image: row 0 is v 1)
            const std::uint32_t x = std::min(width - 1u, static_cast<std::uint32_t>(u * width));
            const std::uint32_t y = std::min(height - 1u, static_cast<std::uint32_t>((1.0f - v) * height));
            const auto texel = image.Texel(level, x, y);
            const double alpha = texel[3] / 255.0;
            const double w = alphaIsCoverage ? alpha : 1.0;
            r += w * texel[0];
            g += w * texel[1];
            bl += w * texel[2];
            weight += w;
            coverage += alpha;
            ++samples;
        }
    if (weight <= 0.0) return {0.0f, 0.0f, 0.0f, 0.0f};
    return {static_cast<float>(r / weight / 255.0), static_cast<float>(g / weight / 255.0),
            static_cast<float>(bl / weight / 255.0), alphaIsCoverage ? static_cast<float>(coverage / samples) : 1.0f};
}

// A triangle's colour: its colour image over the part it covers.
std::array<float, 4> TriangleColor(const Source &source, const sandbox::PhysicsSandboxRenderVertex *corners[3],
                                   bool hasUv) {
    if (source.water) return {0.22f, 0.38f, 0.48f, 0.75f};
    if (source.image == nullptr) return {0.55f, 0.55f, 0.55f, 1.0f};
    return RegionColor(*source.image, corners, hasUv, source.alphaIsCoverage);
}

// The occlusion image over the part a triangle covers (grey: the average of
// its channels; 1 without one).
float TriangleOcclusion(const Source &source, const sandbox::PhysicsSandboxRenderVertex *corners[3], bool hasUv) {
    if (source.occlusion == nullptr) return 1.0f;
    const std::array<float, 4> shade = RegionColor(*source.occlusion, corners, hasUv, false);
    return (shade[0] + shade[1] + shade[2]) / 3.0f;
}

// A triangle waiting for its material's regions (Regions).
struct Pending {
    fvr_flat_vertex corners[3];
    std::array<float, 4> color;
    float occlusion = 1.0f;
    float weight = 0.0f;   // its area
    bool doubleSided = false;
};

float Distance(const std::array<float, 4> &a, const std::array<float, 4> &b) {
    float sum = 0.0f;
    for (int c = 0; c < 4; ++c) sum += (a[c] - b[c]) * (a[c] - b[c]);
    return std::sqrt(sum);
}

// One colour per region of a material's texture: its triangles' colours
// grouped (the few parts an atlas holds: concrete, a red strip, a green
// strip...; a texture's stains and wear stay in their region), each
// triangle taking its group's colour weighted by area, times the group's
// occlusion, so that a surface is one colour rather than a speckle.
void Regions(std::vector<Pending> &triangles) {
    if (triangles.empty()) return;
    // colours further apart than this are different regions
    constexpr float kApart = 0.25f;
    constexpr std::size_t kMost = 8u;
    const auto mean = [&](const std::vector<int> &assignment, int group) {
        std::array<double, 4> sum{0.0, 0.0, 0.0, 0.0};
        double weight = 0.0;
        for (std::size_t i = 0; i < triangles.size(); ++i) {
            if (assignment[i] != group) continue;
            const double w = std::max(triangles[i].weight, 1e-6f);
            for (int c = 0; c < 4; ++c) sum[c] += w * triangles[i].color[c];
            weight += w;
        }
        std::array<float, 4> center{};
        if (weight > 0.0)
            for (int c = 0; c < 4; ++c) center[c] = static_cast<float>(sum[c] / weight);
        return center;
    };
    std::vector<int> assignment(triangles.size(), 0);
    std::vector<std::array<float, 4>> centers{mean(assignment, 0)};
    // more regions while a colour stands apart from all of them
    for (;;) {
        float farthest = 0.0f;
        std::size_t at = 0u;
        for (std::size_t i = 0; i < triangles.size(); ++i) {
            float nearest = 1e9f;
            for (const auto &center : centers) nearest = std::min(nearest, Distance(triangles[i].color, center));
            if (nearest > farthest) {
                farthest = nearest;
                at = i;
            }
        }
        if (farthest <= kApart || centers.size() >= kMost) break;
        centers.push_back(triangles[at].color);
    }
    for (int round = 0; round < 6; ++round) {
        for (std::size_t i = 0; i < triangles.size(); ++i) {
            int best = 0;
            for (std::size_t g = 1; g < centers.size(); ++g)
                if (Distance(triangles[i].color, centers[g]) < Distance(triangles[i].color, centers[best]))
                    best = static_cast<int>(g);
            assignment[i] = best;
        }
        for (std::size_t g = 0; g < centers.size(); ++g) centers[g] = mean(assignment, static_cast<int>(g));
    }
    // each group's occlusion, weighted by area
    std::vector<double> occlusion(centers.size(), 0.0), weight(centers.size(), 0.0);
    for (std::size_t i = 0; i < triangles.size(); ++i) {
        const double w = std::max(triangles[i].weight, 1e-6f);
        occlusion[static_cast<std::size_t>(assignment[i])] += w * triangles[i].occlusion;
        weight[static_cast<std::size_t>(assignment[i])] += w;
    }
    for (std::size_t i = 0; i < triangles.size(); ++i) {
        const std::size_t group = static_cast<std::size_t>(assignment[i]);
        triangles[i].color = centers[group];
        const float shade = weight[group] > 0.0 ? static_cast<float>(occlusion[group] / weight[group]) : 1.0f;
        for (int c = 0; c < 3; ++c) triangles[i].color[c] *= shade;
    }
}

// What the game draws of the world by default (as ForeverTAS's own
// pipeline keeps it).
bool DefaultVisible(const sandbox::PhysicsSandboxRenderInstance &instance) {
    switch (instance.purpose) {
    case sandbox::PhysicsSandboxScenePurpose::Environment:
    case sandbox::PhysicsSandboxScenePurpose::PlacedBlock:
    case sandbox::PhysicsSandboxScenePurpose::SubMobil:
    case sandbox::PhysicsSandboxScenePurpose::Pylon:
    case sandbox::PhysicsSandboxScenePurpose::Decoration:
    case sandbox::PhysicsSandboxScenePurpose::Terrain:
    case sandbox::PhysicsSandboxScenePurpose::Generated:
        return true;
    case sandbox::PhysicsSandboxScenePurpose::Clip:
        return instance.provenance.blockName == "StadiumGrassClip";
    default:
        return false;
    }
}

// Grass blades on the ground (flat strips over grass): left out, as
// ForeverTAS's pipeline does, the ground under them shows.
bool GrassBlades(const sandbox::PhysicsSandboxRenderMesh &mesh, const sandbox::PhysicsSandboxRenderInstance &instance,
                 std::uint8_t surface) {
    if (!mesh.hasNormals || mesh.vertices.empty() || instance.provenance.blockName.empty() ||
        (instance.purpose != sandbox::PhysicsSandboxScenePurpose::PlacedBlock &&
         instance.purpose != sandbox::PhysicsSandboxScenePurpose::Clip) ||
        (surface != 0u && surface != 2u && surface != 20u && surface != 25u) || mesh.vertices.size() < 64u ||
        mesh.indices.size() % 3u != 0u) {
        return false;
    }
    const float width = mesh.boundsMax.x - mesh.boundsMin.x;
    const float height = mesh.boundsMax.y - mesh.boundsMin.y;
    const float depth = mesh.boundsMax.z - mesh.boundsMin.z;
    if (height > 1.0f || std::max(width, depth) < 16.0f) return false;
    const std::size_t flat = std::count_if(mesh.vertices.cbegin(), mesh.vertices.cend(),
                                           [](const auto &vertex) { return std::fabs(vertex.normal.y) >= 0.9f; });
    if (flat * 100u < mesh.vertices.size() * 95u) return false;
    return (mesh.indices.size() / 3u) * 2u == mesh.vertices.size();
}

fv::Vector3 Transform(const sandbox::PhysicsSandboxTransform &t, const fv::Vector3 &p) {
    return {t.basisX.x * p.x + t.basisY.x * p.y + t.basisZ.x * p.z + t.translation.x,
            t.basisX.y * p.x + t.basisY.y * p.y + t.basisZ.y * p.z + t.translation.y,
            t.basisX.z * p.x + t.basisY.z * p.y + t.basisZ.z * p.z + t.translation.z};
}

// A game path in that pack's folder ("Sky\\Media\\...").
bool StartsWithFolder(const std::string &path, const char *folder) {
    const std::size_t length = std::strlen(folder);
    if (path.size() <= length || (path[length] != '\\' && path[length] != '/')) return false;
    for (std::size_t i = 0u; i < length; ++i)
        if (std::tolower(static_cast<unsigned char>(path[i])) != std::tolower(static_cast<unsigned char>(folder[i])))
            return false;
    return true;
}

std::uint8_t Byte(float value) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

}  // namespace

FVR_API fvr_result fvr_flat_map_create(const fvr_flat_map_desc *in, fvr_flat_map *out) {
    return Guard([&]() -> fvr_result {
        fvr_flat_map_desc desc;
        if (out == nullptr || !ReadDesc(in, &desc)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "flat_map: null argument or unsized desc");
        }
        *out = nullptr;
        if (desc.packs_directory == nullptr || *desc.packs_directory == '\0') {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "flat_map: no packs_directory");
        }
        std::vector<std::uint8_t> bytes;
        if (desc.bytes != nullptr && desc.byte_count > 0u) {
            const auto *begin = static_cast<const std::uint8_t *>(desc.bytes);
            bytes.assign(begin, begin + desc.byte_count);
        } else if (desc.path != nullptr) {
            if (!fd::ReadFileBytes(std::filesystem::u8path(desc.path), &bytes)) {
                return Fail(FVR_ERROR_LOAD, std::string("flat_map: cannot read ") + desc.path);
            }
        } else {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "flat_map: no path or bytes");
        }
        // a replay's map, or the map itself
        std::vector<std::uint8_t> challenge;
        if (ReadReplayEmbeddedChallengeBytes(bytes.data(), bytes.size(), &challenge) != ReplayFileReadError::Success)
            challenge = std::move(bytes);
        ReplayFile file;
        if (const ReplayFileReadError read = ReadChallengeBytes(challenge.data(), challenge.size(), &file);
            read != ReplayFileReadError::Success) {
            return Fail(FVR_ERROR_LOAD, std::string("flat_map: not a readable Challenge.Gbx (") +
                                                ReplayFileReadErrorName(read) + ")");
        }
        const ReplayChallengeMetadata &metadata = file.ChallengeMetadata();

        // the installation, as fvr_context_create opens it (no device)
        fe::Options options;
        options.packDirectory = Text(desc.packs_directory);
        fa::Install overrides;
        overrides.gameData = std::filesystem::u8path(Text(desc.game_data_directory));
        std::string findError;
        const std::optional<fa::Install> install =
                fa::FindInstall(std::filesystem::u8path(desc.packs_directory), &findError, &overrides);
        if (!install) return Fail(FVR_ERROR_INSTALLATION, findError);
        options.gameDataDirectory = install->gameData.u8string();
        options.assets = fa::Layer({fa::OpenInstall(*install)});
        fd::Installation installation;
        std::string error;
        if (!fd::OpenInstallation(options, &installation, &error)) return Fail(FVR_ERROR_INSTALLATION, error);
        const CPlugMaterial::DeviceScope deviceScope(installation.renderDevice);
        auto loader = sandbox::MapSceneLoader::Create(std::move(*installation.assets), installation.sandboxOptions);
        if (!loader) return Fail(FVR_ERROR_INSTALLATION, "flat_map: " + fd::SandboxErrorText(loader.Error()));
        auto loaded = loader.Value().LoadMap(
                {reinterpret_cast<const std::byte *>(challenge.data()), challenge.size()},
                fv::ReplayIdentity{metadata.mapIdentifier.id + ".Challenge.Gbx"});
        if (!loaded) return Fail(FVR_ERROR_LOAD, "flat_map: " + fd::SandboxErrorText(loaded.Error()));
        const sandbox::MapSceneView view = std::move(loaded).Value();
        std::shared_ptr<const fa::Provider> files = installation.files;
        if (const auto environment = fd::FromMapEnvironment(view.environment))
            files = fa::WithTrackMod(std::move(files), fd::EnvironmentPackName(*environment), metadata.modPackPath);
        const sandbox::PhysicsSandboxRenderScene &scene = *view.renderScene;

        const bool debug = std::getenv("FOREVERVIEWER_FLAT_MAP_DEBUG") != nullptr;
        std::optional<std::array<float, 4>> probe;
        if (const char *text = std::getenv("FOREVERVIEWER_FLAT_MAP_PROBE")) {
            std::array<float, 4> values{};
            if (std::sscanf(text, "%f %f %f %f", &values[0], &values[1], &values[2], &values[3]) == 4) probe = values;
        }
        std::map<std::string, std::optional<Image>> images;
        std::vector<std::optional<Source>> materials(scene.materials.size());
        std::vector<std::vector<Pending>> pending(scene.materials.size());
        using Key = std::tuple<std::uint32_t, std::uint32_t, std::uint8_t, std::array<float, 12>>;
        std::set<Key> seen;
        auto map = std::make_unique<fvr_flat_map_t>();
        // the meshes being filled: by FVR_FLAT_MESH_* flags
        std::array<int, 4> current{-1, -1, -1, -1};
        const auto meshFor = [&](std::uint32_t flags, std::size_t vertices) -> fvr_flat_map_t::Mesh & {
            int &index = current[flags];
            if (index < 0 || map->meshes[static_cast<std::size_t>(index)].vertices.size() + vertices > kMeshVertexLimit) {
                map->meshes.emplace_back();
                map->meshes.back().flags = flags;
                index = static_cast<int>(map->meshes.size() - 1u);
            }
            return map->meshes[static_cast<std::size_t>(index)];
        };
        for (const sandbox::PhysicsSandboxRenderInstance &instance : scene.instances) {
            if (!instance.visible || instance.lodLevel != 0u ||
                instance.renderLayer != sandbox::PhysicsSandboxRenderLayer::World ||
                instance.vehicleVisualTarget != sandbox::PhysicsSandboxVehicleVisualTarget::None ||
                instance.dynamicVehicle || !DefaultVisible(instance) || instance.meshIndex >= scene.meshes.size() ||
                instance.materialIndex >= scene.materials.size()) {
                continue;
            }
            const sandbox::PhysicsSandboxRenderMaterial &material = scene.materials[instance.materialIndex];
            if (material.additive || material.shaderDisabled || material.renderTarget || material.cubeMap) continue;
            // the sky's dome and clouds (the host draws its own background)
            if (StartsWithFolder(material.sourcePath, "Sky") || StartsWithFolder(material.sourcePath, "Clouds")) continue;
            const sandbox::PhysicsSandboxRenderMesh &mesh = scene.meshes[instance.meshIndex];
            if (mesh.sprite || GrassBlades(mesh, instance, material.surfaceMaterialId)) continue;
            // grass drawn as stacked layers (the fence shaders' grass): the ground under it shows
            if (material.shaderPath.find("Fence") != std::string::npos &&
                material.sourcePath.find("Grass") != std::string::npos) {
                continue;
            }
            const auto &t = instance.worldTransform;
            const Key key{instance.meshIndex, instance.materialIndex, static_cast<std::uint8_t>(instance.purpose),
                          {t.basisX.x, t.basisX.y, t.basisX.z, t.basisY.x, t.basisY.y, t.basisY.z, t.basisZ.x,
                           t.basisZ.y, t.basisZ.z, t.translation.x, t.translation.y, t.translation.z}};
            if (!seen.insert(key).second) continue;
            if (debug) {
                fv::Vector3 low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
                for (int corner = 0; corner < 8; ++corner) {
                    const fv::Vector3 local{(corner & 1) ? mesh.boundsMax.x : mesh.boundsMin.x,
                                            (corner & 2) ? mesh.boundsMax.y : mesh.boundsMin.y,
                                            (corner & 4) ? mesh.boundsMax.z : mesh.boundsMin.z};
                    const fv::Vector3 world = Transform(t, local);
                    low = {std::min(low.x, world.x), std::min(low.y, world.y), std::min(low.z, world.z)};
                    high = {std::max(high.x, world.x), std::max(high.y, world.y), std::max(high.z, world.z)};
                }
                if (high.x - low.x > 2500.0f || high.y - low.y > 1000.0f || high.z - low.z > 2500.0f)
                    std::fprintf(stderr, "flat map: large instance: %s (purpose %u, block %s, %zu triangles): x %.0f..%.0f "
                                 "y %.0f..%.0f z %.0f..%.0f\n", material.sourcePath.c_str(),
                                 static_cast<unsigned>(instance.purpose), instance.provenance.blockName.c_str(),
                                 mesh.indices.size() / 3u, low.x, high.x, low.y, high.y, low.z, high.z);
            }
            std::optional<Source> &source = materials[instance.materialIndex];
            if (!source) source = MaterialSource(material, *files, images, debug);
            // the faces the game shows: both for double-sided materials (the
            // renderer's NativeWorldDisablesFaceCulling), else the front
            const std::uint32_t requirements =
                    material.effectiveShaderRequirementFlags.value_or(material.shaderRequirementFlags);
            const std::uint32_t passState = material.shaderPasses.empty() ? 0u : material.shaderPasses.front().renderState;
            const bool doubleSided = (requirements & 0x400u) != 0u && (passState & 0x300u) != 0x200u;
            const std::size_t count = mesh.indices.size() / 3u * 3u;
            for (std::size_t i = 0u; i < count; i += 3u) {
                const std::uint32_t indices[3] = {mesh.indices[i], mesh.indices[i + 1u], mesh.indices[i + 2u]};
                if (indices[0] >= mesh.vertices.size() || indices[1] >= mesh.vertices.size() ||
                    indices[2] >= mesh.vertices.size()) {
                    continue;
                }
                const sandbox::PhysicsSandboxRenderVertex *corners[3] = {
                        &mesh.vertices[indices[0]], &mesh.vertices[indices[1]], &mesh.vertices[indices[2]]};
                fv::Vector3 world[3];
                for (int c = 0; c < 3; ++c) world[c] = Transform(t, corners[c]->position);
                const float ux = world[1].x - world[0].x, uy = world[1].y - world[0].y, uz = world[1].z - world[0].z;
                const float vx = world[2].x - world[0].x, vy = world[2].y - world[0].y, vz = world[2].z - world[0].z;
                float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
                const float length = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (!(length > 0.0f)) continue;   // (degenerate)
                nx /= length;
                ny /= length;
                nz /= length;
                // its front: where its vertices' normals point (the winding turned to match)
                int order[3] = {0, 1, 2};
                if (mesh.hasNormals) {
                    float ax = 0.0f, ay = 0.0f, az = 0.0f;
                    for (int c = 0; c < 3; ++c) {
                        const fv::Vector3 &n = corners[c]->normal;
                        ax += t.basisX.x * n.x + t.basisY.x * n.y + t.basisZ.x * n.z;
                        ay += t.basisX.y * n.x + t.basisY.y * n.y + t.basisZ.y * n.z;
                        az += t.basisX.z * n.x + t.basisY.z * n.y + t.basisZ.z * n.z;
                    }
                    if (ax * nx + ay * ny + az * nz < 0.0f) {
                        order[1] = 2;
                        order[2] = 1;
                        nx = -nx;
                        ny = -ny;
                        nz = -nz;
                    }
                }
                const std::array<float, 4> color = TriangleColor(*source, corners, mesh.hasUv0);
                // FOREVERVIEWER_FLAT_MAP_PROBE="x y z radius": what the triangles there are
                if (probe) {
                    const float cx = (world[0].x + world[1].x + world[2].x) / 3.0f - (*probe)[0];
                    const float cy = (world[0].y + world[1].y + world[2].y) / 3.0f - (*probe)[1];
                    const float cz = (world[0].z + world[1].z + world[2].z) / 3.0f - (*probe)[2];
                    if (cx * cx + cy * cy + cz * cz < (*probe)[3] * (*probe)[3])
                        std::fprintf(stderr, "flat probe: %s (block %s) at %.1f %.1f %.1f uv %.3f %.3f n %.2f %.2f %.2f%s -> %.2f %.2f %.2f %.2f\n",
                                     material.sourcePath.c_str(), instance.provenance.blockName.c_str(),
                                     cx + (*probe)[0], cy + (*probe)[1], cz + (*probe)[2],
                                     (corners[0]->uv0.x + corners[1]->uv0.x + corners[2]->uv0.x) / 3.0f,
                                     (corners[0]->uv0.y + corners[1]->uv0.y + corners[2]->uv0.y) / 3.0f, nx, ny, nz,
                                     doubleSided ? " two-sided" : "", color[0], color[1], color[2], color[3]);
                }
                if (color[3] <= 0.02f) continue;   // (nothing of it shows)
                Pending triangle;
                triangle.color = color;
                triangle.occlusion = TriangleOcclusion(*source, corners, mesh.hasUv0);
                triangle.weight = 0.5f * length;
                triangle.doubleSided = doubleSided;
                for (int k = 0; k < 3; ++k) {
                    const int c = order[k];
                    fvr_flat_vertex &vertex = triangle.corners[k];
                    vertex = fvr_flat_vertex{};
                    vertex.position[0] = world[c].x;
                    vertex.position[1] = world[c].y;
                    vertex.position[2] = world[c].z;
                    // the mesh's own normals (smooth where the game's are), else the face's
                    float vx2 = nx, vy2 = ny, vz2 = nz;
                    if (mesh.hasNormals) {
                        const fv::Vector3 &n = corners[c]->normal;
                        const float wx = t.basisX.x * n.x + t.basisY.x * n.y + t.basisZ.x * n.z;
                        const float wy = t.basisX.y * n.x + t.basisY.y * n.y + t.basisZ.y * n.z;
                        const float wz = t.basisX.z * n.x + t.basisY.z * n.y + t.basisZ.z * n.z;
                        const float l = std::sqrt(wx * wx + wy * wy + wz * wz);
                        if (l > 0.0f) {
                            vx2 = wx / l;
                            vy2 = wy / l;
                            vz2 = wz / l;
                        }
                    }
                    vertex.normal[0] = vx2;
                    vertex.normal[1] = vy2;
                    vertex.normal[2] = vz2;
                }
                pending[instance.materialIndex].push_back(triangle);
            }
        }
        // each material's triangles in its regions' colours, into the meshes
        for (std::vector<Pending> &triangles : pending) {
            Regions(triangles);
            for (Pending &triangle : triangles) {
                fvr_flat_map_t::Mesh &target =
                        meshFor((triangle.color[3] < 0.97f ? FVR_FLAT_MESH_TRANSLUCENT : 0u) |
                                        (triangle.doubleSided ? FVR_FLAT_MESH_DOUBLE_SIDED : 0u),
                                3u);
                for (fvr_flat_vertex &vertex : triangle.corners) {
                    for (int j = 0; j < 4; ++j) vertex.color[j] = Byte(triangle.color[j]);
                    target.vertices.push_back(vertex);
                }
            }
            std::vector<Pending>().swap(triangles);
        }
        if (debug) {
            std::size_t vertices = 0u;
            for (const auto &mesh : map->meshes) vertices += mesh.vertices.size();
            std::fprintf(stderr, "flat map: %zu meshes, %zu triangles, %zu images\n", map->meshes.size(),
                         vertices / 3u, images.size());
        }
        *out = map.release();
        return Ok();
    });
}

FVR_API uint32_t fvr_flat_map_mesh_count(fvr_flat_map map) {
    return map != nullptr ? static_cast<std::uint32_t>(map->meshes.size()) : 0u;
}

FVR_API fvr_result fvr_flat_map_get_mesh(fvr_flat_map map, uint32_t index, fvr_flat_mesh *out) {
    return Guard([&]() -> fvr_result {
        if (map == nullptr || out == nullptr || index >= map->meshes.size()) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "flat_map: no such mesh");
        }
        const auto &mesh = map->meshes[index];
        fvr_flat_mesh value{};
        value.size = sizeof value;
        value.flags = mesh.flags;
        value.vertices = mesh.vertices.data();
        value.vertex_count = static_cast<std::uint32_t>(mesh.vertices.size());
        WriteInfo(value, out);
        return Ok();
    });
}

FVR_API void fvr_flat_map_destroy(fvr_flat_map map) {
    delete map;
}
