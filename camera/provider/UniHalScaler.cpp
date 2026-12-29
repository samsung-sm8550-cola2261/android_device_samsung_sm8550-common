// SPDX-License-Identifier: Apache-2.0

#define LOG_TAG "UniHalScaler"

#include <dlfcn.h>
#include <log/log.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace unihal::imgproc {

// ABI used by ResizeWithFlip() in libscaler_sw.unifunc.so (arm64).
// Both planes have the same byte stride; pointers may already include a crop.
struct YuvImageData {
    uint8_t* y;
    uint8_t* uv;
    int32_t width;
    int32_t height;
    int32_t stride;
    int32_t depth;
};

static_assert(sizeof(YuvImageData) == 0x20);
static_assert(offsetof(YuvImageData, width) == 0x10);
static_assert(offsetof(YuvImageData, stride) == 0x18);
static_assert(offsetof(YuvImageData, depth) == 0x1c);

__attribute__((visibility("default")))
void ResizeImage(YuvImageData* src, YuvImageData* dst, int interpolation);

namespace {

constexpr int kDepth16U = 2;
constexpr int kLinear = 1;
constexpr int kArea = 3;
constexpr int kMaxDimension = 16384;
constexpr int kP010Shift = 6;
constexpr char kResizeSymbol[] = "_ZN6unihal7imgproc11ResizeImageEPNS0_12YuvImageDataES2_i";

using ResizeFn = void (*)(YuvImageData*, YuvImageData*, int);

ResizeFn getVendorResize() {
    // A specific handle avoids resolving our own interposed symbol again.
    static const auto resize = [] {
        void* handle = dlopen("libimgproc_sw.unifunc@common.so", RTLD_NOW | RTLD_LOCAL);
        LOG_ALWAYS_FATAL_IF(!handle, "Cannot load stock scaler: %s", dlerror());
        auto fn = reinterpret_cast<ResizeFn>(dlsym(handle, kResizeSymbol));
        LOG_ALWAYS_FATAL_IF(!fn || fn == &ResizeImage, "Cannot resolve stock ResizeImage");
        // Keep the library loaded for the lifetime of the provider.
        return fn;
    }();
    return resize;
}

// The proprietary function is not built with the provider's CFI metadata.
__attribute__((no_sanitize("cfi")))
void vendorResize(YuvImageData* src, YuvImageData* dst, int interpolation) {
    getVendorResize()(src, dst, interpolation);
}

bool validP010(const YuvImageData& image) {
    return image.y && image.uv && image.width > 0 && image.height > 0 &&
           image.width <= kMaxDimension && image.height <= kMaxDimension &&
           !(image.width & 1) && !(image.height & 1) && !(image.stride & 1) &&
           image.stride >= image.width * 2 &&
           !(reinterpret_cast<uintptr_t>(image.y) & 1) &&
           !(reinterpret_cast<uintptr_t>(image.uv) & 1);
}

const uint16_t* row(const uint8_t* plane, int stride, int y) {
    return reinterpret_cast<const uint16_t*>(plane + static_cast<size_t>(stride) * y);
}

uint16_t* row(uint8_t* plane, int stride, int y) {
    return reinterpret_cast<uint16_t*>(plane + static_cast<size_t>(stride) * y);
}

// Average each component independently, preserving the high-aligned P010 bits.
// Specialize the common 2x2 case so the compiler can vectorize it.
template <int Channels>
void scale2x2(const uint8_t* src, int srcStride, uint8_t* dst, int dstStride,
              int width, int height) {
    for (int y = 0; y < height; ++y) {
        const auto* a = row(src, srcStride, 2 * y);
        const auto* b = row(src, srcStride, 2 * y + 1);
        auto* out = row(dst, dstStride, y);
        for (int x = 0; x < width; ++x) {
            for (int c = 0; c < Channels; ++c) {
                const int i = 2 * x * Channels + c;
                const unsigned sum = (a[i] >> kP010Shift) +
                                     (a[i + Channels] >> kP010Shift) +
                                     (b[i] >> kP010Shift) +
                                     (b[i + Channels] >> kP010Shift);
                out[x * Channels + c] = ((sum + 2) / 4) << kP010Shift;
            }
        }
    }
}

template <int Channels>
void scaleBox(const uint8_t* src, int srcStride, uint8_t* dst, int dstStride,
              int width, int height, int scaleX, int scaleY) {
    const uint32_t area = static_cast<uint32_t>(scaleX * scaleY);
    const uint32_t halfArea = area / 2;
    for (int y = 0; y < height; ++y) {
        auto* out = row(dst, dstStride, y);
        for (int x = 0; x < width; ++x) {
            uint32_t sum[Channels] = {};
            for (int dy = 0; dy < scaleY; ++dy) {
                const auto* in = row(src, srcStride, y * scaleY + dy);
                for (int dx = 0; dx < scaleX; ++dx) {
                    const int idx = (x * scaleX + dx) * Channels;
                    for (int c = 0; c < Channels; ++c) {
                        sum[c] += in[idx + c] >> kP010Shift;
                    }
                }
            }
            for (int c = 0; c < Channels; ++c) {
                out[x * Channels + c] =
                        static_cast<uint16_t>(((sum[c] + halfArea) / area) << kP010Shift);
            }
        }
    }
}

}  // namespace

// Stock UniHAL routes integer P010 downscales through its broken area-fast
// stride path; handle them in-place with zero heap allocations.
void ResizeImage(YuvImageData* src, YuvImageData* dst, int interpolation) {
    if (!src || !dst) {
        ALOGE("Missing resize descriptor");
        return;
    }
    if (src->depth != kDepth16U || dst->depth != kDepth16U ||
        (interpolation != kLinear && interpolation != kArea) ||
        dst->width <= 0 || dst->height <= 0 ||
        src->width < dst->width || src->height < dst->height ||
        (src->width % dst->width) != 0 || (src->height % dst->height) != 0) {
        vendorResize(src, dst, interpolation);
        return;
    }
    const int scaleX = src->width / dst->width;
    const int scaleY = src->height / dst->height;
    if (scaleX <= 1 && scaleY <= 1) {
        vendorResize(src, dst, interpolation);
        return;
    }

    // This ABI has no status return; reject invalid descriptors rather than
    // touching unknown memory. The caller owns the plane allocations.
    if (!validP010(*src) || !validP010(*dst) || src->y == dst->y || src->uv == dst->uv) {
        ALOGE("Invalid P010 resize descriptors");
        return;
    }

    static std::atomic<bool> logged{false};
    if (!logged.exchange(true, std::memory_order_relaxed)) {
        ALOGI("Using OSS P010 scaler: %dx%d -> %dx%d (stride %d -> %d)",
              src->width, src->height, dst->width, dst->height, src->stride, dst->stride);
    }

    if (scaleX == 2 && scaleY == 2) {
        scale2x2<1>(src->y, src->stride, dst->y, dst->stride, dst->width, dst->height);
        scale2x2<2>(src->uv, src->stride, dst->uv, dst->stride, dst->width / 2, dst->height / 2);
    } else {
        scaleBox<1>(src->y, src->stride, dst->y, dst->stride, dst->width, dst->height,
                    scaleX, scaleY);
        scaleBox<2>(src->uv, src->stride, dst->uv, dst->stride, dst->width / 2, dst->height / 2,
                    scaleX, scaleY);
    }
}

}  // namespace unihal::imgproc
