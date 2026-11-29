#include "engine/core/cmw_nod.h"
#include "engine/resources/system_fid.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "format/archive/system_archive_nod.h"

#include <iostream>
#include <vector>

namespace {
unsigned checks = 0u;
unsigned failures = 0u;
void Check(bool ok, const char *message) {
    ++checks;
    if (!ok) {
        ++failures;
        std::cerr << message << '\n';
    }
}

struct ReportingNode : CMwNod {
    CFastBuffer<SManuallyLoadedFid> reports;
    const CSystemFidParameters *current = nullptr;
    CSystemFidParameters *collected = nullptr;
    unsigned calls = 0u;

    void ApplyFidParameters(
            const CSystemFidParameters *source,
            CSystemFidParameters *destination,
            CFastBuffer<SManuallyLoadedFid> &output) override {
        current = source;
        collected = destination;
        ++calls;
        Check(output.empty(), "manual report buffer must start empty");
        output = reports;
        destination->AddAllParamsFrom(*source);
    }
};
}

int main() {
    CSystemFid first, second, third;
    auto *firstChild = new CSystemFid;
    auto *otherFirstChild = new CSystemFid;
    auto *secondChild = new CSystemFid;
    first.ParametrizedAddFid(firstChild);
    first.ParametrizedAddFid(otherFirstChild);
    second.ParametrizedAddFid(secondChild);
    CSystemFidParameters current, collected;
    const CMwId parameterId = CMwId::CreateFromLocalName("ManualFidTest");
    current.AddParam(CSystemFidParameters::SParam_Id(
            parameterId, 7u, AnyAssetAudience(), 0));
    ReportingNode node;
    CMwNod &base = node;
    CFastBuffer<CSystemFid *> deferred, children;
    auto run = [&] {
        CSystemArchiveNod::InternalApplyFidParameters(
                base, current, collected, deferred, children);
        Check(node.current == &current && node.collected == &collected,
              "virtual call must receive the original parameter objects");
        Check(collected.GetParamIdValue(parameterId) == 7u,
              "node collector mutations must survive the call");
    };

    run();
    Check(node.calls == 1u, "empty reports still invoke the node once");
    Check(children.empty() && deferred.empty(), "empty lists stay empty");

    deferred.Values() = {&first, &second, &third, &first};
    children.Values() = {&third, firstChild};
    node.reports.Values() = {{firstChild, 0u}};
    run();
    Check(children.Values() == std::vector<CSystemFid *>{&third, firstChild},
          "existing actual child must not be duplicated");
    Check(deferred.Values() == std::vector<CSystemFid *>{&first, &second, &third},
          "remove only the first deferred match, replacing with last");

    deferred.Values() = {&first, firstChild, &second, &third};
    node.reports.Values() = {{firstChild, 0u}, {otherFirstChild, 0u}};
    run();
    Check(children.Values() ==
                  std::vector<CSystemFid *>{&third, firstChild, otherFirstChild},
          "distinct parametrized children of one base stay distinct");
    Check(deferred.Values() ==
                  std::vector<CSystemFid *>{&third, firstChild, &second},
          "deferred lookup uses loadable identity, not actual child identity");

    for (u32 skip : {1u, 2u, 0x80000000u, 0xffffffffu}) {
        deferred.Values() = {&first, &second, &third};
        children.clear();
        node.reports.Values() = {{secondChild, skip}};
        run();
        Check(children.empty(), "every nonzero flag suppresses child addition");
        Check(deferred.Values() == std::vector<CSystemFid *>{&first, &third},
              "skipped children must still retire their deferred base");
    }

    deferred.Values() = {&first, &first, &second, &third};
    children.clear();
    node.reports.Values() = {
        {firstChild, 1u}, {firstChild, 0u}, {firstChild, 0u},
        {otherFirstChild, 0u}, {secondChild, 0xffffffffu}, {&third, 0u}};
    run();
    Check(deferred.empty(), "repeated reports retire repeated deferred entries");
    Check(children.Values() ==
                  std::vector<CSystemFid *>{firstChild, otherFirstChild, &third},
          "unique additions retain report order and actual FIDs");

    CMwNod plain;
    deferred.Values() = {&third, &first};
    collected.ResetAllParameters();
    const auto before = children.Values();
    CSystemArchiveNod::InternalApplyFidParameters(
            plain, current, collected, deferred, children);
    Check(children.Values() == before && deferred.Values() ==
                  std::vector<CSystemFid *>{&third, &first},
          "base CMwNod Apply is a no-op");
    Check(!collected.HasNonDefaultParameters(), "base Apply does not collect");
    std::cout << checks << " checks, " << failures << " failures\n";
    return failures == 0u ? 0 : 1;
}
