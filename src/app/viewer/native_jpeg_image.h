#pragma once

#include "format/materials/tga_image.h"

#include <csetjmp>
#include <cstdio>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

extern "C" {
#include <jpeglib.h>
}

namespace foreverviewer {
namespace native_jpeg_detail {

struct Error {
    jpeg_error_mgr manager{};
    std::jmp_buf jump;
};

struct Decoder {
    jpeg_decompress_struct jpeg{};
    Error error;
    TgaFormat::RgbaImage image;
    std::vector<JSAMPLE> row;
    ~Decoder() {
        if (jpeg.mem != nullptr) jpeg_destroy_decompress(&jpeg);
    }
};

inline void Fail(j_common_ptr jpeg) {
    std::longjmp(reinterpret_cast<Error *>(jpeg->err)->jump, 1);
}

inline void Message(j_common_ptr) {}

} // namespace native_jpeg_detail

// Native D3DX9_30 JPEG import uses IJG v6b, ISLOW on its MMX-capable
// path, fancy upsampling and block smoothing (004d027e / 005b1940).
// FileImgImport (00985f30) then mirrors the decoded image vertically.
inline std::optional<TgaFormat::RgbaImage> DecodeNativeJpeg(
        const std::uint8_t *bytes, std::size_t size) {
    if (bytes == nullptr || size < 2u || bytes[0] != 0xffu || bytes[1] != 0xd8u ||
        size > std::numeric_limits<unsigned long>::max()) return std::nullopt;
    // Decoder state lives on the heap so a libjpeg error cannot invalidate
    // modified automatic objects or skip their C++ destructors via longjmp.
    auto decoder = std::make_unique<native_jpeg_detail::Decoder>();
    auto &jpeg = decoder->jpeg;
    jpeg.err = jpeg_std_error(&decoder->error.manager);
    decoder->error.manager.error_exit = native_jpeg_detail::Fail;
    decoder->error.manager.output_message = native_jpeg_detail::Message;
    if (setjmp(decoder->error.jump)) return std::nullopt;
    jpeg_create_decompress(&jpeg);
    jpeg_mem_src(&jpeg, bytes, static_cast<unsigned long>(size));
    if (jpeg_read_header(&jpeg, TRUE) != JPEG_HEADER_OK ||
        (jpeg.num_components != 1 && jpeg.num_components != 3) ||
        jpeg.image_width == 0u || jpeg.image_height == 0u ||
        jpeg.image_width > std::numeric_limits<std::uint16_t>::max() ||
        jpeg.image_height > std::numeric_limits<std::uint16_t>::max() ||
        static_cast<std::uint64_t>(jpeg.image_width) * jpeg.image_height >
                decoder->image.pixels.max_size() / 4u) return std::nullopt;
    jpeg.out_color_space = JCS_RGB;
    jpeg.dct_method = JDCT_ISLOW;
    jpeg.do_fancy_upsampling = TRUE;
    jpeg.do_block_smoothing = TRUE;
    if (!jpeg_start_decompress(&jpeg) || jpeg.output_components != 3) return std::nullopt;
    decoder->image.width = static_cast<std::uint16_t>(jpeg.output_width);
    decoder->image.height = static_cast<std::uint16_t>(jpeg.output_height);
    decoder->image.pixels.resize(static_cast<std::size_t>(jpeg.output_width) * jpeg.output_height * 4u);
    decoder->row.resize(static_cast<std::size_t>(jpeg.output_width) * 3u);
    while (jpeg.output_scanline < jpeg.output_height) {
        const auto y = jpeg.output_height - jpeg.output_scanline - 1u;
        JSAMPROW row = decoder->row.data();
        if (jpeg_read_scanlines(&jpeg, &row, 1u) != 1u) return std::nullopt;
        auto *destination = decoder->image.pixels.data() + static_cast<std::size_t>(y) * jpeg.output_width * 4u;
        for (unsigned x = 0; x < jpeg.output_width; ++x) {
            destination[4u * x] = row[3u * x];
            destination[4u * x + 1u] = row[3u * x + 1u];
            destination[4u * x + 2u] = row[3u * x + 2u];
            destination[4u * x + 3u] = 255u;
        }
    }
    if (!jpeg_finish_decompress(&jpeg)) return std::nullopt;
    return std::move(decoder->image);
}

} // namespace foreverviewer
