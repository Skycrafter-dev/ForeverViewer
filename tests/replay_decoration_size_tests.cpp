#include "format/pack/block_info_catalog/replay_decoration_size.h"

#include <iostream>

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) {
        std::cerr << message << '\n';
    }
    return condition;
}

bool TestExpandedMapSelectionAndAmbiguity() {
    CatalogDecorationSizeDefinition candidate;
    candidate.mapSize = {45u, 36u, 45u};
    candidate.defaultZoneHeight = 8u;
    candidate.selectedDecorationPath = "Bay\\ConstructionDecoration\\Bay.TMDecoration.Gbx";
    candidate.lightMapPackPath = "LightMap\\HmsPackLightMap\\World.PackLightMap.Gbx";

    const GmNat3 serializedMapSize{100u, 100u, 100u};
    const std::optional<CatalogDecorationSizeDefinition> selected =
            SelectReplayDecorationSizeCandidate(
                    candidate, 1u, serializedMapSize);
    bool okay = Check(
            selected.has_value() && selected->mapSize.x == 100u &&
                    selected->mapSize.y == 100u && selected->mapSize.z == 100u &&
                    selected->defaultZoneHeight == 8u &&
                    selected->selectedDecorationPath ==
                            candidate.selectedDecorationPath &&
                    selected->lightMapPackPath == candidate.lightMapPackPath,
            "expanded replay grid did not override nominal decoration size");

    okay &= Check(
            !SelectReplayDecorationSizeCandidate(
                    candidate, 2u, serializedMapSize),
            "ambiguous decoration candidates were accepted");
    return okay;
}

bool TestMoodIdentifierComesFromDecorationReference() {
    bool okay = true;
    const auto night = ReplayDecorationMoodIdentifierFromReference(
            "Alpine\\ConstructionDecorationMood\\AlpineNight.TMDecorationMood.Gbx",
            "Alpine");
    const auto sunset = ReplayDecorationMoodIdentifierFromReference(
            "Speed\\ConstructionDecorationMood\\SpeedSunset.TMDecorationMood.Gbx",
            "Speed");
    const auto sunrise = ReplayDecorationMoodIdentifierFromReference(
            "Rally\\ConstructionDecorationMood\\RallySunrise.TMDecorationMood.Gbx",
            "Rally");
    const auto legacyDay = ReplayDecorationMoodIdentifierFromReference(
            "Rally\\ConstructionDecorationMood\\RallyDay.TMDecorationMood.Gbx",
            "Rally");
    const auto stadiumDay = ReplayDecorationMoodIdentifierFromReference(
            "Stadium\\ConstructionDecorationMood\\Day.TMDecorationMood.Gbx",
            "Stadium");
    okay &= Check(night == "Night", "composite Night mood was not resolved");
    okay &= Check(sunset == "Sunset", "composite Sunset mood was not resolved");
    okay &= Check(sunrise == "Sunrise", "composite Sunrise mood was not resolved");
    okay &= Check(legacyDay == "Day", "legacy Simple mood did not resolve to Day");
    okay &= Check(stadiumDay == "Day", "unprefixed Stadium mood was not resolved");
    okay &= Check(!ReplayDecorationMoodIdentifierFromReference(
                           "Rally\\ConstructionDecorationSize\\Rally32x32.TMDecorationSize.Gbx",
                           "Rally"),
                  "non-mood reference was accepted");
    return okay;
}

}  // namespace

int main() {
    return TestExpandedMapSelectionAndAmbiguity() &&
                   TestMoodIdentifierComesFromDecorationReference()
            ? 0
            : 1;
}
