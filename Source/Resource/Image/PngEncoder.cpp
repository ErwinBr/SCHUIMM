#include "Resource/Image/ImageEncoder.h"

#include "Core/Common/StringBuilder.h"

#include <png.h>

namespace schuimm {

// libpng's simplified API (png_image_write_to_memory): 8-bit RGBA, sRGB, straight alpha, exactly
// the Image format. Two passes: the size, then the bytes.
Result<std::vector<std::byte>> encodePng(const Image& image)
{
    if (image.isEmpty() || image.format() != PixelFormat::RGBA8) {
        return makeError(ErrorCode::InvalidArgument, "encodePng: an empty image or an unsupported format");
    }
    png_image png{};
    png.version = PNG_IMAGE_VERSION;
    png.width = static_cast<png_uint_32>(image.width());
    png.height = static_cast<png_uint_32>(image.height());
    png.format = PNG_FORMAT_RGBA;
    // The row stride is in bytes for 8-bit components.
    const auto stride = static_cast<png_int_32>(image.rowStride());
    png_alloc_size_t size = 0;
    if (png_image_write_to_memory(&png, nullptr, &size, 0, image.pixels().data(), stride, nullptr) == 0) {
        const std::string message = png.message;
        png_image_free(&png);
        return makeError(ErrorCode::IoFailure, concat("encodePng: ", message));
    }
    std::vector<std::byte> out(size);
    if (png_image_write_to_memory(&png, out.data(), &size, 0, image.pixels().data(), stride, nullptr) == 0) {
        const std::string message = png.message;
        png_image_free(&png);
        return makeError(ErrorCode::IoFailure, concat("encodePng: ", message));
    }
    out.resize(size);
    return out;
}

} // namespace schuimm
