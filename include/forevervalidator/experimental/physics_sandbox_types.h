#ifndef FOREVERVALIDATOR_EXPERIMENTAL_PHYSICS_SANDBOX_TYPES_H
#define FOREVERVALIDATOR_EXPERIMENTAL_PHYSICS_SANDBOX_TYPES_H

// This API is experimental. It may change without compatibility guarantees.
// Plain data of the physics sandbox: options, inputs, car and race state,
// render scene and authored scenes. Declares no functions, so code that only
// reads or builds these values links nothing of the simulation.

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <functional>
#include <vector>

#include <forevervalidator/input_state.h>
#include <forevervalidator/validation.h>

namespace forevervalidator::experimental {

enum class PhysicsSandboxErrorCode : std::uint8_t {
    InvalidSandbox,
    InvalidRequest,
    ReplayLoadingFailed,
    MapLoadingFailed,
    SimulationFailed,
    IncompatibleState,
    AllocationFailed,
    UnexpectedFailure,
};

struct PhysicsSandboxError {
    PhysicsSandboxErrorCode code = PhysicsSandboxErrorCode::UnexpectedFailure;
    ValidationError validationError{};
    std::string diagnostic;
};

template<typename T>
using PhysicsSandboxResult =
        DiscriminatedResult<T, PhysicsSandboxError>;

enum class PhysicsSandboxTimelineMode : std::uint8_t {
    RecordedReplay,
    Canonical,
};

struct PhysicsSandboxOptions {
    SimulationBackend backend = SimulationBackend::Reference;
    std::uint32_t tickDurationMs = 10u;
    std::uint32_t prestartDurationMs = 2600u;
    PhysicsSandboxTimelineMode timelineMode =
            PhysicsSandboxTimelineMode::RecordedReplay;
    // Required in canonical mode and unset in recorded-replay mode.
    std::optional<std::uint32_t> simulationHorizonMs;
    // Build the optional map-specific CUDA search module during LoadReplay.
    bool prepareCudaSearchSpecialization = false;
    // Optional installed skin solid used only for presentation. Physics and
    // tuning continue to come from the routed reference vehicle definition.
    std::vector<std::uint8_t> vehicleVisualOverride;
    std::string vehicleVisualOverrideName;
    // Optional replay-opponent visual used by race presentation. It is kept
    // separate from the locally controlled profile vehicle.
    std::vector<std::uint8_t> ghostVehicleVisualOverride;
    std::string ghostVehicleVisualOverrideName;
    bool enableGhostVehicleVisual = false;
    // Optional loose GameData root used by presentation to resolve image
    // payloads that the installed pack references but does not embed.
    std::string gameDataDirectory;
    // Optional reader of loose GameData files by game path, for every scene
    // the sandbox builds (map, race, vehicles, clouds); when set it is used
    // instead of gameDataDirectory (a host's files, not a folder).
    std::function<bool(std::string_view gamePath,
                       std::vector<std::uint8_t> *bytes)> readGameData;
    // Native display gate sampled while deriving static-solid prototypes.
    bool treeAlwaysHighQuality = false;
    // Optional offline United fixed-ad registry from Game.pak. No service calls.
    bool fixedAdvertisingEnabled = false;
    bool advertisingOcclusionQueriesSupported = false;
    // Diagnostic stunt messages are not needed by an interactive race.
    bool retainStuntEvents = true;
    // The race's figure messages in every play mode (the race HUD shows
    // them); otherwise figures are detected only in Stunts.
    bool stuntFigureMessages = false;
};

enum class PhysicsSandboxInputAction : std::uint8_t {
    Unmapped,
    Accelerate,
    Gas,
    Brake,
    Steer,
    SteerLeft,
    SteerRight,
    RaceRunning,
    FinishLine,
    Respawn,
};

enum class PhysicsSandboxInputValueKind : std::uint8_t {
    None,
    Switch,
    Analog,
};

enum class PhysicsSandboxSwitchState : std::uint8_t {
    Released,
    Pressed,
    NonCanonicalActive,
};

struct PhysicsSandboxInputValue {
    PhysicsSandboxInputValueKind kind = PhysicsSandboxInputValueKind::None;
    PhysicsSandboxSwitchState switchState =
            PhysicsSandboxSwitchState::Released;
    AnalogInputState analog = 0;
};

struct PhysicsSandboxInputEvent {
    std::int32_t timeMs = 0;
    PhysicsSandboxInputAction action = PhysicsSandboxInputAction::Unmapped;
    PhysicsSandboxInputValue value{};
};

struct PhysicsSandboxTransform {
    Vector3 basisX{1.0f, 0.0f, 0.0f};
    Vector3 basisY{0.0f, 1.0f, 0.0f};
    Vector3 basisZ{0.0f, 0.0f, 1.0f};
    Vector3 translation{};
};

struct PhysicsSandboxWheelVisualState {
    float spinAngle = 0.0f;
    float suspensionOffsetY = 0.0f;
    PhysicsSandboxTransform surfaceRotation{};
    Vector3 localGroundContactPosition{};
    Vector3 groundContactPosition{};
    std::uint16_t contactMaterialId = 0xffffu;
    bool sliding = false;
};

// The car's physics state as a search reads it, as ForeverValidator's
// condition state: real-time wheel contact and slip rather than the
// presentation's.
struct PhysicsSandboxCarCondition {
    Vector3 localSpeed{};
    bool freeWheeling = false;
    bool sliding = false;
    int gear = 0;
    float rpm = 0.0f;
    float turningRate = 0.0f;
    std::uint32_t turboType = 0u;
    float turboBoostFactor = 0.0f;
    std::array<bool, 4> wheelGroundContact{{false, false, false, false}};
    std::array<bool, 4> wheelSliding{{false, false, false, false}};
    // A surface material id, or 0xffff without contact.
    std::array<std::uint16_t, 4> wheelSurface{{0xffffu, 0xffffu, 0xffffu,
                                               0xffffu}};
};

struct PhysicsSandboxCarState {
    float rotationX = 0.0f;
    float rotationY = 0.0f;
    float rotationZ = 0.0f;
    float rotationW = 1.0f;
    Vector3 position{};
    Vector3 linearSpeed{};
    // Dynamic-body velocity in local coordinates at the completed physics tick.
    Vector3 visualLocalLinearSpeed{};
    Vector3 angularSpeed{};
    Vector3 force{};
    Vector3 torque{};

    // Vehicle signals consumed by the public race-camera controllers. These
    // are exposed with the simulated car state so callers can reproduce the
    // game's airborne, turbo, and gear-transition camera behavior without
    // depending on engine-private vehicle structures.
    float signedSpeed = 0.0f;
    float sideSpeed = 0.0f;
    bool wheelSpeedOverrideActive = false;
    float turbo = 0.0f;
    float turboProgressRatio = 0.0f;
    float dirtIntensity = 0.0f;
    float cameraFlightTransition = 0.0f;
    float pilotHeadRotateX = 0.0f;
    float pilotHeadRotateZ = 0.0f;
    bool burning = false;
    bool gearChanged = false;
    std::uint32_t waterSplashEventCounter = 1u;
    Vector3 waterSplashLocalSpeed{};
    Vector3 waterSplashEventPosition{};
    bool waterSplashEventPositionValid = false;
    float waterSplashVisualIntensity = 0.0f;
    bool continuousWaterSplashActive = false;
    Vector3 continuousWaterSplashPosition{};
    Vector3 continuousWaterSplashVelocity{};
    std::array<bool, 4> wheelContact{{true, true, true, true}};
    std::array<bool, 4> wheelHasSurface{{true, true, true, true}};
    // The car rubbed a wall or another side contact on this tick, which
    // slows it down.
    bool lateralContact = false;
    PhysicsSandboxCarCondition condition{};
    std::array<PhysicsSandboxWheelVisualState, 4> wheelVisuals{};
    // The collision corpus follows the physics surface pose independently
    // from the asynchronously reset wheel presentation used by countdowns.
    std::array<float, 4> wheelCorpusOffsetY{};
    Vector3 cameraSupportUp{0.0f, 1.0f, 0.0f};
    // Original column-basis words for native asynchronous emitter transforms.
    // Reconstructing this matrix from the public quaternion loses rounding.
    std::optional<std::array<float, 9>> corpusRotation;
};

struct PhysicsSandboxCollisionTriangle {
    Vector3 a{};
    Vector3 b{};
    Vector3 c{};
};

struct PhysicsSandboxEllipsoid {
    float rotationX = 0.0f;
    float rotationY = 0.0f;
    float rotationZ = 0.0f;
    float rotationW = 1.0f;
    Vector3 position{};
    Vector3 radii{};
    // The wheel a car shape is (0 front left, 1 front right, 2 rear left,
    // 3 rear right), or -1.
    std::int8_t wheel = -1;
};

struct PhysicsSandboxVector2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct PhysicsSandboxVector4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

enum class PhysicsSandboxScenePurpose : std::uint8_t {
    Environment,
    PlacedBlock,
    SubMobil,
    Clip,
    Helper,
    CheckpointTrigger,
    DedicatedInitialCollision,
    Pylon,
    Decoration,
    Terrain,
    Generated,
};

enum class PhysicsSandboxRenderLayer : std::uint8_t {
    World,
    Background,
};

enum class PhysicsSandboxVehicleVisualTarget : std::uint8_t {
    None,
    Body,
    PilotHead,
    Wheel,
    SecondaryWheel,
    Guard,
    Arm,
};

struct PhysicsSandboxVehicleVisualDriver {
    PhysicsSandboxVehicleVisualTarget target =
            PhysicsSandboxVehicleVisualTarget::None;
    std::uint32_t wheelIndex = 0u;
    PhysicsSandboxTransform restTransform{};
    PhysicsSandboxTransform targetParentRestTransform{};
    PhysicsSandboxTransform targetLocalRestTransform{};
    bool followsSurfaceRotation = false;
    bool absoluteTransform = false;
};

struct PhysicsSandboxVehicleVisualArm {
    PhysicsSandboxTransform visualRestTransform{};
    PhysicsSandboxTransform firstEndpointRestTransform{};
    PhysicsSandboxTransform secondEndpointRestTransform{};
    PhysicsSandboxVehicleVisualDriver firstEndpointDriver{};
    PhysicsSandboxVehicleVisualDriver secondEndpointDriver{};
    Vector3 firstAnchorLocal{};
    Vector3 secondAnchorLocal{};
    float restLength = 1.0f;
    std::uint32_t wheelIndex = 0u;
    bool scalesToEndpoints = false;
    bool followsWheelRotation = false;
};

struct PhysicsSandboxRenderProvenance {
    struct SkinImageRemap {
        std::string sourcePath;
        std::string replacementPrefix;
    };
    struct SkinPackDescriptor {
        std::string name;
        std::string url;
    };

    std::string blockName;
    std::string collection;
    std::string descriptorPath;
    std::string sceneObjectId;
    std::string blockSkinPath;
    std::vector<SkinImageRemap> blockSkinImageRemaps;
    // The parent skin's remaps, applied from the parent pack
    // (blockSkinPackDescriptors[1]).
    std::vector<SkinImageRemap> blockSkinParentImageRemaps;
    std::optional<std::uint64_t> placementIdentity;
    std::optional<std::uint32_t> blockInstanceId;
    std::optional<std::uint32_t> variant;
    std::uint32_t componentIndex = 0u;
    bool authored = false;
    std::array<SkinPackDescriptor, 2u> blockSkinPackDescriptors;
};

struct PhysicsSandboxRenderVertex {
    Vector3 position{};
    Vector3 position1{};
    Vector3 normal{0.0f, 1.0f, 0.0f};
    Vector3 normal1{0.0f, 1.0f, 0.0f};
    PhysicsSandboxVector4 tangent{1.0f, 0.0f, 0.0f, 1.0f};
    Vector3 binormal{0.0f, 0.0f, 1.0f};
    PhysicsSandboxVector4 color{1.0f, 1.0f, 1.0f, 1.0f};
    PhysicsSandboxVector2 uv0{};
    PhysicsSandboxVector2 uv1{};
    PhysicsSandboxVector2 uv2{};
};

struct PhysicsSandboxRenderSubset {
    std::uint32_t indexOffset = 0u;
    std::uint32_t indexCount = 0u;
    std::uint32_t materialSlot = 0u;
};

struct PhysicsSandboxRenderVisualSplit {
    std::uint32_t indexStart = 0u;
    std::uint32_t vertexStart = 0u;
    Vector3 boundsCenter{};
    Vector3 boundsHalfExtents{};
};

enum class PhysicsSandboxVertexColorUpload {
    Unspecified,
    ClassicStatic,
    ClassicDynamic,
};

struct PhysicsSandboxRenderMesh {
    std::uint64_t id = 0u;
    std::vector<PhysicsSandboxRenderVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<PhysicsSandboxRenderSubset> subsets;
    std::uint32_t subVisualVertexCount = 0u;
    std::uint32_t subVisualCount = 1u;
    std::optional<Vector3> boundsCenter;
    std::optional<Vector3> boundsHalfExtents;
    Vector3 boundsMin{};
    Vector3 boundsMax{};
    bool hasNormals = false;
    bool hasPosition1 = false;
    bool hasNormal1 = false;
    bool hasTangents = false;
    bool hasVertexColors = false;
    PhysicsSandboxVertexColorUpload vertexColorUpload =
            PhysicsSandboxVertexColorUpload::Unspecified;
    bool hasUv0 = false;
    bool hasUv1 = false;
    bool hasUv2 = false;
    bool sprite = false;
    std::uint32_t spriteRecordStride = 0u;
    std::uint32_t spriteFlags = 0u;
    Vector3 spriteGlobalDirection{0.0f, 1.0f, 0.0f};
    PhysicsSandboxVector2 spritePivotPoint{};
    std::uint32_t spriteAtlasGridU = 1u;
    std::uint32_t spriteAtlasGridV = 1u;
    bool nativeVertexPrelightEligible = false;
    bool nativeUnitVectorCompressionEligible = false;
    std::optional<std::uint32_t> nativeVertexPrelightSplitCount;
    std::vector<PhysicsSandboxRenderVisualSplit> nativeVisualSplits;
    // Known absent CPlugVisual +76 data, not a geometry-derived cone test.
    // False leaves the native face-culling lifecycle unknown.
    bool nativeFaceCullDisabled = false;
};

struct PhysicsSandboxMaterialBitmap {
    struct ReplacementImage {
        std::string path;
        std::string archiveEntry;
    };

    std::string samplerName;
    std::string sourcePath;
    std::string logicalSourcePath;
    std::string imageSourcePath;
    std::optional<ReplacementImage> replacementImage;
    std::uint32_t bitmapClassId = 0u;
    std::uint32_t renderClassId = 0u;
    std::uint32_t archivedFlags4c = 0u;
    std::uint32_t archivedFlags50 = 0u;
    std::optional<std::uint32_t> archivedFlags54;
    std::uint32_t archivedSamplerFlags = 0x605u;
    std::uint32_t archivedSamplerBorderColor = 0u;
    std::uint32_t archivedTextureOperation = 1u;
    float archivedMipMapLodBias = 0.0f;
    float archivedBitmapMipMapLodBias = 0.0f;
    float archivedBumpScale = 1.0f;
    float archivedBumpMipScale = 0.5f;
    std::uint32_t archivedBitmapBorderColor = 0u;
    float archivedMipMapLowerAlpha = 0.0f;
    std::vector<float> archivedMipAlphaFadeFactors;
    std::optional<std::uint32_t> shaderTextureApplyIndex;
    std::optional<std::uint32_t> generatedUv;
    std::optional<std::uint32_t> textureCoordinateIndex;
    std::optional<std::array<float, 6u>> textureCoordinateTransform;
    std::optional<std::array<float, 16u>> textureCoordinateMatrix;
    std::optional<std::uint32_t> textureIndex;
    std::optional<std::uint32_t> fileGenKind;
    std::vector<std::uint32_t> fileGenIntegerParameters;
    std::vector<std::array<float, 4u>> fileGenVectorParameters;
    std::vector<float> fileGenFloatParameters;
    std::optional<std::uint32_t> hemisphereLayout;
    std::optional<float> hemisphereRadius;
    std::optional<float> hemisphereUnderBlend;
    std::optional<std::uint32_t> lightFromMapMinimumAtlasGrid;
    std::optional<std::uint32_t> lightFromMapMaximumAtlasGrid;
    std::optional<std::array<float, 2u>> lightFromMapObjectYRange;
    std::optional<std::array<std::uint16_t, 4u>> lightFromMapVisibleFilters;
    std::optional<std::array<float, 2u>> lightFromMapRgbRange;
    std::optional<std::array<float, 2u>> lightFromMapAmbientDiffuseRange;
    std::optional<std::array<float, 2u>> lightFromMapDynamicRange;
    std::optional<float> lightOccProjectionExtent;
    std::optional<float> lightOccUnderBlend;
    std::string lightOccSourceBitmapPath;
    std::optional<std::array<float, 7u>> waterFrustum;
    std::optional<std::uint32_t> cameraRenderFlags;
    std::optional<std::uint32_t> cameraRenderPostFlags;
    std::optional<std::array<std::uint16_t, 4u>> cameraRenderVisibleFilters;
    std::optional<std::array<float, 12u>> waterCameraTransform;
    std::optional<std::uint32_t> waterClearColor;
    std::string waterFogImageSourcePath;
    std::uint32_t waterFogBitmapFlags4c = 0u;
    std::uint32_t waterFogBitmapFlags50 = 0u;
    std::optional<float> waterFogDepth;
    std::optional<std::uint32_t> waterFlags;
    std::array<std::uint16_t, 4u> waterVisibleFilters{824u, 0u, 824u, 0u};
    std::optional<float> waterMinimumHeight;
    std::optional<float> waterWaveStep;
    std::optional<float> waterNormalScaleX;
    std::optional<float> waterNormalScaleY;
};

struct PhysicsSandboxRenderTexture {
    struct MipLevel {
        std::uint32_t width = 0u;
        std::uint32_t height = 0u;
        std::vector<std::uint8_t> rgbaPixels;
        std::optional<bool> nativeBlendFromOpacityEligible;
    };

    std::uint64_t id = 0u;
    std::string sourcePath;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::vector<std::uint8_t> rgbaPixels;
    std::vector<MipLevel> mipLevels;
    std::optional<bool> nativeBlendFromOpacityEligible;
    // The image file itself when its texels are not decoded on the CPU
    // (then rgbaPixels and the levels' pixels are empty, their sizes set):
    // 1 DDS, 2 TGA. Renderers decode it on the GPU.
    std::shared_ptr<const std::vector<std::uint8_t>> encoded;
    std::uint8_t encodedKind = 0u;
};

struct PhysicsSandboxShaderLoad {
    std::string name;
    std::array<std::uint32_t, 4u> descriptorWords{};
};

struct PhysicsSandboxShaderProgram {
    bool usesFileReference = false;
    std::string sourcePath;
    std::string selectedPath;
    std::uint32_t classId = 0u;
    std::string source;
    std::optional<std::uint32_t> outputAlphaTextureApplyIndex;
    std::vector<PhysicsSandboxShaderLoad> loads;
    std::vector<std::array<float, 4u>> values;
    std::vector<std::string> skippedSamplers;
};

struct PhysicsSandboxShaderPass {
    std::uint32_t renderState = 0u;
    std::vector<std::string> parameterIds;
    PhysicsSandboxShaderProgram vertexProgram;
    PhysicsSandboxShaderProgram pixelProgram;
};

// Raw ordered address state is separate from successfully decoded images;
// reference presence does not establish readiness or normalized UV state.
struct PhysicsSandboxTextureApply {
    std::uint32_t classId = 0u;
    std::string samplerName;
    bool hasBitmapReference = false;
    std::uint32_t samplerFlags = 0x605u;
    std::uint32_t samplerBorderColor = 0u;
    std::uint32_t textureOperation = 1u;
    float mipMapLodBias = 0.0f;
    float archivedField2c = 1.0f;
    std::uint32_t generatedUv = 0u;
    std::uint32_t textureCoordinateIndex = 0u;
    std::optional<std::array<float, 6u>> textureCoordinateTransform;
    std::optional<std::array<float, 16u>> textureCoordinateMatrix;
};

struct PhysicsSandboxShaderUvFunction {
    bool hasLayerBinding = false;
    bool decoded = false;
    std::string sourcePath;
    std::string selectedPath;
    float period = 1.0f;
    float phase = 0.0f;
    std::uint32_t inputId = UINT32_MAX;
    std::string inputName;
    std::string layerName;
    std::uint32_t signalFlags = 0u;
    std::array<float, 2u> base{};
    std::array<float, 2u> velocity{1.0f, 1.0f};
    std::array<float, 2u> scale{1.0f, 1.0f};
};

struct PhysicsSandboxRenderMaterial {
    std::uint64_t id = 0u;
    std::string sourcePath;
    std::string modelPath;
    std::string shaderPath;
    std::vector<PhysicsSandboxMaterialBitmap> bitmaps;
    std::vector<PhysicsSandboxShaderPass> shaderPasses;
    std::vector<PhysicsSandboxShaderUvFunction> shaderUvFunctions;
    std::uint32_t shaderRequirementFlags = 0u;
    std::optional<std::uint32_t> effectiveShaderRequirementFlags;
    // The renderer selects the actual image/mip after archive decoding.
    // Keep both native load outcomes: ineligible, then eligible opacity format.
    std::array<std::optional<std::uint32_t>, 2u> shaderRequirementsByOpacity;
    bool shaderTransTreeMipEnabled = false;
    std::uint32_t shaderFlags = 0u;
    std::optional<std::uint32_t> shaderShadowReceiverGroupMask;
    std::uint32_t shaderVisibleId = 1u;
    std::uint32_t shaderApplyField = 0x06000001u;
    std::uint32_t shaderApplyField2 = 0x007f007fu;
    std::uint32_t shaderTextureOperationConstant = 0x01010101u;
    std::optional<std::uint32_t> shaderTextureApplyCount;
    std::vector<PhysicsSandboxTextureApply> shaderTextureApplies;
    bool shaderTextureApplySlotsComplete = false;
    bool shaderPassesComplete = false;
    std::array<float, 21u> genericMaterialValues{};
    std::uint32_t genericMaterialFlags = 0u;
    bool hasGenericMaterial = false;
    std::uint8_t surfaceMaterialId = 0u;
    bool water = false;
    bool cubeMap = false;
    bool renderTarget = false;
    bool transparent = false;
    bool additive = false;
    bool shaderDisabled = false;
    std::shared_ptr<const PhysicsSandboxRenderMaterial> nightVariant;
    std::uint32_t shaderClassId = 0u;
};

struct PhysicsSandboxRenderInstance {
    std::uint64_t id = 0u;
    std::uint64_t corpusIdentity = 0u;
    std::uint32_t corpusLightMapBlockCount = 0u;
    std::uint32_t meshIndex = 0u;
    std::uint32_t materialIndex = 0u;
    PhysicsSandboxTransform worldTransform{};
    // Native CHmsZoneVPacker stores each render tree's CPlugTree+0x34
    // bounding box after applying the VPacker location. Preserve that box
    // separately from visual-mesh and whole-corpus collision bounds so
    // PackLightMap can reproduce AllTreesHq's shadow-frustum union.
    Vector3 vpackerTreeBoundsMin{};
    Vector3 vpackerTreeBoundsMax{};
    std::uint32_t vpackerShaderVisibleId = 1u;
    Vector3 corpusBoundsMin{};
    Vector3 corpusBoundsMax{};
    Vector3 vehicleShadowBoundsMin{};
    Vector3 vehicleShadowBoundsMax{};
    Vector3 vehicleShadowBoundsCenter{};
    Vector3 vehicleShadowBoundsHalfExtents{};
    PhysicsSandboxRenderProvenance provenance{};
    PhysicsSandboxScenePurpose purpose =
            PhysicsSandboxScenePurpose::Environment;
    PhysicsSandboxRenderLayer renderLayer =
            PhysicsSandboxRenderLayer::World;
    std::uint32_t lodLevel = 0u;
    float lodFarDistance = 0.0f;
    struct MipBinding {
        std::uint32_t selectorIndex = UINT32_MAX;
        std::uint32_t level = 0u;
    };
    std::vector<MipBinding> mipBindings;
    struct HighMipLeaf {
        Vector3 boundsCenter{};
        Vector3 boundsHalfExtents{};
        PhysicsSandboxTransform parentTransform{};
    };
    // A direct high-detail leaf submitted by RenderStaticGridTree. Its tree
    // box is in parent space, before RenderTree pushes the leaf's local pose.
    std::optional<HighMipLeaf> highMipLeaf;
    struct HighMipVisualPose {
        PhysicsSandboxTransform parentTransform{};
        std::vector<PhysicsSandboxTransform> localTransforms;
    };
    // RenderStaticGridTree composes the parent with the camera before each
    // RenderTree local push. Flattening the world pose changes rounding.
    std::optional<HighMipVisualPose> highMipVisualPose;
    // Direct RenderCorpus traversal starts at the corpus, unlike a packed
    // high-detail branch. Keep its complete local chain through MIP selectors.
    std::optional<HighMipVisualPose> corpusVisualPose;
    // Original tree shader, before viewport wrappers and material fallback.
    std::optional<std::uint32_t> sourceShaderFlags;
    bool visible = true;
    // The decoration's "High" and "Low" trees hold the same surroundings at
    // two levels of detail; the background quality shows one of them.
    // 0: neither, 1: High, 2: Low. backgroundBranchVisible is the visibility
    // with that branch shown.
    std::uint8_t backgroundBranch = 0u;
    bool backgroundBranchVisible = false;
    bool castsShadows = true;
    bool hasVpackerTreeBounds = false;
    // True only for the visual object emitted by CHmsZoneVPacker::AddTree.
    // MIP high-detail instances can retain a useful local box without being
    // separate VPacker objects; the final MIP level is the registered one.
    bool vpackerRegisteredObject = false;
    // Native CHmsZone corpus category 1 (EHmsCorpusCat_StaticVision).
    // PackLightMap's direct shadow render uses this exact zone category.
    bool staticVisionCorpus = false;
    // Native CHmsItem::SetOccluderForLightMap archives physicsFlags bit 22.
    // Keep it separate from ordinary shadow casting: the light-map baker's
    // shadow-caster corpus uses this property, while race-time shadows use
    // castsShadows/shadow groups.
    bool occluderForLightMap = false;
    // Low byte of native CHmsItem::physicsFlags. CHmsZoneVPacker folds this
    // value into its EShadowCaster state when deciding whether the shadow
    // viewport can render the optimized static-tree corpus directly.
    std::uint8_t shadowTexCastedCount = 0u;
    bool shadowTexCastedEnabled = true;
    std::optional<std::uint32_t> shadowReceiverGroupMask;
    std::uint32_t visibleId = 0u;
    bool hasCorpusBounds = false;
    bool hasVehicleShadowBounds = false;
    bool hasVehicleShadowAlignedBounds = false;
    bool dynamicVehicle = false;
    std::uint32_t dynamicVehicleIndex = 0u;
    // The vehicle environment the part draws in (CSceneVehicleEnvironment):
    // 0 both, 1 the open-air one only, 2 the underground one only (a copy
    // of an open-air part with its underground material).
    std::uint8_t vehicleEnvironment = 0u;
    PhysicsSandboxVehicleVisualTarget vehicleVisualTarget =
            PhysicsSandboxVehicleVisualTarget::None;
    std::uint32_t vehicleWheelIndex = 0u;
    std::uint32_t vehicleArmIndex = 0u;
    PhysicsSandboxTransform vehicleTargetRestTransform{};
    PhysicsSandboxTransform vehicleTargetParentRestTransform{};
    PhysicsSandboxTransform vehicleTargetLocalRestTransform{};
    bool vehicleTargetFollowsSurfaceRotation = false;
    bool vehicleTargetAbsolute = false;
    bool dynamicCloud = false;
    std::uint32_t cloudSolidIndex = 0u;
    std::uint32_t cloudRootIndex = 0u;
    // BuildInstances replaces the solid root, and OnRenderBefore replaces
    // only each direct sprite child's translation. Keep its authored basis.
    std::optional<PhysicsSandboxTransform> cloudLocalTransform;
    // RenderVisual filters the tree shader, before selecting its draw shader.
    std::uint32_t shaderVisibleId = 1u;
    // A CFuncTree transform on this instance's tree or an ancestor (windmill
    // blades: CFuncTreeRotate). Each frame the function's value
    // t = frac(time / period + phase) replaces that tree's local rotation
    // (axis, lerp(angleStart, angleEnd, t)) or translation
    // (lerp(from, to, t)); worldTransform is the pose at rest.
    struct FuncTreeAnimation {
        bool rotate = true;
        float period = 1.0f;
        float phase = 0.0f;
        Vector3 axis{1.0f, 0.0f, 0.0f};
        float angleStart = 0.0f;
        float angleEnd = 6.2831855f;
        Vector3 translateFrom{};
        Vector3 translateTo{1.0f, 0.0f, 0.0f};
        std::uint32_t translateFlags = 0u;
        // The animated tree's parent in world space, and its rest local pose.
        PhysicsSandboxTransform parentTransform{};
        PhysicsSandboxTransform restLocalTransform{};
    };
    std::optional<FuncTreeAnimation> funcTreeAnimation;
};

struct PhysicsSandboxVpackerObject {
    Vector3 boundsMin{};
    Vector3 boundsMax{};
    std::uint32_t shaderVisibleId = 1u;
    bool mipRecord = false;
    // Record identity, or the registered parent of a physical MIP member.
    std::uint32_t mipSelectorIndex = UINT32_MAX;
    bool contributesToShadowBounds = true;
    bool incrementsPackedShadowCount = true;
    bool hasPackingBounds = false;
    Vector3 packingBoundsMin{};
    Vector3 packingBoundsMax{};
    Vector3 boundsCenter{};
    Vector3 boundsHalfExtents{};
    bool hasAlignedBounds = false;
    Vector3 packingBoundsCenter{};
    Vector3 packingBoundsHalfExtents{};
    bool hasAlignedPackingBounds = false;
    // CHmsZoneVPacker merges compatible CPlugVisual3D objects per octree
    // cell. Preserve the inputs needed to reconstruct the merged object's
    // culling box without retaining pointers into the source scene graph.
    std::uint32_t packingShaderIndex = UINT32_MAX;
    std::uint32_t packingVertexCount = 0u;
    std::uint32_t packingMode = 0u;
    PhysicsSandboxVector4 packingPlaneY{};
    bool packable = false;
    std::uint32_t sourceInstanceIndex = UINT32_MAX;
    std::uint64_t treeTraversalIndex = 0u;
    std::uint32_t packingTriangleIndexCount = 0u;
    // Preserve AddNewSolid's direct-MIP branch through retired registrations.
    // Logical shadow bounds above are not the selector's registration box.
    bool hasNativeMipRecord = false;
    bool directMipRecord = false;
    Vector3 mipRecordBoundsCenter{};
    Vector3 mipRecordBoundsHalfExtents{};
    // The registered effective shader, before forced shadow substitution.
    // PreLightV changes material/program state, not its archive flag word.
    std::optional<std::uint32_t> packingShaderFlags = std::nullopt;
};

struct PhysicsSandboxVpackerRegistration {
    PhysicsSandboxVpackerObject object;
    std::uint64_t added = 0u;
    std::uint32_t componentOrder = 0u;
    std::optional<std::uint64_t> removed;
    std::uint64_t removalOrder = 0u;
    // Retired sources keep geometry, not live render/collision instances.
    std::uint32_t meshIndex = UINT32_MAX;
    PhysicsSandboxTransform worldTransform{};
    std::vector<std::uint32_t> sourceInstanceIndices;
    // Distinguish AddNewSolid calls sharing one model lifetime/component.
    std::uint64_t corpusOrder = 0u;
    // RegisterObject caches group-one casters even after object removal.
    bool cachesWorldShadowBounds = false;
    // AddNewSolid folds this byte even for registrations later removed.
    std::optional<std::uint8_t> shadowTexCastedCount;
};

struct PhysicsSandboxShadowCorpus {
    Vector3 boundsCenter{};
    Vector3 boundsHalfExtents{};
    PhysicsSandboxTransform worldTransform{};
    std::uint64_t identity = 0u;
    bool staticVision = false;
};

struct PhysicsSandboxVehicleCorpusShape {
    Vector3 restBoundsMin{};
    Vector3 restBoundsMax{};
    std::int32_t wheelIndex = -1;
};

struct PhysicsSandboxPreLightCorpus {
    std::uint64_t identity = 0u;
    std::uint32_t lightMapBlockCount = 0u;
    Vector3 boundsMin{};
    Vector3 boundsMax{};
    // PackLightMap sorts the original GmBoxAligned center and half extents.
    // Reconstructing them from min/max can lose one binary32 ULP.
    Vector3 boundsCenter{};
    Vector3 boundsHalfExtents{};
    bool hasAlignedBounds = false;
    PhysicsSandboxRenderProvenance provenance{};
    PhysicsSandboxScenePurpose purpose =
            PhysicsSandboxScenePurpose::Environment;
};

enum class PhysicsSandboxRenderLightType : std::uint8_t {
    Ball,
    Spot,
    Frustum,
};

struct PhysicsSandboxRenderLight {
    PhysicsSandboxRenderLightType type =
            PhysicsSandboxRenderLightType::Ball;
    Vector3 position{};
    Vector3 direction{0.0f, 0.0f, 1.0f};
    PhysicsSandboxTransform worldTransform{};
    Vector3 baseColor{1.0f, 1.0f, 1.0f};
    Vector3 color{1.0f, 1.0f, 1.0f};
    Vector3 specularColor{1.0f, 1.0f, 1.0f};
    Vector3 shadowColor{1.0f, 1.0f, 1.0f};
    std::uint32_t flags = 0u;
    float radius = 0.0f;
    float specularRadius = 0.0f;
    float shadowRadius = 0.0f;
    float imageRadius = 0.0f;
    float interactionBoundsRadius = 0.0f;
    float innerCosine = 1.0f;
    float outerCosine = 0.0f;
    // The spot's shadow cone (half-angle cosines): projected shadows select
    // their lights and fade with it.
    float shadowInnerCosine = 1.0f;
    float shadowOuterCosine = 0.0f;
    float falloff = 1.0f;
    float intensity = 1.0f;
    float diffuseMultiplier = 1.0f;
    float shadowIntensity = 1.0f;
    float flareIntensity = 1.0f;
    float flareSize = 0.0f;
    float flareZBias = 0.0f;
    float flareMaximumDistance = 0.0f;
    float flareFacingCosine = -1.0f;
    float flareAngleDegrees = 0.0f;
    bool frustumOrthographic = false;
    Vector3 frustumCenter{};
    Vector3 frustumHalfExtents{};
    std::uint32_t frustumFlags = 0u;
    std::string flareBitmapPath;
    std::string projectorBitmapPath;
    std::string sourcePath;
    std::uint32_t lodLevel = 0u;
    std::vector<PhysicsSandboxRenderInstance::MipBinding> mipBindings;
    bool visible = true;
    bool lensFlareEnabled = false;
    bool nightOnly = false;
    // CPlugLight flag 2: the viewport draws the lamp's reflection on the
    // glossy ground under it, on the horizontal plane at reflectionPlaneY
    // (the model root's "PlaneReflect" child, else the light tree's parent
    // origin: light y - its local y).
    bool reflectsOnGround = false;
    float reflectionPlaneY = 0.0f;
    bool dynamicVehicle = false;
    std::uint32_t dynamicVehicleIndex = 0u;
    PhysicsSandboxVehicleVisualTarget vehicleVisualTarget =
            PhysicsSandboxVehicleVisualTarget::None;
    std::uint32_t vehicleWheelIndex = 0u;
    PhysicsSandboxTransform vehicleTargetRestTransform{};
    PhysicsSandboxTransform vehicleTargetParentRestTransform{};
    PhysicsSandboxTransform vehicleTargetLocalRestTransform{};
    bool vehicleTargetFollowsSurfaceRotation = false;
    bool vehicleTargetAbsolute = false;
    bool vehicleBrakeInput = false;
    std::int32_t vehicleVisualLightIndex = -1;
    std::uint32_t attenuationFlags = 0u;
    float attenuationLinear = 0.0f;
    float attenuationQuadratic = 0.0f;
    Vector3 ambientColor{};
    PhysicsSandboxRenderProvenance provenance;
};

struct PhysicsSandboxRenderMipSelector {
    Vector3 boundsMin{};
    Vector3 boundsMax{};
    Vector3 boundsCenter{};
    Vector3 boundsHalfExtents{};
    std::vector<float> levelFarDistances;
    std::vector<Vector3> levelBoundsMin;
    std::vector<Vector3> levelBoundsMax;
    std::vector<bool> levelHasBounds;
    bool hasBounds = false;
    bool hasAlignedBounds = false;
};

struct PhysicsSandboxRenderHighMipBranch {
    std::uint32_t firstInstanceIndex = 0u;
    std::uint32_t instanceCount = 0u;
    Vector3 boundsCenter{};
    Vector3 boundsHalfExtents{};
    PhysicsSandboxTransform parentTransform{};
    // Ancestor local pushes after the registered high-MIP root's parent.
    // Keep them separate: flattening before camera composition changes rounding.
    std::vector<PhysicsSandboxTransform> parentLocalTransforms{};
};

enum class PhysicsSandboxRenderDiagnosticCode : std::uint8_t {
    MissingUv,
    MissingNormal,
    MissingTangent,
    MissingMaterial,
    UnsupportedVisual,
    InvalidTopology,
    CollisionOnlyObjectSkipped,
};

struct PhysicsSandboxVpackerLightRegistration {
    PhysicsSandboxRenderLight light;
    std::uint64_t added = 0u;
    std::uint32_t componentOrder = 0u;
    std::optional<std::uint64_t> removed;
    // Lights enter after all solid corpuses of the owning mobil.
    std::uint64_t corpusOrder = 0u;
    std::uint32_t sourceLightIndex = UINT32_MAX;
};

struct PhysicsSandboxRenderDiagnostic {
    PhysicsSandboxRenderDiagnosticCode code =
            PhysicsSandboxRenderDiagnosticCode::UnsupportedVisual;
    std::string message;
    PhysicsSandboxRenderProvenance provenance{};
};

struct PhysicsSandboxRenderWater {
    std::uint32_t enabled = 0u;
    std::array<float, 3> position{};
    std::array<float, 3> normal{0.0f, 1.0f, 0.0f};
    float renderTileHeight = -1.0f;
    std::vector<std::array<float, 4>> geometryPlanes;
};

struct PhysicsSandboxRenderFog {
    Vector3 color{};
    float start = 0.0f;
    float end = 0.0f;
    float density = 0.0f;
    std::uint32_t flags = 0u;
};

struct PhysicsSandboxRenderAmbient {
    float heightMin = 0.0f;
    float heightMax = 500.0f;
    std::array<float, 3> intensityRgb{1.0f, 1.0f, 1.0f};
    std::string cubeBitmapPath;
    std::string cubeImagePath;
    std::string gradientBitmapPath;
    std::string gradientImagePath;
};

struct PhysicsSandboxRenderDirectionalLight {
    bool shadowFarPointEnabled = false;
    std::array<float, 3> shadowFarPoint{};
    float intensity = 1.0f;
    float shadowIntensity = 1.0f;
    std::array<float, 3> shadowColor{1.0f, 1.0f, 1.0f};
    // GxLight flags (0x10: the sun's lens flare) and FlareIntensity.
    std::uint32_t flags = 0u;
    float flareIntensity = 1.0f;
};

struct PhysicsSandboxVehicleParticleEmitter {
    std::array<float, 3u> zoneScale{1.0f, 1.0f, 1.0f};
    std::uint32_t kind = 0u;
    std::array<std::string, 3u> particleModelPaths;
    std::int32_t materialGroupIndex = -1;
    bool requiresWheelSliding = false;
    bool requiresAllWheelsSliding = false;
    std::int32_t simulationWheelIndex = -1;
    std::int32_t visualTargetIndex = -1;
    // Native local-space flag: transform frame and velocity by the owner.
    std::uint32_t sourceValue = 1u;
    bool eventMode = false;
    std::array<float, 12u> frame{
            1.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 1.0f,
            0.0f, 0.0f, 0.0f};
    std::array<float, 6u> localFreeValues{};
    bool orientFromHorizontalVelocity = false;
    float baseRate = 1.0f;
    std::array<float, 3u> absoluteVelocityRate{};
    float groundedRate = 0.0f;
    std::array<float, 3u> baseDirection{};
    std::array<float, 3u> velocityDirectionScale{};
    std::array<float, 3u> groundedVelocityDirectionScale{};
};

struct PhysicsSandboxVehicleParticleMaterialGroup {
    std::vector<std::uint32_t> materialIds;
};

struct PhysicsSandboxVehicleParticleEnvelope {
    std::array<float, 8u> values{};
    std::uint32_t mode = 0u;
};

struct PhysicsSandboxVehicleParticleColorGradient {
    std::array<float, 14u> values{};
};

struct PhysicsSandboxVehicleParticleType {
    std::string materialPath;
    std::string shaderPath;
    std::uint32_t materialIndex = UINT32_MAX;
    std::uint32_t renderKind = 0u;
    std::uint32_t simulationKind = 0u;
    std::uint32_t standardRenderKind = 0u;
    std::uint32_t multistateRenderKind = 0u;
    bool linkToEmitter = false;
    bool sortSprites = false;
    std::uint32_t atlasMode = 0u;
    std::uint32_t atlasColumns = 1u;
    std::uint32_t atlasRows = 1u;
    std::uint32_t atlasFixedFrame = 0u;
    std::uint32_t maximumParticleCount = 200u;
    std::uint32_t positionKind = 0u;
    std::uint32_t emissionMode = 0u;
    std::uint32_t colorMode = 0u;
    std::uint32_t splashPartCount = 400u;
    std::array<float, 2u> textureScale{{1.0f, 1.0f}};
    std::array<float, 6u> positionValues{{0.0f, 0.0f, 0.0f,
                                          1.0f, 1.0f, 1.0f}};
    std::array<float, 6u> angleValues{};
    float emissionRate = 0.05f;
    float emissionDistance = 2.0f;
    float trailTextureScale = 1.0f;
    float lineSpeedScale = 1.0f;
    std::uint32_t trailRadialSegmentCount = 6u;
    float lifetimeMean = 1.0f;
    float lifetimeSpread = 0.0f;
    float sizeMean = 0.5f;
    float sizeSpread = 0.0f;
    float sizeAspectRatio = 1.0f;
    float sizeEmissionZoneScale = 1.0f;
    float speedMean = 1.0f;
    float speedSpread = 0.0f;
    float rotationMean = 0.0f;
    float rotationSpread = 0.0f;
    float weightMean = 0.0f;
    float weightSpread = 0.0f;
    float alpha = 1.0f;
    float alphaSpread = 0.0f;
    float timeScaleMean = 1.0f;
    float timeScaleSpread = 0.5f;
    float frictionMean = 1.0f;
    float frictionSpread = 0.5f;
    float splashRadiusMean = 1.0f;
    float splashRadiusSpread = 0.3f;
    float splashAngleMean = 60.0f;
    float splashAngleSpread = 20.0f;
    float splashMomentumMinimum = 0.3f;
    float splashMomentumMaximum = 0.7f;
    float splashSpeedMean = 15.0f;
    float splashSpeedSpread = 7.0f;
    bool separateSizeEnvelopeY = false;
    bool sizeUsesEmitterScale = true;
    bool sizeUsesEmitterIntensity = false;
    bool premultiplyAlpha = false;
    bool colorUsesEmitterIntensity = false;
    bool alphaUsesEmitterIntensity = false;
    bool frictionUsesEmitterIntensity = false;
    float frictionIntensityMinimum = 0.0f;
    PhysicsSandboxVehicleParticleEnvelope alphaEnvelope;
    PhysicsSandboxVehicleParticleEnvelope sizeEnvelopeX;
    PhysicsSandboxVehicleParticleEnvelope sizeEnvelopeY;
    PhysicsSandboxVehicleParticleEnvelope intensityEnvelope;
    PhysicsSandboxVehicleParticleColorGradient colorGradient;
    bool multiState = false;
};

// Falling leaves (a CSceneMobilLeaves): its values, the material its quads
// draw with, and its emitters (world ellipsoids) in their attachment order.
struct PhysicsSandboxLeavesEmitter {
    Vector3 position{};
    Vector3 radii{};
};
struct PhysicsSandboxLeaves {
    std::string managerPath;
    std::uint32_t materialIndex = UINT32_MAX;
    float sizeMean = 0.0f;
    float sizeSpread = 0.0f;
    std::uint32_t leafCount = 0u;
    std::uint32_t emitterCapacity = 0u;
    float fallSpeedMean = 0.0f;
    float fallSpeedSpread = 0.0f;
    float spinRateA = 0.0f;
    float spinRateB = 0.0f;
    float swingFrequencyMean = 0.0f;
    float swingFrequencySpread = 0.0f;
    float swingRadiusMean = 0.0f;
    float swingRadiusSpread = 0.0f;
    float lifetimeMs = 0.0f;
    float radius = 0.0f;
    float bend = 0.0f;
    std::vector<PhysicsSandboxLeavesEmitter> emitters;
};

struct PhysicsSandboxVehicleParticleModel {
    std::string sourcePath;
    std::vector<PhysicsSandboxVehicleParticleType> particleTypes;
};

// The blocks the game's underground test can find under and over a car
// (CSceneVehicle's underground state): an underground block's zone, and a
// partly underground block's segment from its face toward open air to its
// face toward the underground.
struct PhysicsSandboxUndergroundZone {
    bool transition = false;
    Vector3 outside{};
    Vector3 inside{};
};

// A block's collision triangle in a column the test can reach, with its
// block's zone (-1: a block above ground).
struct PhysicsSandboxUndergroundTriangle {
    Vector3 a{};
    Vector3 b{};
    Vector3 c{};
    std::int32_t zone = -1;
};

struct PhysicsSandboxUndergroundProbe {
    std::vector<PhysicsSandboxUndergroundZone> zones;
    std::vector<PhysicsSandboxUndergroundTriangle> triangles;
};

struct PhysicsSandboxRenderScene {
    std::vector<PhysicsSandboxRenderMesh> meshes;
    std::vector<PhysicsSandboxRenderTexture> textures;
    std::vector<PhysicsSandboxRenderMaterial> materials;
    std::vector<PhysicsSandboxRenderInstance> instances;
    std::vector<PhysicsSandboxVpackerObject> vpackerObjects;
    std::vector<PhysicsSandboxVpackerRegistration> vpackerHistory;
    std::vector<PhysicsSandboxVpackerLightRegistration> vpackerLightHistory;
    // An empty complete history excludes lights; absent legacy metadata does not.
    bool hasVpackerLightHistory = false;
    std::vector<PhysicsSandboxVehicleCorpusShape> vehicleCorpusShapes;
    std::vector<PhysicsSandboxRenderMipSelector> mipSelectors;
    std::vector<PhysicsSandboxRenderHighMipBranch> highMipBranches;
    std::vector<PhysicsSandboxVehicleVisualArm> vehicleVisualArms;
    std::vector<std::uint32_t> vehicleVisualQualities;
    PhysicsSandboxUndergroundProbe undergroundProbe;
    std::vector<PhysicsSandboxPreLightCorpus> preLightCorpuses;
    // Eligible group-one roots, including collision-only helper corpuses.
    std::vector<PhysicsSandboxShadowCorpus> worldShadowCorpuses;
    bool hasNativeShadowCasterInputs = false;
    std::vector<PhysicsSandboxRenderLight> lights;
    std::vector<PhysicsSandboxRenderDiagnostic> diagnostics;
    std::vector<PhysicsSandboxVehicleParticleMaterialGroup>
            vehicleParticleMaterialGroups;
    std::vector<PhysicsSandboxVehicleParticleEmitter>
            vehicleParticleEmitters;
    std::vector<PhysicsSandboxVehicleParticleModel> vehicleParticleModels;
    std::vector<PhysicsSandboxLeaves> leaves;
    // Explicit loose-octree box supplied by TMUF's challenge light-map setup.
    // Geometry outside this box is stored in the VPacker root cell.
    Vector3 vpackerBoundsMin{};
    Vector3 vpackerBoundsMax{};
    std::uint32_t vpackerLevelX = 0u;
    std::uint32_t vpackerLevelY = 0u;
    std::uint32_t vpackerLevelZ = 0u;
    bool hasVpackerBounds = false;
    std::optional<PhysicsSandboxRenderFog> fog;
    std::optional<PhysicsSandboxRenderAmbient> ambient;
    // Decoration owns the active mood/skin/weather, independently of blocks.
    std::string decorationPackName;
    // Raw CGameCtnCollection +0xac mode passed to native SHmsVPackerCreate.
    std::uint32_t collectionPrelightMode = 0u;
    // Raw collection +0x90 mode selecting packed-only or all shadow receivers.
    std::uint32_t collectionShadowReceiverMode = 0u;
    std::optional<PhysicsSandboxRenderDirectionalLight> directionalLight;
    // Raw collection endpoints; native light-map setup clamps each separately.
    std::array<float, 2> collectionPrelightRange{0.0f, 1.0f};
    // The collection's block grid: a block's width/depth and height (Stadium 32 x 8).
    float collectionSquareSize = 32.0f;
    float collectionSquareHeight = 8.0f;
    bool nightLightsEnabled = false;
    std::optional<PhysicsSandboxRenderWater> water;
};

using PhysicsSandboxRenderSceneHandle =
        std::shared_ptr<const PhysicsSandboxRenderScene>;

// A checkpoint's or the finish's trigger: the world box around it.
struct PhysicsSandboxCheckpointTrigger {
    Vector3 min{};
    Vector3 max{};
    std::string blockName;
};

struct PhysicsSandboxSceneView {
    std::vector<PhysicsSandboxCollisionTriangle> collisionTriangles;
    std::vector<PhysicsSandboxEllipsoid> carEllipsoids;
    std::vector<PhysicsSandboxCheckpointTrigger> checkpointTriggers;
};

struct PhysicsSandboxStateView {
    std::uint64_t tick = 0u;
    std::uint64_t timeMs = 0u;
    std::uint64_t durationMs = 0u;
    MapEnvironment mapEnvironment = MapEnvironment::Unknown;
    std::string mapMood;
    std::string mapName;
    std::string mapAuthor;
    std::string playerNickname;
    std::string vehicleSkinPath;
    std::string avatarPath;
    VehicleModel vehicleModel = VehicleModel::Unknown;
    std::optional<PlayMode> playMode;
    std::optional<std::uint32_t> bronzeTimeMs;
    std::optional<std::uint32_t> silverTimeMs;
    std::optional<std::uint32_t> goldTimeMs;
    std::optional<std::uint32_t> authorTimeMs;
    PhysicsSandboxCarState car{};
    float accelerate = 0.0f;
    float brake = 0.0f;
    float steering = 0.0f;
    std::uint32_t checkpointsCollected = 0u;
    std::uint32_t checkpointsTotal = 0u;
    std::optional<std::uint32_t> lastCheckpointTimeMs;
    std::uint32_t completedLaps = 0u;
    std::uint32_t totalLaps = 1u;
    bool raceCompleted = false;
    std::optional<std::uint32_t> finishTimeMs;
    std::optional<FinishTimeEstimate> finishTime;
    std::uint32_t respawnCount = 0u;
    std::optional<std::uint32_t> stuntsScore;
    // The race's latest figure message (CTrackManiaRace::DisplayStuntMessages).
    struct StuntMessage {
        std::uint32_t raceTimeMs = 0u;
        std::uint32_t figure = 0u;
        std::uint32_t degree = 0u;
        std::uint32_t score = 0u;
        bool straightLanding = false;
        bool reverseLanding = false;
        bool masterJump = false;
        std::uint32_t chain = 0u;
        // The race's combo window then: how long the interface shows it.
        std::uint32_t comboWindowMs = 0u;
    };
    std::optional<StuntMessage> stuntMessage;
    float distanceFromStartMeters = 0.0f;
    // Viewer presentation time is negative during the native race countdown.
    std::int32_t racePresentationTimeMs = 0;
    // Race HUD publication is independent of visible-car interpolation.
    Vector3 raceHudLinearSpeed{};
    // Native race-event time, separate from the refined crossing estimate.
    std::optional<std::uint32_t> raceFinishTimeMs;
    // InputRace's distance feed must not follow visible-car interpolation.
    float raceHudSignedSpeed = 0.0f;
};

// One caller-authored block placement on the archived Challenge.Gbx grid.
// Direction and variant use their archived values; no map file is involved.
struct PhysicsSandboxAuthoredBlock {
    std::string name;
    std::uint32_t x = 0u;
    std::uint32_t y = 0u;
    std::uint32_t z = 0u;
    std::uint32_t direction = 0u;
    std::uint32_t variant = 0u;
    // Ground placements select the block's ground mobil family.
    bool ground = false;
};

// A scene composed in memory by the caller. It is presentation-only: the
// sandbox builds the static render scene and vehicle visual from installed
// assets, exactly as for a replay's map, but does not simulate it.
struct PhysicsSandboxAuthoredScene {
    std::string name;
    MapEnvironment environment = MapEnvironment::Stadium;
    VehicleModel vehicle = VehicleModel::StadiumCar;
    // Decoration mood identifier, such as Sunrise, Day, Sunset, or Night.
    std::string mood = "Day";
    // Block grid size; it must match the environment's decoration size.
    std::array<std::uint32_t, 3u> size{{32u, 32u, 32u}};
    std::vector<PhysicsSandboxAuthoredBlock> blocks;
    // False builds only the blocks above: the environment decoration
    // (stands, terrain, clouds, and its base scene's fog and ambient cube)
    // is not loaded. The mood's sun, sky, and light map still apply.
    bool decoration = true;
};

struct PhysicsSandboxWaterSplashState {
    bool active = false;
    Vector3 position{};
    float intensity = 0.0f;
    Vector3 eventPosition{};
    bool eventPositionValid = false;
};

}  // namespace forevervalidator::experimental

#endif
