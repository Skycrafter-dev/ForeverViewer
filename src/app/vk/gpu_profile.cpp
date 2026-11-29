#include "app/vk/gpu_profile.h"

#include "app/vk/frame.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <optional>

namespace foreverviewer::vk {

namespace {

const char *FormatName(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM: return "rgba8";
    case VK_FORMAT_R8G8B8A8_SRGB: return "rgba8s";
    case VK_FORMAT_B8G8R8A8_UNORM: return "bgra8";
    case VK_FORMAT_B8G8R8A8_SRGB: return "bgra8s";
    case VK_FORMAT_R16G16B16A16_SFLOAT: return "rgba16f";
    case VK_FORMAT_R32G32B32A32_SFLOAT: return "rgba32f";
    case VK_FORMAT_R16G16_SFLOAT: return "rg16f";
    case VK_FORMAT_R32_SFLOAT: return "r32f";
    case VK_FORMAT_R16_SFLOAT: return "r16f";
    case VK_FORMAT_R8_UNORM: return "r8";
    case VK_FORMAT_R8G8_UNORM: return "rg8";
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return "rgb10a2";
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: return "r11g11b10f";
    case VK_FORMAT_D16_UNORM: return "d16";
    case VK_FORMAT_D24_UNORM_S8_UINT: return "d24s8";
    case VK_FORMAT_D32_SFLOAT: return "d32f";
    case VK_FORMAT_D32_SFLOAT_S8_UINT: return "d32fs8";
    case VK_FORMAT_X8_D24_UNORM_PACK32: return "x8d24";
    default: return nullptr;
    }
}

void AppendFormat(std::string &out, VkFormat format) {
    if (const char *name = FormatName(format)) {
        out += name;
    } else {
        out += "fmt" + std::to_string(static_cast<int>(format));
    }
}

void AppendAttachment(std::string &out, const Image *image, VkFormat format, char load) {
    out += ' ';
    if (image != nullptr && !image->Name().empty()) {
        out += image->Name();
    } else {
        out += image == nullptr ? "external" : "unnamed";
    }
    out += '(';
    AppendFormat(out, format);
    out += ',';
    out += load;
    out += ')';
}

}  // namespace

std::string GpuProfile::PassLabel(const Pass &pass) {
    const PassTarget &target = pass.Target();
    const PassClear &clear = pass.Clear();
    const Image *sized = target.colorCount != 0u && target.colors[0] != nullptr ? target.colors[0] : target.depth;
    std::uint32_t width = target.width, height = target.height;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    if (sized != nullptr) {
        const bool depth = sized == target.depth;
        if (width == 0u) {
            width = sized->Width(depth ? target.depthLevel : target.colorLevels[0]);
            height = sized->Height(depth ? target.depthLevel : target.colorLevels[0]);
        }
        samples = sized->Desc().samples;
    }
    std::string label = std::to_string(width) + "x" + std::to_string(height);
    if (samples != VK_SAMPLE_COUNT_1_BIT) label += " ms" + std::to_string(static_cast<int>(samples));
    for (std::uint32_t index = 0u; index < target.colorCount; ++index) {
        const char load = (clear.clearColors >> index) & 1u ? 'C' : (clear.discardColors >> index) & 1u ? 'D' : 'L';
        const Image *image = target.colors[index];
        AppendAttachment(label, image, image != nullptr ? image->Desc().format : target.externalFormats[index], load);
        if (target.resolves[index] != nullptr) label += "->" + target.resolves[index]->Name();
    }
    if (target.depth != nullptr) {
        const char load = clear.clearDepth ? 'C' : clear.discardDepth ? 'D' : 'L';
        AppendAttachment(label, target.depth, target.depth->Desc().format, load);
        if (target.depthReadOnly) label += "ro";
    }
    return label;
}

namespace {
}  // namespace

std::atomic<GpuProfile *> GpuProfile::active_{nullptr};

GpuProfile &GpuProfile::Instance() {
    static GpuProfile instance;
    return instance;
}

bool GpuProfile::InitFromEnvironment() {
    const char *value = std::getenv("FOREVERVIEWER_GPU_PROFILE");
    if (value == nullptr) return false;
    GpuProfile &instance = Instance();
    instance.print_ = true;
    instance.reportEvery_ = std::max(1, std::atoi(value));
    active_.store(&instance);
    return true;
}

void GpuProfile::Enable(bool enable, int windowFrames) {
    Get();
    GpuProfile &instance = Instance();
    if (instance.print_) return;
    if (enable && active_.load() == nullptr) {
        instance.reportEvery_ = std::max(1, windowFrames);
        instance.stages_.clear();
        instance.passes_.clear();
        instance.order_ = 0u;
        instance.frames_ = 0;
        instance.frameMs_ = 0.0;
        instance.idleMs_ = 0.0;
        instance.current_ = nullptr;
    }
    active_.store(enable ? &instance : nullptr);
}

void GpuProfile::Write(Frame &frame, Event event) {
    // Out of queries: the frame records on, unprofiled (FrameRetired skips it).
    event.query = frame.SpareTimestamp();
    if (event.query == ~0u) {
        frame.profileOverflow_ = true;
        return;
    }
    frame.WriteTimestamp(event.query, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    frame.Events().push_back(std::move(event));
}

void GpuProfile::Stage(const char *stage) {
    if (current_ == nullptr) return;
    Event event;
    event.kind = Event::Mark;
    event.stage = stage;
    if (current_->InPass()) {
        // No timestamp inside a pass: the mark only ends the stage.
        current_->Events().push_back(std::move(event));
        return;
    }
    Write(*current_, std::move(event));
}

void GpuProfile::FrameStarted(Frame &frame) {
    current_ = &frame;
    frame.profileEvents_.clear();
    Event event;
    event.kind = Event::Start;
    event.query = frame.frameQueries_[0];
    frame.profileEvents_.push_back(std::move(event));
}

void GpuProfile::PassBegan(Frame &frame, const Pass &pass) {
    Event event;
    event.kind = Event::PassBegin;
    event.label = PassLabel(pass);
    Write(frame, std::move(event));
}

void GpuProfile::PassEnded(Frame &frame, const Pass &pass) {
    Event event;
    event.kind = Event::PassEnd;
    for (const Recorder &recorder : pass.recorders_) {
        event.draws += recorder.DrawCount();
        event.segments += recorder.Recorded() ? 1u : 0u;
    }
    event.statistics = pass.statisticsQuery_;
    Write(frame, std::move(event));
}

void GpuProfile::Submission(Frame &frame, std::uint32_t query, bool begin) {
    if (current_ != &frame) return;
    Event event;
    event.kind = begin ? Event::SubmitBegin : Event::SubmitEnd;
    event.query = query;
    frame.profileEvents_.push_back(std::move(event));
}

void GpuProfile::FrameEnding(Frame &frame) {
    Event event;
    event.kind = Event::End;
    event.query = frame.frameQueries_[1];
    frame.profileEvents_.push_back(std::move(event));
    if (current_ == &frame) current_ = nullptr;
}

void GpuProfile::FrameRetired(Frame &frame, const std::vector<std::uint64_t> &results, std::uint64_t mask,
                              double periodNs) {
    const std::vector<Event> &events = frame.profileEvents_;
    if (frame.profileOverflow_) {
        static bool warned = false;
        if (print_ && !warned) std::fprintf(stderr, "gpu profile: a frame used every timestamp query; skipped\n");
        warned = true;
        return;
    }
    if (events.size() < 2u || events.front().kind != Event::Start || events.back().kind != Event::End) return;
    // The stage of each event: the name of the first mark at or after it.
    std::vector<const char *> stageOf(events.size(), "after-last-stage");
    const char *next = "after-last-stage";
    for (std::size_t index = events.size(); index-- > 0u;) {
        if (events[index].kind == Event::Mark) next = events[index].stage;
        stageOf[index] = next;
    }
    auto at = [&](const Event &event) -> std::optional<std::uint64_t> {
        if (event.query >= results.size()) return std::nullopt;
        return results[event.query];
    };
    const auto first = at(events.front());
    const auto last = at(events.back());
    if (!first || !last) return;
    frameMs_ += static_cast<double>((*last - *first) & mask) * periodNs * 1.0e-6;
    std::optional<std::uint64_t> previous = first;
    std::size_t passBegin = 0u;
    for (std::size_t index = 1u; index < events.size(); ++index) {
        const Event &event = events[index];
        const auto time = at(event);
        if (!time) continue;
        const double ms = static_cast<double>((*time - *previous) & mask) * periodNs * 1.0e-6;
        previous = time;
        if (event.kind == Event::SubmitBegin) {
            idleMs_ += ms;
            continue;
        }
        std::string stage;
        std::string pass;
        if (event.kind == Event::PassEnd) {
            stage = stageOf[passBegin];
            pass = stage + " | " + events[passBegin].label;
        } else {
            stage = stageOf[index];
            pass = stage + " | outside";
        }
        if (event.kind == Event::PassBegin) passBegin = index;
        for (auto *totals : {&stages_[stage], &passes_[pass]}) {
            if (!totals->seen) totals->order = order_++;
            totals->seen = true;
            totals->ms += ms;
            totals->count += event.kind == Event::PassEnd ? 1.0 : 0.0;
            totals->draws += static_cast<double>(event.draws);
            totals->segments += static_cast<double>(event.segments);
            const std::vector<std::uint64_t> &statistics = frame.statisticsResults_;
            if (event.kind == Event::PassEnd && event.statistics != ~0u &&
                std::size_t(event.statistics) * 4u + 3u < statistics.size()) {
                const std::uint64_t *values = statistics.data() + std::size_t(event.statistics) * 4u;
                totals->vertices += static_cast<double>(values[0]);
                totals->primitives += static_cast<double>(values[1]);
                totals->clipped += static_cast<double>(values[2]);
                totals->fragments += static_cast<double>(values[3]);
            }
        }
    }
    if (++frames_ >= reportEvery_) Report();
}

void GpuProfile::Report() {
    const double frames = static_cast<double>(frames_);
    Snapshot snapshot;
    snapshot.serial = latest_.serial + 1u;
    snapshot.frames = frames_;
    snapshot.frameMs = frameMs_ / frames;
    snapshot.idleMs = idleMs_ / frames;
    std::vector<std::pair<std::string, Totals>> stages(stages_.begin(), stages_.end());
    std::sort(stages.begin(), stages.end(),
              [](const auto &a, const auto &b) { return a.second.order < b.second.order; });
    for (const auto &[name, totals] : stages) {
        snapshot.stages.push_back({name, totals.ms / frames, totals.count / frames, totals.draws / frames,
                                   totals.vertices / frames, totals.primitives / frames, totals.clipped / frames,
                                   totals.fragments / frames});
    }
    std::vector<std::pair<std::string, Totals>> passes(passes_.begin(), passes_.end());
    std::sort(passes.begin(), passes.end(), [](const auto &a, const auto &b) { return a.second.ms > b.second.ms; });
    for (const auto &[name, totals] : passes) {
        if (totals.ms / frames < 0.005) break;
        snapshot.passes.push_back({name, totals.ms / frames, totals.count / frames, totals.draws / frames,
                                   totals.vertices / frames, totals.primitives / frames, totals.clipped / frames,
                                   totals.fragments / frames, totals.segments / frames});
    }
    if (print_) {
        std::fprintf(stderr, "gpu profile, mean ms over %d frames: frame %.3f busy %.3f idle %.3f\n", frames_,
                     snapshot.frameMs, snapshot.frameMs - snapshot.idleMs, snapshot.idleMs);
        for (const Entry &stage : snapshot.stages) {
            std::fprintf(stderr, "  stage %-26s %7.3f  passes %5.1f  draws %7.0f\n", stage.name.c_str(), stage.ms,
                         stage.passes, stage.draws);
        }
        for (const Entry &pass : snapshot.passes) {
            if (pass.vertices + pass.primitives + pass.fragments > 0.0) {
                std::fprintf(stderr, "  pass %7.3f  n %4.1f  draws %6.0f  vs %6.2fM  prims %6.2fM->%6.2fM  "
                             "frags %6.2fM  segs %4.1f  %s\n", pass.ms, pass.passes, pass.draws, pass.vertices * 1e-6,
                             pass.primitives * 1e-6, pass.clipped * 1e-6, pass.fragments * 1e-6, pass.segments,
                             pass.name.c_str());
            } else {
                std::fprintf(stderr, "  pass %7.3f  n %4.1f  draws %6.0f  segs %4.1f  %s\n", pass.ms, pass.passes,
                             pass.draws, pass.segments, pass.name.c_str());
            }
        }
    }
    latest_ = std::move(snapshot);
    stages_.clear();
    passes_.clear();
    order_ = 0u;
    frames_ = 0;
    frameMs_ = 0.0;
    idleMs_ = 0.0;
}

}  // namespace foreverviewer::vk
