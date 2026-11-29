#ifdef NDEBUG
#undef NDEBUG
#endif
#include "app/viewer/capture_camera.h"
#include "app/viewer/capture_camera_argument.h"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

int main() {
    std::istringstream good("1 2 3 1 0 0 0 1 0 0 0 1 75");
    const auto values = foreverviewer::ReadCaptureCamera(good);
    assert(values);
    foreverviewer::RenderCameraOutput camera;
    foreverviewer::ApplyCaptureCamera(camera,*values);
    assert(camera.transform.position.x == 1 && camera.transform.position.y == 2);
    assert(camera.nativeBasis && (*camera.nativeBasis)[8] == 1);
    assert(camera.lens.fieldOfViewDegrees == 75);
    const auto inlineCamera = foreverviewer::ReadCaptureCameraArgument(
            "75 1 2 3 1 0 0 0 1 0 0 0 1");
    assert(inlineCamera && inlineCamera->nativeBasis == camera.nativeBasis);
    assert(inlineCamera->transform.position.z == camera.transform.position.z);
    assert(inlineCamera->lens.fieldOfViewDegrees == camera.lens.fieldOfViewDegrees);
    camera.lens.parameter1 = 30;
    camera.lens.parameter2 = 7;
    camera.lens.nearClipDistance = 0.125f;
    camera.lens.farClipDistance = 1000;
    camera.transform.rotation.w = 0.5f;
    foreverviewer::ApplyCaptureCamera(camera, *inlineCamera);
    assert(camera.lens.parameter1 == 30 && camera.lens.parameter2 == 7);
    assert(camera.lens.nearClipDistance == 0.125f && camera.lens.farClipDistance == 1000);
    assert(camera.transform.rotation.w == 0.5f);
    std::istringstream historyInput(
            "-10 75 1 2 3 1 0 0 0 1 0 0 0 1\n"
            "0 75 4 5 6 1 0 0 0 1 0 0 0 1\n"
            "0 75 7 8 9 1 0 0 0 1 0 0 0 1\n");
    const auto history = foreverviewer::ReadCaptureCameraHistory(historyInput);
    assert(history && history->size() == 3);
    foreverviewer::ApplyCaptureCameraHistory(camera, *history, -11);
    assert(camera.transform.position.x == 1);
    foreverviewer::ApplyCaptureCameraHistory(camera, *history, -5);
    assert(camera.transform.position.x == 1);
    foreverviewer::ApplyCaptureCameraHistory(camera, *history, 0);
    assert(camera.transform.position.x == 7);
    foreverviewer::ApplyCaptureCameraHistory(camera, *history, 100);
    assert(camera.transform.position.z == 9 && camera.lens.nearClipDistance == 0.125f);
    for (const char *text : {"", "0 75 1 2 3", "0 75 1 2 3 1 0 0 0 1 0 0 0 1 junk",
            "0 75 1 2 3 1 0 0 0 1 0 0 0 1\n-1 75 1 2 3 1 0 0 0 1 0 0 0 1"}) {
        std::istringstream bad(text);
        assert(!foreverviewer::ReadCaptureCameraHistory(bad));
    }
    const auto directory = std::filesystem::temp_directory_path() /
            ("fv-camera-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(directory);
    const auto path = directory / "native pose.txt";
    {
        std::ofstream file(path);
        file << "1 2 3 1 0 0 0 1 0 0 0 1 75\n";
    }
    for (const bool explicitFile : {false, true}) {
        const auto fileCamera = foreverviewer::ReadCaptureCameraArgument(path.string(), explicitFile);
        assert(fileCamera && fileCamera->nativeBasis == camera.nativeBasis);
        assert(fileCamera->lens.fieldOfViewDegrees == 75);
    }
    assert(!foreverviewer::ReadCaptureCameraArgument("75 1 2 3 1 0 0 0 1 0 0 0 1", true));
    assert(!foreverviewer::ReadCaptureCameraArgument((directory / "missing").string()));
    std::filesystem::remove_all(directory);
    for (const char *text : {"", "1 2", "1 2 3 1 0 0 0 1 0 0 0 1 0",
            "1 2 3 1 0 0 0 1 0 0 0 1 75 trailing"}) {
        std::istringstream bad(text);
        assert(!foreverviewer::ReadCaptureCamera(bad));
    }
}
