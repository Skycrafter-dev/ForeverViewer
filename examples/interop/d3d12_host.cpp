// A Direct3D 12 host (Windows): a GLFW window with a D3D12 swapchain shows a
// replay that ForeverViewer renders with Vulkan into the host's own shared
// resources (committed, D3D12_HEAP_FLAG_SHARED), ordered by one shared
// ID3D12Fence that Vulkan imports as a timeline semaphore. No CPU copies and
// no CPU waits between the two APIs.
//
//   foreverviewer-example-d3d12-host --packs DIR [--game-data DIR] [--cache DIR]
//       [--frames N] REPLAY[::CHALLENGE]
//
// The renderer keeps GL's bottom-up rows: the host samples with v flipped.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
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
    if (FAILED(D3DCompile(Shader, sizeof Shader - 1u, "frame.hlsl", nullptr, nullptr, entry, target, 0u, 0u, &code,
                          &errors))) {
        throw std::runtime_error(errors ? static_cast<const char *>(errors->GetBufferPointer()) : "D3DCompile");
    }
    return code;
}

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = from;
    barrier.Transition.StateAfter = to;
    return barrier;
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
        vk::Device device(vk::DeviceOptions{});
        vk::Context context(device, foreverviewer::Renderer::RecordingThreads());
        vk::Gpu gpu(context);
        const vk::DeviceCapabilities &caps = device.Capabilities();
        if (!caps.externalMemoryWin32 || !caps.externalSemaphoreWin32 || !caps.deviceLuidValid) {
            throw std::runtime_error("the Vulkan device cannot share with D3D");
        }
        ComPtr<IDXGIFactory4> factory;
        Check(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
        LUID luid{};
        std::memcpy(&luid, caps.deviceLuid.data(), sizeof luid);
        ComPtr<IDXGIAdapter1> adapter;
        Check(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter)), "no D3D adapter is the Vulkan device");
        ComPtr<ID3D12Device> d3d;
        Check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d3d)), "D3D12CreateDevice");

        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        ComPtr<ID3D12CommandQueue> queue;
        Check(d3d->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)), "queue");
        std::array<ComPtr<ID3D12CommandAllocator>, Slots> allocators;
        for (auto &allocator : allocators) {
            Check(d3d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "allocator");
        }
        ComPtr<ID3D12GraphicsCommandList> list;
        Check(d3d->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].Get(), nullptr,
                                     IID_PPV_ARGS(&list)),
              "command list");
        list->Close();

        if (glfwInit() != GLFW_TRUE) return 1;
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
        GLFWwindow *window = glfwCreateWindow(Width, Height, "ForeverViewer in Direct3D 12", nullptr, nullptr);
        DXGI_SWAP_CHAIN_DESC1 swapDesc{};
        swapDesc.Width = Width;
        swapDesc.Height = Height;
        swapDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        swapDesc.SampleDesc.Count = 1u;
        swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swapDesc.BufferCount = 2u;
        swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain1> swapchain1;
        Check(factory->CreateSwapChainForHwnd(queue.Get(), glfwGetWin32Window(window), &swapDesc, nullptr, nullptr,
                                              &swapchain1),
              "swapchain");
        ComPtr<IDXGISwapChain3> swapchain;
        Check(swapchain1.As(&swapchain), "IDXGISwapChain3");

        // One shared fence: the renderer signals odd values, the host even ones.
        ComPtr<ID3D12Fence> fence;
        Check(d3d->CreateFence(0u, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence)), "fence");
        HANDLE fenceHandle = nullptr;
        Check(d3d->CreateSharedHandle(fence.Get(), nullptr, GENERIC_ALL, nullptr, &fenceHandle), "fence handle");
        vk::TimelineFrames shared(
                gpu, std::make_unique<vk::SharedSemaphore>(device, vk::ExternalHandle::D3D12Fence, fenceHandle, -1));
        CloseHandle(fenceHandle);

        // Descriptors: the shared frames' SRVs and the back buffers' RTVs.
        D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, Slots,
                                               D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0u};
        ComPtr<ID3D12DescriptorHeap> srvHeap, rtvHeap;
        Check(d3d->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&srvHeap)), "SRV heap");
        D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2u, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0u};
        Check(d3d->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&rtvHeap)), "RTV heap");
        const UINT srvStep = d3d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        const UINT rtvStep = d3d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

        std::array<ComPtr<ID3D12Resource>, Slots> textures;
        for (UINT slot = 0u; slot < Slots; ++slot) {
            D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width = Width;
            desc.Height = Height;
            desc.DepthOrArraySize = 1u;
            desc.MipLevels = 1u;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1u;
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
            Check(d3d->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &desc, D3D12_RESOURCE_STATE_COMMON,
                                               nullptr, IID_PPV_ARGS(&textures[slot])),
                  "shared texture");
            HANDLE handle = nullptr;
            Check(d3d->CreateSharedHandle(textures[slot].Get(), nullptr, GENERIC_ALL, nullptr, &handle),
                  "texture handle");
            const D3D12_RESOURCE_ALLOCATION_INFO info = d3d->GetResourceAllocationInfo(0u, 1u, &desc);
            shared.Add(std::make_unique<vk::SharedImage>(device, Width, Height, VK_FORMAT_R8G8B8A8_UNORM,
                                                         vk::ExternalHandle::D3D12Resource, handle, -1,
                                                         info.SizeInBytes));
            CloseHandle(handle);
            D3D12_CPU_DESCRIPTOR_HANDLE at = srvHeap->GetCPUDescriptorHandleForHeapStart();
            at.ptr += slot * srvStep;
            d3d->CreateShaderResourceView(textures[slot].Get(), nullptr, at);
        }
        std::array<ComPtr<ID3D12Resource>, 2> backBuffers;
        for (UINT index = 0u; index < 2u; ++index) {
            Check(swapchain->GetBuffer(index, IID_PPV_ARGS(&backBuffers[index])), "back buffer");
            D3D12_CPU_DESCRIPTOR_HANDLE at = rtvHeap->GetCPUDescriptorHandleForHeapStart();
            at.ptr += index * rtvStep;
            d3d->CreateRenderTargetView(backBuffers[index].Get(), nullptr, at);
        }

        // The composition pipeline: one SRV table and a static point sampler.
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 0u, 0u, 0u};
        D3D12_ROOT_PARAMETER parameter{};
        parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameter.DescriptorTable = {1u, &range};
        parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rootDesc{1u, &parameter, 1u, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> rootBlob, rootErrors;
        Check(D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rootBlob, &rootErrors),
              "root signature");
        ComPtr<ID3D12RootSignature> root;
        Check(d3d->CreateRootSignature(0u, rootBlob->GetBufferPointer(), rootBlob->GetBufferSize(),
                                       IID_PPV_ARGS(&root)),
              "root signature");
        const ComPtr<ID3DBlob> vsCode = Compile("vs", "vs_5_0"), psCode = Compile("ps", "ps_5_0");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
        psoDesc.pRootSignature = root.Get();
        psoDesc.VS = {vsCode->GetBufferPointer(), vsCode->GetBufferSize()};
        psoDesc.PS = {psCode->GetBufferPointer(), psCode->GetBufferSize()};
        psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        psoDesc.SampleMask = UINT_MAX;
        psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        psoDesc.NumRenderTargets = 1u;
        psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        psoDesc.SampleDesc.Count = 1u;
        ComPtr<ID3D12PipelineState> pso;
        Check(d3d->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pso)), "PSO");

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

        std::uint64_t value = 0u;
        std::array<std::uint64_t, Slots> released{};
        HANDLE cpuEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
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

            // The host's allocator for this slot was last used two frames ago.
            if (fence->GetCompletedValue() < released[slot]) {
                fence->SetEventOnCompletion(released[slot], cpuEvent);
                WaitForSingleObject(cpuEvent, INFINITE);
            }
            Check(queue->Wait(fence.Get(), ready), "queue wait");
            allocators[slot]->Reset();
            list->Reset(allocators[slot].Get(), pso.Get());
            const UINT back = swapchain->GetCurrentBackBufferIndex();
            D3D12_RESOURCE_BARRIER barriers[] = {
                    Transition(backBuffers[back].Get(), D3D12_RESOURCE_STATE_PRESENT,
                               D3D12_RESOURCE_STATE_RENDER_TARGET),
                    Transition(textures[slot].Get(), D3D12_RESOURCE_STATE_COMMON,
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
            list->ResourceBarrier(2u, barriers);
            D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvHeap->GetCPUDescriptorHandleForHeapStart();
            rtv.ptr += back * rtvStep;
            list->OMSetRenderTargets(1u, &rtv, FALSE, nullptr);
            const D3D12_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(Width), static_cast<float>(Height), 0.0f,
                                          1.0f};
            const D3D12_RECT scissor{0, 0, static_cast<LONG>(Width), static_cast<LONG>(Height)};
            list->RSSetViewports(1u, &viewport);
            list->RSSetScissorRects(1u, &scissor);
            list->SetGraphicsRootSignature(root.Get());
            ID3D12DescriptorHeap *heaps[] = {srvHeap.Get()};
            list->SetDescriptorHeaps(1u, heaps);
            D3D12_GPU_DESCRIPTOR_HANDLE srv = srvHeap->GetGPUDescriptorHandleForHeapStart();
            srv.ptr += slot * srvStep;
            list->SetGraphicsRootDescriptorTable(0u, srv);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            list->DrawInstanced(3u, 1u, 0u, 0u);
            std::swap(barriers[0].Transition.StateBefore, barriers[0].Transition.StateAfter);
            std::swap(barriers[1].Transition.StateBefore, barriers[1].Transition.StateAfter);
            list->ResourceBarrier(2u, barriers);
            Check(list->Close(), "close");
            ID3D12CommandList *lists[] = {list.Get()};
            queue->ExecuteCommandLists(1u, lists);
            released[slot] = ++value;
            Check(queue->Signal(fence.Get(), released[slot]), "queue signal");
            swapchain->Present(1u, 0u);
        }
        gpu.Vulkan().Drain();
        fence->SetEventOnCompletion(value, cpuEvent);
        WaitForSingleObject(cpuEvent, INFINITE);
        CloseHandle(cpuEvent);
        renderer.reset();
        glfwDestroyWindow(window);
        glfwTerminate();
    } catch (const std::exception &failure) {
        std::fprintf(stderr, "%s\n", failure.what());
        return 1;
    }
    return 0;
}
