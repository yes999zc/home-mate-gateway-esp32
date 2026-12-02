// SPDX-License-Identifier: Apache-2.0
// Strict PNG and Baseline JPEG (SOF0) header validator for DisplayImage screen-cast.
// Prevents <24 B lodepng over-reads, PNG/JPEG decompression bombs (>480x320),
// oversized allocations (>512 KiB), and unsupported Progressive JPEG (SOF2).

#ifndef HM_PROTOCOL_IMAGE_VALIDATOR_H_
#define HM_PROTOCOL_IMAGE_VALIDATOR_H_

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace hm {

static constexpr size_t kDisplayImageMinBytes = 24;
static constexpr size_t kDisplayImageMaxBytes = 512 * 1024;
static constexpr uint32_t kDisplayImageMaxWidth = 480;
static constexpr uint32_t kDisplayImageMaxHeight = 320;

enum class ImageFormat : uint8_t {
    kUnknown = 0,
    kPng = 1,
    kJpegBaseline = 2,
};

struct ValidatedImage {
    bool ok = false;
    ImageFormat format = ImageFormat::kUnknown;
    uint32_t width = 0;
    uint32_t height = 0;
    const char* error = nullptr;
};

inline uint32_t ReadBe32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

inline uint16_t ReadBe16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

inline ValidatedImage ValidateDisplayImage(const uint8_t* data, size_t len,
                                           uint32_t max_w = kDisplayImageMaxWidth,
                                           uint32_t max_h = kDisplayImageMaxHeight) {
    ValidatedImage res;
    if (data == nullptr || len < kDisplayImageMinBytes) {
        res.error = "payload smaller than 24 bytes";
        return res;
    }
    if (len > kDisplayImageMaxBytes) {
        res.error = "payload exceeds 512 KiB limit";
        return res;
    }

    // PNG signature + IHDR chunk (length 13, type "IHDR", big-endian W/H at bytes 16..24)
    static constexpr uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (std::memcmp(data, kPngSig, 8) == 0) {
        const uint32_t ihdr_len = ReadBe32(data + 8);
        if (ihdr_len != 13 || std::memcmp(data + 12, "IHDR", 4) != 0) {
            res.error = "invalid PNG IHDR header";
            return res;
        }
        const uint32_t w = ReadBe32(data + 16);
        const uint32_t h = ReadBe32(data + 20);
        if (w == 0 || h == 0 || w > max_w || h > max_h) {
            res.error = "PNG dimensions exceed allowed bounds";
            return res;
        }
        res.ok = true;
        res.format = ImageFormat::kPng;
        res.width = w;
        res.height = h;
        return res;
    }

    // JPEG: SOI (FF D8) + marker walk until SOF0 (0xC0). Explicitly reject SOF2 (0xC2).
    if (data[0] == 0xFF && data[1] == 0xD8) {
        size_t i = 2;
        while (i + 1 < len) {
            if (data[i] != 0xFF) {
                res.error = "malformed JPEG marker stream";
                return res;
            }
            while (i < len && data[i] == 0xFF) {
                ++i;
            }
            if (i >= len) {
                break;
            }
            const uint8_t marker = data[i++];
            if (marker == 0x00) {
                res.error = "unexpected stuffed byte 0xFF 0x00 before SOS";
                return res;
            }
            if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) {
                continue;
            }
            if (marker == 0xD9 || marker == 0xDA) {
                break;
            }
            if (i + 2 > len) {
                res.error = "truncated JPEG marker length";
                return res;
            }
            const size_t seg_len = ReadBe16(data + i);
            if (seg_len < 2 || i + seg_len > len) {
                res.error = "invalid or truncated JPEG segment";
                return res;
            }
            if (marker == 0xC2) {
                res.error = "progressive JPEG (SOF2) unsupported";
                return res;
            }
            if (marker == 0xC1 || marker == 0xC3 ||
                (marker >= 0xC5 && marker <= 0xC7) ||
                (marker >= 0xC9 && marker <= 0xCB) ||
                (marker >= 0xCD && marker <= 0xCF)) {
                res.error = "non-baseline JPEG SOF unsupported";
                return res;
            }
            if (marker == 0xC0) {
                if (seg_len < 7) {
                    res.error = "truncated JPEG SOF0 header";
                    return res;
                }
                const uint32_t h = ReadBe16(data + i + 3);
                const uint32_t w = ReadBe16(data + i + 5);
                if (w == 0 || h == 0 || w > max_w || h > max_h) {
                    res.error = "JPEG dimensions exceed allowed bounds";
                    return res;
                }
                res.ok = true;
                res.format = ImageFormat::kJpegBaseline;
                res.width = w;
                res.height = h;
                return res;
            }
            i += seg_len;
        }
        res.error = "JPEG missing baseline SOF0 header";
        return res;
    }

    res.error = "unsupported image format";
    return res;
}

}  // namespace hm

#endif  // HM_PROTOCOL_IMAGE_VALIDATOR_H_
