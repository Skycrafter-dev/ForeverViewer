#include "app/viewer/video_capture.h"

#include <optional>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "app/viewer/presentation_state.h"
#include "app/viewer/starting_vehicle_pose.h"
#include "app/viewer/video_presentation_clock.h"

namespace foreverviewer {

namespace {

void PrintSandboxError(const char *stage,
                       const sandbox::PhysicsSandboxError &error) {
    std::cerr << stage << ": "
              << (error.diagnostic.empty() ? "operation failed"
                                           : error.diagnostic) << '\n';
}

bool WritePpmFile(const std::string &path,
                  const std::vector<std::uint8_t> &rgbTopDown, int width,
                  int height) {
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }
    std::fprintf(file, "P6\n%d %d\n255\n", width, height);
    const bool written =
            rgbTopDown.empty() ||
            std::fwrite(rgbTopDown.data(), 1u, rgbTopDown.size(), file) ==
                    rgbTopDown.size();
    std::fclose(file);
    return written;
}

} // namespace

// ---------------------------------------------------------------------------
// VideoEncoder
// ---------------------------------------------------------------------------

VideoEncoder::~VideoEncoder() {
    if (backend_ != nullptr) {
        Close(nullptr);
    }
}

bool VideoEncoder::Open(const std::string &outputPath, int width, int height,
                        int fps, Container container,
                        const std::string &forcedEncoder, std::string *error) {
    if (backend_ != nullptr) {
        if (error != nullptr) {
            *error = "video encoder already open";
        }
        return false;
    }
    encoder::EncoderRequest request;
    request.outputPath = outputPath;
    request.width = width;
    request.height = height;
    request.fps = fps;
    request.container = container;
    request.forcedEncoder = forcedEncoder;
    auto backend = encoder::CreateFfmpegEncoderBackend();
    if (!backend->Open(request, error)) {
        return false;
    }
    backend_ = std::move(backend);
    return true;
}

bool VideoEncoder::WriteFrame(const std::uint8_t *rgbTopDown,
                              std::string *error) {
    if (backend_ == nullptr) {
        if (error != nullptr) {
            *error = "video encoder is not open";
        }
        return false;
    }
    return backend_->WriteFrame(rgbTopDown, error);
}

bool VideoEncoder::Close(std::string *error) {
    if (backend_ == nullptr) {
        if (error != nullptr) {
            *error = "video encoder is not open";
        }
        return false;
    }
    // The backend is kept (not reset) so a repeated Close keeps returning
    // the remembered failure, matching the historical contract.
    return backend_->Close(error);
}

int VideoEncoder::width() const {
    return backend_ == nullptr ? 0 : backend_->width();
}

int VideoEncoder::height() const {
    return backend_ == nullptr ? 0 : backend_->height();
}

const encoder::EncoderSelection &VideoEncoder::selection() const {
    static const encoder::EncoderSelection empty;
    return backend_ == nullptr ? empty : backend_->selection();
}

// ---------------------------------------------------------------------------
// RunVideoCapture
// ---------------------------------------------------------------------------

int RunVideoCapture(
        const VideoCaptureSettings &settings,
        sandbox::PhysicsSandbox &session,
        sandbox::PhysicsSandboxStateView state,
        const sandbox::PhysicsSandboxStateView &countdownState,
        const sandbox::PhysicsSandboxStateView &countdownCameraTargetState,
        const sandbox::PhysicsSandboxStateView &startingWheelContact,
        camera::RaceCameraSession &raceCamera,
        std::uint32_t prestartDurationMs,
        Renderer &renderer) {
    const auto collisionQuery =
            [&session](const camera::SegmentQuery &query) {
                return IntersectScene(session, query);
            };

    // Integer-microsecond timeline anchored at race start: prestart occupies
    // [-prestart, 0), frame timestamps use the rational 1/fps grid, and the
    // finish presentation mirrors the interactive viewer's default finish clip.
    const std::int64_t prestartUs =
            static_cast<std::int64_t>(prestartDurationMs) * 1000;

    sandbox::PhysicsSandboxStateView precedingSynchronizedState = state;
    sandbox::PhysicsSandboxStateView previousState = state;
    bool raceFinished = false;
    std::int64_t finishUs = 0;
    std::optional<RenderCameraOutput> finishCamera;
    RaceCameraPresentation cameraPresentation(raceCamera);
    std::uint64_t frameIndex = 0u;
    VideoEncoder encoder;
    const bool asyncWrite =
            std::getenv("FOREVERVIEWER_SYNC_VIDEO_WRITE") == nullptr;
    std::vector<std::uint8_t> pendingPixels;
    std::string pendingWriteError;
    std::future<bool> pendingWrite;
    const auto finishPendingWrite = [&]() {
        if (!pendingWrite.valid()) return true;
        if (pendingWrite.get()) return true;
        std::cerr << "video encode failed: " << pendingWriteError << '\n';
        return false;
    };
    std::vector<std::uint8_t> pixels;
    const auto progressStart = std::chrono::steady_clock::now();
    const bool traceCamera = std::getenv("FOREVERVIEWER_CAMERA_TRACE") != nullptr;
    // Diagnostic: draw only the frame at this race time (ms), write it to the
    // video path as a PPM and stop.
    const char *snapshotText = std::getenv("FOREVERVIEWER_VIDEO_SNAPSHOT_MS");
    const std::optional<std::int64_t> snapshotMs = snapshotText != nullptr
            ? std::optional<std::int64_t>(std::atoll(snapshotText))
            : std::nullopt;

    // Diagnostic: FOREVERVIEWER_VIDEO_TIMES=FILE (lines "TIME_US [DUMP
    // [CLOCK_MS]]", race times in microseconds, ascending) draws exactly these
    // frames instead of the fps grid and writes those with DUMP 1 to the
    // frames directory as t_TIME_US.ppm (no video): another program's frame
    // sequence, replayed. CLOCK_MS: that frame's shader function clock.
    std::vector<std::pair<std::int64_t, bool>> frameTimes;
    std::vector<std::optional<std::uint32_t>> frameClocks;
    const bool explicitTimes = std::getenv("FOREVERVIEWER_VIDEO_TIMES") != nullptr;
    if (explicitTimes) {
        std::ifstream timesFile(std::getenv("FOREVERVIEWER_VIDEO_TIMES"));
        std::string line;
        while (std::getline(timesFile, line)) {
            std::istringstream fields(line);
            long long us = 0; int dumpFrame = 0; long long clockMs = -1;
            if (fields >> us) {
                fields >> dumpFrame;
                frameTimes.emplace_back(us, dumpFrame != 0);
                frameClocks.push_back(fields >> clockMs && clockMs >= 0
                        ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(clockMs)) : std::nullopt);
            }
        }
        if (frameTimes.empty() || settings.framesDir.empty()) {
            std::cerr << "video times: no times read or no --video-frames-dir\n";
            return 12;
        }
    }

    renderer.ObservePresentationState(state);
    renderer.ObserveState(state);

    for (;; ++frameIndex) {
        if (explicitTimes && frameIndex >= frameTimes.size()) return 0;
        const std::int64_t frameUs = explicitTimes ? frameTimes[frameIndex].first + prestartUs
                                                   : VideoFrameTimeUs(frameIndex, settings.fps);
        const std::int64_t timeUs = NativeRaceClockUs(frameUs - prestartUs);
        const auto cameraTimeMs = static_cast<std::uint32_t>(
                std::min<std::int64_t>(frameUs / 1000,
                                       std::numeric_limits<
                                               std::uint32_t>::max()));
        renderer.SetRaceHudPresentationTimeMs(cameraTimeMs);
        const std::int64_t raceMsRounded =
                timeUs >= 0 ? (timeUs + 500) / 1000
                            : -((-timeUs + 500) / 1000);

        camera::RaceCameraQuery cameraQuery;
        cameraQuery.segmentCollision = collisionQuery;
        sandbox::PhysicsSandboxStateView presentation = state;
        sandbox::PhysicsSandboxStateView particleEmitterState = state;
        sandbox::PhysicsSandboxStateView vehicleEffectsState = state;
        float vehicleBlend = 0.0f;
        if (timeUs < 0) {
            // Countdown: frozen spawn pose with a negative race time.
            presentation = countdownState;
            presentation.racePresentationTimeMs = static_cast<
                    std::int32_t>(std::clamp<std::int64_t>(
                    raceMsRounded, std::numeric_limits<std::int32_t>::min(),
                    std::numeric_limits<std::int32_t>::max()));
            cameraQuery.vehicle = CountdownCameraVehicle(
                    presentation, countdownCameraTargetState,
                    cameraTimeMs);
        } else {
            // Keep the latest completed simulation tick. Native presents the
            // synchronized car one tick behind the Race/HUD clock and blends
            // it toward that completed state during the following interval.
            while (static_cast<std::int64_t>(state.timeMs) * 1000 + 10000 <=
                           timeUs) {
                auto next = state.raceCompleted
                        ? session.AdvanceFinishedTicks(1u)
                        : state.timeMs >= state.durationMs
                        ? session.AdvanceHeldInputTicks(1u)
                        : session.AdvanceTicks(1u);
                if (!next) {
                    PrintSandboxError("replay video simulation failed",
                                      next.Error());
                    encoder.Close(nullptr);
                    return 11;
                }
                AdvanceVehiclePresentationStateHistory(
                        precedingSynchronizedState, previousState, state,
                        next.Value());
                renderer.ObserveState(state);
                // InputRace consumes the speed cached by the preceding
                // UpdateAsync. Draw publishes the next speed once per frame,
                // after all catch-up physics ticks have consumed that cache.
                if (!raceFinished && (state.raceCompleted ||
                    state.timeMs >= state.durationMs)) {
                    raceFinished = true;
                    finishUs = static_cast<std::int64_t>(state.timeMs) * 1000;
                }
            }
            const auto presentationTimeMs = static_cast<std::uint64_t>(
                    std::max<std::int64_t>(raceMsRounded, 0));
            presentation = state;
            presentation.timeMs = presentationTimeMs;
            presentation.racePresentationTimeMs = static_cast<std::int32_t>(
                    std::min<std::uint64_t>(
                            presentationTimeMs,
                            std::numeric_limits<std::int32_t>::max()));
            vehicleBlend = std::clamp(
                    static_cast<float>(
                            timeUs - static_cast<std::int64_t>(
                                             state.timeMs) * 1000) /
                            10000.0f,
                    0.0f, 1.0f);
            const VehiclePresentationSamples vehicleSamples =
                    EvaluateVehiclePresentationSamples(
                            previousState, state,
                            vehicleBlend,
                            presentationTimeMs);
            SynchronizeVehiclePresentation(
                    presentation, vehicleSamples.visible);
            particleEmitterState = vehicleSamples.particleEmitter;
            vehicleEffectsState = vehicleSamples.effects;
            ApplyStartingWheelCorpusPose(presentation,
                                         startingWheelContact);
            ApplyStartingWheelCorpusPose(vehicleEffectsState,
                                         startingWheelContact);
            cameraQuery.vehicle = PresentedCameraVehicle(
                    state, presentation, cameraTimeMs);
        }
        RenderCameraOutput cameraOutput;
        if (finishCamera) {
            cameraOutput = EvaluateDefaultFinishCamera(
                    *finishCamera,
                    static_cast<std::uint64_t>(std::max<std::int64_t>(
                            timeUs - finishUs, 0)) / 1000u);
        } else {
            cameraOutput = cameraPresentation.Evaluate(
                    cameraQuery, state.respawnCount);
            // FOREVERVIEWER_RACE_CAMERA_FOV=DEGREES (diagnostic): every race
            // camera frame keeps this field of view.
            static const char *const fixedFov = std::getenv("FOREVERVIEWER_RACE_CAMERA_FOV");
            if (fixedFov != nullptr) cameraOutput.lens.fieldOfViewDegrees = static_cast<float>(std::atof(fixedFov));
            if (settings.cameraHistory != nullptr) {
                // FOREVERVIEWER_CAMERA_HISTORY_EXACT (diagnostic): samples
                // apply at their own times only.
                static const bool exactHistory = std::getenv("FOREVERVIEWER_CAMERA_HISTORY_EXACT") != nullptr;
                ApplyCaptureCameraHistory(cameraOutput, *settings.cameraHistory, timeUs / 1000, exactHistory);
                // An exact sample stands for a pose the capture forced on the
                // race camera: its later frames go on from that pose.
                const auto sample = std::find_if(settings.cameraHistory->begin(), settings.cameraHistory->end(),
                        [&](const auto &entry) { return entry.first == timeUs / 1000; });
                if (exactHistory && sample != settings.cameraHistory->end() && sample->second.nativeBasis) {
                    std::array<float, 12u> location{};
                    std::copy(sample->second.nativeBasis->begin(), sample->second.nativeBasis->end(), location.begin());
                    location[9] = sample->second.transform.position.x;
                    location[10] = sample->second.transform.position.y;
                    location[11] = sample->second.transform.position.z;
                    cameraPresentation.ForceOutput(location, sample->second.lens.fieldOfViewDegrees);
                }
            }
            if (timeUs >= 0 && state.raceCompleted) {
                finishCamera = cameraOutput;
                finishUs = timeUs;
            }
        }

        if (traceCamera) {
            const auto &p = cameraOutput.transform.position;
            const auto &q = cameraOutput.transform.rotation;
            std::cerr << std::setprecision(9) << "video camera frame=" << frameIndex
                      << " time=" << cameraTimeMs << " physics=" << state.timeMs
                      << " target=" << cameraQuery.vehicle.transform.position.x << ','
                      << cameraQuery.vehicle.transform.position.y << ','
                      << cameraQuery.vehicle.transform.position.z
                      << " carRotation=" << presentation.car.rotationW << ','
                      << presentation.car.rotationX << ',' << presentation.car.rotationY << ','
                      << presentation.car.rotationZ
                      << " position=" << p.x << ',' << p.y << ',' << p.z
                      << " rotation=" << q.w << ',' << q.x << ',' << q.y << ',' << q.z
                      << " fov=" << cameraOutput.lens.fieldOfViewDegrees
                      << " finish=" << finishCamera.has_value() << " us=" << timeUs;
            if (cameraOutput.nativeBasis) {
                std::cerr << " basis=";
                for (std::size_t i = 0; i < 9u; ++i) std::cerr << (i ? "," : "") << (*cameraOutput.nativeBasis)[i];
            }
            const auto &cv = cameraQuery.vehicle;
            const auto &vq = cv.transform.rotation;
            std::cerr << " input t=" << cv.timeMs << " q=" << vq.w << ',' << vq.x << ',' << vq.y << ',' << vq.z
                      << " p=" << cv.transform.position.x << ',' << cv.transform.position.y << ','
                      << cv.transform.position.z << " v=" << cv.linearSpeed.x << ',' << cv.linearSpeed.y << ','
                      << cv.linearSpeed.z << " speed=" << cv.signedSpeed << " ctrl=" << cv.steering << ','
                      << cv.accelerate << ',' << cv.brake << ',' << cv.turbo << " flight=" << cv.cameraFlightTransition
                      << " burning=" << cv.burning << " gear=" << cv.gearChanged << " contact=";
            for (const bool w : cv.wheelContact) std::cerr << w;
            std::cerr << " surface=";
            for (const bool w : cv.wheelHasSurface) std::cerr << w;
            std::cerr << '\n';
        }
        if (snapshotMs && raceMsRounded < *snapshotMs) continue;
        renderer.SetAnimationClock(
                static_cast<double>(timeUs) / 1000000.0);
        // This output presentation is the offline viewer's explicit completed
        // core step. Draw only consumes the retained shader-function cache.
        // FOREVERVIEWER_ADAPTER_TIME_BASE_MS=X (diagnostic): the shader
        // functions' clock is the race time plus X (a game capture's own).
        std::uint32_t adapterTimeMs = cameraTimeMs;
        if (const char *base = std::getenv("FOREVERVIEWER_ADAPTER_TIME_BASE_MS"))
            adapterTimeMs = static_cast<std::uint32_t>(std::max<std::int64_t>(
                    timeUs / 1000 + std::strtoll(base, nullptr, 10), 0));
        if (explicitTimes && frameClocks[frameIndex]) adapterTimeMs = *frameClocks[frameIndex];
        renderer.UpdateShaderFunctions(adapterTimeMs);
        renderer.SetPresentationAdapterTimeMs(adapterTimeMs);
        renderer.PublishFlarePresentation(
                cameraOutput, presentation,
                timeUs < 0 ? presentation.racePresentationTimeMs
                           : NativeVehicleFlareGhostPresentationTime(
                                     previousState.timeMs, state.timeMs,
                                     vehicleBlend));
        // Diagnostic: FOREVERVIEWER_POSE_SWEEP=FILE (lines "ID FOV X Y Z
        // BASIS9") with the snapshot time draws this state once per pose
        // (FOREVERVIEWER_POSE_SWEEP_SETTLE frames, default 3) and writes
        // FOREVERVIEWER_POSE_SWEEP_OUT/ID.final.ppm and ID-STAGE.rgba.
        if (const char *sweepPath = std::getenv("FOREVERVIEWER_POSE_SWEEP"); sweepPath && snapshotMs) {
            std::ifstream sweepFile(sweepPath);
            const auto poses = ReadCaptureCameraHistory(sweepFile);
            if (!poses) { std::cerr << "pose sweep: unreadable " << sweepPath << '\n'; return 12; }
            const char *outText = std::getenv("FOREVERVIEWER_POSE_SWEEP_OUT");
            const std::string outDir = outText ? outText : ".";
            const char *settleText = std::getenv("FOREVERVIEWER_POSE_SWEEP_SETTLE");
            const int settle = std::max(1, settleText ? std::atoi(settleText) : 3);
            for (const auto &[id, pose] : *poses) {
                RenderCameraOutput poseCamera = cameraOutput;
                ApplyCaptureCamera(poseCamera, pose);
                for (int k = 0; k < settle; ++k) {
                    if (k == settle - 1) renderer.SetFrameStageRawDump(outDir + "/" + std::to_string(id));
                    renderer.UpdateShaderFunctions(cameraTimeMs);
                    renderer.SetPresentationAdapterTimeMs(cameraTimeMs);
                    renderer.PublishFlarePresentation(poseCamera, presentation, presentation.racePresentationTimeMs);
                    renderer.Draw(poseCamera, presentation, nullptr, &particleEmitterState, true, true,
                                  timeUs < 0 ? nullptr : &vehicleEffectsState);
                }
                renderer.SetFrameStageRawDump({});
                if (std::getenv("FOREVERVIEWER_POSE_SWEEP_WATER") != nullptr)
                    renderer.DumpWaterTargets(outDir + "/" + std::to_string(id));
                std::string poseError;
                int poseWidth = 0, poseHeight = 0;
                if (!renderer.ReadFramePixels(&pixels, &poseWidth, &poseHeight, &poseError) ||
                    !WritePpmFile(outDir + "/" + std::to_string(id) + ".final.ppm", pixels, poseWidth, poseHeight)) {
                    std::cerr << "pose sweep: frame " << id << " failed: " << poseError << '\n';
                    return 12;
                }
            }
            return 0;
        }
        renderer.Draw(cameraOutput, presentation, nullptr,
                      &particleEmitterState, true, true,
                      timeUs < 0 ? nullptr : &vehicleEffectsState);
        if (explicitTimes) {
            if (!frameTimes[frameIndex].second) continue;
            std::string timesError;
            int timesWidth = 0, timesHeight = 0;
            if (!renderer.ReadFramePixels(&pixels, &timesWidth, &timesHeight, &timesError) ||
                !WritePpmFile(settings.framesDir + "/t_" + std::to_string(frameTimes[frameIndex].first) + ".ppm",
                              pixels, timesWidth,
                              timesHeight)) {
                std::cerr << "video times: frame " << timeUs << " failed: " << timesError << '\n';
                return 12;
            }
            continue;
        }
        std::string rendererError;
        int readWidth = 0;
        int readHeight = 0;
        if (!renderer.ReadFramePixels(&pixels, &readWidth, &readHeight,
                                      &rendererError)) {
            std::cerr << "video frame read failed: " << rendererError
                      << '\n';
            finishPendingWrite();
            encoder.Close(nullptr);
            return 12;
        }
        if (snapshotMs) {
            return WritePpmFile(settings.outputPath, pixels, readWidth,
                                readHeight) ? 0 : 12;
        }
        if (encoder.width() == 0) {
            if (!encoder.Open(settings.outputPath, readWidth, readHeight,
                              settings.fps,
                              settings.webm ? VideoEncoder::Container::Webm
                                            : VideoEncoder::Container::Mp4,
                              settings.encoder, &rendererError)) {
                std::cerr << "video encoder failed: " << rendererError
                          << '\n';
                return 12;
            }
            if (settings.webm && !settings.encoder.empty() &&
                settings.encoder != "auto") {
                std::cerr << "video encoder: webm always uses libvpx-vp9; "
                             "ignoring --video-encoder\n";
            }
            const encoder::EncoderSelection &selection =
                    encoder.selection();
            std::cerr << "video encoder: " << selection.DisplayName()
                      << (selection.probed ? " (auto-selected)\n" : "\n");
            for (const std::string &line : selection.log) {
                std::cerr << "  " << line << '\n';
            }
        }
        if (!settings.framesDir.empty()) {
            std::ostringstream name;
            name << settings.framesDir << "/frame_"
                 << std::setw(6) << std::setfill('0') << frameIndex
                 << ".ppm";
            if (!WritePpmFile(name.str(), pixels, readWidth,
                              readHeight)) {
                std::cerr << "video frame dump failed: " << name.str()
                          << '\n';
                finishPendingWrite();
                encoder.Close(nullptr);
                return 12;
            }
        }
        if (asyncWrite) {
            if (!finishPendingWrite()) return 12;
            // Keep the encoder's RGB buffer alive while drawing the next frame.
            pendingPixels.swap(pixels);
            pendingWrite = std::async(std::launch::async, [&]() {
                return encoder.WriteFrame(pendingPixels.data(),
                                          &pendingWriteError);
            });
        } else if (!encoder.WriteFrame(pixels.data(), &rendererError)) {
            std::cerr << "video encode failed: " << rendererError << '\n';
            return 12;
        }

        if (frameIndex % 64u == 0u) {
            const auto elapsed = std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - progressStart)
                    .count();
            const double encodeFps =
                    elapsed > 0.0
                    ? static_cast<double>(frameIndex + 1u) / elapsed
                    : 0.0;
            std::cerr << "video frame " << frameIndex << " t="
                      << std::fixed << std::setprecision(3)
                      << static_cast<double>(timeUs) / 1000000.0 << "s"
                      << std::setprecision(1) << " encode=" << encodeFps
                      << " fps\n";
        }
        const std::int64_t holdUs = finishCamera
                ? static_cast<std::int64_t>(DefaultFinishCameraDurationMs) * 1000
                : 1500000;
        if (raceFinished && timeUs >= finishUs + holdUs) {
            break;
        }
    }

    std::string encoderError;
    if (!finishPendingWrite()) return 12;
    if (!encoder.Close(&encoderError)) {
        std::cerr << "video encode failed: " << encoderError << '\n';
        return 12;
    }
    const auto elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - progressStart).count();
    std::cerr << "video wrote " << (frameIndex + 1u) << " frames in "
              << std::fixed << std::setprecision(1) << elapsed << "s -> "
              << settings.outputPath << '\n';
    return 0;
}

} // namespace foreverviewer
