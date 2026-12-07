// Draws a triangle offscreen with WGSL translated from GL-style GLSL, reads
// the pixels back and prints a few of them with a checksum. Proves the
// browser path: C++ -> WebAssembly -> WebGPU device -> render -> readback.
#include <webgpu/webgpu_cpp.h>

#include <emscripten/emscripten.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr std::uint32_t Width = 64, Height = 64, RowBytes = Width * 4;

std::string FetchText(const char *url) {
    // Synchronous XHR is fine for a smoke test page.
    char *text = static_cast<char *>(EM_ASM_PTR({
        const xhr = new XMLHttpRequest();
        xhr.open("GET", UTF8ToString($0), false);
        xhr.send();
        return stringToNewUTF8(xhr.status === 200 ? xhr.responseText : "");
    }, url));
    std::string out(text);
    free(text);
    return out;
}

struct State {
    wgpu::Instance instance;
    wgpu::Adapter adapter;
    wgpu::Device device;
    wgpu::Buffer readback;
};
State state;

wgpu::ShaderModule Module(const std::string &wgsl) {
    wgpu::ShaderSourceWGSL source;
    source.code = wgsl.c_str();
    wgpu::ShaderModuleDescriptor desc;
    desc.nextInChain = &source;
    return state.device.CreateShaderModule(&desc);
}

void Render() {
    wgpu::Device &device = state.device;
    const std::string vs = FetchText("tri.vert.wgsl"), fs = FetchText("tri.frag.wgsl");
    if (vs.empty() || fs.empty()) {
        std::printf("RESULT fail: shaders missing\n");
        return;
    }
    wgpu::TextureDescriptor targetDesc;
    targetDesc.size = {Width, Height, 1};
    targetDesc.format = wgpu::TextureFormat::RGBA8Unorm;
    targetDesc.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc;
    wgpu::Texture target = device.CreateTexture(&targetDesc);

    // The GLSL's loose uniforms became one uniform block (binding 0).
    const float offset[4] = {0.1f, 0.0f, 0.0f, 0.0f};
    wgpu::BufferDescriptor uniformDesc;
    uniformDesc.size = sizeof offset;
    uniformDesc.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst;
    wgpu::Buffer uniforms = device.CreateBuffer(&uniformDesc);
    device.GetQueue().WriteBuffer(uniforms, 0, offset, sizeof offset);

    wgpu::ColorTargetState color;
    color.format = targetDesc.format;
    wgpu::FragmentState fragment;
    fragment.module = Module(fs);
    fragment.entryPoint = "main";
    fragment.targetCount = 1;
    fragment.targets = &color;
    wgpu::RenderPipelineDescriptor pipelineDesc;
    pipelineDesc.vertex.module = Module(vs);
    pipelineDesc.vertex.entryPoint = "main";
    pipelineDesc.fragment = &fragment;
    wgpu::RenderPipeline pipeline = device.CreateRenderPipeline(&pipelineDesc);

    wgpu::BindGroupEntry entry;
    entry.binding = 0;
    entry.buffer = uniforms;
    entry.size = sizeof offset;
    wgpu::BindGroupDescriptor groupDesc;
    groupDesc.layout = pipeline.GetBindGroupLayout(0);
    groupDesc.entryCount = 1;
    groupDesc.entries = &entry;
    wgpu::BindGroup group = device.CreateBindGroup(&groupDesc);

    wgpu::RenderPassColorAttachment attachment;
    attachment.view = target.CreateView();
    attachment.loadOp = wgpu::LoadOp::Clear;
    attachment.storeOp = wgpu::StoreOp::Store;
    attachment.clearValue = {0.0, 0.0, 0.0, 1.0};
    wgpu::RenderPassDescriptor passDesc;
    passDesc.colorAttachmentCount = 1;
    passDesc.colorAttachments = &attachment;

    wgpu::BufferDescriptor readDesc;
    readDesc.size = RowBytes * Height;
    readDesc.usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst;
    state.readback = device.CreateBuffer(&readDesc);

    wgpu::CommandEncoder encoder = device.CreateCommandEncoder();
    wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&passDesc);
    pass.SetPipeline(pipeline);
    pass.SetBindGroup(0, group);
    pass.Draw(3);
    pass.End();
    wgpu::TexelCopyTextureInfo src;
    src.texture = target;
    wgpu::TexelCopyBufferInfo dst;
    dst.buffer = state.readback;
    dst.layout.bytesPerRow = RowBytes;
    dst.layout.rowsPerImage = Height;
    wgpu::Extent3D extent{Width, Height, 1};
    encoder.CopyTextureToBuffer(&src, &dst, &extent);
    wgpu::CommandBuffer commands = encoder.Finish();
    device.GetQueue().Submit(1, &commands);

    state.readback.MapAsync(wgpu::MapMode::Read, 0, readDesc.size, wgpu::CallbackMode::AllowSpontaneous,
                            [](wgpu::MapAsyncStatus status, wgpu::StringView message) {
        if (status != wgpu::MapAsyncStatus::Success) {
            std::printf("RESULT fail: map %.*s\n", int(message.length), message.data);
            return;
        }
        const auto *px = static_cast<const std::uint8_t *>(state.readback.GetConstMappedRange());
        std::uint64_t hash = 1469598103934665603ull;
        std::uint32_t lit = 0;
        for (std::uint32_t i = 0; i < RowBytes * Height; ++i) hash = (hash ^ px[i]) * 1099511628211ull;
        for (std::uint32_t i = 0; i < Width * Height; ++i) lit += (px[i * 4] | px[i * 4 + 1] | px[i * 4 + 2]) != 0;
        auto at = [&](std::uint32_t x, std::uint32_t y) {
            const std::uint8_t *p = px + y * RowBytes + x * 4;
            std::printf(" (%u,%u)=%u,%u,%u", x, y, p[0], p[1], p[2]);
        };
        std::printf("RESULT ok lit=%u hash=%016llx", lit, static_cast<unsigned long long>(hash));
        at(32, 32);
        at(8, 60);
        at(56, 60);
        at(34, 8);
        std::printf("\n");
    });
}

}  // namespace

int main() {
    wgpu::InstanceDescriptor instanceDesc;
    state.instance = wgpu::CreateInstance(&instanceDesc);
    wgpu::RequestAdapterOptions options;
    options.powerPreference = wgpu::PowerPreference::HighPerformance;
    state.instance.RequestAdapter(&options, wgpu::CallbackMode::AllowSpontaneous,
                                  [](wgpu::RequestAdapterStatus status, wgpu::Adapter adapter, wgpu::StringView message) {
        if (status != wgpu::RequestAdapterStatus::Success) {
            std::printf("RESULT fail: adapter %.*s\n", int(message.length), message.data);
            return;
        }
        state.adapter = adapter;
        wgpu::DeviceDescriptor deviceDesc;
        deviceDesc.SetUncapturedErrorCallback([](const wgpu::Device &, wgpu::ErrorType, wgpu::StringView message) {
            std::printf("WEBGPU ERROR %.*s\n", int(message.length), message.data);
        });
        state.adapter.RequestDevice(&deviceDesc, wgpu::CallbackMode::AllowSpontaneous,
                                    [](wgpu::RequestDeviceStatus status, wgpu::Device device, wgpu::StringView message) {
            if (status != wgpu::RequestDeviceStatus::Success) {
                std::printf("RESULT fail: device %.*s\n", int(message.length), message.data);
                return;
            }
            state.device = device;
            Render();
        });
    });
    return 0;
}
