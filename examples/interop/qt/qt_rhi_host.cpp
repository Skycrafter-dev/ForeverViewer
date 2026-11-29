// A Qt host on QRhi (Vulkan): Qt and ForeverViewer share one VkDevice and
// queue. The app makes the device with what both need (vk::Requirements
// plus Qt's preferred extensions), Qt's QRhi imports it, the renderer draws
// a replay into its own image, and QRhi wraps that image (createFrom) and
// draws it on a full-screen triangle. Same queue, same thread: submission
// order and the renderer's final barrier order the two, no semaphores.
//
//   foreverviewer-example-qt-rhi --packs DIR [--game-data DIR] [--cache DIR]
//       [--frames N] [--offscreen OUT.png] REPLAY[::CHALLENGE]
//
// --offscreen renders into a QRhi texture instead of a window (works with
// QT_QPA_PLATFORM=offscreen) and saves the last frame.

#include <algorithm>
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

// After the renderer's headers, so Vulkan's prototypes stay declared (Qt
// includes vulkan.h with VK_NO_PROTOTYPES otherwise).
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QVulkanInstance>
#include <QWindow>
#include <rhi/qrhi.h>

namespace fe = foreverviewer::embed;
namespace vk = foreverviewer::vk;

namespace {

bool ReadFile(const std::filesystem::path &path, std::vector<std::uint8_t> *bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    bytes->assign(std::istreambuf_iterator<char>(file), {});
    return true;
}

QShader LoadShader(const char *name) {
    QFile file(name);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(std::string("no shader ") + name);
    return QShader::fromSerialized(file.readAll());
}

}  // namespace

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    fe::Options options;
    std::string replayArgument, offscreen;
    int frames = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--packs" && i + 1 < argc) options.packDirectory = argv[++i];
        else if (arg == "--game-data" && i + 1 < argc) options.gameDataDirectory = argv[++i];
        else if (arg == "--cache" && i + 1 < argc) options.cacheDirectory = argv[++i];
        else if (arg == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
        else if (arg == "--offscreen" && i + 1 < argc) offscreen = argv[++i];
        else replayArgument = arg;
    }
    if (options.packDirectory.empty() || replayArgument.empty()) {
        std::fprintf(stderr, "usage: %s --packs DIR [--frames N] [--offscreen OUT.png] REPLAY\n", argv[0]);
        return 2;
    }
    if (!offscreen.empty() && frames == 0) frames = 120;
    const QSize size(1280, 720);

    try {
        // Qt's Vulkan instance, then the app's device on it.
        QVulkanInstance instance;
        instance.setApiVersion(QVersionNumber(1, 3));
        instance.setExtensions(QRhiVulkanInitParams::preferredInstanceExtensions());
        if (!instance.create()) {
            throw std::runtime_error("no Vulkan instance (VkResult " + std::to_string(instance.errorCode()) +
                                     "; the Qt platform plugin needs Vulkan support, e.g. xcb or wayland)");
        }
        const std::uint32_t apiVersion =
                instance.apiVersion() >= QVersionNumber(1, 3) ? VK_API_VERSION_1_3 : VK_API_VERSION_1_2;
        std::uint32_t count = 0u;
        vkEnumeratePhysicalDevices(instance.vkInstance(), &count, nullptr);
        std::vector<VkPhysicalDevice> physicals(count);
        vkEnumeratePhysicalDevices(instance.vkInstance(), &count, physicals.data());
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        for (VkPhysicalDevice candidate : physicals) {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(candidate, &properties);
            if (physical == VK_NULL_HANDLE || properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
                physical = candidate;
            }
        }
        std::uint32_t family = 0u;
        {
            std::uint32_t familyCount = 0u;
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
            std::vector<VkQueueFamilyProperties> families(familyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families.data());
            while (family < familyCount && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) ++family;
        }
        // The renderer's requirements, merged with what Qt asks for.
        const std::unique_ptr<vk::DeviceRequirements> required =
                vk::Requirements(physical, apiVersion, offscreen.empty());
        std::vector<std::string> extensionNames;
        for (const char *name : required->deviceExtensions) extensionNames.emplace_back(name);
        std::uint32_t available = 0u;
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &available, nullptr);
        std::vector<VkExtensionProperties> availableList(available);
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &available, availableList.data());
        for (const QByteArray &name : QRhiVulkanInitParams::preferredExtensionsForImportedDevice()) {
            const bool has = std::any_of(availableList.begin(), availableList.end(), [&](const auto &entry) {
                return name == entry.extensionName;
            });
            if (has && std::find(extensionNames.begin(), extensionNames.end(), name.toStdString()) ==
                               extensionNames.end()) {
                extensionNames.push_back(name.toStdString());
            }
        }
        std::vector<const char *> extensions;
        for (const std::string &name : extensionNames) extensions.push_back(name.c_str());
        const float priority = 1.0f;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueFamilyIndex = family;
        queueInfo.queueCount = 1u;
        queueInfo.pQueuePriorities = &priority;
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.pNext = &required->features2;
        deviceInfo.queueCreateInfoCount = 1u;
        deviceInfo.pQueueCreateInfos = &queueInfo;
        deviceInfo.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
        deviceInfo.ppEnabledExtensionNames = extensions.data();
        VkDevice vkDevice = VK_NULL_HANDLE;
        if (vkCreateDevice(physical, &deviceInfo, nullptr, &vkDevice) != VK_SUCCESS) {
            throw std::runtime_error("vkCreateDevice failed");
        }

        {
            // Qt on the device.
            QWindow window;
            QRhiVulkanInitParams params;
            params.inst = &instance;
            if (offscreen.empty()) {
                window.setSurfaceType(QSurface::VulkanSurface);
                window.setVulkanInstance(&instance);
                window.resize(size);
                window.setTitle("ForeverViewer in Qt (QRhi)");
                window.show();
                params.window = &window;
            }
            QRhiVulkanNativeHandles imported;
            imported.physDev = physical;
            imported.dev = vkDevice;
            imported.gfxQueueFamilyIdx = family;
            imported.gfxQueueIdx = 0u;
            std::unique_ptr<QRhi> rhi(QRhi::create(QRhi::Vulkan, &params, {}, &imported));
            if (!rhi) throw std::runtime_error("QRhi could not import the device");

            // The renderer on the same device.
            vk::DeviceOptions deviceOptions;
            vk::HostDevice host;
            host.instance = instance.vkInstance();
            host.physical = physical;
            host.device = vkDevice;
            host.apiVersion = apiVersion;
            host.queueFamily = family;
            deviceOptions.host = host;
            vk::Device device(deviceOptions);
            vk::Context context(device, foreverviewer::Renderer::RecordingThreads());
            vk::Gpu gpu(context);
            options.gpu = &gpu;
            vk::ImageDesc colorDesc;
            colorDesc.width = static_cast<std::uint32_t>(size.width());
            colorDesc.height = static_cast<std::uint32_t>(size.height());
            colorDesc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            const vk::TextureId color = gpu.CreateTexture(colorDesc, "Qt host frame");
            vk::Image &frameImage = gpu.ImageOf(color);

            // Qt's view of the renderer's image, and what draws it.
            std::unique_ptr<QRhiTexture> frameTexture(rhi->newTexture(QRhiTexture::RGBA8, size));
            if (!frameTexture->createFrom({reinterpret_cast<quint64>(frameImage.Handle()),
                                           VK_IMAGE_LAYOUT_UNDEFINED})) {
                throw std::runtime_error("QRhiTexture::createFrom failed");
            }
            std::unique_ptr<QRhiSampler> sampler(rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                                                 QRhiSampler::None, QRhiSampler::ClampToEdge,
                                                                 QRhiSampler::ClampToEdge));
            sampler->create();
            std::unique_ptr<QRhiShaderResourceBindings> bindings(rhi->newShaderResourceBindings());
            bindings->setBindings({QRhiShaderResourceBinding::sampledTexture(
                    0, QRhiShaderResourceBinding::FragmentStage, frameTexture.get(), sampler.get())});
            bindings->create();

            std::unique_ptr<QRhiSwapChain> swapchain;
            std::unique_ptr<QRhiTexture> output;
            std::unique_ptr<QRhiTextureRenderTarget> outputTarget;
            std::unique_ptr<QRhiRenderPassDescriptor> passDescriptor;
            if (offscreen.empty()) {
                swapchain.reset(rhi->newSwapChain());
                swapchain->setWindow(&window);
                passDescriptor.reset(swapchain->newCompatibleRenderPassDescriptor());
                swapchain->setRenderPassDescriptor(passDescriptor.get());
                if (!swapchain->createOrResize()) throw std::runtime_error("swapchain");
            } else {
                output.reset(rhi->newTexture(QRhiTexture::RGBA8, size, 1,
                                             QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
                output->create();
                outputTarget.reset(rhi->newTextureRenderTarget({output.get()}));
                passDescriptor.reset(outputTarget->newCompatibleRenderPassDescriptor());
                outputTarget->setRenderPassDescriptor(passDescriptor.get());
                outputTarget->create();
            }
            std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
            pipeline->setShaderStages({{QRhiShaderStage::Vertex, LoadShader(":/frame.vert.qsb")},
                                       {QRhiShaderStage::Fragment, LoadShader(":/frame.frag.qsb")}});
            pipeline->setVertexInputLayout({});
            pipeline->setShaderResourceBindings(bindings.get());
            pipeline->setRenderPassDescriptor(passDescriptor.get());
            if (!pipeline->create()) throw std::runtime_error("pipeline");

            // The track.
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
            if (!race || !race->SetControls(run.controls, &error) || !renderer ||
                !renderer->LoadRace(*race, &error)) {
                throw std::runtime_error("load: " + error);
            }

            QRhiReadbackResult readback;
            for (int frame = 0; frames == 0 || frame < frames; ++frame) {
                app.processEvents();
                if (offscreen.empty() && !window.isVisible()) break;
                const double clockMs = frame * (1000.0 / 60.0);
                const double raceMs = std::max(0.0, clockMs - 2600.0);
                const auto tick = static_cast<std::uint32_t>(raceMs / 10.0);
                if (race->State().timeMs / 10u < tick) race->Step(tick - race->State().timeMs / 10u, &error);
                fe::RaceFrame view;
                view.clockMs = clockMs;
                view.tickBlend = static_cast<float>((raceMs - tick * 10.0) / 10.0);

                // The renderer's frame; its last barrier makes the image
                // readable by fragment shaders of later submissions (Qt's).
                gpu.BeginFrame();
                renderer->RenderRace(view, {&frameImage, size.width(), size.height()});
                frameImage.Transition(gpu.Outside(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                gpu.EndFrame();
                frameTexture->setNativeLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

                // Qt's frame.
                QRhiCommandBuffer *commands = nullptr;
                QRhiRenderTarget *target = nullptr;
                if (swapchain) {
                    if (rhi->beginFrame(swapchain.get()) != QRhi::FrameOpSuccess) continue;
                    commands = swapchain->currentFrameCommandBuffer();
                    target = swapchain->currentFrameRenderTarget();
                } else {
                    rhi->beginOffscreenFrame(&commands);
                    target = outputTarget.get();
                }
                commands->beginPass(target, Qt::black, {1.0f, 0});
                commands->setGraphicsPipeline(pipeline.get());
                const QSize pixels = target->pixelSize();
                commands->setViewport({0, 0, float(pixels.width()), float(pixels.height())});
                commands->setShaderResources();
                commands->draw(3);
                QRhiResourceUpdateBatch *updates = nullptr;
                if (!swapchain && frame + 1 == frames) {
                    updates = rhi->nextResourceUpdateBatch();
                    updates->readBackTexture({output.get()}, &readback);
                }
                commands->endPass(updates);
                if (swapchain) rhi->endFrame(swapchain.get());
                else rhi->endOffscreenFrame();
                // Where Qt left the image is where the renderer's next frame starts.
                frameImage.AssumeLayout(static_cast<VkImageLayout>(frameTexture->nativeTexture().layout));
            }
            rhi->finish();
            if (!offscreen.empty()) {
                QImage image(reinterpret_cast<const uchar *>(readback.data.constData()), readback.pixelSize.width(),
                             readback.pixelSize.height(), QImage::Format_RGBA8888);
                image.save(QString::fromStdString(offscreen));
                std::printf("wrote %s (%d frames, validation errors %u)\n", offscreen.c_str(), frames,
                            device.ValidationErrors());
            }
            renderer.reset();
            race.reset();
            gpu.Vulkan().Drain();
            pipeline.reset();
            bindings.reset();
            sampler.reset();
            frameTexture.reset();
            outputTarget.reset();
            output.reset();
            passDescriptor.reset();
            swapchain.reset();
            gpu.DestroyTexture(color);
        }
        vkDestroyDevice(vkDevice, nullptr);
    } catch (const std::exception &failure) {
        std::fprintf(stderr, "%s\n", failure.what());
        return 1;
    }
    return 0;
}
