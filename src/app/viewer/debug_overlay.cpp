#include "app/viewer/debug_overlay.h"

#include "app/viewer/debug_overlay_font.h"
#include "app/viewer/draw_profile.h"
#include "app/vk/gpu_profile.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace foreverviewer {

namespace {

namespace font = debug_overlay_font;

constexpr const char *VertexShader = R"glsl(
#version 330 core
layout(location = 0) in vec2 aPosition;
layout(location = 1) in vec2 aUv;
layout(location = 2) in vec4 aColor;
uniform vec2 uViewport;
uniform float uScale;
out vec2 vUv;
out vec4 vColor;
void main() {
    vUv = aUv;
    vColor = aColor;
    vec2 position = aPosition * uScale;
    gl_Position = vec4(2.0 * position.x / uViewport.x - 1.0, 1.0 - 2.0 * position.y / uViewport.y, 0.0, 1.0);
}
)glsl";

constexpr const char *FragmentShader = R"glsl(
#version 330 core
in vec2 vUv;
in vec4 vColor;
uniform sampler2D uFont;
out vec4 fragColor;
void main() {
    float coverage = vUv.x < 0.0 ? 1.0 : texelFetch(uFont, ivec2(vUv), 0).r;
    fragColor = vec4(vColor.rgb, vColor.a * coverage);
}
)glsl";

constexpr std::uint32_t Rgba(std::uint32_t r, std::uint32_t g, std::uint32_t b, std::uint32_t a = 255u) {
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

constexpr std::uint32_t Background = Rgba(0u, 0u, 0u, 170u);
constexpr std::uint32_t TextColor = Rgba(235u, 235u, 235u);
constexpr std::uint32_t DimText = Rgba(150u, 150u, 150u);
constexpr std::uint32_t FrameColor = Rgba(90u, 150u, 230u, 220u);
constexpr std::uint32_t SlowFrameColor = Rgba(235u, 80u, 60u, 230u);
constexpr std::uint32_t CpuColor = Rgba(90u, 230u, 200u);
constexpr std::uint32_t GpuColor = Rgba(255u, 170u, 40u);
constexpr std::uint32_t GridColor = Rgba(255u, 255u, 255u, 50u);
constexpr std::uint32_t BarColor = Rgba(255u, 170u, 40u, 150u);

constexpr float Margin = 8.0f;
constexpr float Padding = 6.0f;
constexpr float LineHeight = static_cast<float>(font::CellHeight);
constexpr float Advance = static_cast<float>(font::Advance);

double ThreadMs() {
#if defined(CLOCK_THREAD_CPUTIME_ID)
    timespec time{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time);
    return static_cast<double>(time.tv_sec) * 1.0e3 + static_cast<double>(time.tv_nsec) / 1.0e6;
#else
    return 0.0;
#endif
}

// The graph's full scale: the next of these at or above `ms`.
float GraphScale(float ms) {
    for (float scale : {2.0f, 4.0f, 8.0f, 1000.0f / 60.0f, 1000.0f / 30.0f, 1000.0f / 15.0f, 250.0f, 1000.0f}) {
        if (ms <= scale) return scale;
    }
    return 4000.0f;
}

}  // namespace

DebugOverlay::~DebugOverlay() { Release(); }

DebugOverlay::Mode DebugOverlay::ModeFromEnvironment() {
    const char *value = std::getenv("FOREVERVIEWER_OVERLAY");
    if (value == nullptr) return Mode::Off;
    const int mode = std::atoi(value);
    return mode >= 2 ? Mode::Passes : mode == 1 ? Mode::Timing : Mode::Off;
}

bool DebugOverlay::Build(vk::Gpu &gpu, std::string *error) {
    gpu_ = &gpu;
    vk::ProgramSources sources;
    sources.name = "debug overlay";
    sources.vertex = VertexShader;
    sources.fragment = FragmentShader;
    program_ = vk::Program::Build(gpu.GetDevice(), sources, error);
    if (!program_) return false;
    fontSlot_ = program_->Uniform("uFont");
    viewportSlot_ = program_->Uniform("uViewport");
    scaleSlot_ = program_->Uniform("uScale");
    vertexInput_.Clear();
    vertexInput_.Binding(0u, VK_NULL_HANDLE, 0u, sizeof(Vertex));
    vertexInput_.Attribute(0u, 0u, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, x));
    vertexInput_.Attribute(1u, 0u, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, u));
    vertexInput_.Attribute(2u, 0u, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex, color));

    // Glyphs side by side in one row, top rows first.
    constexpr int glyphs = font::LastChar - font::FirstChar + 1;
    constexpr int atlasWidth = glyphs * font::CellWidth;
    std::vector<std::uint8_t> texels(static_cast<std::size_t>(atlasWidth) * font::CellHeight);
    for (int glyph = 0; glyph < glyphs; ++glyph) {
        const std::uint8_t *cell = font::Glyphs + glyph * font::CellWidth * font::CellHeight / 2;
        for (int y = 0; y < font::CellHeight; ++y) {
            for (int x = 0; x < font::CellWidth; ++x) {
                const int index = y * font::CellWidth + x;
                const int coverage = (cell[index / 2] >> ((index & 1) * 4)) & 15;
                texels[static_cast<std::size_t>(y) * atlasWidth + glyph * font::CellWidth + x] =
                        static_cast<std::uint8_t>(coverage * 17);
            }
        }
    }
    try {
        vk::ImageDesc desc;
        desc.format = VK_FORMAT_R8_UNORM;
        desc.width = atlasWidth;
        desc.height = font::CellHeight;
        font_ = gpu.CreateTexture(desc, "debug overlay font");
        gpu.Upload(font_, 0u, 0u, 0u, 0u, atlasWidth, font::CellHeight, texels.data(), texels.size());
    } catch (const std::exception &failure) {
        if (error != nullptr) *error = std::string("debug overlay font: ") + failure.what();
        return false;
    }
    vertices_.reserve(16384u);
    return true;
}

void DebugOverlay::Release() {
    if (mode_ == Mode::Passes) vk::GpuProfile::Enable(false);
    if (gpu_ != nullptr && font_ != 0u) gpu_->DestroyTexture(font_);
    font_ = 0u;
    program_.reset();
    gpu_ = nullptr;
}

void DebugOverlay::SetMode(Mode mode) {
    if (mode == mode_) return;
    if (mode == Mode::Passes || mode_ == Mode::Passes) vk::GpuProfile::Enable(mode == Mode::Passes);
    mode_ = mode;
}

void DebugOverlay::CycleMode() {
    SetMode(mode_ == Mode::Off ? Mode::Timing : mode_ == Mode::Timing ? Mode::Passes : Mode::Off);
}

void DebugOverlay::BeginFrame() {
    const auto now = std::chrono::steady_clock::now();
    if (started_) {
        samples_[next_].frameMs = std::chrono::duration<float, std::milli>(now - frameStart_).count();
    }
    frameStart_ = now;
    threadStartMs_ = mode_ != Mode::Off ? ThreadMs() : 0.0;
    started_ = true;
}

void DebugOverlay::FrameFinished() {
    if (sampleCount_ == 0u) return;
    samples_[(next_ + History - 1u) % History].presentMs =
            std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - drawn_).count();
}

void DebugOverlay::Rect(float x, float y, float width, float height, std::uint32_t color) {
    const float right = x + width, bottom = y + height;
    vertices_.insert(vertices_.end(), {{x, y, -1.0f, 0.0f, color},
                                       {x, bottom, -1.0f, 0.0f, color},
                                       {right, bottom, -1.0f, 0.0f, color},
                                       {x, y, -1.0f, 0.0f, color},
                                       {right, bottom, -1.0f, 0.0f, color},
                                       {right, y, -1.0f, 0.0f, color}});
}

float DebugOverlay::Text(float x, float y, std::string_view text, std::uint32_t color) {
    for (const char character : text) {
        const int code = static_cast<unsigned char>(character);
        if (code > font::FirstChar && code <= font::LastChar) {
            const float u = static_cast<float>((code - font::FirstChar) * font::CellWidth);
            const float right = x + font::CellWidth, bottom = y + LineHeight;
            const float u1 = u + font::CellWidth;
            vertices_.insert(vertices_.end(), {{x, y, u, 0.0f, color},
                                               {x, bottom, u, LineHeight, color},
                                               {right, bottom, u1, LineHeight, color},
                                               {x, y, u, 0.0f, color},
                                               {right, bottom, u1, LineHeight, color},
                                               {right, y, u1, 0.0f, color}});
        }
        x += Advance;
    }
    return x;
}

void DebugOverlay::UpdateSummary() {
    // Means over the frames of the last half second.
    double frameSum = 0.0, cpuSum = 0.0, threadSum = 0.0, gpuSum = 0.0, presentSum = 0.0;
    float worst = 0.0f;
    std::size_t count = 0u;
    std::array<float, History> recent{};
    for (; count < sampleCount_ && frameSum < 500.0; ++count) {
        const Sample &sample = samples_[(next_ + History - 1u - count) % History];
        frameSum += sample.frameMs;
        cpuSum += sample.cpuMs;
        threadSum += sample.threadMs;
        gpuSum += sample.gpuMs;
        presentSum += sample.presentMs;
        worst = std::max(worst, sample.frameMs);
        recent[count] = sample.frameMs;
    }
    if (count == 0u) return;
    const std::size_t p99 = std::min(count - 1u, static_cast<std::size_t>(std::floor(0.99 * count)));
    std::nth_element(recent.begin(), recent.begin() + p99, recent.begin() + count);
    const double n = static_cast<double>(count);
    summary_.fps = frameSum > 0.0 ? 1000.0 * n / frameSum : 0.0;
    summary_.frameMs = frameSum / n;
    summary_.p99Ms = recent[p99];
    summary_.worstMs = worst;
    summary_.cpuMs = cpuSum / n;
    summary_.threadMs = threadSum / n;
    summary_.gpuMs = gpuSum / n;
    summary_.presentMs = presentSum / n;
    // The rest of the frame: the host's own work between frames.
    summary_.appMs = std::max(0.0, summary_.frameMs - summary_.cpuMs - summary_.presentMs);
}

void DebugOverlay::DrawGraph(float x, float y, float width, float height) {
    Rect(x, y, width, height, Rgba(0u, 0u, 0u, 90u));
    const std::size_t count = std::min(sampleCount_, History);
    // Scaled to the 95th percentile, so one spike (a load, a hitch) does
    // not flatten the rest; bars above the scale are clipped.
    std::array<float, History> times{};
    for (std::size_t index = 0u; index < count; ++index) {
        const Sample &sample = samples_[(next_ + History - 1u - index) % History];
        times[index] = std::max(sample.frameMs, sample.gpuMs);
    }
    const std::size_t p95 = count != 0u ? std::min(count - 1u, count * 95u / 100u) : 0u;
    std::nth_element(times.begin(), times.begin() + p95, times.begin() + count);
    const float scale = GraphScale(1.2f * times[p95]);
    const float barWidth = width / static_cast<float>(History);
    // Lines at 60 and 120 fps when they fit.
    for (float ms : {1000.0f / 60.0f, 1000.0f / 120.0f}) {
        if (ms < scale) Rect(x, y + height * (1.0f - ms / scale), width, 1.0f, GridColor);
    }
    for (std::size_t index = 0u; index < count; ++index) {
        // Newest on the right.
        const Sample &sample = samples_[(next_ + History - 1u - index) % History];
        const float left = x + width - static_cast<float>(index + 1u) * barWidth;
        const float frameHeight = height * std::min(1.0f, sample.frameMs / scale);
        Rect(left, y + height - frameHeight, barWidth, frameHeight,
             sample.frameMs > 1000.0f / 30.0f ? SlowFrameColor : FrameColor);
        const float cpu = height * std::min(1.0f, sample.cpuMs / scale);
        Rect(left, y + height - cpu - 1.0f, barWidth, 2.0f, CpuColor);
        const float gpu = height * std::min(1.0f, sample.gpuMs / scale);
        Rect(left, y + height - gpu - 1.0f, barWidth, 2.0f, GpuColor);
    }
    char label[32];
    std::snprintf(label, sizeof(label), scale < 10.0f ? "%.0f ms" : "%.1f ms", scale);
    Text(x + 2.0f, y + 1.0f, label, DimText);
}

void DebugOverlay::DrawStages(float x, float y, float width, std::size_t maxPasses) {
    const vk::GpuProfile *profile = vk::GpuProfile::Get();
    const int columns = static_cast<int>(width / Advance);
    char line[512];
    if (profile == nullptr || profile->Latest().frames == 0) {
        Text(x, y, "gpu profile: waiting for frames", DimText);
        return;
    }
    const vk::GpuProfile::Snapshot &latest = profile->Latest();
    // The frame thread's CPU ms of the same stages.
    const DrawProfile *drawProfile = DrawProfile::Get();
    const auto cpuMs = [&](const std::string &stage) -> double {
        if (drawProfile == nullptr) return -1.0;
        for (const DrawProfile::StageMs &entry : drawProfile->Latest()) {
            if (entry.name != nullptr && stage == entry.name) return entry.cpuMs;
        }
        return -1.0;
    };
    double cpuTotal = 0.0;
    if (drawProfile != nullptr) {
        for (const DrawProfile::StageMs &entry : drawProfile->Latest()) cpuTotal += entry.cpuMs;
    }
    char title[64];
    std::snprintf(title, sizeof(title), "stage (mean of %d frames)", latest.frames);
    std::snprintf(line, sizeof(line), "%-25s%7s %7s   frame cpu %.2f gpu %.2f", title, "cpu ms", "gpu ms", cpuTotal,
                  latest.frameMs);
    Text(x, y, line, DimText);
    y += LineHeight;
    const float barLeft = x + 42.0f * Advance;
    const float barWidth = std::max(0.0f, x + width - barLeft);
    const double barScale = std::max(cpuTotal, latest.frameMs);
    const float barHeight = (LineHeight - 6.0f) / 2.0f;
    for (const vk::GpuProfile::Entry &stage : latest.stages) {
        const double cpu = cpuMs(stage.name);
        Text(x, y, std::string_view(stage.name).substr(0, 24), TextColor);
        float after = x + 25.0f * Advance;
        if (cpu >= 0.0) {
            std::snprintf(line, sizeof(line), "%7.3f ", cpu);
        } else {
            std::snprintf(line, sizeof(line), "%7s ", "-");
        }
        after = Text(after, y, line, CpuColor);
        std::snprintf(line, sizeof(line), "%7.3f", stage.ms);
        Text(after, y, line, GpuColor);
        if (barScale > 0.0) {
            if (cpu > 0.0) {
                Rect(barLeft, y + 3.0f, barWidth * static_cast<float>(std::min(1.0, cpu / barScale)), barHeight,
                     CpuColor);
            }
            Rect(barLeft, y + 3.0f + barHeight, barWidth * static_cast<float>(std::min(1.0, stage.ms / barScale)),
                 barHeight, BarColor);
        }
        y += LineHeight;
    }
    y += LineHeight / 2.0f;
    Text(x, y, "slowest passes: ms  passes  draws  stage | target", DimText);
    y += LineHeight;
    const std::size_t shown = std::min(latest.passes.size(), maxPasses);
    for (std::size_t index = 0u; index < shown; ++index) {
        const vk::GpuProfile::Entry &pass = latest.passes[index];
        const int length = std::snprintf(line, sizeof(line), "%7.3f %4.1f %6.0f  %s", pass.ms, pass.passes,
                                         pass.draws, pass.name.c_str());
        Text(x, y, std::string_view(line, std::clamp(length, 0, std::min<int>(columns, sizeof(line) - 1))),
             TextColor);
        y += LineHeight;
    }
}

void DebugOverlay::Draw(vk::DrawState &ds, int width, int height) {
    Sample &sample = samples_[next_];
    sample.cpuMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - frameStart_).count();
    sample.threadMs = mode_ != Mode::Off ? static_cast<float>(ThreadMs() - threadStartMs_) : 0.0f;
    sample.gpuMs = gpu_ != nullptr ? static_cast<float>(gpu_->Vulkan().LastFrameGpuMs()) : 0.0f;
    sample.presentMs = 0.0f;
    drawn_ = std::chrono::steady_clock::now();
    next_ = (next_ + 1u) % History;
    sampleCount_ = std::min(sampleCount_ + 1u, History);
    if (mode_ == Mode::Off || program_ == nullptr || width <= 0 || height <= 0) return;

    const auto now = std::chrono::steady_clock::now();
    if (summaryTime_ == std::chrono::steady_clock::time_point{} || now - summaryTime_ > std::chrono::milliseconds(250)) {
        UpdateSummary();
        summaryTime_ = now;
    }
    // Twice the size from 4K up.
    scale_ = height >= 2000 ? 2.0f : 1.0f;
    const float viewWidth = static_cast<float>(width) / scale_;
    const float panelWidth = std::min(viewWidth - 2.0f * Margin, mode_ == Mode::Passes ? 760.0f : 520.0f);
    const float inner = panelWidth - 2.0f * Padding;
    const float graphHeight = 90.0f;
    const vk::GpuProfile *profile = vk::GpuProfile::Get();
    float panelHeight = 2.0f * Padding + 3.0f * LineHeight + 4.0f + graphHeight;
    std::size_t passes = 0u;
    if (mode_ == Mode::Passes) {
        const std::size_t stages = profile != nullptr ? profile->Latest().stages.size() : 0u;
        // As many of the slowest passes as fit, up to 12.
        const float room = static_cast<float>(height) / scale_ - 2.0f * Margin - panelHeight - 6.0f -
                LineHeight * (2.5f + static_cast<float>(stages));
        passes = profile != nullptr
                ? std::min({profile->Latest().passes.size(), std::size_t{12u},
                            static_cast<std::size_t>(std::max(0.0f, room / LineHeight))})
                : 0u;
        panelHeight += LineHeight * (2.5f + static_cast<float>(stages + passes)) + 6.0f;
    }

    vertices_.clear();
    float x = Margin, y = Margin;
    Rect(x, y, panelWidth, panelHeight, Background);
    x += Padding;
    y += Padding;
    char line[160];
    std::snprintf(line, sizeof(line), "%6.1f fps  %6.2f ms  p99 %6.2f  max %6.2f", summary_.fps, summary_.frameMs,
                  summary_.p99Ms, summary_.worstMs);
    Text(x, y, line, TextColor);
    y += LineHeight;
    std::snprintf(line, sizeof(line), " %5.2f  thread %5.2f  present %5.2f  app %5.2f  ", summary_.cpuMs,
                  summary_.threadMs, summary_.presentMs, summary_.appMs);
    float after = Text(Text(x, y, "cpu", CpuColor), y, line, TextColor);
    std::snprintf(line, sizeof(line), " %5.2f", summary_.gpuMs);
    Text(Text(after, y, "gpu", GpuColor), y, line, TextColor);
    y += LineHeight;
    std::snprintf(line, sizeof(line), "%dx%d  %s", width, height, info_.c_str());
    Text(x, y, std::string_view(line).substr(0, static_cast<std::size_t>(inner / Advance)), DimText);
    y += LineHeight + 4.0f;
    DrawGraph(x, y, inner, graphHeight);
    y += graphHeight + 6.0f;
    if (mode_ == Mode::Passes) DrawStages(x, y, inner, passes);

    const vk::DrawState::Saved saved = ds.Save();
    ds.UseProgram(program_.get());
    ds.Set(viewportSlot_, static_cast<float>(width), static_cast<float>(height));
    ds.Set(scaleSlot_, scale_);
    ds.SetTexture(fontSlot_, font_);
    ds.Depth(false, false);
    ds.Stencil(false);
    ds.CullEnable(false);
    ds.ColorMask(true, true, true, true);
    ds.BlendSeparate(true, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_ZERO,
                     VK_BLEND_FACTOR_ONE);
    ds.Viewport(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height));
    ds.Scissor(false);
    ds.TopOrigin(false);
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    const vk::RingSpan stream = ds.Stream(vertices_.data(), vertices_.size() * sizeof(Vertex));
    ds.Vertices() = vertexInput_;
    ds.Vertices().Binding(0u, stream.buffer, stream.offset, sizeof(Vertex));
    ds.Draw(static_cast<std::uint32_t>(vertices_.size()));
    ds.Restore(saved);
}

}  // namespace foreverviewer
