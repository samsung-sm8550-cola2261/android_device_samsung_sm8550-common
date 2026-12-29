// SPDX-License-Identifier: Apache-2.0

#define LOG_TAG "CamDevSession-params"

#include "SamsungParameters.h"
#include "SamsungUtils.h"

#include <cutils/properties.h>
#include <log/log.h>

#include <cstdint>
#include <string>
#include <string_view>
#ifdef CAMERA_HIGH_FPS_PACKAGE_HINT
#include <vector>
#endif

namespace android::hardware::camera::device::implementation {
namespace {

using ::aidl::android::hardware::camera::device::StreamConfiguration;
#ifdef CAMERA_HIGH_FPS_PACKAGE_HINT
using ::aidl::android::hardware::camera::device::StreamType;

constexpr size_t kVdisStreamConfigSize = 7;

struct StreamSize {
    int32_t width;
    int32_t height;
};
#endif

class SamsungParameters {
  public:
    void add(std::string_view key, std::string_view value);
    void apply(const camera3_device_t* device) const;

  private:
    std::string mParameters;
};

void SamsungParameters::add(std::string_view key, std::string_view value) {
    if (!mParameters.empty()) {
        mParameters += ';';
    }
    mParameters.append(key);
    mParameters += '=';
    mParameters.append(value);
}

void SamsungParameters::apply(const camera3_device_t* device) const {
    if (mParameters.empty()) {
        return;
    }
    if (!device->ops->set_parameter) {
        ALOGE("set_parameter is unavailable");
        return;
    }

    char overrideParameters[PROPERTY_VALUE_MAX] = {};
    const char* parameters = mParameters.c_str();
    if (property_get("debug.vendor.camera.set_parameter", overrideParameters, nullptr) > 0) {
        parameters = overrideParameters;
    }

    ALOGI("%s: Applying parameters: %s", __FUNCTION__, parameters);
    const int ret = device->ops->set_parameter(device, parameters);
    if (ret != 0) {
        ALOGE("set_parameter failed: %d", ret);
    }
}

// Package hints are independent flags. Keep unknown effects named by bit.
enum PackageHint : uint32_t {
    kNoPackageHints = 0,
    kVersionCompatibility = 1u << 1,
    kSsrmHintBit2 = 1u << 2,
    kSsrmHintBit3 = 1u << 3,
    kOisHint = 1u << 5,
    kSsrmHintBit6 = 1u << 6,
};

void addPackageHints(SamsungParameters& parameters, uint32_t hints) {
    if (hints != kNoPackageHints) {
        parameters.add("pkgNameHint", std::to_string(hints));
    }
}

int32_t getRecordingFps(const camera_metadata_t* metadata) {
    camera_metadata_ro_entry_t entry{};
    if (metadata && find_camera_metadata_ro_entry(metadata, ANDROID_CONTROL_AE_TARGET_FPS_RANGE,
                                                  &entry) == 0 &&
        entry.type == TYPE_INT32 && entry.count == 2 && entry.data.i32[0] > 0 &&
        entry.data.i32[1] >= entry.data.i32[0]) {
        return entry.data.i32[1];
    }
    return 30;
}

bool isNormalOperationMode(const StreamConfiguration& config) {
    return static_cast<uint32_t>(config.operationMode) ==
           CAMERA3_STREAM_CONFIGURATION_NORMAL_MODE;
}

bool needsHighFpsPackageHint([[maybe_unused]] bool isLogicalMultiCamera) {
#ifdef CAMERA_HIGH_FPS_PACKAGE_HINT
    return isLogicalMultiCamera;
#else
    return false;
#endif
}

void addVdisParameters(SamsungParameters& parameters, bool enabled, int32_t recordingFps,
                       bool forceRecordingFps) {
    parameters.add("sw-vdis", enabled ? "true" : "false");
    parameters.add("sw-super_vdis", "false");
    if (enabled || forceRecordingFps) {
        parameters.add("recording-fps", std::to_string(recordingFps));
    }
}

#ifdef CAMERA_HIGH_FPS_PACKAGE_HINT
bool supportsUniHalVdis(const camera_metadata_t* characteristics,
                        const std::vector<StreamSize>& vdisStreams) {
    if (!characteristics || vdisStreams.empty()) {
        return true;
    }
    camera_metadata_ro_entry_t entry{};
    if (!findVendorInt32Entry(characteristics, "samsung.android.unihal",
                              "videoAvailableVdisStreamConfigurations", &entry)) {
        return true;
    }
    if (entry.count % kVdisStreamConfigSize != 0) {
        return false;
    }

    for (const auto& s : vdisStreams) {
        if (s.width <= 0 || s.height <= 0) {
            return false;
        }
        bool found = false;
        for (size_t i = 0; i < entry.count; i += kVdisStreamConfigSize) {
            if (entry.data.i32[i + 1] == s.width && entry.data.i32[i + 2] == s.height) {
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}
#endif

}  // namespace

bool validateSamsungStreamConfiguration([[maybe_unused]] const StreamConfiguration& config,
                                       [[maybe_unused]] const camera_metadata_t* sessionParams,
                                       [[maybe_unused]] common::helper::CameraMetadata& characteristics,
                                       [[maybe_unused]] bool isLogicalMultiCamera) {
#ifndef CAMERA_HIGH_FPS_PACKAGE_HINT
    return true;
#else
    // Bypassing UniHAL on >30 FPS logical HDR selects a 10-bit 60fps sensor mode
    // with mismatched RDI output and aborts CSL; only allow when UniHAL VDIS will
    // intercept all preview/record streams.
    if (!isLogicalMultiCamera || !isNormalOperationMode(config) ||
        getRecordingFps(sessionParams) <= 30) {
        return true;
    }

    bool hasHdrOutput = false;
    std::vector<StreamSize> vdisStreams;
    for (const auto& stream : config.streams) {
        if (stream.streamType != StreamType::OUTPUT) {
            continue;
        }
        if (isTenBitHdrProfile(static_cast<int64_t>(stream.dynamicRangeProfile))) {
            hasHdrOutput = true;
        }
        const int format = static_cast<int>(stream.format);
        if (static_cast<int64_t>(stream.useCase) !=
                    ANDROID_SCALER_AVAILABLE_STREAM_USE_CASES_STILL_CAPTURE &&
            (format == HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED ||
             format == HAL_PIXEL_FORMAT_YCbCr_420_888)) {
            vdisStreams.push_back({stream.width, stream.height});
        }
    }
    if (!hasHdrOutput) {
        return true;
    }

    if (!isVideoStabilizationEnabled(sessionParams)) {
        ALOGW("%s: Rejecting unstabilized high-FPS HDR stream configuration", __FUNCTION__);
        return false;
    }

    const camera_metadata_t* charBuffer = characteristics.getAndLock();
    const bool vdisSupported = supportsUniHalVdis(charBuffer, vdisStreams);
    characteristics.unlock(charBuffer);
    if (!vdisSupported) {
        ALOGW("%s: Rejecting high-FPS HDR stream configuration unsupported by UniHAL VDIS",
              __FUNCTION__);
        return false;
    }
    return true;
#endif
}

void configureSamsungParameters(const camera3_device_t* device, const StreamConfiguration& config,
                               const camera_metadata_t* metadata, bool isLogicalMultiCamera) {
    const int32_t recordingFps = getRecordingFps(metadata);
    const bool needsHint =
            isNormalOperationMode(config) && needsHighFpsPackageHint(isLogicalMultiCamera);
    uint32_t hints = kNoPackageHints;
    if (needsHint && recordingFps > 30 && recordingFps <= 60) {
        hints |= kSsrmHintBit6;
    }

    SamsungParameters parameters;
    // Select Samsung's 3rd-party camera pipeline.
    parameters.add("samsungcamera", "false");
    addVdisParameters(parameters, isVideoStabilizationEnabled(metadata), recordingFps, needsHint);
    addPackageHints(parameters, hints);
    parameters.apply(device);
}

}  // namespace android::hardware::camera::device::implementation
