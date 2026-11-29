#include "video_writer.h"

#include <wels/codec_api.h>

#define MINIMP4_IMPLEMENTATION
#include "minimp4.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

namespace forevertas_module {

struct VideoWriter::State {
    std::FILE *file = nullptr;
    ISVCEncoder *encoder = nullptr;
    MP4E_mux_t *mux = nullptr;
    mp4_h26x_writer_t writer{};
    bool writerOpen = false;
    int width = 0;
    int height = 0;
    int framesPerSecond = 60;
    long long frame = 0;
    std::vector<unsigned char> yuv;
};

namespace {

int WriteToFile(int64_t offset, const void *buffer, size_t size, void *token) {
    std::FILE *file = static_cast<std::FILE *>(token);
#if defined(_WIN32)
    if (_fseeki64(file, offset, SEEK_SET) != 0) return 1;
#else
    if (fseeko(file, static_cast<off_t>(offset), SEEK_SET) != 0) return 1;
#endif
    return std::fwrite(buffer, 1, size, file) == size ? 0 : 1;
}

std::FILE *OpenFile(const std::string &path) {
#if defined(_WIN32)
    return _wfopen(std::filesystem::u8path(path).wstring().c_str(), L"wb");
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

// BT.709 limited range, as players expect for HD video.
void RgbaToI420(const unsigned char *rgba, int width, int height,
                unsigned char *y, unsigned char *u, unsigned char *v) {
    for (int row = 0; row < height; ++row) {
        const unsigned char *pixel = rgba + static_cast<std::size_t>(row) * width * 4;
        unsigned char *line = y + static_cast<std::size_t>(row) * width;
        for (int column = 0; column < width; ++column, pixel += 4) {
            line[column] = static_cast<unsigned char>(
                    (47 * pixel[0] + 157 * pixel[1] + 16 * pixel[2] + 4096 + 128) >> 8);
        }
    }
    const int chromaWidth = width / 2;
    for (int row = 0; row < height / 2; ++row) {
        for (int column = 0; column < chromaWidth; ++column) {
            int r = 0, g = 0, b = 0;
            for (int dy = 0; dy < 2; ++dy) {
                const unsigned char *pixel = rgba +
                        (static_cast<std::size_t>(row * 2 + dy) * width + column * 2) * 4;
                r += pixel[0] + pixel[4];
                g += pixel[1] + pixel[5];
                b += pixel[2] + pixel[6];
            }
            r /= 4;
            g /= 4;
            b /= 4;
            u[row * chromaWidth + column] = static_cast<unsigned char>(
                    (-26 * r - 87 * g + 112 * b + 32768 + 128) >> 8);
            v[row * chromaWidth + column] = static_cast<unsigned char>(
                    (112 * r - 102 * g - 10 * b + 32768 + 128) >> 8);
        }
    }
}

}  // namespace

VideoWriter::VideoWriter() : state_(std::make_unique<State>()) {}

VideoWriter::~VideoWriter() {
    std::string ignored;
    Close(&ignored);
}

bool VideoWriter::Open(const std::string &path, int width, int height,
                       int framesPerSecond, int bitrateKbps,
                       std::string *error) {
    State &s = *state_;
    if (width <= 0 || height <= 0 || width % 2 != 0 || height % 2 != 0 ||
        framesPerSecond <= 0) {
        *error = "the video size must be even and the frame rate positive";
        return false;
    }
    s.file = OpenFile(path);
    if (s.file == nullptr) {
        *error = "the video file could not be created";
        return false;
    }
    if (WelsCreateSVCEncoder(&s.encoder) != 0 || s.encoder == nullptr) {
        *error = "the H.264 encoder could not start";
        return false;
    }
    if (bitrateKbps <= 0) {
        // About 0.1 bit per pixel, generous for game footage.
        bitrateKbps = static_cast<int>(static_cast<long long>(width) * height *
                                       framesPerSecond / 10000);
    }
    SEncParamExt parameters;
    s.encoder->GetDefaultParams(&parameters);
    parameters.iUsageType = CAMERA_VIDEO_REAL_TIME;
    parameters.iPicWidth = width;
    parameters.iPicHeight = height;
    parameters.fMaxFrameRate = static_cast<float>(framesPerSecond);
    parameters.iTargetBitrate = bitrateKbps * 1000;
    parameters.iMaxBitrate = UNSPECIFIED_BIT_RATE;
    parameters.iRCMode = RC_BITRATE_MODE;
    parameters.bEnableFrameSkip = false;
    parameters.uiIntraPeriod = static_cast<unsigned>(framesPerSecond * 2);
    parameters.iMultipleThreadIdc = 0;
    parameters.eSpsPpsIdStrategy = CONSTANT_ID;
    parameters.iSpatialLayerNum = 1;
    parameters.sSpatialLayers[0].iVideoWidth = width;
    parameters.sSpatialLayers[0].iVideoHeight = height;
    parameters.sSpatialLayers[0].fFrameRate = static_cast<float>(framesPerSecond);
    parameters.sSpatialLayers[0].iSpatialBitrate = bitrateKbps * 1000;
    parameters.sSpatialLayers[0].iMaxSpatialBitrate = UNSPECIFIED_BIT_RATE;
    if (s.encoder->InitializeExt(&parameters) != 0) {
        *error = "the H.264 encoder rejected the video settings";
        return false;
    }
    int format = videoFormatI420;
    s.encoder->SetOption(ENCODER_OPTION_DATAFORMAT, &format);
    s.mux = MP4E_open(0, 0, s.file, WriteToFile);
    if (s.mux == nullptr ||
        mp4_h26x_write_init(&s.writer, s.mux, width, height, 0) != MP4E_STATUS_OK) {
        *error = "the MP4 file could not be started";
        return false;
    }
    s.writerOpen = true;
    s.width = width;
    s.height = height;
    s.framesPerSecond = framesPerSecond;
    s.yuv.resize(static_cast<std::size_t>(width) * height * 3 / 2);
    return true;
}

bool VideoWriter::Write(const unsigned char *rgba, std::string *error) {
    State &s = *state_;
    unsigned char *y = s.yuv.data();
    unsigned char *u = y + static_cast<std::size_t>(s.width) * s.height;
    unsigned char *v = u + static_cast<std::size_t>(s.width) * s.height / 4;
    RgbaToI420(rgba, s.width, s.height, y, u, v);
    SSourcePicture picture{};
    picture.iPicWidth = s.width;
    picture.iPicHeight = s.height;
    picture.iColorFormat = videoFormatI420;
    picture.iStride[0] = s.width;
    picture.iStride[1] = s.width / 2;
    picture.iStride[2] = s.width / 2;
    picture.pData[0] = y;
    picture.pData[1] = u;
    picture.pData[2] = v;
    picture.uiTimeStamp = s.frame * 1000 / s.framesPerSecond;
    SFrameBSInfo info{};
    if (s.encoder->EncodeFrame(&picture, &info) != cmResultSuccess) {
        *error = "a video frame could not be encoded";
        return false;
    }
    ++s.frame;
    if (info.eFrameType == videoFrameTypeSkip) return true;
    const unsigned duration = static_cast<unsigned>(90000 / s.framesPerSecond);
    for (int layer = 0; layer < info.iLayerNum; ++layer) {
        const SLayerBSInfo &bits = info.sLayerInfo[layer];
        const unsigned char *nal = bits.pBsBuf;
        for (int index = 0; index < bits.iNalCount; ++index) {
            const int length = bits.pNalLengthInByte[index];
            if (mp4_h26x_write_nal(&s.writer, nal, length, duration) != MP4E_STATUS_OK) {
                *error = "a video frame could not be written";
                return false;
            }
            nal += length;
        }
    }
    return true;
}

bool VideoWriter::Close(std::string *error) {
    State &s = *state_;
    bool okay = true;
    if (s.writerOpen) {
        mp4_h26x_write_close(&s.writer);
        s.writerOpen = false;
    }
    if (s.mux != nullptr) {
        okay &= MP4E_close(s.mux) == MP4E_STATUS_OK;
        s.mux = nullptr;
    }
    if (s.encoder != nullptr) {
        s.encoder->Uninitialize();
        WelsDestroySVCEncoder(s.encoder);
        s.encoder = nullptr;
    }
    if (s.file != nullptr) {
        okay &= std::fclose(s.file) == 0;
        s.file = nullptr;
    }
    if (!okay) *error = "the video file could not be finished";
    return okay;
}

}  // namespace forevertas_module
