#include "app/viewer/native_water_plane.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
unsigned cases = 0, checks = 0, failures = 0;
void Check(bool value, const char *message) {
    ++checks;
    if (!value && ++failures <= 8) std::cerr << message << " at case " << cases << '\n';
}
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    try {
        std::ifstream input(argv[1]), source(argv[2]);
        if (!input || !source) throw std::runtime_error("missing fixture/source");
        std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line);
            std::uint32_t flags, count, background, fog, after, final;
            row >> std::hex >> flags >> count >> background >> fog >> after >> final;
            if (!row) throw std::runtime_error("invalid fixture");
            row >> std::ws;
            if (!row.eof()) throw std::runtime_error("extra fixture words");
            ++cases;
            const auto active = foreverviewer::NativeWaterBackgroundClips(flags) ? count : 0u;
            Check(active == background, "background plane count");
            Check(active == fog, "background fog plane count");
            Check(count == after && count == final, "world plane count restoration");
        }
        Check(cases == 56u, "native corpus extent");
        const std::string renderer(std::istreambuf_iterator<char>(source), {});
        const auto begin = renderer.find("const auto drawWaterCapture =");
        const auto backgroundBind = renderer.find("NativeWaterBackgroundClips(waterBitmap->waterFlags.value_or(0u))", begin);
        const auto backgroundDraw = renderer.find("drawAllCaptured(backgroundOpaque)", begin);
        const auto backgroundFog = renderer.find("drawWaterFog({&backgroundOpaque, &backgroundTransparent, &backgroundAdditive, &backgroundAlphaAdditive})", begin);
        const auto worldBind = renderer.find("bindWaterClipPlane(clipPlane.has_value())", begin);
        const auto worldDraw = renderer.find("drawAllCaptured(worldOpaque)", begin);
        const auto worldFog = renderer.find("drawWaterFog({&worldOpaque, &vehicleOpaque, &clouds, &transparent, &vehicleDistance,\n"
                "                          &additive, &vehicleAdditive, &alphaAdditive, &vehicleAlphaAdditive})", begin);
        const auto reset = renderer.find("bindWaterClipPlane(false)", begin);
        const auto publish = renderer.find("publishWaterCapture(capture)", reset);
        Check(begin < backgroundBind && backgroundBind < backgroundDraw && backgroundDraw < backgroundFog &&
                backgroundFog < worldBind && worldBind < worldDraw && worldDraw < worldFog &&
                worldFog < reset && reset < publish && publish != std::string::npos,
                "production background/world/fog clip scope order");
        Check(renderer.find("if (enabled) glEnable(GL_CLIP_DISTANCE0)", begin) != std::string::npos &&
                renderer.find("else glDisable(GL_CLIP_DISTANCE0)", begin) != std::string::npos &&
                renderer.find("drawState_.Uniform1i(clipEnabledLocation_, enabled ? GL_TRUE : GL_FALSE)", begin) != std::string::npos,
                "clip distance state and shader gate must agree");
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
    std::cout << cases << " native clip-scope cases, " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
