#include "module_test.h"

#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>

namespace fvt {
namespace {

struct Entry {
    Case run;
    const char *summary;
};

std::map<std::string, Entry> &Cases() {
    static std::map<std::string, Entry> cases;
    return cases;
}

int Print(const char *label, int status, const char *format, va_list arguments) {
    std::printf("%s: ", label);
    std::vprintf(format, arguments);
    std::printf("\n");
    std::fflush(stdout);
    return status;
}

} // namespace

Register::Register(const char *name, Case run, const char *summary) { Cases()[name] = {run, summary}; }

int Failed(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int status = Print("FAIL", Fail, format, arguments);
    va_end(arguments);
    return status;
}

int Skipped(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int status = Print("SKIP", Skip, format, arguments);
    va_end(arguments);
    return status;
}

bool Check(bool condition, const char *what) {
    if (!condition) {
        const char *error = fvr_last_error();
        std::printf("check failed: %s%s%s\n", what, error[0] != '\0' ? ": " : "", error);
        std::fflush(stdout);
    }
    return condition;
}

fvr_context_desc ContextDesc(const Options &options) {
    fvr_context_desc desc = FVR_INIT(fvr_context_desc);
    desc.packs_directory = options.packs.empty() ? nullptr : options.packs.c_str();
    desc.game_data_directory = options.gameData.empty() ? nullptr : options.gameData.c_str();
    desc.cache_directory = options.cache.empty() ? nullptr : options.cache.c_str();
    static std::string downloads;
    downloads = options.corpus.empty() ? std::string() : options.corpus + "/downloads";
    if (!downloads.empty() && std::filesystem::is_directory(downloads)) desc.downloads_directory = downloads.c_str();
    return desc;
}

int OpenContext(const Options &options, std::uint32_t flags, fvr::Context *context, const fvr_host_vulkan *host) {
    if (options.packs.empty()) return Skipped("no installation (--packs)");
    fvr_context_desc desc = ContextDesc(options);
    desc.flags = flags;
    desc.host_vulkan = host;
    fvr_context handle = nullptr;
    const fvr_result result = fvr_context_create(&desc, &handle);
    if (result == FVR_ERROR_DEVICE) return Skipped("no Vulkan device: %s", fvr_last_error());
    if (result != FVR_OK) return Failed("context: %d: %s", result, fvr_last_error());
    *context = fvr::Context(handle);
    fvr_vulkan_handles handles = FVR_INIT(fvr_vulkan_handles);
    fvr_context_get_vulkan(handle, &handles);
    std::printf("device: %s\n", handles.device_name != nullptr ? handles.device_name : "?");
    return Pass;
}

fvr_blocks_desc ShowroomDesc() {
    static const fvr_block block{sizeof(fvr_block), "StadiumRoadMain", 16u, 1u, 16u, 0u, 0u, FVR_BLOCK_GROUND};
    fvr_blocks_desc desc = FVR_INIT(fvr_blocks_desc);
    desc.flags = FVR_SCENE_NO_DECORATION;
    desc.name = "module-tests-showroom";
    desc.environment = FVR_ENVIRONMENT_STADIUM;
    desc.vehicle = FVR_VEHICLE_STADIUM_CAR;
    desc.mood = "Sunset";
    desc.blocks = &block;
    desc.block_count = 1u;
    desc.light_map_atlas_limit = 1024u;
    desc.light_map_shadow_scale = 8.0f;
    return desc;
}

fvr::Scene LoadShowroom(const fvr::Context &context) {
    const fvr_blocks_desc desc = ShowroomDesc();
    return fvr::Scene::LoadBlocks(context, desc);
}

fvr_vehicle ShowroomCarPose() {
    fvr_vehicle car = FVR_INIT(fvr_vehicle);
    std::copy_n(ShowroomCar, 3, car.position);
    car.rotation[3] = 1.0f;
    return car;
}

fvr_view ShowroomView(int frame, const fvr_vehicle *car) {
    thread_local fvr_camera camera;
    camera = FVR_INIT(fvr_camera);
    const float angle = 0.6f + 0.25f * static_cast<float>(frame);
    camera.position[0] = ShowroomCar[0] + 9.0f * std::cos(angle);
    camera.position[1] = ShowroomCar[1] + 3.5f;
    camera.position[2] = ShowroomCar[2] + 9.0f * std::sin(angle);
    std::copy_n(ShowroomCar, 3, camera.target);
    camera.vertical_fov_degrees = 55.0f;
    fvr_view view = FVR_INIT(fvr_view);
    view.camera = &camera;
    view.time_seconds = 0.5 + 0.25 * frame;
    view.vehicles = car;
    view.vehicle_count = car != nullptr ? 1u : 0u;
    return view;
}

std::string CorpusMap(const Options &options, const std::string &stem) {
    if (options.corpus.empty()) return {};
    const std::string path = options.corpus + "/maps/" + stem + ".Challenge.Gbx";
    return std::filesystem::is_regular_file(path) ? path : std::string();
}

fvr_vehicle StartCar(const fvr_scene_info &info) {
    fvr_vehicle car = FVR_INIT(fvr_vehicle);
    std::copy_n(info.start_position, 3, car.position);
    std::copy_n(info.start_rotation, 4, car.rotation);
    return car;
}

fvr_view StartView(const fvr_scene_info &info, const fvr_vehicle *car, double seconds) {
    // Behind and above the start, looking along the car's heading.
    const float *q = info.start_rotation;
    const float forward[3] = {2.0f * (q[0] * q[2] + q[3] * q[1]), 2.0f * (q[1] * q[2] - q[3] * q[0]),
                              1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1])};
    thread_local fvr_camera camera;
    camera = FVR_INIT(fvr_camera);
    for (int axis = 0; axis < 3; ++axis) {
        camera.position[axis] = info.start_position[axis] - 7.0f * forward[axis];
        camera.target[axis] = info.start_position[axis] + 4.0f * forward[axis];
    }
    camera.position[1] += 2.5f;
    fvr_view view = FVR_INIT(fvr_view);
    view.camera = &camera;
    view.time_seconds = seconds;
    view.vehicles = car;
    view.vehicle_count = car != nullptr ? 1u : 0u;
    return view;
}

bool ReadFrame(fvr_target target, std::uint32_t width, std::uint32_t height, Image *image) {
    image->width = width;
    image->height = height;
    image->rgb.assign(static_cast<std::size_t>(width) * height * 3u, 0u);
    return Check(fvr_target_read_pixels(target, FVR_FORMAT_RGB8, image->rgb.data(), image->rgb.size(), 0u) ==
                         FVR_OK,
                 "fvr_target_read_pixels");
}

namespace {

bool EndsWith(const std::string &text, const char *suffix) {
    const std::size_t length = std::strlen(suffix);
    return text.size() >= length && text.compare(text.size() - length, length, suffix) == 0;
}

} // namespace

bool WritePpm(const std::string &path, const Image &image) {
    const std::string header = "P6\n" + std::to_string(image.width) + " " + std::to_string(image.height) + "\n255\n";
    if (EndsWith(path, ".gz")) {
        gzFile file = gzopen(path.c_str(), "wb9");
        if (file == nullptr) return false;
        const bool ok = gzwrite(file, header.data(), static_cast<unsigned>(header.size())) ==
                                static_cast<int>(header.size()) &&
                        gzwrite(file, image.rgb.data(), static_cast<unsigned>(image.rgb.size())) ==
                                static_cast<int>(image.rgb.size());
        return gzclose(file) == Z_OK && ok;
    }
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) return false;
    const bool ok = std::fwrite(header.data(), 1u, header.size(), file) == header.size() &&
                    std::fwrite(image.rgb.data(), 1u, image.rgb.size(), file) == image.rgb.size();
    return std::fclose(file) == 0 && ok;
}

bool ReadPpm(const std::string &path, Image *image) {
    // gzread reads plain files as they are, so one path serves both.
    gzFile file = gzopen(path.c_str(), "rb");
    if (file == nullptr) return false;
    std::vector<std::uint8_t> bytes;
    std::uint8_t buffer[65536];
    for (int count; (count = gzread(file, buffer, sizeof buffer)) > 0;) bytes.insert(bytes.end(), buffer, buffer + count);
    gzclose(file);
    // "P6" width height 255, each followed by one whitespace byte.
    std::size_t at = 0u;
    auto field = [&](unsigned long *value) {
        while (at < bytes.size() && std::isspace(bytes[at])) ++at;
        const std::size_t start = at;
        while (at < bytes.size() && !std::isspace(bytes[at])) ++at;
        const std::string text(bytes.begin() + static_cast<std::ptrdiff_t>(start),
                               bytes.begin() + static_cast<std::ptrdiff_t>(at));
        if (value == nullptr) return text == "P6";
        char *end = nullptr;
        *value = std::strtoul(text.c_str(), &end, 10);
        return !text.empty() && *end == '\0';
    };
    unsigned long width = 0u, height = 0u, maximum = 0u;
    if (!field(nullptr) || !field(&width) || !field(&height) || !field(&maximum) || maximum != 255u) return false;
    ++at;
    const std::size_t size = static_cast<std::size_t>(width) * height * 3u;
    if (bytes.size() < at + size) return false;
    image->width = static_cast<std::uint32_t>(width);
    image->height = static_cast<std::uint32_t>(height);
    image->rgb.assign(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                      bytes.begin() + static_cast<std::ptrdiff_t>(at + size));
    return true;
}

Difference Compare(const Image &a, const Image &b) {
    Difference difference;
    difference.sameSize = a.width == b.width && a.height == b.height && a.rgb.size() == b.rgb.size();
    if (!difference.sameSize) return difference;
    std::uint64_t total = 0u;
    for (std::size_t index = 0u; index < a.rgb.size(); ++index) {
        const int value = std::abs(static_cast<int>(a.rgb[index]) - static_cast<int>(b.rgb[index]));
        difference.differing += value != 0 ? 1u : 0u;
        difference.largest = std::max(difference.largest, value);
        total += static_cast<std::uint64_t>(value);
    }
    difference.mean = a.rgb.empty() ? 0.0 : static_cast<double>(total) / static_cast<double>(a.rgb.size());
    return difference;
}

double Lit(const Image &image) {
    if (image.rgb.empty()) return 0.0;
    const auto lit = std::count_if(image.rgb.begin(), image.rgb.end(), [](std::uint8_t value) { return value > 8u; });
    return static_cast<double>(lit) / static_cast<double>(image.rgb.size());
}

void Dump(const Options &options, const std::string &name, const Image &image) {
    if (options.dump.empty()) return;
    std::filesystem::create_directories(options.dump);
    const std::string path = options.dump + "/" + name + ".ppm";
    if (WritePpm(path, image)) std::printf("wrote %s\n", path.c_str());
}

} // namespace fvt

int main(int argc, char **argv) {
    // Line by line, so a crash still shows how far a case got.
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    using fvt::Cases;
    fvt::Options options;
    std::string name;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        const bool hasValue = index + 1 < argc;
        if (argument == "--packs" && hasValue) options.packs = argv[++index];
        else if (argument == "--game-data" && hasValue) options.gameData = argv[++index];
        else if (argument == "--cache" && hasValue) options.cache = argv[++index];
        else if (argument == "--corpus" && hasValue) options.corpus = argv[++index];
        else if (argument == "--references" && hasValue) options.references = argv[++index];
        else if (argument == "--dump" && hasValue) options.dump = argv[++index];
        else if (argument == "--update") options.update = true;
        else if (argument.rfind("--", 0) == 0) name.clear(), index = argc;
        else if (name.empty()) name = argument;
        else options.arguments.push_back(argument);
    }
    if (name == "list") {
        for (const auto &[caseName, entry] : Cases()) std::printf("%-24s %s\n", caseName.c_str(), entry.summary);
        return 0;
    }
    const auto found = Cases().find(name);
    if (found == Cases().end()) {
        std::fprintf(stderr,
                     "usage: %s CASE [ARGUMENT...] [--packs DIR] [--game-data DIR] [--cache DIR] [--corpus DIR]\n"
                     "       [--references DIR] [--update] [--dump DIR]\n"
                     "       %s list\n",
                     argv[0], argv[0]);
        return 2;
    }
    // An empty value means "not given" (ctest passes unset cache variables).
    if (!options.packs.empty() && !std::filesystem::exists(options.packs)) options.packs.clear();
    if (!options.corpus.empty() && !std::filesystem::is_directory(options.corpus)) options.corpus.clear();
    if (!options.cache.empty()) std::filesystem::create_directories(options.cache);
    std::printf("case %s\n", name.c_str());
    std::fflush(stdout);
    const int status = found->second.run(options);
    std::printf("%s\n", status == fvt::Pass ? "PASS" : status == fvt::Skip ? "SKIPPED" : "FAILED");
    return status;
}
