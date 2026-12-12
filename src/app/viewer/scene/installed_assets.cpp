#include "app/viewer/scene/installed_assets.h"

#include "app/viewer/block_skin_images.h"
#include "app/viewer/draw/texture_upload.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/installed_user_content.h"
#include "app/viewer/lightmap_cache_identity.h"
#include "app/viewer/mood_image_binding.h"
#include "app/viewer/native_jpeg_image.h"
#include "app/viewer/native_projector_color.h"
#include "app/viewer/native_projector_image_gpu.h"
#include "app/viewer/native_scene_fx_runtime.h"
#include "app/viewer/native_tga_gpu.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/video_playback.h"
#include "format/archive/archive_class_ids.h"
#include "format/config/light_map_cache_gbx_reader.h"
#include "format/effects/colors_gbx_reader.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/materials/skin_material_remap_catalog.h"
#include "format/materials/tga_image.h"
#include "format/pack/installed/installed_pack_session.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include "format/static_solid/static_solid_light_gbx_decoder.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

std::uint32_t VideoClockMilliseconds() {
    return static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            ProcessUptime()).count());
}

std::shared_ptr<VideoPlayback> OpenGameVideo(const assets::GameFile &file, std::string *error) {
    const std::filesystem::path local = file.LocalPath();
    if (!local.empty()) return VideoPlayback::Open(local, VideoClockMilliseconds, error);
    std::vector<std::uint8_t> bytes;
    if (!file.Read(&bytes)) {
        if (error != nullptr) *error = "video file unavailable";
        return {};
    }
    return VideoPlayback::Open(std::move(bytes), VideoClockMilliseconds, error);
}

bool ExtractInstalledPackFile(const assets::Provider &files,
                              const char *packName,
                              const char *plainPath,
                              std::vector<unsigned char> *output) {
    if (packName == nullptr || plainPath == nullptr || output == nullptr) {
        return false;
    }
    const std::shared_ptr<const CPlugFilePack> pack =
            OpenInstalledPack(files, packName, packName);
    if (!pack) {
        return false;
    }
    const CPlugFilePack &archive = *pack;
    ByteBuffer extracted;
    const bool plainExtracted = archive.ExtractPath(plainPath, &extracted);
    if (!plainExtracted) {
        std::array<char, 2048> selectedPath{};
        const bool selected = archive.SelectedPathForPlainRef(
                plainPath, selectedPath.data(), selectedPath.size());
        const bool selectedExtracted = selected &&
                archive.ExtractPath(selectedPath.data(), &extracted);
        if (RenderDiagnostics::Get().diagnostics &&
            std::strstr(plainPath, "PointsInSphere") != nullptr) {
            std::fprintf(stderr,
                         "pack extract probe root=%s pack=%s plain=%s "
                         "selected=%u selectedPath=%s selectedExtract=%u\n",
                         "packs", packName, plainPath,
                         selected ? 1u : 0u,
                         selected ? selectedPath.data() : "",
                         selectedExtracted ? 1u : 0u);
        }
        if (!selectedExtracted) {
            return false;
        }
    } else if (RenderDiagnostics::Get().diagnostics &&
               std::strstr(plainPath, "PointsInSphere") != nullptr) {
        std::fprintf(stderr,
                     "pack extract probe root=%s pack=%s plain=%s "
                     "plainExtract=1\n",
                     "packs", packName, plainPath);
    }
    output->assign(extracted.Data(), extracted.Data() + extracted.Size());
    return true;
}

bool LoadInstalledColorsEffect(
        const assets::Provider &files,
        forevervalidator::effects::GameInterfaceSceneFxArchive *sceneFx,
        forevervalidator::effects::ColorsConfig *colors,
        std::optional<std::vector<std::uint32_t>> *materialDeviceWords,
        std::string *error) {
    const std::shared_ptr<const CPlugFilePack> gamePack =
            OpenInstalledPack(files, "Game", "Game");
    if (!gamePack) {
        if (error != nullptr) {
            *error = "installed Scene-FX Game pack could not be opened";
        }
        return false;
    }
    const CPlugFilePack &pack = *gamePack;
    // CGbxGame::StartApp selects this application in United. Both subsequent
    // FIDs come from typed archive fields, never from candidate filenames.
    if (!forevervalidator::effects::DecodeInstalledSceneFxGraphFromGameInterface(
                pack, "TrackManiaUnited.TrackMania.Gbx", sceneFx, error)) {
        return false;
    }
    const forevervalidator::effects::SceneFxGraphArchiveReference *reference =
            nullptr;
    for (const auto &candidate : sceneFx->archive.effectReferences) {
        if (NativeSceneFxEffectKindFromClassId(candidate.classId) !=
            NativeSceneFxEffectKind::Colors) {
            continue;
        }
        if (reference != nullptr) {
            if (error != nullptr) {
                *error = "multiple installed Colors effects are unsupported";
            }
            return false;
        }
        reference = &candidate;
    }
    if (reference == nullptr) {
        if (error != nullptr) {
            *error = "installed Scene-FX graph has no Colors effect";
        }
        return false;
    }
    ByteBuffer bytes;
    if (!pack.ExtractPathWithStreamFeedbackStrict(
                reference->selectedPath.c_str(), &bytes) || bytes.Empty()) {
        if (error != nullptr) {
            *error = "installed graph Colors effect could not be extracted";
        }
        return false;
    }
    if (!forevervalidator::effects::DecodeColorsGbx(
                bytes.Data(), bytes.Size(), reference->resolvedPlainPath,
                colors, error)) {
        return false;
    }
    const auto material = DecodeMaterialRenderArchive(
            pack, colors->CapabilityMaterialReference().resolvedPlainPath.c_str());
    if (!material || !material->ArchivedDeviceWords()) {
        if (error != nullptr) {
            *error = "installed Colors material device table is unresolved";
        }
        return false;
    }
    *materialDeviceWords = material->ArchivedDeviceWords();
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "scene fx application=%s interface=%s graph=%s "
                     "colors=%s material=%s deviceEntries=%zu\n",
                     sceneFx->selection.applicationPlainPath.c_str(),
                     sceneFx->selection.interfacePlainPath.c_str(),
                     sceneFx->selection.graphPlainPath.c_str(),
                     reference->resolvedPlainPath.c_str(),
                     colors->CapabilityMaterialReference().resolvedPlainPath.c_str(),
                     (*materialDeviceWords)->size());
    }
    return true;
}

bool LoadInstalledRaceHudControlModel(
        const assets::Provider &files,
        StaticSolidArchiveControlModel *output,
        std::array<float, 2> *masterTextScaleOut,
        std::string *error) {
    if (output == nullptr || masterTextScaleOut == nullptr) return false;
    constexpr const char *DefaultRaceHudPath =
            "Interface\\Mobil\\72C5ADE34EC6B8DB010B97E0C76248701B";
    const char *RaceHudPath = CACHED_GETENV("FOREVERVIEWER_RACE_HUD_PATH");
    if (RaceHudPath == nullptr || RaceHudPath[0] == '\0') {
        RaceHudPath = DefaultRaceHudPath;
    }
    const std::shared_ptr<const CPlugFilePack> gamePack =
            OpenInstalledPack(files, "Game", "Game");
    if (!gamePack) {
        if (error != nullptr) *error = "installed Game pack could not be opened";
        return false;
    }
    const CPlugFilePack &pack = *gamePack;
    const CPlugFileFidContainer_SFileDesc *unitedFontFile = nullptr;
    for (const CPlugFileFidContainer_SFileDesc &candidate : pack.files) {
        if (candidate.classId == TMNF_CLASS_CPlugFontBitmap &&
            (unitedFontFile == nullptr ||
             candidate.uncompressedSize > unitedFontFile->uncompressedSize)) {
            // Game.pak contains the small LED font and the much larger,
            // multi-page United UI font. TextRaceStaticSmall falls back to
            // the latter through CControlBase::GetStyle.
            unitedFontFile = &candidate;
        }
    }
    if (RenderDiagnostics::Get().diagnostics) {
        for (const CPlugFileFidContainer_SFileDesc &candidate : pack.files) {
            if (candidate.classId != 0x0904e000u) continue;
            std::array<char, 2048> candidatePath{};
            if (pack.FileDescPlainPath(
                        &candidate, candidatePath.data(),
                        candidatePath.size())) {
                std::fprintf(stderr,
                             "installed font path=%s bytes=%u\n",
                             candidatePath.data(), candidate.uncompressedSize);
            }
        }
    }
    std::array<char, 2048> selectedPath{};
    if (!pack.SelectedPathForPlainRef(
                RaceHudPath, selectedPath.data(), selectedPath.size())) {
        if (pack.FindFileDescByPath(RaceHudPath) == nullptr ||
            std::strlen(RaceHudPath) >= selectedPath.size()) {
            if (error != nullptr) *error = "installed race HUD archive is missing";
            return false;
        }
        std::memcpy(selectedPath.data(), RaceHudPath,
                    std::strlen(RaceHudPath) + 1u);
    }
    const CPlugFileFidContainer_SFileDesc *file =
            pack.FindFileDescByPath(selectedPath.data());
    if (file == nullptr) {
        if (error != nullptr) *error = "installed race HUD descriptor is missing";
        return false;
    }
    const u32 descriptorIndex = static_cast<u32>(file - pack.files.data());
    StaticSolidArchiveLoadSession session;
    CGameCtnReplayStaticSolidDecodedPayload decoded;
    CGameCtnReplayStaticSolidArchiveDecodeStats stats;
    if (!session.DecodePackFilePayloadWithStreamFeedback(
                pack, *file, descriptorIndex, 0u, RaceHudPath,
                selectedPath.data(), &decoded, &stats)) {
        if (error != nullptr) *error = "installed race HUD archive could not be decoded";
        return false;
    }
    const auto decodeControlStyle = [&](const char *plainPath) {
        std::array<char, 2048> styleSelectedPath{};
        if (!pack.SelectedPathForPlainRef(
                    plainPath, styleSelectedPath.data(),
                    styleSelectedPath.size())) {
            if (RenderDiagnostics::Get().diagnostics) {
                std::fprintf(stderr, "race HUD style missing: %s\n", plainPath);
            }
            return false;
        }
        const CPlugFileFidContainer_SFileDesc *styleFile =
                pack.FindFileDescByPath(styleSelectedPath.data());
        if (styleFile == nullptr) {
            if (RenderDiagnostics::Get().diagnostics) {
                std::fprintf(stderr, "race HUD style descriptor missing: %s => %s\n",
                             plainPath, styleSelectedPath.data());
            }
            return false;
        }
        const u32 styleDescriptorIndex = static_cast<u32>(
                styleFile - pack.files.data());
        CGameCtnReplayStaticSolidDecodedPayload styleDecoded;
        CGameCtnReplayStaticSolidArchiveDecodeStats styleStats;
        const bool decodedOk = session.DecodePackFilePayloadWithStreamFeedback(
                pack, *styleFile, styleDescriptorIndex, 0u, plainPath,
                styleSelectedPath.data(), &styleDecoded, &styleStats) != 0;
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "race HUD style decode: %s => %s class=%08x bytes=%u ok=%d\n",
                         plainPath, styleSelectedPath.data(), styleFile->classId,
                         styleFile->uncompressedSize, decodedOk);
        }
        return decodedOk;
    };
    const auto decodeLooseControlStyle = [&](const char *plainPath) {
        const assets::GameFile path(files, assets::Area::GameData, plainPath);
        std::vector<unsigned char> bytes;
        CGameCtnReplayStaticSolidArchiveDecodeStats styleStats;
        const bool decodedOk = ReadFileBytes(path, &bytes) &&
                session.DecodePlainFilePayload(
                        bytes.data(), static_cast<u32>(bytes.size()),
                        TMNF_CLASS_CControlStyle, plainPath,
                        &styleStats) != 0;
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr,
                         "race HUD loose style decode: %s bytes=%zu ok=%d\n",
                         plainPath, bytes.size(), decodedOk);
        }
        return decodedOk;
    };
    const std::shared_ptr<const CPlugFilePack> openedResourcePack =
            OpenInstalledPack(files, "Resource", "Resource");
    if (!openedResourcePack) {
        if (error != nullptr) *error = "installed Resource pack could not be opened";
        return false;
    }
    const CPlugFilePack &resourcePack = *openedResourcePack;
    constexpr const char *DefaultStylePath =
            "Media\\ControlStyle\\Default.ControlStyle.Gbx";
    std::array<char, 2048> defaultStyleSelectedPath{};
    const CPlugFileFidContainer_SFileDesc *defaultStyleFile = nullptr;
    if (!resourcePack.SelectedPathForPlainRef(
                DefaultStylePath, defaultStyleSelectedPath.data(),
                defaultStyleSelectedPath.size()) ||
        (defaultStyleFile = resourcePack.FindFileDescByPath(
                 defaultStyleSelectedPath.data())) == nullptr) {
        if (error != nullptr) *error = "installed default control style is missing";
        return false;
    }
    CGameCtnReplayStaticSolidDecodedPayload defaultStyleDecoded;
    CGameCtnReplayStaticSolidArchiveDecodeStats defaultStyleStats;
    const u32 defaultStyleDescriptorIndex = static_cast<u32>(
            defaultStyleFile - resourcePack.files.data());
    if (!session.DecodePackFilePayloadWithStreamFeedback(
                resourcePack, *defaultStyleFile, defaultStyleDescriptorIndex,
                0u, DefaultStylePath, defaultStyleSelectedPath.data(),
                &defaultStyleDecoded, &defaultStyleStats) ||
        !decodeControlStyle(
                "Menu\\Media\\StyleSheet\\TMU.StyleSheet.Gbx")) {
        if (error != nullptr) {
            *error = "installed race HUD stylesheet could not be decoded";
        }
        return false;
    }
    const u32 masterNodeStart = session.ControlModel().NodeCount();
    if (!decodeControlStyle(
                "Menu\\Media\\ControlStyle\\United\\"
                "MasterStyle.ControlStyle.Gbx")) {
        if (error != nullptr) {
            *error = "installed race HUD master style could not be decoded";
        }
        return false;
    }
    bool hasMasterTextScale = false;
    for (u32 index = masterNodeStart;
         index < session.ControlModel().NodeCount(); ++index) {
        const StaticSolidArchiveControlNode &node =
                session.ControlModel().Nodes()[index];
        if (node.classId == TMNF_CLASS_CControlStyle &&
            node.hasStyleTextSettings) {
            *masterTextScaleOut = node.styleTextScale;
            hasMasterTextScale = true;
            break;
        }
    }
    if (!hasMasterTextScale ||
        !decodeControlStyle(
                "Menu\\Mobil\\B2E4D2CFFEC23ACE716DFA00AC8A8621C5") ||
        !decodeControlStyle(
                "Menu\\Mobil\\Control\\Frame\\United\\"
                "CardPositionActive.Frame.Gbx") ||
        !decodeControlStyle(
                "Interface\\Mobil\\32A951B6F2CC590DB649702EF9F127B44B") ||
        !decodeControlStyle(
                "Interface\\Mobil\\628310DAA77F97763783547BD44E96D504") ||
        !decodeControlStyle(
                "Interface\\Mobil\\C22FA44C5C9170E2480B4F4F5DE216D373") ||
        !decodeControlStyle(
                "MenuForever\\Media\\ControlStyle\\"
                "TextRaceStaticSmall.ControlStyle.Gbx") ||
        !decodeControlStyle(
                "MenuForever\\Media\\ControlStyle\\"
                "TextRaceChrono.ControlStyle.Gbx") ||
        !decodeControlStyle(
                "MenuForever\\Media\\ControlStyle\\"
                "TextRaceMessage.ControlStyle.Gbx") ||
        !decodeLooseControlStyle(
                "MenuForever/Media/ControlStyle/"
                "TextPlayerCardName.ControlStyle.Gbx") ||
        !decodeLooseControlStyle(
                "MenuForever/Media/ControlStyle/"
                "TextPlayerCardScore.ControlStyle.Gbx") ||
        !decodeControlStyle(
                "MenuForever\\Media\\ControlStyle\\"
                "BgsPlayerCard.ControlStyle.Gbx") ||
        !decodeControlStyle(
                "MenuForever\\Func\\FuncEnum\\"
                "BgsPlayerCard.FuncEnum.Gbx") ||
        !decodeControlStyle(
                "Interface\\Media\\ControlStyle\\"
                "UiDriving_BgCard.ControlStyle.Gbx")) {
        if (error != nullptr) {
            *error = "installed race HUD styles could not be decoded";
        }
        return false;
    }
    std::array<char, 2048> unitedFontPath{};
    if (unitedFontFile == nullptr ||
        !pack.FileDescPlainPath(unitedFontFile, unitedFontPath.data(),
                                unitedFontPath.size())) {
        if (error != nullptr) *error = "installed United font is missing";
        return false;
    }
    CGameCtnReplayStaticSolidDecodedPayload fontDecoded;
    CGameCtnReplayStaticSolidArchiveDecodeStats fontStats;
    const u32 fontDescriptorIndex = static_cast<u32>(
            unitedFontFile - pack.files.data());
    if (!session.DecodePackFilePayloadWithStreamFeedback(
                pack, *unitedFontFile, fontDescriptorIndex, 0u,
                "Menu\\Media\\Font\\United.Font.Gbx",
                unitedFontPath.data(), &fontDecoded, &fontStats)) {
        if (error != nullptr) *error = "installed United font could not be decoded";
        return false;
    }
    constexpr const char *LedFontPlainPath =
            "Interface\\Media\\Font\\Led.Font.Gbx";
    std::array<char, 2048> ledFontSelectedPath{};
    const CPlugFileFidContainer_SFileDesc *ledFontFile = nullptr;
    if (!pack.SelectedPathForPlainRef(
                LedFontPlainPath, ledFontSelectedPath.data(),
                ledFontSelectedPath.size()) ||
        (ledFontFile = pack.FindFileDescByPath(
                 ledFontSelectedPath.data())) == nullptr) {
        if (error != nullptr) *error = "installed LED font is missing";
        return false;
    }
    CGameCtnReplayStaticSolidDecodedPayload ledFontDecoded;
    CGameCtnReplayStaticSolidArchiveDecodeStats ledFontStats;
    const u32 ledFontDescriptorIndex = static_cast<u32>(
            ledFontFile - pack.files.data());
    if (!session.DecodePackFilePayloadWithStreamFeedback(
                pack, *ledFontFile, ledFontDescriptorIndex, 0u,
                LedFontPlainPath, ledFontSelectedPath.data(),
                &ledFontDecoded, &ledFontStats)) {
        if (error != nullptr) *error = "installed LED font could not be decoded";
        return false;
    }
    *output = session.ControlModel();
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr, "race HUD controls nodes=%u children=%u\n",
                     output->NodeCount(), output->ChildCount());
        for (const StaticSolidArchiveControlNode &node : output->Nodes()) {
            std::fprintf(stderr,
                         "race HUD payload=%u node=%u class=%08x id=%s text=%s icon=%s style=%s%u styleId=%s size=%g,%g bounds=%g,%g,%g,%g,%g,%g align=%u,%u children=%u\n",
                         node.key.payload.Index(), node.key.node.Index(),
                         node.classId, node.id.c_str(),
                         node.text.c_str(), node.iconId.c_str(),
                         node.hasStyle ? "" : "none/",
                         node.style.node.Index(),
                         node.styleId.c_str(),
                         node.size[0], node.size[1],
                         node.bounds[0], node.bounds[1], node.bounds[2],
                         node.bounds[3], node.bounds[4], node.bounds[5],
                         node.verticalAlign, node.horizontalAlign,
                         node.childCount);
            if (node.hasEntryFormat) {
                std::fprintf(stderr,
                             "race HUD entry node=%u id=%s format=%u maxChars=%u\n",
                             node.key.node.Index(), node.id.c_str(),
                             node.entryFormat, node.entryMaxCharacters);
            }
            if (node.hasBitmapApplyTransform) {
                std::fprintf(stderr,
                             "race HUD bitmap apply node=%u bitmap=%u transform=%g,%g,%g,%g,%g,%g\n",
                             node.key.node.Index(),
                             node.bitmapApplyBitmap.Index(),
                             node.bitmapApplyTransform[0],
                             node.bitmapApplyTransform[1],
                             node.bitmapApplyTransform[2],
                             node.bitmapApplyTransform[3],
                             node.bitmapApplyTransform[4],
                             node.bitmapApplyTransform[5]);
            }
            if (node.hasStyleTextSettings) {
                std::fprintf(stderr,
                             "race HUD style node=%u font=%u scale=%g,%g modes=%u,%u,%u colors0=%g,%g,%g,%g chars=%s|%s|%s\n",
                             node.key.node.Index(), node.styleFont.Index(),
                             node.styleTextScale[0], node.styleTextScale[1],
                             node.styleTextMode[0], node.styleTextMode[1],
                             node.styleTextMode[2],
                             node.styleTextColor[0][0],
                             node.styleTextColor[0][1],
                             node.styleTextColor[0][2],
                             node.styleTextColor[0][3],
                             node.styleTextCharacters[0].c_str(),
                             node.styleTextCharacters[1].c_str(),
                             node.styleTextCharacters[2].c_str());
            }
            if (node.hasFontMetrics) {
                std::fprintf(stderr,
                             "race HUD font node=%u base=%u ascent=%d glyphs=%zu alignRect=%d [%g,%g,%g,%g]\n",
                             node.key.node.Index(), node.fontBase,
                             node.fontAscent, node.fontGlyphs.size(),
                             node.hasFontAlignmentRect,
                             node.fontAlignmentRect[0],
                             node.fontAlignmentRect[1],
                             node.fontAlignmentRect[2],
                             node.fontAlignmentRect[3]);
                for (const StaticSolidArchiveFontGlyph &glyph :
                     node.fontGlyphs) {
                    if (glyph.character != 'A' && glyph.character != '0' &&
                        glyph.character != '-' && glyph.character != 'a') {
                        continue;
                    }
                    std::fprintf(stderr,
                                 "race HUD glyph char=%u uv=%g,%g,%g,%g metrics=%d,%d,%d,%d,%d page=%u\n",
                                 glyph.character, glyph.textureRect[0],
                                 glyph.textureRect[1], glyph.textureRect[2],
                                 glyph.textureRect[3], glyph.metrics[0],
                                 glyph.metrics[1], glyph.metrics[2],
                                 glyph.metrics[3], glyph.metrics[4],
                                 glyph.page);
                }
            }
            if (node.hasFuncEnumLayout) {
                std::fprintf(stderr,
                             "race HUD enum node=%u layout=%u,%u,%u values=%zu offsets=%zu texture=%g,%g:%g,%g\n",
                             node.key.node.Index(), node.funcEnumLayout[0],
                             node.funcEnumLayout[1], node.funcEnumLayout[2],
                             node.funcEnumValues.size(),
                             node.funcEnumValueOffsets.size(),
                             node.funcEnumTextureMin[0],
                             node.funcEnumTextureMin[1],
                             node.funcEnumTextureMax[0],
                             node.funcEnumTextureMax[1]);
                for (std::size_t index = 0u;
                     index < node.funcEnumValues.size(); ++index) {
                    std::fprintf(stderr,
                                 "race HUD enum value=%zu ref=%u offset=%d\n",
                                 index, node.funcEnumValues[index].Index(),
                                 index < node.funcEnumValueOffsets.size()
                                         ? node.funcEnumValueOffsets[index]
                                         : 0);
                }
            }
        }
        for (const StaticSolidArchiveControlChild &child : output->Children()) {
            std::fprintf(stderr,
                         "race HUD child payload=%u parent=%u child=%u instance=%s archiveT=%g,%g,%g frameT=%g,%g,%g\n",
                         child.parent.payload.Index(),
                         child.parent.node.Index(), child.child.node.Index(),
                         child.instanceId.c_str(),
                         child.archiveTransform[9], child.archiveTransform[10],
                         child.archiveTransform[11], child.frameTransform[9],
                         child.frameTransform[10], child.frameTransform[11]);
        }
    }
    return true;
}

bool ExtractInstalledLightMapMood(
        const assets::Provider &files,
        const std::string &packName,
        const std::string &mood,
        std::vector<unsigned char> *output) {
    if (packName.empty() || output == nullptr) return false;
    const auto lowerAscii = [](std::string value) {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char character) {
                           return static_cast<char>(std::tolower(character));
                       });
        return value;
    };
    std::string packFileName = packName;
    packFileName[0] = static_cast<char>(std::toupper(
            static_cast<unsigned char>(packFileName[0])));
    const std::shared_ptr<const CPlugFilePack> openedPack =
            OpenInstalledPack(files, packFileName, packName);
    if (!openedPack) {
        return false;
    }
    const CPlugFilePack &pack = *openedPack;
    constexpr std::uint32_t LightMapMoodClass = 0x06023000u;
    const std::string moodNeedle = "\\moods\\" + lowerAscii(mood) + "\\";
    const CPlugFileFidContainer_SFileDesc *fallback = nullptr;
    const CPlugFileFidContainer_SFileDesc *selected = nullptr;
    std::array<char, 2048> path{};
    for (const auto &file : pack.files) {
        if (file.classId != LightMapMoodClass ||
            !pack.FileDescPlainPath(&file, path.data(), path.size())) {
            continue;
        }
        const std::string lowerPath = lowerAscii(path.data());
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr,
                         "light-map mood candidate pack=%s path=%s\n",
                         packName.c_str(), path.data());
        }
        if (lowerPath.find(moodNeedle) != std::string::npos) {
            selected = &file;
            break;
        }
        if (lowerPath.rfind("lightmap\\", 0u) == 0u) fallback = &file;
    }
    if (selected == nullptr) selected = fallback;
    if (selected == nullptr ||
        !pack.FileDescPlainPath(selected, path.data(), path.size())) {
        return false;
    }
    ByteBuffer extracted;
    if (!pack.ExtractPath(path.data(), &extracted)) return false;
    output->assign(extracted.Data(), extracted.Data() + extracted.Size());
    return true;
}

bool ExtractInstalledDirectionalSceneLight(
        const assets::Provider &files,
        const std::string &environment,
        const std::string &mood,
        std::vector<unsigned char> *output) {
    if (environment.empty() || output == nullptr) return false;
    const std::string moodPath = environment + "\\Media\\Moods\\" + mood +
            "\\Directional.SceneLight.Gbx";
    if (!mood.empty() && ExtractInstalledPackFile(
                files, environment.c_str(), moodPath.c_str(), output)) {
        return true;
    }
    const std::string basePath = environment +
            "\\Media\\Light\\Directional.SceneLight.Gbx";
    return ExtractInstalledPackFile(
            files, environment.c_str(), basePath.c_str(), output);
}

void ApplyInstalledProjectorLightColors(
        vk::Gpu &gpu,
        sandbox::PhysicsSandboxRenderScene *scene,
        const assets::Provider &files,
        const std::string &environment,
        const assets::GameFile &moodDirectory,
        const std::vector<GameSkinImageRemap> &moodImageRemaps) {
    if (scene == nullptr) return;
    std::unordered_map<std::string, std::optional<MaterialRenderBitmapDefinition>> bitmaps;
    using ImageKey = std::tuple<std::string, std::string, std::uint32_t, std::uint32_t>;
    std::map<ImageKey, std::optional<std::array<std::uint8_t, 3u>>> colors;
    const auto readPacked = [&](const std::string &path, std::vector<unsigned char> *bytes) {
        return ExtractInstalledPackFile(files, environment.c_str(), path.c_str(), bytes) ||
                ExtractInstalledPackFile(files, "Game", path.c_str(), bytes);
    };
    for (auto &light : scene->lights) {
        // ComputeColorFromBitmapProjector (0089ad80) excludes GxLightFrustum.
        if (light.projectorBitmapPath.empty() ||
            light.type == sandbox::PhysicsSandboxRenderLightType::Frustum) continue;
        auto found = bitmaps.find(light.projectorBitmapPath);
        if (found == bitmaps.end()) {
            std::vector<unsigned char> bytes;
            std::optional<MaterialRenderBitmapDefinition> bitmap;
            if (readPacked(light.projectorBitmapPath, &bytes))
                bitmap = DecodeBitmapRenderArchive(bytes.data(), bytes.size(), light.projectorBitmapPath.c_str());
            found = bitmaps.emplace(light.projectorBitmapPath, std::move(bitmap)).first;
        }
        if (!found->second || found->second->imagePlainPath.empty()) continue;
        const auto &bitmap = *found->second;
        const auto replacement = ResolveInstalledBlockSkinImage(
                files, light.provenance, bitmap.imagePlainPath);
        const auto path = replacement ? assets::GameFile::FromText(files, replacement->path)
                : ResolveMoodImagePath(bitmap.imagePlainPath,
                        InstalledPath(files, bitmap.imagePlainPath),
                        moodDirectory, moodImageRemaps, false);
        const std::string entry = replacement ? replacement->archiveEntry : std::string{};
        const ImageKey key{path.string(), entry, bitmap.archivedFlags4c, bitmap.archivedFlags50};
        auto color = colors.find(key);
        if (color == colors.end()) {
            std::optional<std::array<std::uint8_t, 3u>> rgb;
            std::optional<TgaFormat::RgbaImage> image;
            vk::Gpu::Bytes texels;
            std::uint32_t texelsWidth = 0u, texelsHeight = 0u;
            std::vector<unsigned char> bytes;
            const bool read = entry.empty() ? ReadFileBytes(path, &bytes) : ExtractZipFile(path, entry, &bytes);
            if (!read && !replacement) readPacked(bitmap.imagePlainPath, &bytes);
            if (bytes.size() >= 4u && ReadU32Le(bytes, 0u) == 0x20534444u) {
                // Authored mip chains need no generation: their last level,
                // decoded on the GPU. Border forcing and single-level DDS
                // generation still require their own proof.
                rgb = ProjectorDdsColorGpu(gpu, bytes, bitmap.archivedFlags50);
            } else {
                if (bytes.size() >= 3u && bytes[0] == 'B' && bytes[1] == 'I' && bytes[2] == 'K') {
                    // The native projector samples the regenerated initial CPU
                    // image, not the later animated GPU texture. CPU rows are
                    // bottom-up; VideoPlayback supplies top-down RGBA.
                    if (entry.empty()) {
                        std::string error;
                        const auto video = OpenGameVideo(path, &error);
                        const auto *frame = video ? video->Frame(0u, &error) : nullptr;
                        if (frame && video->HasNativeOpaqueBinkFrame() &&
                            video->Width() <= 65535u && video->Height() <= 65535u) {
                            image.emplace();
                            image->width = static_cast<std::uint16_t>(video->Width());
                            image->height = static_cast<std::uint16_t>(video->Height());
                            image->pixels.resize(frame->size());
                            const std::size_t stride = static_cast<std::size_t>(image->width) * 4u;
                            for (unsigned y = 0; y < image->height; ++y)
                                std::copy_n(frame->data() + y * stride, stride,
                                        image->pixels.data() + (image->height - y - 1u) * stride);
                        }
                    }
                } else if (bytes.size() >= 2u && bytes[0] == 0xffu && bytes[1] == 0xd8u) {
                    image = DecodeNativeJpeg(bytes.data(), bytes.size());
                } else if (DecodeTgaRgbaBytesGpu(gpu, bytes, &texels, &texelsWidth, &texelsHeight)) {
                    // TGA texels decoded on the GPU.
                }
                if (image) {
                    texels = gpu.StageBytes(image->pixels.data(), image->pixels.size());
                    texelsWidth = image->width;
                    texelsHeight = image->height;
                }
                if (texels.buffer) {
                    // The native projector chain on the GPU; its last level's texel.
                    rgb = ProjectorRgbaColorGpu(gpu, texels, texelsWidth, texelsHeight, bitmap.archivedFlags4c,
                                                bitmap.archivedFlags50);
                }
            }
            if (RenderDiagnostics::Get().diagnostics) {
                if (rgb) std::fprintf(stderr, "projector CPU color %s entry=%s rgb=%u,%u,%u\n",
                        path.c_str(), entry.c_str(), (*rgb)[0], (*rgb)[1], (*rgb)[2]);
                else std::fprintf(stderr, "projector CPU color unresolved: %s entry=%s\n",
                        path.c_str(), entry.c_str());
            }
            color = colors.emplace(key, rgb).first;
        }
        if (!color->second) continue;
        const auto native = NativeProjectorColorFromRgb(
                *color->second, light.intensity, light.diffuseMultiplier);
        light.baseColor = {native.base[0], native.base[1], native.base[2]};
        light.color = {native.diffuse[0], native.diffuse[1], native.diffuse[2]};
    }
}

void ApplyInstalledMoodLightRemapping(
        sandbox::PhysicsSandboxRenderScene *scene,
        const assets::Provider &files,
        const std::string &packName,
        const std::string &environment,
        const std::string &mood) {
    if (scene == nullptr || packName.empty() || environment.empty() ||
        mood.empty()) {
        return;
    }

    std::unordered_map<std::string, CPlugLightDefinition> replacements;
    std::unordered_set<std::string> attempted;
    for (const sandbox::PhysicsSandboxRenderLight &light : scene->lights) {
        const std::size_t separator = light.sourcePath.find_last_of("\\/");
        if (separator == std::string::npos ||
            separator + 1u >= light.sourcePath.size()) {
            continue;
        }
        const std::string fileName = light.sourcePath.substr(separator + 1u);
        if (!attempted.insert(fileName).second) {
            continue;
        }
        const std::string moodPath = environment + "\\Media\\Moods\\" +
                mood + "\\" + fileName;
        std::vector<unsigned char> bytes;
        CPlugLightDefinition definition;
        if (ExtractInstalledPackFile(
                    files, packName.c_str(), moodPath.c_str(),
                    &bytes) &&
            DecodeStaticSolidLightGbx(
                    bytes.data(), bytes.size(), moodPath.c_str(),
                    moodPath.c_str(), &definition) &&
            definition.IsValid()) {
            replacements.emplace(fileName, std::move(definition));
        }
    }

    constexpr float Pi = 3.14159265358979323846f;
    for (sandbox::PhysicsSandboxRenderLight &light : scene->lights) {
        const std::size_t separator = light.sourcePath.find_last_of("\\/");
        if (separator == std::string::npos) {
            continue;
        }
        const auto found = replacements.find(
                light.sourcePath.substr(separator + 1u));
        if (found == replacements.end()) {
            continue;
        }
        const CPlugLightDefinition &definition = found->second;
        light.type = definition.type == CPlugLightType::Spot
                ? sandbox::PhysicsSandboxRenderLightType::Spot
                : (definition.type == CPlugLightType::Frustum
                           ? sandbox::PhysicsSandboxRenderLightType::Frustum
                           : sandbox::PhysicsSandboxRenderLightType::Ball);
        light.color = {
                definition.color.x, definition.color.y, definition.color.z};
        light.baseColor = {
                definition.baseColor.x, definition.baseColor.y,
                definition.baseColor.z};
        light.specularColor = {
                definition.specularColor.x, definition.specularColor.y,
                definition.specularColor.z};
        light.intensity = definition.intensity;
        light.diffuseMultiplier = definition.diffuseMultiplier;
        light.attenuationFlags = definition.attenuationFlags;
        light.attenuationLinear = definition.attenuationLinear;
        light.attenuationQuadratic = definition.attenuationQuadratic;
        light.ambientColor = {
                definition.ambientColor.x, definition.ambientColor.y,
                definition.ambientColor.z};
        light.flareIntensity = definition.flareIntensity;
        light.flags = definition.flags;
        light.radius = definition.radius;
        light.specularRadius = definition.specularRadius;
        light.shadowRadius = definition.shadowRadius;
        light.imageRadius = definition.imageRadius;
        light.interactionBoundsRadius =
                definition.interactionBoundsRadius;
        light.innerCosine = std::cos(
                definition.innerAngleDegrees * Pi / 360.0f);
        light.outerCosine = std::cos(
                definition.outerAngleDegrees * Pi / 360.0f);
        light.shadowInnerCosine = std::cos(
                definition.shadowInnerAngleDegrees * Pi / 360.0f);
        light.shadowOuterCosine = std::cos(
                definition.shadowOuterAngleDegrees * Pi / 360.0f);
        light.falloff = definition.falloff;
        light.flareSize = definition.flareSize;
        light.flareZBias = definition.flareZBias;
        light.flareMaximumDistance = definition.flareMaximumDistance;
        light.flareFacingCosine = definition.flareFacingCosine;
        light.flareBitmapPath = definition.flareBitmapPath;
        light.projectorBitmapPath = definition.projectorBitmapPath;
        light.frustumOrthographic = definition.frustumOrthographic;
        light.frustumCenter = {
                definition.frustumCenter.x, definition.frustumCenter.y,
                definition.frustumCenter.z};
        light.frustumHalfExtents = {
                definition.frustumHalfExtents.x,
                definition.frustumHalfExtents.y,
                definition.frustumHalfExtents.z};
        light.frustumFlags = definition.frustumFlags;
        light.sourcePath = definition.plainPath;
        light.nightOnly = (definition.plugFlags & 1u) != 0u;
    }
}

std::string DecodeUrlFileComponent(const std::string &encoded) {
    const auto hexValue = [](char character) -> int {
        if (character >= '0' && character <= '9') return character - '0';
        if (character >= 'a' && character <= 'f') return character - 'a' + 10;
        if (character >= 'A' && character <= 'F') return character - 'A' + 10;
        return -1;
    };
    std::string decoded;
    decoded.reserve(encoded.size());
    for (std::size_t index = 0u; index < encoded.size(); ++index) {
        if (encoded[index] == '%' && index + 2u < encoded.size()) {
            const int high = hexValue(encoded[index + 1u]);
            const int low = hexValue(encoded[index + 2u]);
            if (high >= 0 && low >= 0) {
                decoded.push_back(static_cast<char>((high << 4) | low));
                index += 2u;
                continue;
            }
        }
        decoded.push_back(encoded[index] == '+' ? ' ' : encoded[index]);
    }
    return decoded;
}

std::string LowerAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char character) {
                       return static_cast<char>(std::tolower(character));
                   });
    return value;
}

std::uint32_t LightMapQualitySize(std::uint32_t quality) {
    // CSystemConfigDisplay::LightMapQualityGetSize.
    switch (quality) {
    case 1u: return 2048u;
    case 2u: return 4096u;
    case 3u: return 8192u;
    default: return 0u;
    }
}

LightMapPackingFingerprint SceneLightMapPackingFingerprint(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    constexpr std::uint32_t PackedGeometryBlocks = 6u * 10u;
    LightMapPackingFingerprint result;
    std::uint32_t packedCount = 0u;
    for (const auto &corpus : scene.preLightCorpuses) {
        if (corpus.provenance.sceneObjectId == "Warp" && corpus.lightMapBlockCount == 1u) {
            ++packedCount;
        } else {
            result.ordinaryBlocks += corpus.lightMapBlockCount;
        }
    }
    if (packedCount == 1u) {
        result.packedWidth = 6u;
        result.packedHeight = 10u;
    }
    const std::uint32_t totalBlocks =
            result.ordinaryBlocks + PackedGeometryBlocks * packedCount;
    if (totalBlocks == 0u) return result;
    result.columns = static_cast<std::uint32_t>(std::nearbyint(
            std::sqrt(static_cast<double>(totalBlocks)) + 0.5));
    result.rows = result.columns > 0u ? result.columns - 1u : 0u;
    while (result.columns * result.rows < totalBlocks) {
        ++result.rows;
    }
    return result;
}

bool LightMapCacheMatches(
        const assets::GameFile &archive,
        const LightMapPackingFingerprint &fingerprint,
        const std::string &challengeUid,
        const std::string &mood,
        std::uint32_t atlasSize) {
    std::vector<unsigned char> bytes;
    forevervalidator::config::LightMapCacheMetadata metadata;
    std::string error;
    if (!ExtractZipFile(archive, "LightMapCache.Gbx", &bytes) ||
        !forevervalidator::config::DecodeLightMapCacheGbx(
                bytes.data(), bytes.size(), &metadata, &error)) {
        return false;
    }
    if (!MatchesNativeLightMapCacheId(metadata.challengeId, metadata.mood,
                metadata.atlasSize, challengeUid, mood, atlasSize)) return false;
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "light map cache meta mood=%s packedAD=%u "
                     "samples=%u,%u,%u powers=%g,%g packing=%u,%u,%u,%u,%u\n",
                     metadata.mood.c_str(),
                     metadata.ambientDirectionalAsRedGreen ? 1u : 0u,
                     metadata.ambientSampleCount,
                     metadata.directionalSampleCount,
                     metadata.pointLightSampleCount,
                     metadata.ambientOcclusionPower,
                     metadata.directionalOcclusionPower,
                     metadata.columnCount, metadata.rowCount,
                     metadata.ordinaryBlockCount,
                     metadata.packedGeometryWidth,
                     metadata.packedGeometryHeight);
    }
    return
            metadata.columnCount == fingerprint.columns &&
            metadata.rowCount == fingerprint.rows &&
            metadata.ordinaryBlockCount == fingerprint.ordinaryBlocks &&
            metadata.packedGeometryWidth == fingerprint.packedWidth &&
            metadata.packedGeometryHeight == fingerprint.packedHeight;
}

std::string SpecializedBaseMapName(const std::string &mapName) {
    const std::string lower = LowerAscii(mapName);
    for (const char *suffix : {
                 ".baycar", ".coastcar", ".desertcar", ".islandcar",
                 ".rallycar", ".snowcar", ".stadiumcar"}) {
        const std::size_t suffixSize = std::strlen(suffix);
        if (lower.size() > suffixSize &&
            lower.compare(lower.size() - suffixSize, suffixSize, suffix) ==
                    0) {
            return mapName.substr(0u, mapName.size() - suffixSize);
        }
    }
    return {};
}

assets::GameFile FindInstalledLightMap(
        const assets::Provider &files,
        const std::string &mapName,
        const std::string &mapAuthor,
        const std::string &challengeUid,
        const std::string &mood,
        const sandbox::PhysicsSandboxRenderScene &scene,
        std::uint32_t atlasSize) {
    if (challengeUid.empty()) return {};
    const std::string baseMapName = SpecializedBaseMapName(mapName);
    const LightMapPackingFingerprint fingerprint =
            SceneLightMapPackingFingerprint(scene);
    // The game's light-map caches: GameData's, and the downloads.
    std::vector<assets::GameFile> preferred, remaining;
    for (const auto &[area, directory] :
         {std::pair{assets::Area::GameData, "LightmapsCache"},
          std::pair{assets::Area::Downloads, ""}}) {
        std::vector<assets::FileInfo> listed;
        files.List(area, directory, &listed);
        for (const assets::FileInfo &info : listed) {
            const assets::GameFile file(files, area, info.path);
            const std::string encoded = file.filename().string();
            const std::size_t underscore = encoded.find('_');
            if (underscore == std::string::npos) continue;
            const std::string identity = LowerAscii(DecodeUrlFileComponent(
                    encoded.substr(underscore + 1u)));
            constexpr std::string_view suffix = ".lightmap.zip";
            if (identity.size() < suffix.size() ||
                identity.compare(identity.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
            // The human-readable filename is only an I/O ordering hint.
            // A renamed/re-authored challenge retains its native UID key.
            auto &candidates = LightMapCacheFilenameHint(identity, mapName,
                    mapAuthor, mood, baseMapName, atlasSize) ? preferred : remaining;
            candidates.push_back(file);
        }
    }
    for (const auto *candidates : {&preferred, &remaining})
        for (const auto &path : *candidates)
            if (LightMapCacheMatches(path, fingerprint, challengeUid, mood, atlasSize)) return path;
    return {};
}

assets::GameFile InstalledPath(const assets::Provider &files,
                               const std::string &logicalPath) {
    return assets::GameFile(files, assets::Area::GameData, logicalPath);
}

}  // namespace foreverviewer
