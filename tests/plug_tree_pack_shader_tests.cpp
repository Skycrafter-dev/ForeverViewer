#include "engine/rendering/plug_tree_pack_shader.h"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <utility>
#include <vector>

#include "engine/core/cmw_nod.h"
#include "engine/rendering/plug_material.h"
#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_tree.h"
#include "engine/rendering/plug_visual.h"
#include "engine/rendering/plug_visual_brother_merge.h"
#include "fixtures/native_brother_merge_fixtures.h"

namespace {

class TestSpriteVisual : public CPlugVisualIndexedTriangles {
public:
    bool IsSprite() const override {
        ++probeCount;
        return true;
    }

    mutable unsigned probeCount = 0u;
};

std::uint32_t Bits(float value) {
    std::uint32_t result = 0u;
    std::memcpy(&result, &value, sizeof(result));
    return result;
}

bool Check(bool condition, const char *message) {
    if (!condition) {
        std::cerr << message << '\n';
    }
    return condition;
}

std::unique_ptr<CPlugTree> RenderTree(
        CPlugVisual *visual,
        CPlugShader *shader,
        CPlugMaterial *material,
        CPlugTree::SFlags state = CPlugTree::SFlags{}) {
    auto tree = std::make_unique<CPlugTree>();
    tree->ApplyLoadedState(state);
    tree->SetVisual(visual, shader, nullptr, 0);
    if (material != nullptr) {
        tree->SetMaterialPreserveShader(material);
    }
    return tree;
}

struct NestedSpriteFixture {
    CMwNodRef<TestSpriteVisual> sprite = MakeMwNod<TestSpriteVisual>();
    CMwNodRef<CPlugShaderApply> shader = MakeMwNod<CPlugShaderApply>();
    CMwNodRef<CPlugMaterial> material = MakeMwNod<CPlugMaterial>();
    std::unique_ptr<CPlugTreeVisualMip> mip =
            std::make_unique<CPlugTreeVisualMip>();
    CPlugTree *spriteTree = nullptr;

    NestedSpriteFixture(float firstFar = 128.0f,
                        float secondFar = 4096.0f,
                        CPlugTree::SFlags spriteState = CPlugTree::SFlags{}) {
        auto group = std::make_unique<CPlugTree>();
        auto spriteChild = RenderTree(
                sprite.Get(), shader.Get(), material.Get(), spriteState);
        spriteTree = spriteChild.get();
        group->AddOwnedChild(std::move(spriteChild));
        mip->AddOwnedLevel(std::move(group), firstFar);
        mip->AddOwnedLevel(std::make_unique<CPlugTree>(), secondFar);
    }
};

bool HasNativeTwoLevelDistances(const CPlugTreeVisualMip &mip) {
    return Bits(mip.LevelFarZ(0u)) == 0x44fa0000u &&
           Bits(mip.LevelFarZ(1u)) == 0x44fc8000u;
}

bool TestNativeFormulaAndRepeatedCalls() {
    NestedSpriteFixture authored(128.0f, 4096.0f);
    ApplyNativePackBrotherShaderMipDistances(authored.mip.get(), true);
    bool okay = Check(HasNativeTwoLevelDistances(*authored.mip),
                      "authored 128/4096 distances were not replaced by 2000/2020");
    ApplyNativePackBrotherShaderMipDistances(authored.mip.get(), true);
    okay &= Check(HasNativeTwoLevelDistances(*authored.mip),
                  "repeated native sprite MIP traversal was not stable");

    NestedSpriteFixture descending(128.0f, 256.0f);
    ApplyNativePackBrotherShaderMipDistances(descending.mip.get(), true);
    okay &= Check(HasNativeTwoLevelDistances(*descending.mip),
                  "MIP levels were not updated in native descending order");

    auto exactFormula = std::make_unique<CPlugTreeVisualMip>();
    CMwNodRef<TestSpriteVisual> formulaSprite = MakeMwNod<TestSpriteVisual>();
    CMwNodRef<CPlugShaderApply> formulaShader = MakeMwNod<CPlugShaderApply>();
    CMwNodRef<CPlugMaterial> formulaMaterial = MakeMwNod<CPlugMaterial>();
    auto firstLevel = std::make_unique<CPlugTree>();
    firstLevel->AddOwnedChild(RenderTree(
            formulaSprite.Get(), formulaShader.Get(), formulaMaterial.Get()));
    exactFormula->AddOwnedLevel(std::move(firstLevel), 100.0f);
    for (unsigned long level = 1u; level <= 32u; ++level) {
        exactFormula->AddOwnedLevel(
                std::make_unique<CPlugTree>(),
                100.0f + static_cast<float>(level) * 50.0f);
    }
    ApplyNativePackBrotherShaderMipDistances(exactFormula.get(), true);
    okay &= Check(Bits(exactFormula->LevelFarZ(32u)) == 0x45250000u,
                  "level 32 did not use native double-expression rounding");
    return okay;
}

bool TestWaterReflectionAndCanBePackedGates() {
    NestedSpriteFixture waterOff;
    ApplyNativePackBrotherShaderMipDistances(waterOff.mip.get(), false);
    bool okay = Check(Bits(waterOff.mip->LevelFarZ(0u)) == 0x43000000u &&
                              Bits(waterOff.mip->LevelFarZ(1u)) == 0x45800000u &&
                              waterOff.sprite->probeCount == 0u,
                      "treeAlwaysHighQuality=false rewrote sprite MIP distances");

    CPlugTree::SFlags renderBefore;
    renderBefore.renderBeforeFidParametrization = true;
    NestedSpriteFixture flagged(128.0f, 4096.0f, renderBefore);
    ApplyNativePackBrotherShaderMipDistances(flagged.mip.get(), true);
    okay &= Check(Bits(flagged.mip->LevelFarZ(0u)) == 0x43000000u,
                  "tree flag 0x1000 did not suppress the sprite rewrite");

    NestedSpriteFixture masked;
    masked.shader->SetArchiveFlags(0x00400000u);
    ApplyNativePackBrotherShaderMipDistances(masked.mip.get(), true);
    okay &= Check(Bits(masked.mip->LevelFarZ(0u)) == 0x43000000u,
                  "shader mask 0x00c00000 did not suppress the sprite rewrite");

    NestedSpriteFixture noShader;
    noShader.spriteTree->SetShader(nullptr);
    ApplyNativePackBrotherShaderMipDistances(noShader.mip.get(), true);
    okay &= Check(Bits(noShader.mip->LevelFarZ(0u)) == 0x43000000u,
                  "missing shader did not suppress the sprite rewrite");

    auto noMaterialMip = std::make_unique<CPlugTreeVisualMip>();
    auto noMaterialGroup = std::make_unique<CPlugTree>();
    CMwNodRef<TestSpriteVisual> sprite = MakeMwNod<TestSpriteVisual>();
    CMwNodRef<CPlugShaderApply> shader = MakeMwNod<CPlugShaderApply>();
    noMaterialGroup->AddOwnedChild(
            RenderTree(sprite.Get(), shader.Get(), nullptr));
    noMaterialMip->AddOwnedLevel(std::move(noMaterialGroup), 128.0f);
    noMaterialMip->AddOwnedLevel(std::make_unique<CPlugTree>(), 4096.0f);
    ApplyNativePackBrotherShaderMipDistances(noMaterialMip.get(), true);
    okay &= Check(Bits(noMaterialMip->LevelFarZ(0u)) == 0x43000000u,
                  "missing material did not suppress the sprite rewrite");
    return okay;
}

bool TestMipParentSkipAndNearestAncestor() {
    CMwNodRef<TestSpriteVisual> directSprite = MakeMwNod<TestSpriteVisual>();
    CMwNodRef<CPlugShaderApply> shader = MakeMwNod<CPlugShaderApply>();
    CMwNodRef<CPlugMaterial> material = MakeMwNod<CPlugMaterial>();
    auto direct = std::make_unique<CPlugTreeVisualMip>();
    direct->AddOwnedLevel(
            RenderTree(directSprite.Get(), shader.Get(), material.Get()),
            128.0f);
    direct->AddOwnedLevel(std::make_unique<CPlugTree>(), 4096.0f);
    ApplyNativePackBrotherShaderMipDistances(direct.get(), true);
    bool okay = Check(Bits(direct->LevelFarZ(0u)) == 0x43000000u &&
                              directSprite->probeCount == 0u,
                      "direct CPlugTreeVisualMip child was incorrectly probed");

    auto outer = std::make_unique<CPlugTreeVisualMip>();
    auto outerGroup = std::make_unique<CPlugTree>();
    auto inner = std::make_unique<CPlugTreeVisualMip>();
    CPlugTreeVisualMip *innerView = inner.get();
    auto innerGroup = std::make_unique<CPlugTree>();
    CMwNodRef<TestSpriteVisual> nestedSprite = MakeMwNod<TestSpriteVisual>();
    innerGroup->AddOwnedChild(
            RenderTree(nestedSprite.Get(), shader.Get(), material.Get()));
    inner->AddOwnedLevel(std::move(innerGroup), 128.0f);
    inner->AddOwnedLevel(std::make_unique<CPlugTree>(), 4096.0f);
    outerGroup->AddOwnedChild(std::move(inner));
    outer->AddOwnedLevel(std::move(outerGroup), 64.0f);
    outer->AddOwnedLevel(std::make_unique<CPlugTree>(), 8192.0f);
    ApplyNativePackBrotherShaderMipDistances(outer.get(), true);
    okay &= Check(HasNativeTwoLevelDistances(*innerView),
                  "nearest nested MIP selector was not rewritten");
    okay &= Check(Bits(outer->LevelFarZ(0u)) == 0x42800000u &&
                          Bits(outer->LevelFarZ(1u)) == 0x46000000u,
                  "sprite rewrite escaped to a non-nearest MIP ancestor");
    return okay;
}

bool TestSiblingProbeAndMergeRemovalOrder() {
    CMwNodRef<CPlugShaderApply> shader = MakeMwNod<CPlugShaderApply>();
    CMwNodRef<CPlugMaterial> spriteMaterial = MakeMwNod<CPlugMaterial>();
    CMwNodRef<CPlugMaterial> firstMaterial = MakeMwNod<CPlugMaterial>();
    CMwNodRef<CPlugMaterial> secondMaterial = MakeMwNod<CPlugMaterial>();
    CMwNodRef<CPlugVisualIndexedTriangles> firstVisual =
            MakeMwNod<CPlugVisualIndexedTriangles>();
    CMwNodRef<CPlugVisualIndexedTriangles> secondVisual =
            MakeMwNod<CPlugVisualIndexedTriangles>();
    CMwNodRef<TestSpriteVisual> sprite = MakeMwNod<TestSpriteVisual>();

    auto mip = std::make_unique<CPlugTreeVisualMip>();
    auto group = std::make_unique<CPlugTree>();
    group->AddOwnedChild(RenderTree(
            firstVisual.Get(), shader.Get(), firstMaterial.Get()));
    group->AddOwnedChild(RenderTree(
            secondVisual.Get(), shader.Get(), secondMaterial.Get()));
    group->AddOwnedChild(RenderTree(
            sprite.Get(), shader.Get(), spriteMaterial.Get()));
    mip->AddOwnedLevel(std::move(group), 128.0f);
    mip->AddOwnedLevel(std::make_unique<CPlugTree>(), 256.0f);
    ApplyNativePackBrotherShaderMipDistances(mip.get(), true);
    bool okay = Check(HasNativeTwoLevelDistances(*mip),
                      "merge-removal traversal skipped the following sprite");

    CMwNodRef<TestSpriteVisual> priorSprite = MakeMwNod<TestSpriteVisual>();
    auto priorMip = std::make_unique<CPlugTreeVisualMip>();
    auto priorGroup = std::make_unique<CPlugTree>();
    priorGroup->AddOwnedChild(RenderTree(
            priorSprite.Get(), shader.Get(), spriteMaterial.Get()));
    priorGroup->AddOwnedChild(RenderTree(
            secondVisual.Get(), shader.Get(), secondMaterial.Get()));
    priorMip->AddOwnedLevel(std::move(priorGroup), 128.0f);
    priorMip->AddOwnedLevel(std::make_unique<CPlugTree>(), 256.0f);
    ApplyNativePackBrotherShaderMipDistances(priorMip.get(), true);
    okay &= Check(priorSprite->probeCount == 2u,
                  "earlier non-packable sprite was not re-probed by sibling scan");

    CMwNodRef<TestSpriteVisual> convergingSprite =
            MakeMwNod<TestSpriteVisual>();
    auto convergingMip = std::make_unique<CPlugTreeVisualMip>();
    auto convergingGroup = std::make_unique<CPlugTree>();
    convergingGroup->AddOwnedChild(RenderTree(
            convergingSprite.Get(), shader.Get(), spriteMaterial.Get()));
    convergingGroup->AddOwnedChild(RenderTree(
            secondVisual.Get(), shader.Get(), secondMaterial.Get()));
    convergingMip->AddOwnedLevel(std::move(convergingGroup), 5000.0f);
    convergingMip->AddOwnedLevel(
            std::make_unique<CPlugTree>(), 6000.0f);
    ApplyNativePackBrotherShaderMipDistances(convergingMip.get(), true);
    okay &= Check(HasNativeTwoLevelDistances(*convergingMip) &&
                          convergingSprite->probeCount == 2u,
                  "ordered repeated sprite probes did not converge 5000/6000");

    NestedSpriteFixture singleProbe(5000.0f, 6000.0f);
    ApplyNativePackBrotherShaderMipDistances(singleProbe.mip.get(), true);
    okay &= Check(Bits(singleProbe.mip->LevelFarZ(0u)) == 0x44fa0000u &&
                          Bits(singleProbe.mip->LevelFarZ(1u)) == 0x45bb8000u,
                  "a single sprite probe did not preserve blocked level 1");
    ApplyNativePackBrotherShaderMipDistances(singleProbe.mip.get(), true);
    okay &= Check(HasNativeTwoLevelDistances(*singleProbe.mip),
                  "a second traversal did not reproduce native convergence");

    CMwNodRef<TestSpriteVisual> stoppedSprite = MakeMwNod<TestSpriteVisual>();
    CMwNodRef<CPlugVisualIndexedTriangles> thirdVisual =
            MakeMwNod<CPlugVisualIndexedTriangles>();
    CMwNodRef<CPlugMaterial> thirdMaterial = MakeMwNod<CPlugMaterial>();
    auto stoppedMip = std::make_unique<CPlugTreeVisualMip>();
    auto stoppedGroup = std::make_unique<CPlugTree>();
    stoppedGroup->AddOwnedChild(RenderTree(
            firstVisual.Get(), shader.Get(), firstMaterial.Get()));
    stoppedGroup->AddOwnedChild(RenderTree(
            stoppedSprite.Get(), shader.Get(), spriteMaterial.Get()));
    stoppedGroup->AddOwnedChild(RenderTree(
            thirdVisual.Get(), shader.Get(), thirdMaterial.Get()));
    stoppedMip->AddOwnedLevel(std::move(stoppedGroup), 128.0f);
    stoppedMip->AddOwnedLevel(std::make_unique<CPlugTree>(), 256.0f);
    ApplyNativePackBrotherShaderMipDistances(stoppedMip.get(), true);
    okay &= Check(stoppedSprite->probeCount == 1u,
                  "prior-sibling scan did not stop at first compatible tree");
    return okay;
}

float Float(std::uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

std::vector<GmVec3> Directions(const std::vector<std::uint32_t> &words) {
    std::vector<GmVec3> values;
    for (std::size_t index = 0u; index < words.size(); index += 3u) {
        values.push_back({Float(words[index]), Float(words[index + 1u]),
                          Float(words[index + 2u])});
    }
    return values;
}

CMwNodRef<CPlugVisualIndexedTriangles> FixtureVisual(
        const NativeBrotherVisualFixture &fixture) {
    auto visual = MakeMwNod<CPlugVisualIndexedTriangles>();
    std::vector<GxVertex> vertices(fixture.vertices.size() / 10u);
    static_assert(sizeof(GxVertex) == 40u);
    for (std::size_t index = 0u; index < vertices.size(); ++index) {
        auto &vertex = vertices[index];
        const auto *words = fixture.vertices.data() + index * 10u;
        vertex.position = {Float(words[0]), Float(words[1]), Float(words[2])};
        vertex.normal = {Float(words[3]), Float(words[4]), Float(words[5])};
        for (unsigned channel = 0u; channel < 4u; ++channel) {
            vertex.color[channel] = Float(words[6u + channel]);
        }
    }
    visual->SetOwnedGeometry(std::move(vertices), fixture.indices);
    visual->EnableVertexNormal(fixture.normal);
    visual->EnableVertexColor(fixture.color);
    const auto &box = fixture.box;
    visual->SetBoundingBox({{Float(box[0]), Float(box[1]), Float(box[2])},
                            {Float(box[3]), Float(box[4]), Float(box[5])}});
    for (const auto &words : fixture.texCoords) {
        const std::size_t count = words.size() / 2u;
        auto uv = GxTexCoordSet::Create(GxTexCoordDimension::Two, count != 0u ? count : 1u);
        for (std::size_t index = 0u; index < count; ++index) {
            uv.SetCoordinate(index, {Float(words[index * 2u]), Float(words[index * 2u + 1u]), 0.0f, 0.0f});
        }
        const auto index = visual->AddTexCoordSet(uv);
        if (count == 0u) visual->TexCoordSetAt(index).Resize(0u);
    }
    visual->tangents = Directions(fixture.tangents);
    visual->binormals = Directions(fixture.binormals);
    return visual;
}

template <typename Value>
bool SameWords(const std::vector<Value> &values,
               const std::vector<std::uint32_t> &words) {
    return values.size() * sizeof(Value) == words.size() * sizeof(std::uint32_t) &&
           (words.empty() || std::memcmp(values.data(), words.data(), words.size() * 4u) == 0);
}

bool Matches(const CPlugVisualIndexedTriangles &visual,
             const NativeBrotherVisualFixture &fixture) {
    const auto &box = visual.BoundingBox();
    const std::array<std::uint32_t, 6u> bounds{
            Bits(box.center.x), Bits(box.center.y), Bits(box.center.z),
            Bits(box.halfExtents.x), Bits(box.halfExtents.y), Bits(box.halfExtents.z)};
    if (bounds != fixture.box || visual.HasVertexNormal() != (fixture.normal != 0u) ||
        visual.HasVertexColor() != (fixture.color != 0u) ||
        !SameWords(visual.CanonicalVertices(1, 1, 1), fixture.vertices) ||
        visual.indices != fixture.indices || visual.TexCoordSetCount() != fixture.texCoords.size() ||
        !SameWords(visual.tangents, fixture.tangents) || !SameWords(visual.binormals, fixture.binormals)) {
        return false;
    }
    for (u32 index = 0u; index < visual.TexCoordSetCount(); ++index) {
        const auto &set = visual.TexCoordSetAt(index);
        const auto &words = fixture.texCoords[index];
        if (set.Dimension() != GxTexCoordDimension::Two || set.Count() * 2u != words.size()) return false;
        for (std::size_t vertex = 0u; vertex < set.Count(); ++vertex) {
            const auto value = set.Coordinate4At(vertex);
            if (Bits(value.u) != words[vertex * 2u] || Bits(value.v) != words[vertex * 2u + 1u]) return false;
        }
    }
    return true;
}

bool TestNativeMergeGeometry() {
    bool okay = true;
    for (const auto &fixture : NativeBrotherMergeFixtures) {
        auto destination = FixtureVisual(fixture.destination);
        auto source = FixtureVisual(fixture.source);
        auto merged = MergeNativeBrotherVisuals(*destination, *source, -1);
        okay &= Check(merged != nullptr && Matches(
                static_cast<const CPlugVisualIndexedTriangles &>(*merged), fixture.expected),
                "brother geometry differs from the original executable fixture");
        okay &= Check(Matches(*destination, fixture.destination) && Matches(*source, fixture.source),
                      "brother merge mutated a shared source provider");
    }
    auto destination = MakeMwNod<CPlugVisualIndexedTriangles>();
    auto source = MakeMwNod<CPlugVisualIndexedTriangles>();
    destination->SetOwnedGeometry(std::vector<GxVertex>(65535u), {0u, 65534u, 65535u});
    source->SetOwnedGeometry(std::vector<GxVertex>(2u), {0u, 1u, 65535u});
    auto merged = MergeNativeBrotherVisuals(*destination, *source, -1);
    okay &= Check(merged != nullptr &&
                  static_cast<const CPlugVisualIndexedTriangles &>(*merged).indices ==
                          std::vector<std::uint16_t>{0u, 65534u, 65535u, 65535u, 0u, 65534u},
                  "brother index offsets did not wrap at 16 bits");
    okay &= Check(!MergeNativeBrotherVisuals(*destination, *destination, -1),
                  "aliased AddMerge inputs were accepted without a native proof");
    auto uv = GxTexCoordSet::Create(GxTexCoordDimension::Three, 65535u);
    destination->AddTexCoordSet(uv);
    okay &= Check(!MergeNativeBrotherVisuals(*destination, *source, -1),
                  "unsupported UV layout was partially merged");
    return okay;
}

bool TestNativeMergeTreeOwnership() {
    const auto &fixture = NativeBrotherMergeFixtures.front();
    auto destination = FixtureVisual(fixture.destination);
    auto source = FixtureVisual(fixture.source);
    destination->SetNativeSplits(3u, std::vector<CPlugVisual::SSplit>(3u));
    source->SetNativeSplits(2u, std::vector<CPlugVisual::SSplit>(2u));
    auto firstMaterial = MakeMwNod<CPlugMaterial>();
    auto secondMaterial = MakeMwNod<CPlugMaterial>();
    MaterialRenderDefinition definition;
    definition.SetShaderPaths("shared.Shader.Gbx", "shared-shader-resource");
    definition.InheritShaderBitmapParameter("Diffuse", "same-bitmap-resource");
    MaterialRenderShaderPassDefinition pass;
    pass.pixelProgram.skippedSamplers = {"FakeSpec"};
    definition.ReplaceShaderPasses({pass});
    firstMaterial->SetReplayRenderDefinition(definition);
    secondMaterial->SetReplayRenderDefinition(definition);
    auto authored = std::make_unique<CPlugTree>();
    authored->AddOwnedChild(RenderTree(destination.Get(), firstMaterial->ReplayArchiveShader(), firstMaterial.Get()));
    authored->AddOwnedChild(RenderTree(source.Get(), secondMaterial->ReplayArchiveShader(), secondMaterial.Get()));
    authored->AddOwnedChild(RenderTree(destination.Get(), firstMaterial->ReplayArchiveShader(), nullptr));
    std::unique_ptr<CPlugTree> first(authored->InternalCreateSolidModelInstance());
    std::unique_ptr<CPlugTree> second(authored->InternalCreateSolidModelInstance());
    bool okay = Check(ApplyNativePackBrotherShaders(first.get(), false) == 1u,
                      "treeAlwaysHighQuality=false incorrectly suppressed geometry merging");
    okay &= Check(first->GetChildCount() == 2u && first->GetChild(0)->Visual() == first->GetChild(1)->Visual() &&
                  first->GetChild(0)->Visual() != destination.Get(),
                  "prototype-local shared provider aliases were not retained");
    okay &= Check(first->GetChild(0)->Visual()->NativeSplitCount() == 0u &&
                  first->GetChild(0)->Visual()->NativeSplits().empty() &&
                  first->GetChild(0)->Visual()->NativeFaceCullDisabled() &&
                  destination->NativeSplitCount() == 3u && source->NativeSplitCount() == 2u,
                  "PackShaderRecur did not reset temporary splits without mutating the archive");
    okay &= Check(Matches(*destination, fixture.destination) && Matches(*source, fixture.source) &&
                  second->GetChildCount() == 3u && authored->GetChildCount() == 3u,
                  "sibling merging leaked into another prototype or the archive tree");
    okay &= Check(ApplyNativePackBrotherShaders(first.get(), true) == 0u &&
                  ApplyNativePackBrotherShaders(second.get(), true) == 1u,
                  "repeated or independently instantiated sibling merges were unstable");
    std::unique_ptr<CPlugTree> retained(authored->InternalCreateSolidModelInstance());
    retained->GetChild(1)->AddOwnedChild(std::make_unique<CPlugTree>());
    okay &= Check(ApplyNativePackBrotherShaders(retained.get(), false) == 1u &&
                  retained->GetChildCount() == 3u && retained->GetChild(1)->GetChildCount() == 1u &&
                  retained->GetChild(1)->Visual() == nullptr && retained->GetChild(1)->Shader() == nullptr &&
                  retained->GetChild(1)->Material() == nullptr,
                  "a merged non-leaf lost its children or retained its visual binding");
    return okay;
}

bool TestNativeMergeSplitLifecycle() {
    const auto &fixture = NativeBrotherMergeFixtures.front();
    auto destination = FixtureVisual(fixture.destination);
    auto source = FixtureVisual(fixture.source);
    bool okay = Check(!destination->NativeSplitCount() && !destination->NativeFaceCullDisabled(),
                      "unproved visual lifecycle acquired native metadata");
    auto unknown = MergeNativeBrotherVisuals(*destination, *source, -1);
    okay &= Check(unknown && !unknown->NativeSplitCount() && unknown->NativeFaceCullDisabled(),
                  "clone did not clear face cones or invented unknown split records");
    destination->SetNativeSplits(0u, {});
    source->SetNativeSplits(3u, std::vector<CPlugVisual::SSplit>(3u));
    const GmBoxAligned box{{-0.0f, 1.0f, -2.0f}, {-0.0f, 3.0f, 4.0f}};
    source->SetBoundingBox(box);
    auto merged = MergeNativeBrotherVisuals(*destination, *source, -1);
    if (!Check(merged && merged->NativeSplitCount() == 2u && merged->NativeSplits().size() == 2u,
               "empty destination did not seed a split and append one source split")) return false;
    const auto &splits = merged->NativeSplits();
    okay &= Check(splits[0].indexStart == 0u && splits[0].vertexStart == 0u &&
                  std::memcmp(&splits[0].bounds, &destination->BoundingBox(), sizeof(GmBoxAligned)) == 0 &&
                  splits[1].indexStart == destination->indices.size() &&
                  splits[1].vertexStart == destination->positions.size() &&
                  Bits(splits[1].bounds.center.x) == 0u &&
                  Bits(splits[1].bounds.halfExtents.x) == 0u &&
                  splits[1].bounds.center.y == 1.0f && splits[1].bounds.center.z == -2.0f &&
                  splits[1].bounds.halfExtents.y == 3.0f && splits[1].bounds.halfExtents.z == 4.0f,
                  "merge split starts/bounds differ from 0088db70 identity transport");
    const auto &triangles = static_cast<const CPlugVisualIndexedTriangles &>(*merged);
    auto next = MergeNativeBrotherVisuals(triangles, *source, -1);
    okay &= Check(next && next->NativeSplitCount() == 3u && next->NativeSplits().size() == 3u &&
                  std::memcmp(next->NativeSplits().data(), splits.data(), 2u * sizeof(CPlugVisual::SSplit)) == 0 &&
                  next->NativeSplits().back().vertexStart == triangles.positions.size() &&
                  next->NativeSplits().back().indexStart == triangles.indices.size(),
                  "repeated merge replaced existing splits or expanded the source's splits");
    okay &= Check(destination->NativeSplitCount() == 0u && source->NativeSplitCount() == 3u,
                  "merge mutated the source split metadata");
    destination->SetNativeSplits(2u, {});
    auto incomplete = MergeNativeBrotherVisuals(*destination, *source, -1);
    okay &= Check(!incomplete, "incomplete native split metadata was silently repaired");
    return okay;
}

bool TestNativeMergeIdentityGates() {
    const auto &fixture = NativeBrotherMergeFixtures.front();
    bool okay = true;
    for (unsigned mode = 0u; mode < 13u; ++mode) {
        auto destination = FixtureVisual(fixture.destination);
        auto source = FixtureVisual(fixture.source);
        auto firstMaterial = MakeMwNod<CPlugMaterial>();
        auto secondMaterial = MakeMwNod<CPlugMaterial>();
        MaterialRenderDefinition firstDefinition, secondDefinition;
        firstDefinition.SetShaderPaths("same.Shader.Gbx", "same-resource");
        secondDefinition.SetShaderPaths("same.Shader.Gbx", mode == 0u ? "different-resource" : "same-resource");
        firstDefinition.InheritShaderBitmapParameter("Diffuse", "bitmap-a");
        secondDefinition.InheritShaderBitmapParameter("Diffuse", mode == 1u ? "bitmap-b" : "bitmap-a");
        if (mode == 2u) secondDefinition.InheritShaderFlagsParameter({0u, 0u, 0u, 0u, 1u});
        if (mode >= 11u) {
            MaterialRenderShaderPassDefinition pass;
            firstDefinition.ReplaceShaderPasses({pass});
            (mode == 11u ? pass.vertexProgram : pass.pixelProgram).skippedSamplers = {"FakeSpec"};
            secondDefinition.ReplaceShaderPasses({pass});
        }
        firstMaterial->SetReplayRenderDefinition(firstDefinition);
        secondMaterial->SetReplayRenderDefinition(secondDefinition);
        CPlugTree::SFlags state;
        if (mode == 4u) state.visible = false;
        if (mode == 5u) state.castsShadows = false;
        if (mode == 6u) state.usesLocation = true;
        if (mode == 7u) state.renderBeforeFidParametrization = true;
        if (mode == 8u) secondMaterial->ReplayArchiveShader()->SetArchiveFlags(0x00400000u);
        auto firstDirectShader = MakeMwNod<CPlugShaderApply>();
        auto secondDirectShader = MakeMwNod<CPlugShaderApply>();
        auto root = std::make_unique<CPlugTree>();
        root->AddOwnedChild(RenderTree(destination.Get(), mode == 10u ? firstDirectShader.Get() :
                                       firstMaterial->ReplayArchiveShader(), firstMaterial.Get()));
        root->AddOwnedChild(RenderTree(source.Get(), mode == 10u ? secondDirectShader.Get() :
                                       secondMaterial->ReplayArchiveShader(),
                                       mode == 3u ? firstMaterial.Get() : secondMaterial.Get(), state));
        auto surface = MakeMwNod<CPlugSurface>();
        if (mode == 9u) root->GetChild(1)->SetSurface(surface.Get());
        okay &= Check(ApplyNativePackBrotherShaders(root.get(), false) == 0u && root->GetChildCount() == 2u,
                      "a native sibling state or parameterized shader identity gate was ignored");
    }
    return okay;
}

} // namespace

int main() {
    bool okay = true;
    okay &= TestNativeFormulaAndRepeatedCalls();
    okay &= TestWaterReflectionAndCanBePackedGates();
    okay &= TestMipParentSkipAndNearestAncestor();
    okay &= TestSiblingProbeAndMergeRemovalOrder();
    okay &= TestNativeMergeGeometry();
    okay &= TestNativeMergeTreeOwnership();
    okay &= TestNativeMergeSplitLifecycle();
    okay &= TestNativeMergeIdentityGates();
    return okay ? 0 : 1;
}
