// A Direct3D 11 host (Windows): a GLFW window with a D3D11 swapchain shows a
// replay that ForeverViewer renders with Vulkan into the host's own shared
// textures, without copies through the CPU. The host makes the textures
// (shared NT handles) and one shared fence (ID3D11Fence, D3D11.4); the
// renderer imports them (vk::TimelineFrames) and both sides order their
// work on the fence's timeline, on the GPU.
//
//   foreverviewer-example-d3d11-host --packs DIR [--game-data DIR] [--cache DIR]
//       [--frames N] REPLAY[::CHALLENGE]
//
// The renderer keeps GL's bottom-up rows: the host samples with v flipped.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#define GLFW_INCLUDE_NONE
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
// windows.h defines near and far as empty macros; renderer headers use them as names.
#undef near
#undef far

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <foreverviewer/embed.h>

#include "app/viewer/renderer.h"
#include "app/vk/gpu.h"
#include "app/vk/interop.h"

using Microsoft::WRL::ComPtr;
namespace fe = foreverviewer::embed;
namespace vk = foreverviewer::vk;

namespace {

void Check(HRESULT result, const char *what) {
    if (FAILED(result)) {
        char text[96];
        std::snprintf(text, sizeof text, "%s failed (0x%08lx)", what, static_cast<unsigned long>(result));
        throw std::runtime_error(text);
    }
}

bool ReadFile(const std::filesystem::path &path, std::vector<std::uint8_t> *bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    bytes->assign(std::istreambuf_iterator<char>(file), {});
    return true;
}

// A full-screen triangle sampling the frame with v flipped (bottom-up rows).
constexpr char Shader[] = R"(
Texture2D frame : register(t0);
SamplerState point : register(s0);
struct Out { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Out vs(uint id : SV_VertexID) {
    Out o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.position = float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = float2(p.x, 1 - p.y);
    return o;
}
float4 ps(Out i) : SV_Target { return frame.Sample(point, i.uv); }
)";

ComPtr<ID3DBlob> Compile(const char *entry, const char *target) {
    ComPtr<ID3DBlob> code, errors;
    const HRESULT result = D3DCompile(Shader, sizeof Shader - 1u, "frame.hlsl", nullptr, nullptr, entry, target, 0u,
                                      0u, &code, &errors);
    if (FAILED(result)) {
        throw std::runtime_error(errors ? static_cast<const char *>(errors->GetBufferPointer()) : "D3DCompile");
    }
    return code;
}

}  // namespace

int main(int argc, char **argv) {
    fe::Options options;
    std::string replayArgument;
    int frames = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--packs" && i + 1 < argc) options.packDirectory = argv[++i];
        else if (arg == "--game-data" && i + 1 < argc) options.gameDataDirectory = argv[++i];
        else if (arg == "--cache" && i + 1 < argc) options.cacheDirectory = argv[++i];
        else if (arg == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
        else replayArgument = arg;
    }
    if (options.packDirectory.empty() || replayArgument.empty()) {
        std::fprintf(stderr, "usage: %s --packs DIR [--frames N] REPLAY\n", argv[0]);
        return 2;
    }
    constexpr UINT Width = 1280u, Height = 720u;
    constexpr UINT Slots = 2u;
    try {
        // The renderer's device first: the host's D3D device must be on the same adapter (LUID).
        vk::Device device(vk::DeviceOptions{});
        vk::Context context(device, foreverviewer::Renderer::RecordingThreads());
        vk::Gpu gpu(context);
        const vk::DeviceCapabilities &caps = device.Capabilities();
        if (!caps.externalMemoryWin32 || !caps.externalSemaphoreWin32 || !caps.deviceLuidValid) {
            throw std::runtime_error("the Vulkan device cannot share with D3D");
        }
        ComPtr<IDXGIFactory1> factory;
        Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT index = 0u; factory->EnumAdapters1(index, &adapter) != DXGI_ERROR_NOT_FOUND; ++index) {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            if (std::memcmp(&desc.AdapterLuid, caps.deviceLuid.data(), sizeof(LUID)) == 0) break;
            adapter.Reset();
        }
        if (!adapter) throw std::runtime_error("no D3D adapter is the Vulkan device");

        if (glfwInit() != GLFW_TRUE) return 1;
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
        GLFWwindow *window = glfwCreateWindow(Width, Height, "ForeverViewer in Direct3D 11", nullptr, nullptr);
        DXGI_SWAP_CHAIN_DESC swapDesc{};
        swapDesc.BufferDesc.Width = Width;
        swapDesc.BufferDesc.Height = Height;
        swapDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        swapDesc.SampleDesc.Count = 1u;
        swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swapDesc.BufferCount = 2u;
        swapDesc.OutputWindow = glfwGetWin32Window(window);
        swapDesc.Windowed = TRUE;
        swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<ID3D11Device> base;
        ComPtr<ID3D11DeviceContext> baseContext;
        ComPtr<IDXGISwapChain> swapchain;
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1;
        Check(D3D11CreateDeviceAndSwapChain(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0u, &level, 1u,
                                            D3D11_SDK_VERSION, &swapDesc, &swapchain, &base, nullptr, &baseContext),
              "D3D11CreateDeviceAndSwapChain");
        ComPtr<ID3D11Device5> d3d;
        ComPtr<ID3D11DeviceContext4> d3dContext;
        Check(base.As(&d3d), "ID3D11Device5 (D3D11.4 fences)");
        Check(baseContext.As(&d3dContext), "ID3D11DeviceContext4");

        // The host's shared fence and textures, imported by the renderer.
        ComPtr<ID3D11Fence> fence;
        Check(d3d->CreateFence(0u, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence)), "CreateFence");
        HANDLE fenceHandle = nullptr;
        Check(fence->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &fenceHandle), "fence handle");
        vk::TimelineFrames shared(
                gpu, std::make_unique<vk::SharedSemaphore>(device, vk::ExternalHandle::D3D12Fence, fenceHandle, -1));
        CloseHandle(fenceHandle);
        std::array<ComPtr<ID3D11Texture2D>, Slots> textures;
        std::array<ComPtr<ID3D11ShaderResourceView>, Slots> views;
        for (UINT slot = 0u; slot < Slots; ++slot) {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = Width;
            desc.Height = Height;
            desc.MipLevels = desc.ArraySize = 1u;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1u;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
            Check(d3d->CreateTexture2D(&desc, nullptr, &textures[slot]), "CreateTexture2D");
            Check(d3d->CreateShaderResourceView(textures[slot].Get(), nullptr, &views[slot]), "SRV");
            ComPtr<IDXGIResource1> resource;
            Check(textures[slot].As(&resource), "IDXGIResource1");
            HANDLE handle = nullptr;
            Check(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                               nullptr, &handle),
                  "texture handle");
            shared.Add(std::make_unique<vk::SharedImage>(device, Width, Height, VK_FORMAT_R8G8B8A8_UNORM,
                                                         vk::ExternalHandle::D3D11Texture, handle, -1));
            CloseHandle(handle);
        }

        // The host's composition: a full-screen triangle into the back buffer.
        const ComPtr<ID3DBlob> vsCode = Compile("vs", "vs_5_0"), psCode = Compile("ps", "ps_5_0");
        ComPtr<ID3D11VertexShader> vs;
        ComPtr<ID3D11PixelShader> ps;
        Check(d3d->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &vs), "VS");
        Check(d3d->CreatePixelShader(psCode->GetBufferPointer(), psCode->GetBufferSize(), nullptr, &ps), "PS");
        D3D11_SAMPLER_DESC samplerDesc{};
        samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        ComPtr<ID3D11SamplerState> sampler;
        Check(d3d->CreateSamplerState(&samplerDesc, &sampler), "sampler");
        ComPtr<ID3D11Texture2D> backBuffer;
        Check(swapchain->GetBuffer(0u, IID_PPV_ARGS(&backBuffer)), "back buffer");
        ComPtr<ID3D11RenderTargetView> backView;
        Check(d3d->CreateRenderTargetView(backBuffer.Get(), nullptr, &backView), "RTV");

        // The track.
        options.gpu = &gpu;
        const std::size_t separator = replayArgument.find("::");
        const std::filesystem::path replayFile = std::filesystem::u8path(replayArgument.substr(0, separator));
        std::string stem = replayFile.filename().u8string();
        stem = stem.substr(0, stem.find('.'));
        const std::filesystem::path challengeFile = separator != std::string::npos
                ? std::filesystem::u8path(replayArgument.substr(separator + 2u))
                : replayFile.parent_path() / std::filesystem::u8path(stem + ".Challenge.Gbx");
        std::vector<std::uint8_t> replay, challenge;
        if (!ReadFile(replayFile, &replay) || !ReadFile(challengeFile, &challenge)) {
            throw std::runtime_error("replay or challenge unreadable");
        }
        std::string error;
        fe::ReplayRun run;
        if (!fe::ReadReplay(options, replay, &run, &error)) run.controls = {{0, fe::Control::Accelerate, 1}};
        auto race = fe::Race::Create(options, challenge, &error);
        auto renderer = race ? fe::Renderer::Create(options, &error) : nullptr;
        if (!race || !race->SetControls(run.controls, &error) || !renderer || !renderer->LoadRace(*race, &error)) {
            throw std::runtime_error("load: " + error);
        }

        // The fence's timeline: the renderer signals odd values (frame
        // ready), the host even ones (slot released).
        std::uint64_t value = 0u;
        std::array<std::uint64_t, Slots> released{};
        const double start = glfwGetTime();
        for (int frame = 0; !glfwWindowShouldClose(window) && (frames == 0 || frame < frames); ++frame) {
            glfwPollEvents();
            const UINT slot = static_cast<UINT>(frame) % Slots;
            const double clockMs = (glfwGetTime() - start) * 1000.0;
            const double raceMs = std::max(0.0, clockMs - 2600.0);
            const auto tick = static_cast<std::uint32_t>(raceMs / 10.0);
            if (race->State().timeMs / 10u < tick) race->Step(tick - race->State().timeMs / 10u, &error);
            fe::RaceFrame view;
            view.clockMs = clockMs;
            view.tickBlend = static_cast<float>((raceMs - tick * 10.0) / 10.0);

            gpu.BeginFrame();
            vk::Image &target = shared.Begin(slot, released[slot]);
            renderer->RenderRace(view, {&target, static_cast<int>(Width), static_cast<int>(Height)});
            const std::uint64_t ready = ++value;
            shared.End(ready);
            gpu.EndFrame();

            Check(d3dContext->Wait(fence.Get(), ready), "fence wait");
            ID3D11RenderTargetView *targets[] = {backView.Get()};
            d3dContext->OMSetRenderTargets(1u, targets, nullptr);
            const D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(Width), static_cast<float>(Height), 0.0f,
                                          1.0f};
            d3dContext->RSSetViewports(1u, &viewport);
            d3dContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            d3dContext->VSSetShader(vs.Get(), nullptr, 0u);
            d3dContext->PSSetShader(ps.Get(), nullptr, 0u);
            ID3D11ShaderResourceView *resources[] = {views[slot].Get()};
            d3dContext->PSSetShaderResources(0u, 1u, resources);
            ID3D11SamplerState *samplers[] = {sampler.Get()};
            d3dContext->PSSetSamplers(0u, 1u, samplers);
            d3dContext->Draw(3u, 0u);
            ID3D11ShaderResourceView *none[] = {nullptr};
            d3dContext->PSSetShaderResources(0u, 1u, none);
            released[slot] = ++value;
            Check(d3dContext->Signal(fence.Get(), released[slot]), "fence signal");
            d3dContext->Flush();
            swapchain->Present(1u, 0u);
        }
        gpu.Vulkan().Drain();
        renderer.reset();
        glfwDestroyWindow(window);
        glfwTerminate();
    } catch (const std::exception &failure) {
        std::fprintf(stderr, "%s\n", failure.what());
        return 1;
    }
    return 0;
}
