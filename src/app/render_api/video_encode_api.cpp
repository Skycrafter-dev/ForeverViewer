// fvr_video_encoder_*: the GPU's video encoder on the frames of a target.
#include <foreverviewer/render.h>

#include <memory>
#include <vector>

#include "app/render_api/render_api_internal.h"
#include "app/vk/device.h"
#include "app/vk/frame.h"
#include "app/vk/gpu.h"
#include "app/vk/video_encoder.h"

namespace fvk = foreverviewer::vk;
using namespace foreverviewer::render_api;

struct fvr_video_encoder_t {
    fvr_context context = nullptr;
    std::unique_ptr<fvk::VideoEncoder> encoder;
    std::vector<fvk::VideoEncoder::Packet> ready;
    std::size_t next = 0u;
    fvk::VideoEncoder::Packet current;
};

namespace {

// quality 1..100 to an AV1 quantizer index (255..10); 0: the default
std::uint32_t QIndexFor(std::uint32_t quality) {
    if (quality == 0u) quality = 60u;
    quality = std::min(quality, 100u);
    return 255u - (quality - 1u) * 245u / 99u;
}

}  // namespace

FVR_API fvr_result fvr_video_encoder_create(fvr_context context, const fvr_video_encoder_desc *desc,
                                            fvr_video_encoder *out) {
    return Guard([&]() -> fvr_result {
        if (context == nullptr || desc == nullptr || out == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "video_encoder_create: null argument");
        }
        *out = nullptr;
        if (desc->codec != FVR_VIDEO_AV1) return Fail(FVR_ERROR_UNSUPPORTED, "video_encoder_create: unknown codec");
        fvk::VideoEncoder::Settings settings;
        settings.width = desc->width;
        settings.height = desc->height;
        settings.framesPerSecond = desc->frames_per_second == 0u ? 60u : desc->frames_per_second;
        settings.keyInterval = desc->key_interval != 0u ? desc->key_interval : settings.framesPerSecond * 5u;
        settings.qIndex = QIndexFor(desc->quality);
        const std::string why = fvk::VideoEncoder::Unsupported(*context->device, settings);
        if (!why.empty()) return Fail(FVR_ERROR_UNSUPPORTED, "video_encoder_create: " + why);
        auto encoder = std::make_unique<fvr_video_encoder_t>();
        encoder->context = context;
        encoder->encoder = std::make_unique<fvk::VideoEncoder>(*context->device, *context->gpu, settings);
        *out = encoder.release();
        return Ok();
    });
}

FVR_API void fvr_video_encoder_destroy(fvr_video_encoder encoder) {
    try {
        delete encoder;
    } catch (...) {
    }
}

FVR_API fvr_result fvr_video_encoder_sequence_header(fvr_video_encoder encoder, const uint8_t **bytes,
                                                     size_t *byte_count) {
    return Guard([&]() -> fvr_result {
        if (encoder == nullptr || bytes == nullptr || byte_count == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "video_encoder_sequence_header: null argument");
        }
        const std::vector<std::uint8_t> &header = encoder->encoder->SequenceHeader();
        *bytes = header.data();
        *byte_count = header.size();
        return Ok();
    });
}

FVR_API fvr_result fvr_video_encoder_encode(fvr_video_encoder encoder, fvr_target target) {
    return Guard([&]() -> fvr_result {
        if (encoder == nullptr || target == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "video_encoder_encode: null argument");
        }
        if (target->context != encoder->context || target->shared || target->timeline) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "video_encoder_encode: not a plain target of the context");
        }
        fvk::Image &image = target->Image();
        // (a host's image goes back to the layout its frames leave it in)
        const VkImageLayout after = target->host ? target->layoutAfter : image.Layout();
        encoder->encoder->Encode(image, after);
        return Ok();
    });
}

FVR_API fvr_result fvr_video_encoder_finish(fvr_video_encoder encoder) {
    return Guard([&]() -> fvr_result {
        if (encoder == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "video_encoder_finish: null argument");
        encoder->encoder->Finish();
        return Ok();
    });
}

FVR_API fvr_result fvr_video_encoder_next(fvr_video_encoder encoder, fvr_video_packet *packet) {
    return Guard([&]() -> fvr_result {
        if (encoder == nullptr || packet == nullptr || packet->size < sizeof(fvr_video_packet)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "video_encoder_next: null argument or unsized packet");
        }
        if (encoder->next >= encoder->ready.size()) {
            encoder->ready = encoder->encoder->Take();
            encoder->next = 0u;
            if (encoder->ready.empty()) return FVR_ERROR_NOT_READY;
        }
        encoder->current = std::move(encoder->ready[encoder->next++]);
        packet->bytes = encoder->current.bytes.data();
        packet->byte_count = encoder->current.bytes.size();
        packet->key = encoder->current.key ? 1u : 0u;
        packet->frame = encoder->current.frame;
        return Ok();
    });
}
