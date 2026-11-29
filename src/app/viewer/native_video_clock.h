#pragma once

#include <cstdint>
#include <limits>

namespace foreverviewer {

inline std::int64_t NativeVideoSignedWord(std::uint32_t value) {
    return value < 0x80000000u ? static_cast<std::int64_t>(value)
                             : static_cast<std::int64_t>(value) - 0x100000000ll;
}

inline std::uint32_t NativeVideoTimeNow(
        std::uint32_t mode, std::uint32_t adapterTimeMs,
        std::uint32_t monotonicTimeMs, std::uint32_t manualTimeMs = 0u) {
    // CPlugFileVideo::GetTimeNow (0089f000). The adapter is the selected
    // core adapter, not necessarily the local race/presentation adapter.
    return mode == 0u ? adapterTimeMs : mode == 1u ? monotonicTimeMs
            : mode == 2u ? manualTimeMs : 0u;
}

inline std::uint32_t NativeVideoTargetFrame(
        std::uint32_t nowMs, std::uint32_t &startMs,
        std::uint32_t numerator, std::uint32_t denominator,
        std::uint32_t frameCount, bool loop) {
    if (frameCount == 0u || numerator == 0u || denominator == 0u) return 0u;
    if (startMs == std::numeric_limits<std::uint32_t>::max()) startMs = nowMs;
    // UpdateVideoFrame (0083aeb0) sign-extends the wrapped SUB before its
    // signed 64-bit multiply/divide. Division truncates toward zero.
    const std::int64_t elapsed = NativeVideoSignedWord(nowMs - startMs);
    const std::int64_t position = elapsed * numerator / (1000ll * denominator);
    if (loop) {
        const std::int64_t remainder = position % frameCount;
        return static_cast<std::uint32_t>(remainder < 0 ? remainder + frameCount : remainder);
    }
    const std::int64_t oneBased = NativeVideoSignedWord(static_cast<std::uint32_t>(position + 1));
    if (oneBased <= 1) return 0u;
    return oneBased >= frameCount ? frameCount - 1u : static_cast<std::uint32_t>(oneBased - 1);
}

// The original Bink no-audio scheduler, including its independently rounded
// deadlines and late-frame resynchronization. Audio-backed clocks are distinct.
struct NativeSilentBinkClock {
    std::uint32_t decodedFrames = 0u;
    std::uint32_t originMs = 0u;
    std::uint32_t originDecodedFrame = 0u;
    std::uint32_t pausedElapsedMs = 0u;
    std::uint32_t frameCheck = 0u;
    std::uint32_t loopStartMs = 0u;
    bool paused = false;
    bool restartOnDecode = false;

    void Initialize(std::uint32_t nowMs) {
        if (originMs != 0u) return;
        originMs = nowMs;
        originDecodedFrame = decodedFrames - 1u;
        pausedElapsedMs = 0u;
    }

    std::uint32_t DeadlineMs(std::uint32_t numerator, std::uint32_t denominator) const {
        // Bink first multiplies the frame difference by 1000 in 32 bits,
        // then uses MUL/DIV and the no-audio 1.0 (16.16) clock scale.
        const std::uint32_t milliseconds = (decodedFrames - originDecodedFrame) * 1000u;
        return static_cast<std::uint32_t>(static_cast<std::uint64_t>(milliseconds) * denominator / numerator);
    }

    template <class ReadClock>
    bool WaitWithClock(ReadClock readClock, std::uint32_t numerator, std::uint32_t denominator) {
        // _BinkWait@4, RVA fa30.
        if (decodedFrames == 0u && !paused) return false;
        if (originMs == 0u) Initialize(readClock());
        const auto nowMs = readClock();
        return paused || (numerator != 0u &&
                NativeVideoSignedWord(nowMs - DeadlineMs(numerator, denominator) - originMs) < 0);
    }

    bool Wait(std::uint32_t nowMs, std::uint32_t numerator, std::uint32_t denominator) {
        return WaitWithClock([nowMs] { return nowMs; }, numerator, denominator);
    }

    template <class ReadClock>
    void BeforeNextFrameWithClock(ReadClock readClock, std::uint32_t numerator, std::uint32_t denominator) {
        // _BinkNextFrame@4 -> RVA e600. A delay beyond two frame durations
        // restarts the silent clock instead of seeking to a wall-clock index.
        if (frameCheck == 0u) {
            if (originMs == 0u) Initialize(readClock());
            if (numerator != 0u) {
                const auto nowMs = readClock();
                const auto late = NativeVideoSignedWord(nowMs - DeadlineMs(numerator, denominator) - originMs);
                const auto tolerance = NativeVideoSignedWord(static_cast<std::uint32_t>(
                        static_cast<std::uint64_t>(denominator) * 2000u / numerator));
                if (late >= 0 && late > tolerance) {
                    originMs = nowMs;
                    originDecodedFrame = decodedFrames - 1u;
                    pausedElapsedMs = 0u;
                }
            }
        }
        frameCheck = 0u;
    }

    void BeforeNextFrame(std::uint32_t nowMs, std::uint32_t numerator, std::uint32_t denominator) {
        BeforeNextFrameWithClock([nowMs] { return nowMs; }, numerator, denominator);
    }

    void Decoded(std::uint32_t nowMs) {
        // _BinkDoFrame@4 -> RVA ec30, after a newly decoded frame.
        ++decodedFrames;
        Initialize(nowMs);
    }

    void LoopFrame(std::uint32_t nowMs) {
        // NextFrame -> RVA d1f0 checks this only when selecting frame one.
        if (loopStartMs == 0u) loopStartMs = nowMs;
        if (nowMs - loopStartMs > 300000u) {
            loopStartMs = nowMs;
            restartOnDecode = true;
        }
    }

    void BeginDecode() {
        // _BinkDoFrame@4 -> RVA eb40 applies the deferred loop restart.
        if (restartOnDecode || paused) {
            originMs = 0u;
            pausedElapsedMs = 0u;
        }
        restartOnDecode = false;
        frameCheck = 0u;
    }

    void Pause(bool value, std::uint32_t nowMs) {
        // _BinkPause@8, RVA fbb0.
        if (value && !paused) pausedElapsedMs = originMs == 0u ? 0u : nowMs - originMs;
        if (!value && paused) originMs = nowMs - pausedElapsedMs;
        paused = value;
    }
};

}  // namespace foreverviewer
