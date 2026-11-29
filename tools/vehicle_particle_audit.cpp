#include <filesystem>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <vector>

#include "format/pack/installed/installed_pack_key_catalog.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/pack/default_vehicle_pack_archive.h"
#include "format/pack/installed_vehicle_asset_graph.h"
#include "engine/rendering/plug_material.h"
#include "engine/game/material_render_definition.h"
#include "format/materials/material_render_archive_decoder.h"
#include "app/viewer/native_render_device.h"
#include "format/vehicle_tuning/curve_definition.h"

static std::vector<unsigned char> Read(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return {};
    std::vector<unsigned char> bytes(static_cast<std::size_t>(in.tellg()));
    in.seekg(0);
    in.read(reinterpret_cast<char *>(bytes.data()), bytes.size());
    return bytes;
}

template <typename T> static void Values(const char *name, const T &values) {
    std::cout << name << '=';
    for (const auto &v : values) std::cout << v << ',';
    std::cout << '\n';
}

int main(int argc, char **argv) {
    if (argc != 3 && argc != 4) return 2;
    std::optional<CPlugMaterial::DeviceScope> deviceScope;
    if (argc == 4) deviceScope.emplace(foreverviewer::NativeConfiguredRenderDevice(std::stoul(argv[3])));
    const auto list = Read(std::filesystem::path(argv[1]) / "packlist.dat");
    const auto bytes = Read(std::filesystem::path(argv[1]) / (std::string(argv[2]) + ".pak"));
    InstalledPackKeyCatalog keys;
    CPlugFilePack pack;
    if (!keys.LoadFromMemory(list.data(), list.size(), "TmForever") ||
        !pack.OpenFromMemory(bytes.data(), bytes.size(), keys, argv[2])) return 3;
    const auto graph = InstalledVehicleAssetGraph::ResolveFromPack(pack);
    if (!graph) return 4;
    for (const auto *a : {&graph->collector, &graph->mobil, &graph->vehicleStruct, &graph->tuning})
        std::cout << "vehicleAsset=" << a->logicalPath << " selected=" << a->selectedPath << '\n';
    const auto data = DefaultVehiclePackArchive::LoadFromPack(pack, *graph);
    if (!data) return 4;
    ByteBuffer tuningBytes;
    VehicleTuningArchiveDocument tuningArchive;
    std::vector<VehicleTuningCurveRecord> tuningCurves;
    if (pack.ExtractPath(graph->tuning.selectedPath.c_str(), &tuningBytes) &&
            tuningArchive.Load(std::vector<unsigned char>(tuningBytes.Data(),
                    tuningBytes.Data() + tuningBytes.Size())) == 0 &&
            ReadVehicleTuningCurves(tuningArchive, tuningCurves) == 0) {
        for (const auto &record : tuningCurves) {
            std::cout << "tuningCurve=" << std::hex << record.chunk.ValueForDiagnostic()
                    << std::dec << '/' << record.nodRefIndex << " keys=";
            for (const auto &key : record.keys)
                std::cout << key.position << ':' << key.value << ',';
            std::cout << '\n';
        }
    }
    std::cout << std::setprecision(9);
    std::cout << "waterThresholds=" << data->tuning.water.splashHorizontalSpeedThreshold
              << ',' << data->tuning.water.splashTotalSpeedThreshold << '\n';
    const auto curve = [](const char *name, const auto &definition) {
        std::cout << name << '=';
        if (definition) for (const auto &key : definition->keys)
            std::cout << key.position << ':' << key.value << ',';
        std::cout << '\n';
    };
    curve("waterIntensityCurve", data->tuning.curves.waterSplashIntensityFromSpeed);
    curve("waterVerticalImpulseCurve", data->tuning.curves.splashVerticalImpulse);
    curve("waterHorizontalImpulseCurve", data->tuning.curves.splashHorizontalImpulse);
    std::size_t i = 0;
    for (const auto &g : data->vehicle.particleMaterialGroups) {
        std::cout << "group=" << i++ << '\n';
        Values("materials", g.materialIds);
    }
    i = 0;
    for (const auto &e : data->vehicle.particleEmitters) {
        std::cout << "emitter=" << i++ << " kind=" << e.kind
                  << " wheel=" << e.simulationWheelIndex << " group=" << e.materialGroupIndex
                  << " sliding=" << e.requiresWheelSliding << " allSliding=" << e.requiresAllWheelsSliding
                  << " orientVelocity=" << e.orientFromHorizontalVelocity
                  << " localSpace=" << e.sourceValue << " event=" << e.eventMode
                  << " rate=" << e.baseRate << " overrideRate=" << e.groundedRate << '\n';
        Values("models", e.particleModelPaths);
        Values("frame", e.frame);
        Values("absoluteVelocityRate", e.absoluteVelocityRate);
        Values("baseDirection", e.baseDirection);
        Values("velocityScale", e.velocityDirectionScale);
        Values("overrideVelocityScale", e.groundedVelocityDirectionScale);
    }
    for (const auto &m : data->vehicle.particleModels) {
        std::cout << "model=" << m.sourcePath << '\n';
        i = 0;
        for (const auto &t : m.model.particleTypes) {
            std::cout << "type=" << i++ << " material=" << t.materialPath << " shader=" << t.shaderPath
                      << " kind=" << t.renderKind << " multiState=" << t.multiState
                      << " capacity=" << t.maximumParticleCount << " mode=" << t.emissionMode
                      << " period=" << t.emissionRate << " distance=" << t.emissionDistance
                      << " life=" << t.lifetimeMean << ',' << t.lifetimeSpread
                      << " size=" << t.sizeMean << ',' << t.sizeSpread << " aspect=" << t.sizeAspectRatio
                      << " speed=" << t.speedMean << ',' << t.speedSpread
                      << " weight=" << t.weightMean << ',' << t.weightSpread
                      << " friction=" << t.frictionMean << ',' << t.frictionSpread
                      << " rotationRate=" << t.timeScaleMean << ',' << t.timeScaleSpread
                      << " alpha=" << t.alpha << " colorMode=" << t.colorMode
                      << " sizeIntensity=" << t.sizeUsesEmitterIntensity
                      << " colorIntensity=" << t.colorUsesEmitterIntensity
                      << " alphaIntensity=" << t.alphaUsesEmitterIntensity
                      << " frictionIntensity=" << t.frictionUsesEmitterIntensity
                      << " frictionMinimum=" << t.frictionIntensityMinimum
                      << " positionKind=" << t.positionKind << " emitterSize=" << t.sizeUsesEmitterScale
                      << " zoneScale=" << t.sizeEmissionZoneScale << " trailScale=" << t.trailTextureScale
                      << " lineSpeed=" << t.lineSpeedScale << '\n';
            std::cout << "atlas=" << t.atlasMode << ',' << t.atlasColumns << ','
                      << t.atlasRows << ',' << t.atlasFixedFrame
                      << " premultiplyAlpha=" << t.premultiplyAlpha
                      << " splash=" << t.splashPartCount << ',' << t.splashRadiusMean << ','
                      << t.splashRadiusSpread << ',' << t.splashAngleMean << ','
                      << t.splashAngleSpread << ',' << t.splashMomentumMinimum << ','
                      << t.splashMomentumMaximum << ',' << t.splashSpeedMean << ','
                      << t.splashSpeedSpread << '\n';
            Values("position", t.positionValues);
            Values("textureScale", t.textureScale);
            Values("angles", t.angleValues);
            Values("alphaEnvelope", t.alphaEnvelope.values);
            Values("sizeEnvelopeX", t.sizeEnvelopeX.values);
            Values("sizeEnvelopeY", t.sizeEnvelopeY.values);
            Values("intensityEnvelope", t.intensityEnvelope.values);
            Values("colorGradient", t.colorGradient.values);
            const auto decodedMaterial = t.materialPath.empty() ? std::optional<MaterialRenderDefinition>{}
                    : DecodeMaterialRenderArchive(pack, ("Vehicles" + t.materialPath.substr(t.materialPath.find("\\Media\\"))).c_str());
            if (t.material || decodedMaterial) {
                const auto &r = t.material ? t.material->ReplayRenderDefinition() : *decodedMaterial;
                if (r.ArchivedDeviceWords()) Values("materialDevices", *r.ArchivedDeviceWords());
                std::cout << "materialNight=" << (r.NightVariant() ? r.NightVariant()->ShaderPlainPath() : "<same>") << '\n';
                if (decodedMaterial) {
                    std::cout << "decodedShader=" << decodedMaterial->ShaderPlainPath()
                              << " decodedNight=" << (decodedMaterial->NightVariant()
                                  ? decodedMaterial->NightVariant()->ShaderPlainPath() : "<same>") << '\n';
                }
                std::cout << "shader=" << r.ShaderPlainPath() << " flags=" << std::hex
                          << r.ShaderFlags() << " visible=" << r.ShaderVisibleId()
                          << " apply=" << r.ShaderApplyField()
                          << ',' << r.ShaderApplyField2() << std::dec << '\n';
                for (const auto &f : r.ShaderUvFunctions()) {
                    std::cout << "uvFunction=" << f.sourcePlainPath << " layer=" << f.layerName
                              << " flags=" << std::hex << f.signalFlags << " input=" << f.inputId
                              << std::dec << " decoded=" << f.decoded << " period=" << f.period
                              << " phase=" << f.phase << '\n';
                    Values("uvBase", f.base); Values("uvVelocity", f.velocity); Values("uvScale", f.scale);
                }
                if (r.ShaderFlagsParameter()) Values("shaderFlagsParameter", *r.ShaderFlagsParameter());
                for (const auto &b : r.Bitmaps()) {
                    std::cout << "bitmap=" << b.samplerName << " plain=" << b.plainPath
                              << " image=" << b.imagePlainPath << " flags=" << std::hex
                              << b.archivedFlags4c << ',' << b.archivedFlags50
                              << " sampler=" << b.archivedSamplerFlags
                              << " operation=" << b.archivedTextureOperation << std::dec
                              << " applyIndex=" << b.shaderTextureApplyIndex.value_or(UINT32_MAX)
                              << " tc=" << b.textureCoordinateIndex.value_or(UINT32_MAX)
                              << " generatedUv=" << b.generatedUv.value_or(0u) << '\n';
                    Values("bitmapUv", b.archivedUvTransform);
                    if (b.image) std::cout << "image=" << b.image->plainPath
                            << " selected=" << b.image->selectedPath
                            << " size=" << b.image->width << ',' << b.image->height << '\n';
                    if (b.textureCoordinateTransform)
                        Values("layerUv", *b.textureCoordinateTransform);
                    if (b.textureCoordinateMatrix)
                        Values("layerMatrix", *b.textureCoordinateMatrix);
                }
                for (const auto &p : r.ShaderPasses()) {
                    std::cout << "pass=" << std::hex << p.renderState << std::dec << '\n'
                              << "vertex=" << p.vertexProgram.plainPath << '\n'
                              << "pixel=" << p.pixelProgram.plainPath << '\n';
                    if (!p.pixelProgram.source.empty()) {
                        std::cout << "pixelSourceBegin\n" << p.pixelProgram.source
                                  << "\npixelSourceEnd\n";
                    }
                    if (!p.vertexProgram.source.empty()) {
                        std::cout << "vertexSourceBegin\n" << p.vertexProgram.source
                                  << "\nvertexSourceEnd\n";
                    }
                }
            }
        }
    }
}
