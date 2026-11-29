#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <forevervalidator/experimental/physics_sandbox.h>

namespace foreverviewer {

// Optional pass executor owned by one synchronous bake. CPU layout/culling
// stays shared with the reference; implementations own their scratch targets.
class LightMapBakePasses {
public:
    struct Vertex {
        std::array<float, 3u> position;
        std::array<float, 2u> uv;
    };
    struct Receiver {
        std::array<float, 3u> position;
        std::array<float, 3u> normal;
        std::array<float, 3u> directPosition;
        std::array<float, 3u> directNormal;
        std::uint32_t pixel = 0u;
        bool primary = true;
        bool ambientEligible = false;
    };
    struct ReceiverRef {
        std::uint32_t index = 0u;
        std::uint32_t firstSample = 0u;
    };
    struct LightReceiverBounds {
        std::array<float, 3u> minimum{};
        std::array<float, 3u> maximum{};
        float radius = 0.0f;
        std::uint32_t sampleCount = 0u;
    };
    struct CasterTriangle {
        std::array<float, 3u> position{};
        std::array<float, 3u> edge1{};
        std::array<float, 3u> edge2{};
        std::array<float, 2u> uv{};
        std::array<float, 2u> uvEdge1{};
        std::array<float, 2u> uvEdge2{};
        float depthOffset = 0.0f;
    };
    struct ShadowDraw {
        std::uint32_t first = 0u;
        std::uint32_t count = 0u;
        // Unfixed D3D clip rows, followed by the R32F color-depth varying.
        std::array<std::array<float, 4u>, 5u> rows{};
        std::array<float, 4u> colorYRow{};
        const forevervalidator::experimental::PhysicsSandboxRenderTexture *alpha = nullptr;
        std::array<unsigned, 2u> address{{0u, 0u}};
        unsigned alphaCompare = 6u;
        float alphaReference = 0.0f;
        float lodBias = 0.0f;
        float constantDepthBias = 0.000009999999747378752f;
        float slopeDepthBias = 0.69999998807907104f;
        bool anisotropic = false;
        bool doubleSided = false;
        bool clockwise = true;
        // Mesh casters: the draw is every triangle of `mesh`, built on the
        // GPU as the reference builds TraceTriangles (TransformPoint with
        // `transform`, uv set `uvIndex`); first/count are unused.
        const forevervalidator::experimental::PhysicsSandboxRenderMesh *mesh = nullptr;
        std::array<float, 12u> transform{};  // basis X, Y, Z, translation
        std::uint32_t uvIndex = 0u;
        float depthOffset = 0.0f;
        bool localTransform = false;
        // Identifies the caster's draw-independent data (one per instance).
        std::uint32_t casterId = 0u;
    };
    struct LightSample {
        std::array<float, 3u> position{};
        std::array<float, 3u> direction{};
        std::array<float, 3u> color{};
        std::array<std::array<float, 4u>, 3u> textureRows{};
        std::array<float, 4u> receiverDepthRow{};
        float radius = 1.0f;
        float innerCosine = 1.0f;
        float outerCosine = 0.0f;
        float scale = 1.0f;
        std::uint32_t index = 0u;
        bool spot = false;
        bool shadowed = false;
        bool direct = false;
        // Spot shadows: the shadow-map texels (inclusive x0, y0, x1, y1)
        // the light's receivers read for this sample, from QuerySpotBounds.
        // Texels outside are never read, so the pass may skip them; an
        // empty rectangle (x0 > x1) means no receiver is lit.
        bool hasRect = false;
        std::array<std::int32_t, 4u> rect{{0, 0, -1, -1}};
    };
    struct GlobalShadowProjection {
        std::array<float, 3u> center{};
        std::array<float, 3u> side{};
        std::array<float, 3u> up{};
        std::array<float, 3u> direction{};
        std::array<float, 2u> halfExtent{};
        std::array<float, 2u> pixelsPerWorld{};
        float nearZ = 0.0f;
        float depthRange = 1.0f;
        float inverseDepthRange = 1.0f;
    };
    struct GlobalLightSample {
        std::array<std::array<float, 4u>, 3u> textureRows{};
        std::array<float, 3u> direction{};
        float scale = 1.0f;
        bool ambient = false;
        bool directionalMask = true;
        bool shadowed = true;
    };
    struct AmbientCubeFace {
        std::uint32_t width = 0u;
        std::uint32_t height = 0u;
        const std::vector<std::uint8_t> *rgba = nullptr;
    };

    virtual ~LightMapBakePasses() = default;

    virtual bool SetGeometry(const std::vector<Vertex> &vertices,
                     const std::vector<Receiver> &receivers,
                     const std::vector<std::uint8_t> &initialRgba, std::string *error) = 0;
    // Input order is native shadow submission order; equal D24 values retain
    // the first submitted primitive. Each sample replaces the scratch map.
    virtual bool RenderShadow(const std::vector<ShadowDraw> &draws, std::string *error) = 0;
    virtual bool RenderSpotShadow(const std::vector<ShadowDraw> &draws,
                     const LightSample &sample, std::string *error) = 0;
    // Optional conservative bounds cover every sample position for this light.
    virtual bool BeginLight(const std::vector<ReceiverRef> &receivers, std::string *error,
                     const LightReceiverBounds *bounds = nullptr) = 0;
    virtual bool Accumulate(const LightSample &sample, std::string *error) = 0;
    virtual bool FinishLight(const std::array<float, 3u> &color, std::string *error) = 0;
    virtual bool Readback(std::vector<std::uint8_t> *rgba, std::string *error) = 0;
    virtual bool ReadShadowPixel(int x, int y, float *depth, std::string *error) = 0;
    virtual bool SetCasters(const std::vector<Vertex> &vertices,
                     const std::vector<CasterTriangle> &triangles, std::string *error) = 0;
    virtual bool RenderGlobalShadow(const std::vector<ShadowDraw> &draws,
                     const GlobalShadowProjection &projection, std::string *error) = 0;
    virtual bool AccumulateGlobal(const GlobalLightSample &sample, std::string *error) = 0;
    virtual bool FinishGlobal(unsigned channel, const std::vector<std::uint8_t> &powerCurve,
                     std::string *error) = 0;
    virtual bool FinishGlobalRgb(const std::array<AmbientCubeFace, 6u> &cube,
                     const std::array<float, 3u> &directionalColor, bool isolateLocal,
                     std::string *error) = 0;
    virtual bool ReadAccumulation(std::vector<std::uint16_t> *units, std::string *error) = 0;
    // Mesh casters: the GPU builds caster triangles itself, so the caller
    // sends no per-triangle data. Every draw of a phase is offered once
    // before its shadow passes.
    virtual bool BuildsCasterTriangles() const { return false; }
    // Shadow passes the bake will submit (for progress reports).
    virtual void AddExpectedPasses(std::uint64_t) {}
    // Receivers rasterized on the GPU (packed ambient/directional maps).
    struct ReceiverInstance {
        const forevervalidator::experimental::PhysicsSandboxRenderMesh *mesh = nullptr;
        // The mesh's vertex normals as the receiver raster's vertex stream
        // holds them (after normal compression).
        const std::vector<std::array<float, 3u>> *rasterNormals = nullptr;
        std::array<float, 12u> transform{};  // basis X, Y, Z, translation
        std::array<float, 4u> mapping{};
        std::uint32_t uvIndex = 0u;
        std::uint32_t ordinalBase = 0u;  // scene-order number of the mesh's first triangle
        std::uint32_t chart = 0u;
        bool packed = false;
        bool ambientEligible = false;
    };
    virtual bool RastersReceivers() const { return false; }
    // Rasterizes the receivers in scene order and keeps them as the bake's
    // receivers (texel order); covered atlas texels get alpha 255.
    // `coverage` receives 255 per covered texel. With `overlaps` (RGB maps)
    // the fragments each texel's last one overwrote are kept as well.
    virtual bool RasterReceivers(const std::vector<ReceiverInstance> &, bool /*overlaps*/,
                                 std::vector<std::uint8_t> *, std::string *error) {
        if (error) *error = "GPU receiver raster is unsupported";
        return false;
    }
    // Gutter dilation (DilateFourNeighbours) of the atlas, then its readback
    // into `rgba` (left empty when the atlas stays on the GPU).
    virtual bool Finish(std::uint32_t, std::vector<std::uint8_t> *, std::uint64_t *, std::string *error) {
        if (error) *error = "GPU finish is unsupported";
        return false;
    }
    // An overwritten receiver fragment: its scene-order triangle number and
    // instance (chart).
    struct RasterFragment {
        Receiver receiver;
        std::uint32_t chart = 0u;
        std::uint32_t ordinal = 0u;
    };
    // Reads back what RasterReceivers left on the GPU: the receivers in
    // texel order with their charts and, when it kept overlaps, each
    // receiver's overlapped fragments (scene order), receiver i owning
    // overlaps [overlapEnds[i - 1], overlapEnds[i]).
    virtual bool ReadRasterReceivers(std::vector<Receiver> *, std::vector<std::uint32_t> * /*charts*/,
                                     std::vector<std::uint32_t> * /*overlapEnds*/,
                                     std::vector<RasterFragment> * /*overlaps*/, std::string *error) {
        if (error) *error = "GPU receiver raster is unsupported";
        return false;
    }
    // BeginLight over every receiver of RasterReceivers.
    virtual bool BeginAllReceivers(std::string *error) {
        if (error) *error = "GPU receiver raster is unsupported";
        return false;
    }
    virtual bool PrepareCasters(const std::vector<ShadowDraw> &, std::string *) { return true; }
    // Optional GPU planning for global-scope multisample local lights. Chart
    // entries are the first eligible sample, UINT_MAX means absent, and chart
    // IDs outside the table start at zero, matching the reference baker.
    virtual bool CanGenerateReceiverReferences() const { return false; }
    // Spot bounds before the shadow passes: SelectLight picks a light's
    // receivers (as BeginLight or BeginGeneratedLight would, without
    // starting it), QuerySpotBounds queues one sample's texel rectangle and
    // tiles, ReadSpotBounds returns them in order (one wait).
    virtual bool CanQuerySpotBounds() const { return false; }
    virtual bool SelectLight(const std::vector<ReceiverRef> *, const std::vector<std::uint32_t> *, bool,
                             std::string *error) {
        if (error) *error = "GPU spot bounds are unsupported";
        return false;
    }
    virtual bool QuerySpotBounds(const LightSample &, std::string *error) {
        if (error) *error = "GPU spot bounds are unsupported";
        return false;
    }
    struct SpotBounds {
        std::array<std::int32_t, 4u> rect{{0, 0, -1, -1}};
        // Bit y * 64 + x: a queried texel lies in tile (x, y), tiles of
        // max(1, shadow size / 64) texels square.
        std::array<std::uint32_t, 128u> tiles{};
    };
    virtual bool ReadSpotBounds(std::vector<SpotBounds> *, std::string *error) {
        if (error) *error = "GPU spot bounds are unsupported";
        return false;
    }
    virtual bool SetGeometryWithReceiverCharts(const std::vector<Vertex> &,
                     const std::vector<Receiver> &, const std::vector<std::uint32_t> &,
                     const std::vector<std::uint8_t> &, std::string *error) {
        if (error) *error = "GPU receiver generation is unsupported";
        return false;
    }
    virtual bool BeginGeneratedLight(const std::vector<std::uint32_t> &, bool,
                     const LightReceiverBounds &, std::string *error) {
        if (error) *error = "GPU receiver generation is unsupported";
        return false;
    }
};

} // namespace foreverviewer
