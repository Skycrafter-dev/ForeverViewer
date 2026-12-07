#include "app/vk/pipeline.h"

#include "app/vk/load_profile.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

namespace foreverviewer::vk {

// Hashed and compared as bytes: every byte must be a member.
static_assert(sizeof(PipelineDesc) == 272u + sizeof(void *), "PipelineDesc has padding");

// Whether the program has late-specialized bools (ProgramSources::lateSpecialized).
static bool HasLate(const Program &program) {
    for (const Specialization &specialization : program.Specializations()) {
        if (specialization.word == LateWord) return true;
    }
    return false;
}

std::size_t PipelineDescHash::operator()(const PipelineDesc &desc) const {
    const auto *words = reinterpret_cast<const std::uint32_t *>(&desc);
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (std::size_t index = 0u; index < sizeof(PipelineDesc) / 4u; ++index) {
        hash = (hash ^ words[index]) * 0x100000001b3ull;
    }
    return static_cast<std::size_t>(hash ^ (hash >> 32u));
}

VkShaderStageFlags PushConstantStages() {
    // FOREVERVIEWER_PUSH_STAGES=all: every stage (else the graphics stages
    // programs have).
    static const VkShaderStageFlags stages = [] {
        const char *value = std::getenv("FOREVERVIEWER_PUSH_STAGES");
        return value != nullptr && std::strcmp(value, "all") == 0
                ? VkShaderStageFlags(VK_SHADER_STAGE_ALL)
                : VkShaderStageFlags(VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_GEOMETRY_BIT |
                                     VK_SHADER_STAGE_FRAGMENT_BIT);
    }();
    return stages;
}

PipelineLayout::PipelineLayout(Device &device, VkDescriptorSetLayout textureTable) : device_(device) {
    // The program's constants and its large arrays (see Program::LargeOffset).
    std::array<VkDescriptorSetLayoutBinding, 2> constants{};
    for (std::uint32_t binding = 0u; binding < 2u; ++binding) {
        constants[binding].binding = binding;
        constants[binding].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        constants[binding].descriptorCount = 1u;
        constants[binding].stageFlags = VK_SHADER_STAGE_ALL;
    }
    VkDescriptorSetLayoutCreateInfo constantsInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    constantsInfo.bindingCount = 2u;
    constantsInfo.pBindings = constants.data();
    Check(vkCreateDescriptorSetLayout(device.Handle(), &constantsInfo, nullptr, &constants_),
          "Create constants layout");

    std::vector<VkDescriptorSetLayoutBinding> push;
    for (std::uint32_t binding = 0u; binding < StorageBufferBindings; ++binding) {
        push.push_back({binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_ALL, nullptr});
    }
    for (std::uint32_t binding = 0u; binding < StorageImageBindings; ++binding) {
        push.push_back({StorageImageFirstBinding + binding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1u,
                        VK_SHADER_STAGE_ALL, nullptr});
    }
    VkDescriptorSetLayoutCreateInfo pushInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    pushInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    pushInfo.bindingCount = static_cast<std::uint32_t>(push.size());
    pushInfo.pBindings = push.data();
    Check(vkCreateDescriptorSetLayout(device.Handle(), &pushInfo, nullptr, &push_), "Create push layout");

    const VkDescriptorSetLayout sets[] = {textureTable, constants_, push_};
    pushBytes_ = PushConstantBytes(device);
    VkPushConstantRange range{PushConstantStages(), 0u, pushBytes_};
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = 3u;
    info.pSetLayouts = sets;
    info.pushConstantRangeCount = 1u;
    info.pPushConstantRanges = &range;
    Check(vkCreatePipelineLayout(device.Handle(), &info, nullptr, &layout_), "Create pipeline layout");
}

PipelineLayout::~PipelineLayout() {
    vkDestroyPipelineLayout(device_.Handle(), layout_, nullptr);
    vkDestroyDescriptorSetLayout(device_.Handle(), push_, nullptr);
    vkDestroyDescriptorSetLayout(device_.Handle(), constants_, nullptr);
}

Pipelines::Pipelines(Device &device, PipelineLayout &layout) : device_(device), layout_(layout), parts_(device) {
    VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    Check(vkCreatePipelineCache(device.Handle(), &info, nullptr, &cache_), "Create pipeline cache");
    parts_.Use(layout_.Handle(), cache_);
    // FOREVERVIEWER_PIPELINE_CACHE: a file the driver's cache is loaded
    // from and saved to (tests on slow drivers).
    if (const char *path = std::getenv("FOREVERVIEWER_PIPELINE_CACHE")) LoadCache(path);
}

Pipelines::~Pipelines() {
    {
        std::lock_guard<std::mutex> lock(optimizeMutex_);
        stopOptimizing_ = true;
        optimizeQueue_.clear();
    }
    optimizeWake_.notify_all();
    if (optimizer_.joinable()) optimizer_.join();
    if (const char *path = std::getenv("FOREVERVIEWER_PIPELINE_CACHE")) SaveCache(path);
    for (const auto &entry : graphics_) vkDestroyPipeline(device_.Handle(), entry.second, nullptr);
    for (const auto &entry : replaced_) vkDestroyPipeline(device_.Handle(), entry.second, nullptr);
    for (const auto &entry : compute_) vkDestroyPipeline(device_.Handle(), entry.second, nullptr);
    vkDestroyPipelineCache(device_.Handle(), cache_, nullptr);
}

namespace {

// Pipeline lists: a header naming the description layout, then records.
constexpr std::uint32_t ListMagic = 0x4c505646u;  // "FVPL"
constexpr std::uint32_t ListRecordBytes = sizeof(ProgramKey) + sizeof(PipelineDesc);
// The most pipelines a list keeps (the newest).
constexpr std::size_t ListLimit = 16384u;
// The driver's cache keeps every pipeline ever merged into it: a larger
// file is dropped, and the next save holds this run's pipelines alone
// (the list's prewarm remakes those of the programs alive).
constexpr std::uintmax_t CacheByteLimit = 256u << 20u;

}  // namespace

void Pipelines::LoadCache(const std::string &path) {
    std::error_code sizeError;
    const std::uintmax_t bytes = std::filesystem::file_size(path, sizeError);
    std::ifstream file(path, std::ios::binary);
    if (!file) return;
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!sizeError && bytes <= CacheByteLimit) {
        std::vector<char> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
        info.initialDataSize = data.size();
        info.pInitialData = data.data();
        VkPipelineCache loaded = VK_NULL_HANDLE;
        if (vkCreatePipelineCache(device_.Handle(), &info, nullptr, &loaded) != VK_SUCCESS) return;
        vkMergePipelineCaches(device_.Handle(), cache_, 1u, &loaded);
        vkDestroyPipelineCache(device_.Handle(), loaded, nullptr);
        std::size_t size = 0u;
        if (vkGetPipelineCacheData(device_.Handle(), cache_, &size, nullptr) == VK_SUCCESS) savedBytes_ = size;
    }

    std::ifstream list(path + ".list", std::ios::binary);
    std::uint32_t header[2] = {};
    if (!list.read(reinterpret_cast<char *>(header), sizeof header) || header[0] != ListMagic ||
        header[1] != ListRecordBytes) {
        return;
    }
    earlier_.clear();
    Recorded record;
    while (earlier_.size() < ListLimit && list.read(reinterpret_cast<char *>(record.key.data()), sizeof record.key) &&
           list.read(reinterpret_cast<char *>(&record.desc), sizeof record.desc)) {
        earlier_.push_back(record);
    }
}

void Pipelines::SaveCache(const std::string &path) const {
    std::size_t size = 0u;
    if (vkGetPipelineCacheData(device_.Handle(), cache_, &size, nullptr) != VK_SUCCESS || size == savedBytes_) return;
    std::vector<char> data(size);
    if (vkGetPipelineCacheData(device_.Handle(), cache_, &size, data.data()) != VK_SUCCESS) return;
    {
        std::ofstream file(path + ".tmp", std::ios::binary | std::ios::trunc);
        file.write(data.data(), static_cast<std::streamsize>(size));
        if (!file) return;
    }
    std::error_code ignored;
    std::filesystem::rename(path + ".tmp", path, ignored);
    if (ignored) return;
    savedBytes_ = size;
    {
        // Other files of the device (other drivers' and builds'): the
        // newest few stay (builds side by side), the rest go.
        const std::filesystem::path file(path);
        const std::string name = file.filename().string();
        std::size_t cut = 0u;
        for (int dash = 0; dash < 3 && cut != std::string::npos; ++dash) cut = name.find('-', cut + (dash != 0));
        const std::string prefix = name.substr(0u, cut == std::string::npos ? name.size() : cut + 1u);
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> others;
        for (const auto &entry : std::filesystem::directory_iterator(file.parent_path(), ignored)) {
            const std::string other = entry.path().filename().string();
            if (other == name || other.rfind(prefix, 0u) != 0u || other.size() < 4u ||
                other.compare(other.size() - 4u, 4u, ".bin") != 0) continue;
            others.emplace_back(entry.last_write_time(ignored), entry.path());
        }
        constexpr std::size_t KeptOthers = 2u;
        std::sort(others.begin(), others.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
        for (std::size_t index = KeptOthers; index < others.size(); ++index) {
            std::filesystem::remove(others[index].second, ignored);
            std::filesystem::remove(others[index].second.string() + ".list", ignored);
        }
    }

    // This run's pipelines first, then the earlier ones it did not make.
    std::vector<Recorded> list;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        list = made_;
        std::unordered_map<PipelineDesc, std::vector<ProgramKey>, PipelineDescHash> seen;
        for (const Recorded &record : made_) seen[record.desc].push_back(record.key);
        for (const Recorded &record : earlier_) {
            if (list.size() >= ListLimit) break;
            auto &keys = seen[record.desc];
            if (std::find(keys.begin(), keys.end(), record.key) != keys.end()) continue;
            keys.push_back(record.key);
            list.push_back(record);
        }
    }
    {
        std::ofstream file(path + ".list.tmp", std::ios::binary | std::ios::trunc);
        const std::uint32_t header[2] = {ListMagic, ListRecordBytes};
        file.write(reinterpret_cast<const char *>(header), sizeof header);
        for (const Recorded &record : list) {
            file.write(reinterpret_cast<const char *>(record.key.data()), sizeof record.key);
            file.write(reinterpret_cast<const char *>(&record.desc), sizeof record.desc);
        }
        if (!file) return;
    }
    std::filesystem::rename(path + ".list.tmp", path + ".list", ignored);
}

std::size_t Pipelines::Prewarm(std::uint32_t threads) {
    std::vector<Recorded> work;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        work = earlier_;
    }
    std::atomic<std::size_t> next{0u};
    std::atomic<std::size_t> made{0u};
    std::vector<std::uint8_t> stale(work.size(), 0u);
    const auto run = [&] {
        for (std::size_t index = next++; index < work.size(); index = next++) {
            // The programs stay alive while their pipelines are made.
            Program::WithAlive(work[index].key, [&](const Program &program) {
                // Draws give every vertex input an attribute (a constant one
                // when the mesh lacks it): a record without them is stale.
                const PipelineDesc &recorded = work[index].desc;
                for (const VertexInput &input : program.VertexInputs()) {
                    bool found = false;
                    for (std::uint32_t attribute = 0u; attribute < recorded.vertexAttributeCount && !found; ++attribute)
                        found = recorded.attributes[attribute].location == input.location;
                    if (!found) {
                        stale[index] = 1u;
                        return;
                    }
                }
                PipelineDesc desc = recorded;
                desc.source = &program;
                desc.program = program.Id();
                {
                    std::shared_lock<std::shared_mutex> lock(mutex_);
                    if (graphics_.find(desc) != graphics_.end()) return;
                }
                try {
                    Graphics(desc);
                    ++made;
                } catch (const std::exception &) {
                    // A draw that needs it makes it again and reports the failure.
                }
            });
        }
    };
    std::vector<std::thread> workers;
    const std::size_t count = std::min<std::size_t>(std::max(threads, 1u), work.size());
    for (std::size_t worker = 1u; worker < count; ++worker) workers.emplace_back(run);
    run();
    for (std::thread &worker : workers) worker.join();
    // Stale records leave the list (SaveCache writes the earlier ones back).
    if (std::find(stale.begin(), stale.end(), 1u) != stale.end()) {
        std::unordered_map<PipelineDesc, std::vector<ProgramKey>, PipelineDescHash> dropped;
        for (std::size_t index = 0u; index < work.size(); ++index)
            if (stale[index] != 0u) dropped[work[index].desc].push_back(work[index].key);
        std::unique_lock<std::shared_mutex> lock(mutex_);
        std::vector<Recorded> kept;
        kept.reserve(earlier_.size());
        for (const Recorded &record : earlier_) {
            const auto found = dropped.find(record.desc);
            if (found == dropped.end() ||
                std::find(found->second.begin(), found->second.end(), record.key) == found->second.end()) {
                kept.push_back(record);
            }
        }
        earlier_.swap(kept);
    }
    return made;
}

void Pipelines::Register(const Program &program) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    programs_[program.Id()] = &program;
}

void Pipelines::Unregister(const Program &program) {
    // No optimized link of the program's parts runs or stays queued. The
    // linking lock first, then the queue's (the optimizer thread makes
    // pipelines, which queues their links, while it holds the first).
    std::lock_guard<std::mutex> linking(linkingMutex_);
    std::lock_guard<std::mutex> queue(optimizeMutex_);
    for (auto job = optimizeQueue_.begin(); job != optimizeQueue_.end();) {
        if (job->desc.program == program.Id()) {
            job = optimizeQueue_.erase(job);
        } else {
            job = std::next(job);
        }
    }
    std::unique_lock<std::shared_mutex> lock(mutex_);
    // Handles destroyed here may name new pipelines later.
    successors_.clear();
    for (auto entry = replaced_.begin(); entry != replaced_.end();) {
        if (entry->first == program.Id()) {
            vkDestroyPipeline(device_.Handle(), entry->second, nullptr);
            entry = replaced_.erase(entry);
        } else {
            ++entry;
        }
    }
    generation_.fetch_add(1u, std::memory_order_acq_rel);
    destroyed_.fetch_add(1u, std::memory_order_acq_rel);
    programs_.erase(program.Id());
    for (auto entry = graphics_.begin(); entry != graphics_.end();) {
        if (entry->first.program == program.Id()) {
            vkDestroyPipeline(device_.Handle(), entry->second, nullptr);
            entry = graphics_.erase(entry);
        } else {
            ++entry;
        }
    }
    parts_.Forget(program.Id());
    const auto compute = compute_.find(program.Id());
    if (compute != compute_.end()) {
        vkDestroyPipeline(device_.Handle(), compute->second, nullptr);
        compute_.erase(compute);
    }
}

std::size_t Pipelines::Count() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return graphics_.size() + compute_.size();
}

VkPipeline Pipelines::Graphics(const PipelineDesc &desc) {
    const Program *program = nullptr;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        const auto found = graphics_.find(desc);
        if (found != graphics_.end()) return found->second;
        const auto named = programs_.find(desc.program);
        program = named != programs_.end() ? named->second : desc.source;
        if (program == nullptr) throw std::runtime_error("Pipeline without a program");
    }
    const auto start = LoadProfile::Clock::now();
    PipelineParts::Libraries libraries{};
    const VkPipeline made = Create(desc, *program, &libraries);
    LoadProfile::Add("pipelines/graphics", LoadProfile::Since(start));
    std::unique_lock<std::shared_mutex> lock(mutex_);
    const auto inserted = graphics_.emplace(desc, made);
    if (!inserted.second) {
        vkDestroyPipeline(device_.Handle(), made, nullptr);
        return inserted.first->second;
    }
    Recorded record;
    record.key = program->Key();
    record.desc = desc;
    record.desc.source = nullptr;
    record.desc.program = 0u;
    made_.push_back(record);
    lock.unlock();
    if (libraries[0] != VK_NULL_HANDLE && parts_.Optimizing()) Optimize(desc, libraries, *program);
    return made;
}

// A fast-linked pipeline runs as made; a background thread links it again
// with link-time optimization and swaps the result in (the generation
// moves, so draw states look it up again).
void Pipelines::Optimize(const PipelineDesc &desc, const PipelineParts::Libraries &libraries, const Program &program) {
    {
        std::lock_guard<std::mutex> lock(optimizeMutex_);
        if (stopOptimizing_) return;
        OptimizeJob job;
        job.desc = desc;
        job.libraries = libraries;
        // Late bools: the optimized link uses parts compiled for them.
        job.late = HasLate(program) && desc.specialized[LateWord] != GenericLate;
        if (job.late) job.key = program.Key();
        optimizeQueue_.push_back(job);
        if (!optimizer_.joinable()) optimizer_ = std::thread([this] { OptimizeLoop(); });
    }
    optimizeWake_.notify_one();
}

void Pipelines::OptimizeLoop() {
    while (true) {
        OptimizeJob job;
        bool registered = false;
        {
            std::unique_lock<std::mutex> queue(optimizeMutex_);
            optimizeWake_.wait(queue, [&] { return stopOptimizing_ || !optimizeQueue_.empty(); });
            if (stopOptimizing_) return;
            job = optimizeQueue_.front();
            optimizeQueue_.pop_front();
            std::shared_lock<std::shared_mutex> lock(mutex_);
            registered = programs_.count(job.desc.program) != 0u;
        }
        // Held while linking: Unregister waits for it before destroying the
        // parts. Taken after the queue's lock (Unregister takes this one
        // first): a job whose program Unregister removed meanwhile is dropped.
        std::unique_lock<std::mutex> linking(linkingMutex_);
        if (registered) {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            if (programs_.count(job.desc.program) == 0u) continue;
        }
        VkPipeline optimized = VK_NULL_HANDLE;
        try {
            if (job.late) {
                bool alive = false;
                Program::WithAlive(job.key, [&](const Program &program) {
                    if (&program != job.desc.source) return;
                    job.libraries = MakeParts(job.desc, program);
                    alive = true;
                });
                if (!alive) continue;
            }
            optimized = parts_.LinkOptimized(job.libraries);
        } catch (const std::exception &) {
            continue;  // the fast-linked pipeline stays
        }
        std::unique_lock<std::shared_mutex> pipelines(mutex_);
        const auto found = graphics_.find(job.desc);
        if (found == graphics_.end()) {
            vkDestroyPipeline(device_.Handle(), optimized, nullptr);
            continue;
        }
        // The fast-linked one may still be recorded in frames in flight.
        replaced_.emplace_back(job.desc.program, found->second);
        successors_[found->second] = optimized;
        found->second = optimized;
        generation_.fetch_add(1u, std::memory_order_acq_rel);
        pipelines.unlock();
        // FOREVERVIEWER_OPTIMIZE_LOG=1: when the background links catch up.
        static const bool log = std::getenv("FOREVERVIEWER_OPTIMIZE_LOG") != nullptr;
        if (log) {
            static std::uint32_t linked = 0u;
            static const auto started = std::chrono::steady_clock::now();
            ++linked;
            if (job.late) ++lateLinked_;
            std::size_t left = 0u;
            {
                std::lock_guard<std::mutex> queue(optimizeMutex_);
                left = optimizeQueue_.size();
            }
            if (left == 0u) {
                std::fprintf(stderr, "optimizer idle: %u links (%u late) %.2f s after the first\n", linked,
                             lateLinked_, std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
            }
        }
    }
}

VkPipeline Pipelines::Current(VkPipeline pipeline) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (auto found = successors_.find(pipeline); found != successors_.end(); found = successors_.find(pipeline)) {
        pipeline = found->second;
    }
    return pipeline;
}

VkPipeline Pipelines::Compute(const Program &program) {
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        const auto found = compute_.find(program.Id());
        if (found != compute_.end()) return found->second;
    }
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = program.Compute();
    info.stage.pName = "main";
    info.layout = layout_.Handle();
    VkPipeline made = VK_NULL_HANDLE;
    const auto start = LoadProfile::Clock::now();
    Check(vkCreateComputePipelines(device_.Handle(), cache_, 1u, &info, nullptr, &made), "Create compute pipeline");
    LoadProfile::Add("pipelines/compute", LoadProfile::Since(start));
    std::unique_lock<std::shared_mutex> lock(mutex_);
    const auto inserted = compute_.emplace(program.Id(), made);
    if (!inserted.second) {
        vkDestroyPipeline(device_.Handle(), made, nullptr);
        return inserted.first->second;
    }
    return made;
}

namespace {

// The create infos of a pipeline, filled from its description. Members
// point at each other: made in place, never copied.
struct PipelineState {
    PipelineState() = default;
    PipelineState(const PipelineState &) = delete;
    PipelineState &operator=(const PipelineState &) = delete;

    std::array<std::uint32_t, 1u + MaxSpecializedUniforms> values{};
    std::array<VkSpecializationMapEntry, 1u + MaxSpecializedUniforms> entries{};
    VkSpecializationInfo specialization{};
    std::vector<VkPipelineShaderStageCreateInfo> stages;
    std::vector<VkVertexInputBindingDescription> bindings;
    std::vector<VkVertexInputAttributeDescription> attributes;
    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    VkPipelineViewportDepthClipControlCreateInfoEXT clipControl{
            VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT};
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    VkPipelineRasterizationProvokingVertexStateCreateInfoEXT provoking{
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_PROVOKING_VERTEX_STATE_CREATE_INFO_EXT};
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    std::array<VkPipelineColorBlendAttachmentState, MaxColorAttachments> blends{};
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    std::array<VkDynamicState, 8> dynamics{
            VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS,
            VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
            VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_BLEND_CONSTANTS, VK_DYNAMIC_STATE_LINE_WIDTH};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    std::array<VkFormat, MaxColorAttachments> colors{};
    VkPipelineRenderingCreateInfoKHR rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR};

    void Fill(const PipelineDesc &desc, const Program &program, const DeviceCapabilities &capabilities) {
        // gl_ClipDistance planes the GL had disabled always pass: the shader's
        // clip writes read this mask (constant 0).
        // Specialized uniforms follow it (Program::Specializations).
        values[0] = desc.clipPlanes;
        entries[0] = {0u, 0u, sizeof(std::uint32_t)};
        const auto &specialized = program.Specializations();
        for (std::size_t index = 0u; index < specialized.size(); ++index) {
            const Specialization &entry = specialized[index];
            const std::uint32_t word = desc.specialized[entry.word];
            // A late bool reads its uniform where the word is GenericLate.
            values[index + 1u] = entry.bit == Specialization::WholeWord ? word
                    : entry.word == LateWord && word == GenericLate ? 2u : (word >> entry.bit) & 1u;
            entries[index + 1u] = {entry.id, static_cast<std::uint32_t>(4u * (index + 1u)), sizeof(std::uint32_t)};
        }
        const auto entryCount = static_cast<std::uint32_t>(1u + specialized.size());
        specialization = {entryCount, entries.data(), 4u * entryCount, values.data()};
        const auto addStage = [&](VkShaderStageFlagBits stage, VkShaderModule module) {
            if (module == VK_NULL_HANDLE) return;
            VkPipelineShaderStageCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            info.stage = stage;
            info.module = module;
            info.pName = "main";
            if (program.WritesClipDistance() || !specialized.empty()) info.pSpecializationInfo = &specialization;
            stages.push_back(info);
        };
        addStage(VK_SHADER_STAGE_VERTEX_BIT, program.Vertex());
        addStage(VK_SHADER_STAGE_GEOMETRY_BIT, program.Geometry());
        if (desc.fragmentless == 0u) addStage(VK_SHADER_STAGE_FRAGMENT_BIT, program.Fragment());

        for (std::uint32_t binding = 0u; binding < desc.vertexBindingCount; ++binding) {
            bindings.push_back({binding, desc.vertexStrides[binding],
                                (desc.instanceBindings >> binding) & 1u ? VK_VERTEX_INPUT_RATE_INSTANCE
                                                                         : VK_VERTEX_INPUT_RATE_VERTEX});
        }
        for (std::uint32_t index = 0u; index < desc.vertexAttributeCount; ++index) {
            const VertexAttribute &attribute = desc.attributes[index];
            attributes.push_back({attribute.location, attribute.binding, static_cast<VkFormat>(attribute.format),
                                  attribute.offset});
        }
        vertexInput.vertexBindingDescriptionCount = static_cast<std::uint32_t>(bindings.size());
        vertexInput.pVertexBindingDescriptions = bindings.data();
        vertexInput.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attributes.size());
        vertexInput.pVertexAttributeDescriptions = attributes.data();

        assembly.topology = static_cast<VkPrimitiveTopology>(desc.topology);
        assembly.primitiveRestartEnable = desc.primitiveRestart;

        viewport.viewportCount = 1u;
        viewport.scissorCount = 1u;
        if (capabilities.depthClipControl && !desc.zeroToOneDepth) {
            clipControl.negativeOneToOne = VK_TRUE;
            viewport.pNext = &clipControl;
        }

        raster.polygonMode = static_cast<VkPolygonMode>(desc.polygonMode);
        raster.cullMode = desc.cullMode;
        raster.frontFace = static_cast<VkFrontFace>(desc.frontFace);
        raster.depthBiasEnable = desc.depthBias;
        raster.depthClampEnable = desc.depthClamp;
        raster.lineWidth = 1.0f;
        if (capabilities.provokingVertexLast && !desc.provokingFirst) {
            provoking.provokingVertexMode = VK_PROVOKING_VERTEX_MODE_LAST_VERTEX_EXT;
            raster.pNext = &provoking;
        }

        multisample.rasterizationSamples = static_cast<VkSampleCountFlagBits>(desc.samples);
        multisample.alphaToCoverageEnable = desc.alphaToCoverage;
        multisample.sampleShadingEnable = desc.sampleShading;
        multisample.minSampleShading = 1.0f;

        const auto stencilFace = [](const StencilFace &face) {
            VkStencilOpState state{};
            state.failOp = static_cast<VkStencilOp>(face.fail);
            state.passOp = static_cast<VkStencilOp>(face.pass);
            state.depthFailOp = static_cast<VkStencilOp>(face.depthFail);
            state.compareOp = static_cast<VkCompareOp>(face.compare);
            state.compareMask = 0xffu;
            state.writeMask = 0xffu;
            return state;
        };
        depth.depthTestEnable = desc.depthTest;
        depth.depthWriteEnable = desc.depthWrite;
        depth.depthCompareOp = static_cast<VkCompareOp>(desc.depthCompare);
        depth.stencilTestEnable = desc.stencilTest;
        depth.front = stencilFace(desc.front);
        depth.back = stencilFace(desc.back);

        for (std::uint32_t index = 0u; index < desc.colorCount; ++index) {
            const AttachmentBlend &from = desc.blend[index];
            VkPipelineColorBlendAttachmentState &to = blends[index];
            to.blendEnable = from.enable;
            to.srcColorBlendFactor = static_cast<VkBlendFactor>(from.sourceColor);
            to.dstColorBlendFactor = static_cast<VkBlendFactor>(from.destinationColor);
            to.colorBlendOp = static_cast<VkBlendOp>(from.colorOp);
            to.srcAlphaBlendFactor = static_cast<VkBlendFactor>(from.sourceAlpha);
            to.dstAlphaBlendFactor = static_cast<VkBlendFactor>(from.destinationAlpha);
            to.alphaBlendOp = static_cast<VkBlendOp>(from.alphaOp);
            to.colorWriteMask = from.writeMask;
        }
        blend.attachmentCount = desc.colorCount;
        blend.pAttachments = blends.data();
        if (desc.logicOp != 0u) {
            blend.logicOpEnable = VK_TRUE;
            blend.logicOp = static_cast<VkLogicOp>(desc.logicOp - 1u);
        }

        dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamics.size());
        dynamic.pDynamicStates = dynamics.data();

        for (std::uint32_t index = 0u; index < desc.colorCount; ++index) {
            colors[index] = static_cast<VkFormat>(desc.colorFormats[index]);
        }
        rendering.colorAttachmentCount = desc.colorCount;
        rendering.pColorAttachmentFormats = colors.data();
        rendering.depthAttachmentFormat = static_cast<VkFormat>(desc.depthFormat);
        rendering.stencilAttachmentFormat = static_cast<VkFormat>(desc.stencilFormat);
    }
};

// The parts of a description each library part is made from; the rest
// is zero, so equal parts compare equal as descriptions.
PipelineDesc PartOf(PipelineParts::Kind kind, const PipelineDesc &desc) {
    PipelineDesc part{};
    switch (kind) {
    case PipelineParts::VertexInput:
        part.topology = desc.topology;
        part.primitiveRestart = desc.primitiveRestart;
        part.vertexBindingCount = desc.vertexBindingCount;
        part.vertexAttributeCount = desc.vertexAttributeCount;
        part.vertexStrides = desc.vertexStrides;
        part.instanceBindings = desc.instanceBindings;
        part.attributes = desc.attributes;
        break;
    case PipelineParts::PreRasterization:
        part.program = desc.program;
        part.specialized = desc.specialized;
        part.clipPlanes = desc.clipPlanes;
        part.polygonMode = desc.polygonMode;
        part.cullMode = desc.cullMode;
        part.frontFace = desc.frontFace;
        part.depthBias = desc.depthBias;
        part.depthClamp = desc.depthClamp;
        part.zeroToOneDepth = desc.zeroToOneDepth;
        part.provokingFirst = desc.provokingFirst;
        break;
    case PipelineParts::FragmentShader:
        part.program = desc.program;
        part.fragmentless = desc.fragmentless;
        part.specialized = desc.specialized;
        part.clipPlanes = desc.clipPlanes;
        part.depthTest = desc.depthTest;
        part.depthWrite = desc.depthWrite;
        part.depthCompare = desc.depthCompare;
        part.stencilTest = desc.stencilTest;
        part.front = desc.front;
        part.back = desc.back;
        part.samples = desc.samples;
        part.sampleShading = desc.sampleShading;
        part.alphaToCoverage = desc.alphaToCoverage;
        part.depthFormat = desc.depthFormat;
        part.stencilFormat = desc.stencilFormat;
        break;
    case PipelineParts::FragmentOutput:
        part.colorCount = desc.colorCount;
        part.blend = desc.blend;
        part.colorFormats = desc.colorFormats;
        part.depthFormat = desc.depthFormat;
        part.stencilFormat = desc.stencilFormat;
        part.samples = desc.samples;
        part.sampleShading = desc.sampleShading;
        part.alphaToCoverage = desc.alphaToCoverage;
        part.logicOp = desc.logicOp;
        break;
    }
    return part;
}

}  // namespace

VkPipeline Pipelines::Create(const PipelineDesc &desc, const Program &program, PipelineParts::Libraries *libraries) {
    PipelineState state;
    if (parts_.Enabled()) {
        // Late bools: linked first from the shader parts that read them as
        // uniforms; Optimize compiles the parts for their values.
        PipelineDesc generic = desc;
        if (HasLate(program)) generic.specialized[LateWord] = GenericLate;
        state.Fill(generic, program, device_.Capabilities());
        PipelineParts::Libraries used{};
        const VkPipeline linked = parts_.Link(generic, program, [&](PipelineParts::Kind kind) {
            return CreatePart(kind, &state, program);
        }, &used);
        if (libraries != nullptr) *libraries = used;
        return linked;
    }
    state.Fill(desc, program, device_.Capabilities());
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &state.rendering;
    info.stageCount = static_cast<std::uint32_t>(state.stages.size());
    info.pStages = state.stages.data();
    info.pVertexInputState = &state.vertexInput;
    info.pInputAssemblyState = &state.assembly;
    info.pViewportState = &state.viewport;
    info.pRasterizationState = &state.raster;
    info.pMultisampleState = &state.multisample;
    info.pDepthStencilState = &state.depth;
    info.pColorBlendState = &state.blend;
    info.pDynamicState = &state.dynamic;
    info.layout = layout_.Handle();
    const bool statistics = device_.Capabilities().pipelineExecutableInfo;
    if (statistics) info.flags |= VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
    VkPipeline pipeline = VK_NULL_HANDLE;
    Check(vkCreateGraphicsPipelines(device_.Handle(), cache_, 1u, &info, nullptr, &pipeline),
          ("Create pipeline for " + program.Name()).c_str());
    if (statistics) {
        // One line per stage: the program (and its variant) and the
        // driver's statistics.
        const char *variant = program.RecordsOf() == nullptr ? "plain" : program.PushInBlock() ? "resident" : "records";
        static const auto vkGetPipelineExecutablePropertiesKHR = reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(
                vkGetDeviceProcAddr(device_.Handle(), "vkGetPipelineExecutablePropertiesKHR"));
        static const auto vkGetPipelineExecutableStatisticsKHR = reinterpret_cast<PFN_vkGetPipelineExecutableStatisticsKHR>(
                vkGetDeviceProcAddr(device_.Handle(), "vkGetPipelineExecutableStatisticsKHR"));
        VkPipelineInfoKHR pipelineInfo{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR};
        pipelineInfo.pipeline = pipeline;
        std::uint32_t count = 0u;
        vkGetPipelineExecutablePropertiesKHR(device_.Handle(), &pipelineInfo, &count, nullptr);
        std::vector<VkPipelineExecutablePropertiesKHR> executables(count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
        vkGetPipelineExecutablePropertiesKHR(device_.Handle(), &pipelineInfo, &count, executables.data());
        for (std::uint32_t index = 0u; index < count; ++index) {
            VkPipelineExecutableInfoKHR executable{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR};
            executable.pipeline = pipeline;
            executable.executableIndex = index;
            std::uint32_t statCount = 0u;
            vkGetPipelineExecutableStatisticsKHR(device_.Handle(), &executable, &statCount, nullptr);
            std::vector<VkPipelineExecutableStatisticKHR> stats(statCount, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
            vkGetPipelineExecutableStatisticsKHR(device_.Handle(), &executable, &statCount, stats.data());
            // The specialized words (Program::Specializations) tell material
            // modes apart.
            std::string line = "pipeline stats " + program.Name() + " " + variant + " spec";
            for (const std::uint32_t word : desc.specialized) line += " " + std::to_string(word);
            line += std::string(desc.fragmentless != 0u ? " fragmentless" : "") + " " + executables[index].name + ":";
            for (const auto &stat : stats) {
                line += std::string(" ") + stat.name + "=";
                switch (stat.format) {
                case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR: line += std::to_string(stat.value.b32); break;
                case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR: line += std::to_string(stat.value.i64); break;
                case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR: line += std::to_string(stat.value.u64); break;
                case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR: line += std::to_string(stat.value.f64); break;
                default: break;
                }
            }
            std::fprintf(stderr, "%s\n", line.c_str());
        }
    }
    return pipeline;
}

PipelineParts::Libraries Pipelines::MakeParts(const PipelineDesc &desc, const Program &program) {
    PipelineState state;
    state.Fill(desc, program, device_.Capabilities());
    return parts_.Make(desc, [&](PipelineParts::Kind kind) { return CreatePart(kind, &state, program); });
}

VkPipeline Pipelines::CreatePart(PipelineParts::Kind kind, const void *filled, const Program &program) {
    const PipelineState &state = *static_cast<const PipelineState *>(filled);
    VkGraphicsPipelineLibraryCreateInfoEXT library{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT};
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &library;
    // Attachment formats belong to the fragment output (and the depth
    // formats to the fragment shader's depth state); a part leaves out
    // what is not its own, so parts are shared across them.
    VkPipelineRenderingCreateInfoKHR rendering = state.rendering;
    if (kind == PipelineParts::PreRasterization || kind == PipelineParts::VertexInput) {
        rendering.depthAttachmentFormat = VK_FORMAT_UNDEFINED;
        rendering.stencilAttachmentFormat = VK_FORMAT_UNDEFINED;
    }
    if (kind != PipelineParts::FragmentOutput) {
        rendering.colorAttachmentCount = 0u;
        rendering.pColorAttachmentFormats = nullptr;
    }
    library.pNext = &rendering;
    info.flags = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
    if (parts_.Optimizing()) info.flags |= VK_PIPELINE_CREATE_RETAIN_LINK_TIME_OPTIMIZATION_INFO_BIT_EXT;
    info.pDynamicState = &state.dynamic;
    info.layout = layout_.Handle();
    std::vector<VkPipelineShaderStageCreateInfo> stages;
    switch (kind) {
    case PipelineParts::VertexInput:
        library.flags = VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT;
        info.pVertexInputState = &state.vertexInput;
        info.pInputAssemblyState = &state.assembly;
        break;
    case PipelineParts::PreRasterization:
        library.flags = VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT;
        for (const auto &stage : state.stages) {
            if (stage.stage != VK_SHADER_STAGE_FRAGMENT_BIT) stages.push_back(stage);
        }
        info.pViewportState = &state.viewport;
        info.pRasterizationState = &state.raster;
        break;
    case PipelineParts::FragmentShader:
        library.flags = VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT;
        for (const auto &stage : state.stages) {
            if (stage.stage == VK_SHADER_STAGE_FRAGMENT_BIT) stages.push_back(stage);
        }
        info.pMultisampleState = &state.multisample;
        info.pDepthStencilState = &state.depth;
        break;
    case PipelineParts::FragmentOutput:
        library.flags = VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT;
        info.pMultisampleState = &state.multisample;
        info.pColorBlendState = &state.blend;
        break;
    }
    info.stageCount = static_cast<std::uint32_t>(stages.size());
    info.pStages = stages.empty() ? nullptr : stages.data();
    VkPipeline part = VK_NULL_HANDLE;
    Check(vkCreateGraphicsPipelines(device_.Handle(), cache_, 1u, &info, nullptr, &part),
          ("Create pipeline part for " + program.Name()).c_str());
    return part;
}

// ------------------------------------------------------------ PipelineParts

PipelineParts::PipelineParts(Device &device) : device_(device) {
    // FOREVERVIEWER_PIPELINE_LIBRARIES=0: whole pipelines only; =fast:
    // fast-linked pipelines, never optimized.
    const char *setting = std::getenv("FOREVERVIEWER_PIPELINE_LIBRARIES");
    enabled_ = device.Capabilities().pipelineLibrary && (setting == nullptr || std::strcmp(setting, "0") != 0);
    optimizing_ = enabled_ && (setting == nullptr || std::strcmp(setting, "fast") != 0);
}

void PipelineParts::Use(VkPipelineLayout layout, VkPipelineCache cache) {
    layout_ = layout;
    cache_ = cache;
}

PipelineParts::~PipelineParts() {
    for (auto &parts : parts_) {
        for (auto &entry : parts) {
            if (entry.second.valid()) {
                try {
                    vkDestroyPipeline(device_.Handle(), entry.second.get(), nullptr);
                } catch (const std::exception &) {
                }
            }
        }
    }
}

VkPipeline PipelineParts::Part(Kind kind, const PipelineDesc &desc, const std::function<VkPipeline(Kind)> &make) {
    const PipelineDesc key = PartOf(kind, desc);
    std::promise<VkPipeline> promise;
    std::shared_future<VkPipeline> future;
    bool mine = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto &slot = parts_[kind][key];
        if (!slot.valid()) {
            slot = promise.get_future().share();
            mine = true;
        }
        future = slot;
    }
    // Made outside the lock; threads asking for the same part meanwhile
    // wait for this one.
    if (mine) {
        try {
            promise.set_value(make(kind));
        } catch (...) {
            promise.set_exception(std::current_exception());
            std::lock_guard<std::mutex> lock(mutex_);
            parts_[kind].erase(key);
            throw;
        }
    }
    return future.get();
}

VkPipeline PipelineParts::Link(const PipelineDesc &desc, const Program &program,
                               const std::function<VkPipeline(Kind)> &make, Libraries *used) {
    Libraries libraries{};
    for (std::uint32_t kind = 0u; kind < KindCount; ++kind) {
        libraries[kind] = Part(static_cast<Kind>(kind), desc, make);
    }
    *used = libraries;
    VkPipelineLibraryCreateInfoKHR linked{VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR};
    linked.libraryCount = KindCount;
    linked.pLibraries = libraries.data();
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &linked;
    info.layout = layout_;
    VkPipeline pipeline = VK_NULL_HANDLE;
    Check(vkCreateGraphicsPipelines(device_.Handle(), cache_, 1u, &info, nullptr, &pipeline),
          ("Link pipeline for " + program.Name()).c_str());
    return pipeline;
}

PipelineParts::Libraries PipelineParts::Make(const PipelineDesc &desc, const std::function<VkPipeline(Kind)> &make) {
    Libraries libraries{};
    for (std::uint32_t kind = 0u; kind < KindCount; ++kind) {
        libraries[kind] = Part(static_cast<Kind>(kind), desc, make);
    }
    return libraries;
}

VkPipeline PipelineParts::LinkOptimized(const Libraries &libraries) {
    VkPipelineLibraryCreateInfoKHR linked{VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR};
    linked.libraryCount = KindCount;
    linked.pLibraries = libraries.data();
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &linked;
    info.flags = VK_PIPELINE_CREATE_LINK_TIME_OPTIMIZATION_BIT_EXT;
    info.layout = layout_;
    VkPipeline pipeline = VK_NULL_HANDLE;
    Check(vkCreateGraphicsPipelines(device_.Handle(), cache_, 1u, &info, nullptr, &pipeline),
          "Link an optimized pipeline");
    return pipeline;
}

void PipelineParts::Forget(std::uint32_t program) {
    std::vector<std::shared_future<VkPipeline>> dropped;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &parts : parts_) {
            for (auto entry = parts.begin(); entry != parts.end();) {
                if (entry->first.program == program) {
                    dropped.push_back(entry->second);
                    entry = parts.erase(entry);
                } else {
                    ++entry;
                }
            }
        }
    }
    for (auto &part : dropped) {
        try {
            vkDestroyPipeline(device_.Handle(), part.get(), nullptr);
        } catch (const std::exception &) {
        }
    }
}

}  // namespace foreverviewer::vk
