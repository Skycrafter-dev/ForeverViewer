#include "engine/rendering/plug_bitmap.h"

#include <array>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
struct Record {
    char tag;
    std::vector<u32> words;
};
std::array<CPlugBitmap *, 2> bitmaps{};
std::array<CPlugFileImg *, 4> images{};
std::array<bool, 2> bitmapAlive{};
std::array<bool, 4> imageAlive{};
u32 videoMask, regenMode, redirectMode, phase;
bool redirected;
bool liveOnly = false, destroyingBitmap = false;
std::vector<Record> actual;
std::size_t checks = 0, failures = 0, cases = 0;

template <class T, std::size_t N> u32 Identity(T *value, const std::array<T *, N> &objects) {
    if (value == nullptr) return 0u;
    for (std::size_t i = 0; i < N; ++i) if (value == objects[i]) return i + 1u;
    throw std::runtime_error("Unknown bitmap/image identity");
}
u32 Refs(CMwNod &node) {
    const auto count = node.MwAddRef() - 1u;
    node.MwForceRef(count); // Also safe inside a zero-reference destructor callback.
    return count;
}
void Event(char tag, std::initializer_list<u32> words) { actual.push_back({tag, words}); }
void State() {
    Record record{'S', {phase}};
    auto &words = record.words;
    for (std::size_t i = 0; i < bitmaps.size(); ++i) {
        auto *bitmap = bitmaps[i]; const bool alive = bitmapAlive[i];
        words.insert(words.end(), {alive, alive ? Identity(bitmap->Image(), images) : 0u,
            alive ? Refs(*bitmap) : 0u, alive && bitmap->IsDirty(),
            alive ? static_cast<u32>(bitmap->PixelUpdateKind()) : 0u,
            alive ? static_cast<u32>(bitmap->DefaultVideoTimer()) : 0u});
    }
    for (std::size_t i = 0; i < images.size(); ++i) {
        auto *image = images[i]; const bool alive = imageAlive[i];
        words.insert(words.end(), {alive, alive ? Identity(image->BitmapOwner(), bitmaps) : 0u,
            alive ? Refs(*image) : 0u,
            alive && (videoMask & (1u << i)) ? Identity(static_cast<CPlugFileVideo *>(image)->ActiveBitmap(), bitmaps) : 0u,
            alive && image->IsInSystemMemory()});
    }
    actual.push_back(std::move(record));
}
void Pixels(CPlugFileImg &image, u32 bpp, u32 width) {
    const auto format = bpp == 1u ? CPlugFileImg::EFormat_Alpha8 :
            bpp == 3u ? CPlugFileImg::EFormat_RGB8 : CPlugFileImg::EFormat_BGRA8;
    image.AssignPixels(width, 2u, 1u, format, std::vector<unsigned char>(width * 2u * bpp));
}
void Dying(CPlugFileImg &image) {
    const u32 id = Identity(&image, images);
    Event('D', {phase, id});
    if (!liveOnly || !destroyingBitmap) State();
    imageAlive.at(id - 1u) = false;
}
struct Image : CPlugFileImg {
    ~Image() override { Dying(*this); }
};
struct Video : CPlugFileVideo {
    ~Video() override { Dying(*this); }
    void Play(EPlugVideoTimer timer, int restart, unsigned long frame) override {
        Event('P', {phase, Identity(static_cast<CPlugFileImg *>(this), images), static_cast<u32>(timer),
                static_cast<u32>(restart), static_cast<u32>(frame)}); State();
        if (redirectMode == 1u && !redirected) {
            redirected = true; AutoInitBitmap(bitmaps[1]);
        }
    }
    int ReGenerate() override {
        Event('G', {phase, Identity(static_cast<CPlugFileImg *>(this), images)}); State();
        if (redirectMode == 2u && !redirected) {
            redirected = true; AutoInitBitmap(bitmaps[1]);
        }
        if ((regenMode & 1u) != 0u) Pixels(*this, BytesPerPixel(), Width());
        return (regenMode & 2u) != 0u;
    }
    void UpdateVideoTexture(CPlugBitmap *bitmap, SGxPixRect *rect, const SPlugPixelDirtyFormat &format,
            unsigned char *data, unsigned long count) override {
        u32 mask = 0u;
        for (u32 i = 0; i < 4u; ++i) if (format.channelPresent[i]) mask |= 1u << i;
        Event('U', {phase, Identity(static_cast<CPlugFileImg *>(this), images), Identity(bitmap, bitmaps),
                rect != nullptr, static_cast<u32>(format.bytesPerPixel), mask, data != nullptr, static_cast<u32>(count)});
        State();
        if (redirectMode == 3u && !redirected) {
            redirected = true; AutoInitBitmap(bitmaps[1]);
        }
    }
};
void Reset(u32 mask, u32 bpp, u32 timer, bool resident) {
    bitmaps = {}; images = {}; bitmapAlive = {}; imageAlive = {};
    videoMask = mask; regenMode = redirectMode = phase = 0u; redirected = false;
    for (u32 i = 0; i < 2u; ++i) {
        bitmaps[i] = new CPlugBitmap(); bitmaps[i]->MwAddRef(); bitmapAlive[i] = true;
        bitmaps[i]->SetDefaultVideoTimer(static_cast<EPlugVideoTimer>(timer + i)); bitmaps[i]->SetDirty(0);
    }
    for (u32 i = 0; i < 4u; ++i) {
        images[i] = (mask & (1u << i)) ? static_cast<CPlugFileImg *>(new Video()) : new Image();
        Pixels(*images[i], bpp, i + 1u);
        if (!resident) images[i]->DeletePixels();
        images[i]->MwAddRef(); imageAlive[i] = true;
    }
}
void ReleaseBitmap(u32 i) {
    destroyingBitmap = true; bitmaps[i]->MwRelease(); destroyingBitmap = false; bitmapAlive[i] = false;
}
void Lifecycle(const std::vector<u32> &input) {
    Reset(input.at(0), input.at(1), input.at(2), true); State();
    phase = 1; bitmaps[0]->SetPixelUpdate(static_cast<CPlugBitmap::EPixelUpdate>(input.at(3)), nullptr);
    bitmaps[0]->SetImage(images[0]); State();
    phase = 2; bitmaps[0]->SetDirty(0); bitmaps[0]->SetImage(images[0]); State();
    phase = 3; bitmaps[1]->SetImage(images[0]); State();
    phase = 4; bitmaps[0]->SetImage(images[1]); State();
    phase = 5; bitmaps[1]->SetImage(images[1]); State();
    phase = 6; bitmaps[0]->SetImage(images[2]); State();
    phase = 7; bitmaps[1]->SetDirty(0); bitmaps[1]->SetImage(images[1]); State();
    phase = 8; ReleaseBitmap(1); State();
    phase = 9; bitmaps[0]->SetImage(images[3]); State();
    phase = 10; images[3]->MwRelease(); State();
    phase = 11; bitmaps[0]->SetImage(images[2]); State();
    phase = 12; images[2]->MwRelease(); State();
    phase = 13; ReleaseBitmap(0); State();
    phase = 14; images[0]->MwRelease(); images[1]->MwRelease(); State();
}
void InitializeVideo(const std::vector<u32> &input) {
    Reset(15u, input.at(0), input.at(4), input.at(1)); regenMode = input.at(2); redirectMode = input.at(3); State();
    auto *video = static_cast<CPlugFileVideo *>(images[0]);
    phase = 1; video->AutoInitBitmap(bitmaps[0]); State();
    phase = 2; video->AutoInitBitmap(bitmaps[0]); State();
    phase = 3; ReleaseBitmap(0); ReleaseBitmap(1); State();
    phase = 4; for (auto *image : images) image->MwRelease(); State();
}
void Timers(const std::vector<u32> &input) {
    Reset(0u, 3u, input.at(0), true); State();
    const auto timer = static_cast<EPlugVideoTimer>(input.at(1));
    phase = 1; bitmaps[0]->SetDefaultVideoTimer(timer); State();
    phase = 2; bitmaps[0]->SetDirty(0); bitmaps[0]->SetDefaultVideoTimer(timer); State();
    phase = 3; ReleaseBitmap(0); ReleaseBitmap(1); for (auto *image : images) image->MwRelease(); State();
}
void SharedTeardown(const std::vector<u32> &input) {
    Reset(input.at(0), input.at(1), input.at(2), true); State(); const u32 first = input.at(3);
    phase = 1; bitmaps[0]->SetImage(images[0]); bitmaps[1]->SetImage(images[0]); State();
    phase = 2; ReleaseBitmap(first); State();
    phase = 3; bitmaps[1u - first]->SetDirty(0); bitmaps[1u - first]->SetImage(images[0]); State();
    phase = 4; ReleaseBitmap(1u - first); State();
    phase = 5; for (auto *image : images) image->MwRelease(); State();
}
void Check(bool condition, const std::string &context) {
    ++checks;
    if (!condition) {
        if (failures < 12u) std::cerr << "Case " << cases << ": " << context << '\n';
        ++failures;
    }
}
void Compare(const Record &input, std::vector<Record> expected) {
    ++cases; actual.clear();
    if (liveOnly && input.tag == 'L') {
        // The former default destructor destroyed the pixel state before the
        // image. Do not inspect already-destroyed members in baseline runs.
        for (std::size_t i = expected.size(); i-- > 1u;) {
            if (expected[i].tag == 'S' && expected[i - 1u].tag == 'D' && expected[i - 1u].words.at(0) == 13u)
                expected.erase(expected.begin() + i);
        }
    }
    if (input.tag == 'L') Lifecycle(input.words);
    else if (input.tag == 'V') InitializeVideo(input.words);
    else if (input.tag == 'H') SharedTeardown(input.words);
    else Timers(input.words);
    Check(actual.size() == expected.size(), "event count");
    for (std::size_t i = 0; i < actual.size() && i < expected.size(); ++i) {
        Check(actual[i].tag == expected[i].tag, "event order");
        Check(actual[i].words.size() == expected[i].words.size(), "event width");
        for (std::size_t j = 0; j < actual[i].words.size() && j < expected[i].words.size(); ++j) {
            Check(actual[i].words[j] == expected[i].words[j], "event " + std::to_string(i) + " (" + actual[i].tag +
                ") word " + std::to_string(j) + ": " + std::to_string(actual[i].words[j]) +
                " != " + std::to_string(expected[i].words[j]));
        }
    }
}
}
int main(int argc, char **argv) {
    try {
        if (argc != 2 && argc != 3) throw std::runtime_error("Expected native ownership fixture path");
        if (argc == 3) {
            if (std::string(argv[2]) != "--live-only") throw std::runtime_error("Unknown test mode");
            liveOnly = true;
        }
        std::ifstream stream(argv[1]); if (!stream) throw std::runtime_error("Cannot open native fixture");
        Record input{}; std::vector<Record> expected; std::string line;
        while (std::getline(stream, line)) {
            std::istringstream fields(line); Record record{}; fields >> record.tag; u32 value;
            while (fields >> std::hex >> value) record.words.push_back(value);
            if (record.tag == 'L' || record.tag == 'V' || record.tag == 'T' || record.tag == 'H') {
                if (input.tag != 0) Compare(input, expected);
                input = std::move(record); expected.clear();
            } else expected.push_back(std::move(record));
        }
        if (input.tag != 0) Compare(input, expected);
        Check(cases == 1316u, "complete fixture coverage");
        std::cout << cases << " native bitmap/image cases, " << checks << " exact checks, " << failures << " mismatches\n";
        return failures == 0 ? 0 : 1;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 2;
    }
}
