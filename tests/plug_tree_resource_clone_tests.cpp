#include "engine/rendering/plug_tree.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_parameter_types.h"

#include <array>
#include <iostream>
#include <vector>

namespace {
unsigned checks = 0u, failures = 0u, cases = 0u;
std::vector<unsigned> loads;
std::array<CSystemFidFile, 6u> fids;
std::array<CMwNod *, 6u> replacements{};
CMwNod *expectedOwner = nullptr;
unsigned failMask = 0u;
CMwId scopeId = CMwId::CreateFromLocalName("TreeResourceScope");

void Check(bool value, const char *message) {
    ++checks;
    if (!value) {
        if (failures < 16u) std::cerr << message << '\n';
        ++failures;
    }
}

struct Generator : CPlugTreeGenerator {
    unsigned cleanCalls = 0u, copyCalls = 0u;
    const CPlugTree *expectedSource = nullptr;
    void GenerateTree(CPlugTree *) override {}
    void CleanTree(CPlugTree *tree) override {
        ++cleanCalls;
        Check(tree == expectedOwner, "cleanup owner is not the destination");
    }
    void CopyGeneratedTree(const CPlugTree *source, CPlugTree *tree) override {
        ++copyCalls;
        Check(source == expectedSource && tree == expectedOwner,
              "generator copy operands differ");
    }
    void GetOptimizedGroups(CFastBuffer<SPlugTreeOptimGroup *> &,
                            const SPlugTreeOptimCriteria &,
                            const SPlugTreeOptimTravel &,
                            CPlugTree *) override {}
};
}

// The production clone and its parameter-scope visibility run unchanged.
// Resource loading is the boundary; each FID can succeed or fail independently.
extern "C" int
__wrap__ZN20CSystemFidParameters19RemappedLoadFromFidERP6CMwNodP10CSystemFidS1_(
        CMwNod *&out, CSystemFid *fid, CMwNod *owner) {
    for (unsigned index = 0u; index < fids.size(); ++index) {
        if (fid != &fids[index]) continue;
        loads.push_back(index);
        Check(owner == expectedOwner, "resource remap owner is not the clone");
        Check(CSystemFidParameters::GetCurrentParameters().GetParamIdValue(scopeId) == 71u,
              "clone lost the caller's resource scope");
        out = (failMask & (1u << index)) ? nullptr : replacements[index];
        return out != nullptr;
    }
    Check(false, "unexpected resource FID");
    out = nullptr;
    return 0;
}

int main() {
    for (unsigned materialMode = 0u; materialMode < 3u; ++materialMode)
    for (unsigned hasGenerator = 0u; hasGenerator < 2u; ++hasGenerator)
    for (unsigned boundMask = 0u; boundMask < 64u; ++boundMask)
    for (unsigned failureMode = 0u; failureMode < 7u; ++failureMode) {
        ++cases;
        auto shader = MakeMwNod<CPlugShader>();
        auto otherShader = MakeMwNod<CPlugShader>();
        auto material = MakeMwNod<CPlugMaterial>(shader.Get());
        auto otherMaterial = MakeMwNod<CPlugMaterial>(otherShader.Get());
        auto visual = MakeMwNod<CPlugVisual>();
        auto otherVisual = MakeMwNod<CPlugVisual>();
        auto generator = MakeMwNod<Generator>();
        auto otherGenerator = MakeMwNod<Generator>();
        auto function = MakeMwNod<CFuncTree>();
        auto otherFunction = MakeMwNod<CFuncTree>();
        auto surfaceMaterial = MakeMwNod<CPlugMaterial>();
        auto otherSurfaceMaterial = MakeMwNod<CPlugMaterial>();
        const std::array<CMwNod *, 6u> originals{
            shader.Get(), material.Get(), visual.Get(), generator.Get(),
            function.Get(), surfaceMaterial.Get()};
        replacements = {otherShader.Get(), otherMaterial.Get(), otherVisual.Get(),
                        otherGenerator.Get(), otherFunction.Get(), otherSurfaceMaterial.Get()};
        for (unsigned index = 0u; index < originals.size(); ++index) {
            originals[index]->fid = (boundMask & (1u << index)) ? &fids[index] : nullptr;
        }
        failMask = failureMode == 6u ? 0u : (1u << failureMode);
        const auto resolved = [&](unsigned index) -> CMwNod * {
            if (!(boundMask & (1u << index))) return originals[index];
            return (failMask & (1u << index)) ? nullptr : replacements[index];
        };

        auto surface = MakeMwNod<CPlugSurface>();
        Check(surface->SetMaterialCount(1u) != 0, "surface setup failed");
        surface->SetMaterialAt(0u, surfaceMaterial.Get());
        CPlugTree source;
        source.SetVisual(visual.Get(), shader.Get(),
                         materialMode == 1u ? material.Get() : nullptr, 0);
        if (materialMode == 2u) source.SetMaterialPreserveShader(material.Get());
        source.SetSurface(surface.Get());
        source.SetFuncTree(function.Get());
        if (hasGenerator) source.SetGenerator(generator.Get(), 0);
        generator->expectedSource = otherGenerator->expectedSource = &source;
        CPlugTree destination;
        expectedOwner = &destination;
        CSystemFidParameters parameters(CSystemFidParameters::Empty);
        parameters.AddParam(CSystemFidParameters::SParam_Id(
                scopeId, 71u, AnyAssetAudience(), 0));
        const CSystemFidParameters::Scope scope(parameters, 1);
        loads.clear();
        destination.CopyFromModel(&source, cases & 1u);

        std::vector<unsigned> expected;
        const auto expectLoad = [&](unsigned index) {
            if (boundMask & (1u << index)) expected.push_back(index);
        };
        if (hasGenerator) expectLoad(3u);
        const bool generated = hasGenerator && resolved(3u) != nullptr;
        if (!generated) {
            expectLoad(materialMode == 1u ? 1u : 0u);
            expectLoad(2u);
            if (materialMode == 2u) expectLoad(1u);
            expectLoad(5u);
            Check(destination.Visual() == resolved(2u), "visual was shared instead of remapped");
            if (resolved(2u) != nullptr) {
                if (materialMode == 1u) {
                    Check(destination.Material() == resolved(1u), "material was shared instead of remapped");
                    if (resolved(1u) != nullptr) {
                        Check(destination.Shader() == static_cast<CPlugMaterial *>(resolved(1u))->GetSupportedShader(),
                              "clone did not use the remapped material's shader");
                    }
                } else if (resolved(0u) != nullptr) {
                    Check(destination.Shader() == resolved(0u), "direct shader was shared instead of remapped");
                }
            }
            if (materialMode == 2u) {
                Check(destination.Material() == resolved(1u), "direct-shader material metadata was lost");
                Check(destination.MaterialPreservesDirectShader() == (resolved(1u) != nullptr),
                      "direct-shader preservation state differs");
            }
            Check(destination.Surface() != nullptr && destination.Surface() != surface.Get(),
                  "surface was not cloned");
            Check(destination.Surface() != nullptr && destination.Surface()->MaterialAt(0u) == resolved(5u),
                  "surface material remap differs");
        } else {
            Check(destination.Visual() == nullptr && destination.Surface() == nullptr,
                  "generator branch copied ordinary render resources");
        }
        expectLoad(4u);
        Check(loads == expected, "native resource-remap order differs");
        Check(generator->copyCalls + otherGenerator->copyCalls == unsigned(generated),
              "generator copy dispatch differs");
        Check(destination.FunctionTree() == resolved(4u), "function tree remap differs");
        Check(source.Visual() == visual.Get() && source.Surface() == surface.Get(),
              "clone mutated the model resources");
    }

    // Reusing a destination invokes its old generator before model resolution.
    for (unsigned generated = 0u; generated < 2u; ++generated) {
        ++cases;
        auto previous = MakeMwNod<Generator>();
        auto next = MakeMwNod<Generator>();
        CPlugTree source, destination;
        expectedOwner = &destination;
        next->expectedSource = &source;
        destination.SetGenerator(previous.Get(), 0);
        if (generated) source.SetGenerator(next.Get(), 0);
        destination.CopyFromModel(nullptr, 0);
        Check(previous->cleanCalls == 0u, "null model changed the destination");
        destination.CopyFromModel(&source, 0);
        Check(previous->cleanCalls == (generated ? 1u : 2u), "old generator cleanup differs");
        Check(next->copyCalls == generated, "unbound generator was not copied directly");
    }

    for (unsigned oldGenerator = 0u; oldGenerator < 2u; ++oldGenerator) {
        ++cases;
        auto generator = MakeMwNod<CPlugTreeGenSolid>();
        auto previous = MakeMwNod<CPlugTreeGenSolid>();
        auto visual = MakeMwNod<CPlugVisual>();
        auto shader = MakeMwNod<CPlugShader>();
        auto surface = MakeMwNod<CPlugSurface>();
        CPlugTree source, destination;
        source.SetVisual(visual.Get(), shader.Get(), nullptr, 0);
        source.SetSurface(surface.Get());
        source.SetGenerator(generator.Get(), 0);
        auto volatileChild = std::make_unique<CPlugTree>();
        volatileChild->SetIsRooted(0);
        auto volatileGrandchild = std::make_unique<CPlugTree>();
        volatileGrandchild->SetIsRooted(0);
        volatileChild->AddOwnedChild(std::move(volatileGrandchild));
        volatileChild->AddOwnedChild(std::make_unique<CPlugTree>());
        source.AddOwnedChild(std::move(volatileChild));
        source.AddOwnedChild(std::make_unique<CPlugTree>());
        destination.AddOwnedChild(std::make_unique<CPlugTree>());
        auto existingVolatile = std::make_unique<CPlugTree>();
        existingVolatile->SetIsRooted(0);
        destination.AddOwnedChild(std::move(existingVolatile));
        if (oldGenerator) destination.SetGenerator(previous.Get(), 0);
        destination.CopyFromModel(&source, 1);
        Check(destination.Generator() == generator.Get(), "generated clone lost its generator");
        Check(destination.Visual() == visual.Get() && destination.Shader() == shader.Get(),
              "generated clone lost its shared render resources");
        Check(destination.Surface() == surface.Get(), "generated surface should be shared, not cloned");
        Check(destination.GetChildCount() == (oldGenerator ? 2u : 3u),
              "generated child copy incorrectly cleared or copied rooted children");
        CPlugTree *child = destination.GetChild(destination.GetChildCount() - 1u);
        Check(child->GetIsRooted() == 0 && child != source.GetChild(0u),
              "volatile child was not instantiated");
        Check(child->GetChildCount() == 1u && child->GetChild(0u)->GetIsRooted() == 0,
              "generated recursion copied rooted descendants instead of volatile descendants");
    }
    std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n";
    return failures != 0u;
}
