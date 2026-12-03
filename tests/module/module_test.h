#ifndef FOREVERVIEWER_MODULE_TEST_H
#define FOREVERVIEWER_MODULE_TEST_H

// The render module's test suite: one program, one case per run, through
// the public headers only.
//
//   foreverviewer-module-tests CASE [ARGUMENT...] [--packs DIR]
//       [--game-data DIR] [--cache DIR] [--corpus DIR] [--references DIR]
//       [--update] [--dump DIR]
//
// Exit status: 0 passed, 1 failed, 77 skipped (no installation, corpus map
// or Vulkan device), 2 usage. `foreverviewer-module-tests list` prints the
// cases.

#include <foreverviewer/render.h>
#include <foreverviewer/render.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fvt {

constexpr int Pass = 0;
constexpr int Fail = 1;
constexpr int Skip = 77;

struct Options {
    std::string packs, gameData, cache, corpus, references, dump;
    bool update = false;
    std::vector<std::string> arguments; // after the case name
};

using Case = int (*)(const Options &);

struct Register {
    Register(const char *name, Case run, const char *summary);
};

#define FVT_CASE(name, function, summary) \
    static const ::fvt::Register function##Registered(name, function, summary)

// Print "FAIL: ..." / "SKIP: ..." and return Fail / Skip.
int Failed(const char *format, ...);
int Skipped(const char *format, ...);
// Prints the failed check (with fvr_last_error) and returns false.
bool Check(bool condition, const char *what);
#define FVT_CHECK(condition) ::fvt::Check(static_cast<bool>(condition), #condition)

// A context on the installation in the options (and a device): Skip when
// either is missing, Fail on other errors, else Pass with *context set.
int OpenContext(const Options &options, std::uint32_t flags, fvr::Context *context,
                const fvr_host_vulkan *host = nullptr);
fvr_context_desc ContextDesc(const Options &options);

// A one-block Stadium showroom, quick to bake, and views around its car.
constexpr float ShowroomCar[3] = {528.0f, 9.0f, 528.0f};
fvr_blocks_desc ShowroomDesc();
fvr::Scene LoadShowroom(const fvr::Context &context);
fvr_vehicle ShowroomCarPose();
// (Its camera stays valid until the next call on this thread.)
fvr_view ShowroomView(int frame, const fvr_vehicle *car);

// A corpus map's path (CORPUS/maps/STEM.Challenge.Gbx), "" when absent.
std::string CorpusMap(const Options &options, const std::string &stem);
// The car at the map's start and a camera behind and above it.
fvr_vehicle StartCar(const fvr_scene_info &info);
// (Its camera stays valid until the next call on this thread.)
fvr_view StartView(const fvr_scene_info &info, const fvr_vehicle *car, double seconds);

// Frames: RGB, top-down rows.
struct Image {
    std::uint32_t width = 0u, height = 0u;
    std::vector<std::uint8_t> rgb;
};
bool ReadFrame(fvr_target target, std::uint32_t width, std::uint32_t height, Image *image);
// Binary PPM, gzip-compressed when the path ends in .gz.
bool WritePpm(const std::string &path, const Image &image);
bool ReadPpm(const std::string &path, Image *image);

struct Difference {
    std::size_t differing = 0u; // bytes
    int largest = 0;
    double mean = 0.0;          // mean absolute difference per byte
    bool sameSize = true;
    bool Identical() const { return sameSize && differing == 0u; }
};
Difference Compare(const Image &a, const Image &b);
// Share of bytes brighter than 8: a blank or black frame is near 0.
double Lit(const Image &image);

// Writes the frame to --dump DIR/NAME.ppm when a dump directory is given.
void Dump(const Options &options, const std::string &name, const Image &image);

} // namespace fvt

#endif
