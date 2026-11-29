#include "app/viewer/native_shader_include.h"
#include "app/viewer/native_authored_common.h"
#include "engine/resources/plug_file_text.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid.h"
#include "engine/resources/system_fids.h"

#include <algorithm>
#include <limits>
#include <memory>

namespace foreverviewer {

std::optional<std::string> OpenNativeShaderInclude(NativeShaderIncludeState &state,
        CSystemEngine &engine, CSystemFid *origin, unsigned type, std::string_view name,
        NativeShaderCommonText common) {
    name = name.substr(0, name.find('\0'));
    CSystemEngine::Scope scope(engine);
    CSystemFids *location = nullptr;
    if (type == 0u) {
        location = origin ? origin->Location() : nullptr;
    } else if (type == 1u) {
        const CFastString requested{SStringParam(name)};
        const CPlugFileText *cached = nullptr;
        bool pixel = false;
        if (requested.CompareNoCase("common.vhlsl.txt", 0u) == 0) cached = common.vertex;
        else if (requested.CompareNoCase("common.phlsl.txt", 0u) == 0) {
            cached = common.pixel;
            pixel = true;
        }
        if (cached) {
            std::string text(pixel ? NativeAuthoredPixelCommonPrefix() : NativeAuthoredVertexCommonPrefix());
            text += "\r\n";
            text += cached->Text().String();
            return text;
        }
        location = engine.GetLocationData();
    }
    auto *fid = location ? location->FindFid(CFastStringInt(SStringParam(name)), 1,
                                           CSystemFids::FindWay_ChildrenOnly) : nullptr;
    if (!fid) {
        state.missing.emplace_back(name);
        return {};
    }
    if (std::find(state.dependencies.begin(), state.dependencies.end(), fid) == state.dependencies.end())
        state.dependencies.push_back(fid);
    const auto close = [fid](CClassicBuffer *buffer) { fid->BufferClose(buffer); };
    std::unique_ptr<CClassicBuffer, decltype(close)> buffer(fid->BufferOpen(CClassicBuffer::EMode::Read), close);
    if (!buffer || buffer->GetActualSize() > std::numeric_limits<u32>::max()) return {};
    std::string text(buffer->GetActualSize(), '\0');
    if (buffer->Read(text.data(), text.size()) != text.size()) return {};
    return text;
}

} // namespace foreverviewer
