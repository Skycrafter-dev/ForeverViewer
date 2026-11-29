#include "app/viewer/native_video_clock.h"

#include <iostream>
#include <stdexcept>

namespace {
void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

void TestSelector() {
    using namespace foreverviewer;
    Require(NativeVideoTimeNow(0, 85117, 86563, 7) == 85117, "core adapter clock");
    Require(NativeVideoTimeNow(1, 85117, 86563, 7) == 86563, "unscaled clock");
    Require(NativeVideoTimeNow(2, 85117, 86563, 7) == 7, "manual clock");
    Require(NativeVideoTimeNow(7, 85117, 86563, 7) == 0, "unknown time mode");
    std::uint32_t start = 1000;
    const auto frame = [&](std::uint32_t now, bool loop = true) {
        return NativeVideoTargetFrame(now, start, 10000000, 833333, 36, loop);
    };
    Require(frame(917) == 0 && frame(916) == 35, "negative time truncation and modulo");
    Require(frame(1083) == 0 && frame(1084) == 1, "rational game-clock frame boundary");
    Require(frame(916, false) == 0 && frame(4000, false) == 35, "nonloop clamp");
    start = 0xfffffff0u;
    Require(frame(0x44) == 1, "32-bit clock wrap");
    start = 0xffffffffu;
    Require(frame(333098) == 0 && start == 333098, "lazy native start sentinel");
    start = 85117;
    Require(frame(1) == 23, "retained native RACE reset selects frame 24");
    Require(NativeVideoSignedWord(0x80000000) == -2147483648ll, "signed SUB minimum");
}

void TestSilentScheduler() {
    using namespace foreverviewer;
    NativeSilentBinkClock clock;
    Require(!clock.Wait(1000, 10000000, 833333), "undecoded video does not wait");
    clock.Decoded(1000);
    Require(clock.Wait(1082, 10000000, 833333), "silent video before deadline");
    Require(!clock.Wait(1083, 10000000, 833333), "Bink deadline floors, unlike game selector");
    auto threshold = clock;
    threshold.BeforeNextFrame(1249, 10000000, 833333);
    Require(threshold.originMs == 1000, "late threshold is strict");
    clock.BeforeNextFrame(1250, 10000000, 833333);
    Require(clock.originMs == 1250 && clock.originDecodedFrame == 0, "long stall resynchronizes");
    clock.Decoded(1250);
    Require(clock.Wait(1415, 10000000, 833333) && !clock.Wait(1416, 10000000, 833333),
            "resynchronized deadline retains decoded-frame origin");
    clock.Pause(true, 1400);
    Require(clock.Wait(9000, 10000000, 833333), "paused Bink waits");
    clock.Pause(false, 9000);
    Require(clock.originMs == 8850 && clock.pausedElapsedMs == 150, "resume excludes pause duration");
    Require(clock.Wait(9015, 10000000, 833333) && !clock.Wait(9016, 10000000, 833333), "resume deadline");
    NativeSilentBinkClock wrapped;
    wrapped.Decoded(0xfffffff0u);
    Require(wrapped.Wait(0x42, 10000000, 833333) && !wrapped.Wait(0x43, 10000000, 833333), "Bink clock wrap");
    NativeSilentBinkClock independent;
    independent.Decoded(1100);
    Require(independent.Wait(1182, 10000000, 833333), "per-video decoder origin");
    Require(!independent.Wait(1183, 10000000, 833333), "independent first deadline");
    independent.loopStartMs = 1100;
    independent.LoopFrame(301100);
    Require(!independent.restartOnDecode, "periodic loop restart is strict");
    independent.LoopFrame(301101);
    Require(independent.restartOnDecode && independent.loopStartMs == 301101, "periodic restart at frame one");
    independent.BeginDecode();
    Require(independent.originMs == 0 && !independent.restartOnDecode, "restart precedes decode completion");
    independent.Decoded(301102);
    Require(independent.originMs == 301102 && independent.originDecodedFrame == 1, "restarted decoder origin");
    NativeSilentBinkClock initializing;
    initializing.decodedFrames = 1;
    unsigned reads = 0;
    Require(!initializing.WaitWithClock([&] { return reads++ == 0 ? 0u : 84u; }, 10000000, 833333),
            "wait reads the timer again after zero-origin initialization");
    Require(reads == 2 && initializing.originMs == 0, "zero origin is not initialized twice in one wait");
}
}

int main() {
    try {
        TestSelector();
        TestSilentScheduler();
        std::cout << "Native video clock tests passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
