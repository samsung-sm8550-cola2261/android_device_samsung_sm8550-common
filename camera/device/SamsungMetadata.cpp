// SPDX-License-Identifier: Apache-2.0

#include "SamsungMetadata.h"
#include "SamsungUtils.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include <cutils/properties.h>
#include <system/camera_metadata.h>
#include <system/graphics.h>

namespace android::hardware::camera::device::implementation {
namespace {

using common::helper::CameraMetadata;

constexpr int32_t kVideoFps = 60;
constexpr int64_t kVideoFrameDuration = 1000000000LL / kVideoFps;
constexpr size_t kVideoConfigSize = 6;
constexpr size_t kStreamConfigSize = 4;
constexpr size_t kSensorModeSize = 3;
constexpr size_t kSensorModeHeaderSize = 2;

struct Size {
    int32_t width;
    int32_t height;
};

// Companion preview sizes for FHD60 recording. availablePreviewStreamConfigurations
// also lists high-res sizes, so we cannot promote the whole preview table blindly.
constexpr Size kCompanionPreviewSizes[] = {
        {1440, 1080},
        {1280, 720},
};

bool isCompanionPreviewSize(Size size) {
    for (const auto& candidate : kCompanionPreviewSizes) {
        if (candidate.width == size.width && candidate.height == size.height) {
            return true;
        }
    }
    return false;
}

bool readEntry(const camera_metadata_t* metadata, uint32_t tag, uint8_t type, size_t stride,
               camera_metadata_ro_entry_t* entry) {
    return find_camera_metadata_ro_entry(metadata, tag, entry) == 0 && entry->type == type &&
           entry->count != 0 && entry->count % stride == 0;
}

bool contains(const camera_metadata_ro_entry_t& entry, int32_t value) {
    return std::find(entry.data.i32, entry.data.i32 + entry.count, value) !=
           entry.data.i32 + entry.count;
}

bool supportsSensorMode(const camera_metadata_ro_entry_t& modes, Size size) {
    for (size_t i = kSensorModeHeaderSize; i < modes.count; i += kSensorModeSize) {
        const auto* mode = modes.data.i32 + i;
        if (mode[0] >= size.width && mode[1] >= size.height && mode[2] == kVideoFps) {
            return true;
        }
    }
    return false;
}

bool hasPrivateOutput(const camera_metadata_ro_entry_t& streams, Size size) {
    for (size_t i = 0; i < streams.count; i += kStreamConfigSize) {
        const auto* stream = streams.data.i32 + i;
        if (stream[0] == HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED &&
            stream[1] == size.width && stream[2] == size.height &&
            stream[3] == ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT) {
            return true;
        }
    }
    return false;
}

bool hasFixedVideoFps(const camera_metadata_ro_entry_t& video, Size size) {
    for (size_t i = 0; i < video.count; i += kVideoConfigSize) {
        const auto* config = video.data.i32 + i;
        if (config[0] == size.width && config[1] == size.height &&
            config[2] == kVideoFps && config[3] == kVideoFps) {
            return true;
        }
    }
    return false;
}

bool hasFpsRange(const std::vector<int32_t>& ranges, int32_t lower, int32_t upper) {
    for (size_t i = 0; i < ranges.size(); i += 2) {
        if (ranges[i] == lower && ranges[i + 1] == upper) {
            return true;
        }
    }
    return false;
}

bool collectVideoMetadata(const camera_metadata_t* metadata, std::vector<int32_t>* ranges,
                          std::vector<int64_t>* durations) {
    camera_metadata_ro_entry_t capabilities{}, requestKeys{}, sessionKeys{}, fps{}, streams{},
            minDurations{}, video{}, modes{}, preview{};
    // Requiring Qualcomm's SensorModeTable safely no-ops on Exynos/non-QCOM devices.
    if (!readEntry(metadata, ANDROID_REQUEST_AVAILABLE_CAPABILITIES, TYPE_BYTE, 1, &capabilities) ||
        std::find(capabilities.data.u8, capabilities.data.u8 + capabilities.count,
                  ANDROID_REQUEST_AVAILABLE_CAPABILITIES_BACKWARD_COMPATIBLE) ==
                capabilities.data.u8 + capabilities.count ||
        !readEntry(metadata, ANDROID_REQUEST_AVAILABLE_REQUEST_KEYS, TYPE_INT32, 1, &requestKeys) ||
        !contains(requestKeys, ANDROID_CONTROL_AE_TARGET_FPS_RANGE) ||
        !readEntry(metadata, ANDROID_REQUEST_AVAILABLE_SESSION_KEYS, TYPE_INT32, 1, &sessionKeys) ||
        !contains(sessionKeys, ANDROID_CONTROL_AE_TARGET_FPS_RANGE) ||
        !readEntry(metadata, ANDROID_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, TYPE_INT32, 2, &fps) ||
        !readEntry(metadata, ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, TYPE_INT32,
                   kStreamConfigSize, &streams) ||
        !readEntry(metadata, ANDROID_SCALER_AVAILABLE_MIN_FRAME_DURATIONS, TYPE_INT64,
                   kStreamConfigSize, &minDurations) ||
        !findVendorInt32Entry(metadata, "samsung.android.scaler", "availableVideoConfigurations",
                              &video) || video.count == 0 || video.count % kVideoConfigSize != 0 ||
        !findVendorInt32Entry(metadata, "org.quic.camera2.sensormode.info", "SensorModeTable",
                              &modes) || modes.count < kSensorModeHeaderSize ||
        modes.data.i32[0] <= 0 ||
        modes.data.i32[1] != static_cast<int32_t>(kSensorModeSize) ||
        (modes.count - kSensorModeHeaderSize) % kSensorModeSize != 0 ||
        static_cast<size_t>(modes.data.i32[0]) !=
                (modes.count - kSensorModeHeaderSize) / kSensorModeSize) {
        return false;
    }

    const bool hasPreviewTable =
            findVendorInt32Entry(metadata, "samsung.android.scaler",
                                 "availablePreviewStreamConfigurations", &preview) &&
            preview.count % kStreamConfigSize == 0;

    // Only promote normal PRIVATE video outputs. The shared Samsung video table
    // alone is not sufficient evidence for an individual camera's capabilities.
    const Size fullHd{1920, 1080};
    const bool hasFullHd60 = hasFixedVideoFps(video, fullHd) &&
            hasPrivateOutput(streams, fullHd) && supportsSensorMode(modes, fullHd);
    bool hasVideoOutput = false;
    bool hasVariableRange = false;
    durations->assign(minDurations.data.i64, minDurations.data.i64 + minDurations.count);
    for (size_t i = 0; i < durations->size(); i += kStreamConfigSize) {
        auto* duration = durations->data() + i;
        if (duration[0] != HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED ||
            duration[1] <= 0 || duration[1] > INT32_MAX ||
            duration[2] <= 0 || duration[2] > INT32_MAX || duration[3] <= 0) {
            continue;
        }
        const Size size{static_cast<int32_t>(duration[1]), static_cast<int32_t>(duration[2])};
        if (!hasPrivateOutput(streams, size) || !supportsSensorMode(modes, size)) {
            continue;
        }
        if (hasFixedVideoFps(video, size)) {
            hasVideoOutput = true;
            for (size_t j = 0; j < video.count; j += kVideoConfigSize) {
                const auto* config = video.data.i32 + j;
                if (config[0] == size.width && config[1] == size.height &&
                    config[2] == 15 && config[3] == kVideoFps) {
                    hasVariableRange = true;
                }
            }
        } else {
            if (!hasFullHd60 || !hasPreviewTable || !hasPrivateOutput(preview, size) ||
                !isCompanionPreviewSize(size)) {
                continue;
            }
        }
        duration[3] = std::min(duration[3], kVideoFrameDuration);
    }
    if (!hasVideoOutput) {
        return false;
    }

    ranges->assign(fps.data.i32, fps.data.i32 + fps.count);
    if (hasVariableRange && !hasFpsRange(*ranges, 15, kVideoFps)) {
        ranges->insert(ranges->end(), {15, kVideoFps});
    }
    if (!hasFpsRange(*ranges, kVideoFps, kVideoFps)) {
        ranges->insert(ranges->end(), {kVideoFps, kVideoFps});
    }
    return true;
}

void translateVideoCharacteristics(CameraMetadata& metadata) {
    std::vector<int32_t> ranges;
    std::vector<int64_t> durations;
    const camera_metadata_t* buffer = metadata.getAndLock();
    const bool valid = buffer && collectVideoMetadata(buffer, &ranges, &durations);
    metadata.unlock(buffer);
    if (!valid) {
        return;
    }

    CameraMetadata updated(metadata);
    if (!updated.isEmpty() &&
        updated.update(ANDROID_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, ranges.data(),
                       ranges.size()) == OK &&
        updated.update(ANDROID_SCALER_AVAILABLE_MIN_FRAME_DURATIONS, durations.data(),
                       durations.size()) == OK) {
        metadata.swap(updated);
    }
}

void translateAwbCharacteristics(CameraMetadata& metadata) {
    camera_metadata_ro_entry_t capabilities{}, requestKeys{}, resultKeys{}, modes{}, vendorModes{};
    const camera_metadata_t* buffer = metadata.getAndLock();
    std::vector<uint8_t> available;
    if (buffer &&
        readEntry(buffer, ANDROID_REQUEST_AVAILABLE_CAPABILITIES, TYPE_BYTE, 1, &capabilities) &&
        std::find(capabilities.data.u8, capabilities.data.u8 + capabilities.count,
                  ANDROID_REQUEST_AVAILABLE_CAPABILITIES_BACKWARD_COMPATIBLE) !=
                capabilities.data.u8 + capabilities.count &&
        readEntry(buffer, ANDROID_REQUEST_AVAILABLE_REQUEST_KEYS, TYPE_INT32, 1, &requestKeys) &&
        contains(requestKeys, ANDROID_CONTROL_AWB_MODE) &&
        readEntry(buffer, ANDROID_REQUEST_AVAILABLE_RESULT_KEYS, TYPE_INT32, 1, &resultKeys) &&
        contains(resultKeys, ANDROID_CONTROL_AWB_MODE) &&
        readEntry(buffer, ANDROID_CONTROL_AWB_AVAILABLE_MODES, TYPE_BYTE, 1, &modes) &&
        findVendorInt32Entry(buffer, "samsung.android.control", "awbAvailableModes",
                             &vendorModes)) {
        available.assign(modes.data.u8, modes.data.u8 + modes.count);
        // Only standard presets, never Samsung's private white balance modes.
        constexpr uint8_t presets[] = {ANDROID_CONTROL_AWB_MODE_INCANDESCENT,
                                       ANDROID_CONTROL_AWB_MODE_FLUORESCENT,
                                       ANDROID_CONTROL_AWB_MODE_WARM_FLUORESCENT,
                                       ANDROID_CONTROL_AWB_MODE_DAYLIGHT,
                                       ANDROID_CONTROL_AWB_MODE_CLOUDY_DAYLIGHT,
                                       ANDROID_CONTROL_AWB_MODE_TWILIGHT,
                                       ANDROID_CONTROL_AWB_MODE_SHADE};
        for (const uint8_t mode : presets) {
            if (contains(vendorModes, mode) &&
                std::find(available.begin(), available.end(), mode) == available.end()) {
                available.push_back(mode);
            }
        }
        if (available.size() == modes.count) {
            available.clear();
        }
    }
    metadata.unlock(buffer);
    if (!available.empty()) {
        CameraMetadata updated(metadata);
        if (!updated.isEmpty() &&
            updated.update(ANDROID_CONTROL_AWB_AVAILABLE_MODES, available.data(),
                           available.size()) == OK) {
            metadata.swap(updated);
        }
    }
}

void appendKey(std::vector<int32_t>& keys, int32_t key) {
    if (std::find(keys.begin(), keys.end(), key) == keys.end()) {
        keys.push_back(key);
    }
}

void pruneMissingCharacteristicsKeys(CameraMetadata& metadata) {
    std::vector<int32_t> filteredKeys;
    size_t removedCount = 0;
    {
        const camera_metadata_t* buffer = metadata.getAndLock();
        if (buffer != nullptr) {
            camera_metadata_ro_entry_t charKeys{};
            if (readEntry(buffer, ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS, TYPE_INT32, 1,
                          &charKeys)) {
                filteredKeys.reserve(charKeys.count);
                for (size_t i = 0; i < charKeys.count; ++i) {
                    const int32_t tag = charKeys.data.i32[i];
                    camera_metadata_ro_entry_t entry{};
                    if (find_camera_metadata_ro_entry(buffer, static_cast<uint32_t>(tag), &entry) ==
                        0) {
                        appendKey(filteredKeys, tag);
                    } else {
                        ++removedCount;
                    }
                }
            }
            metadata.unlock(buffer);
        }
    }
    if (removedCount == 0 || filteredKeys.empty()) {
        return;
    }

    CameraMetadata updated(metadata);
    if (!updated.isEmpty() &&
        updated.update(ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS, filteredKeys.data(),
                       filteredKeys.size()) == OK) {
        metadata.swap(updated);
    }
}

void translateRawBitDepthCharacteristics(CameraMetadata& metadata) {
    // Some Samsung sensors emit narrower-bit RAW16 (e.g. 10-bit) than the standard
    // static white/black levels; align both using samsung.android.sensor.info.whiteLevel.
    int32_t vendorWhite = 0;
    int32_t newBlack[4]{};
    {
        const camera_metadata_t* buffer = metadata.getAndLock();
        if (buffer != nullptr) {
            const int32_t resolved = resolveVendorRawWhiteLevel(buffer);
            camera_metadata_ro_entry_t whiteLevel{}, blackLevel{};
            if (resolved > 0 &&
                readEntry(buffer, ANDROID_SENSOR_INFO_WHITE_LEVEL, TYPE_INT32, 1, &whiteLevel) &&
                whiteLevel.count == 1 &&
                readEntry(buffer, ANDROID_SENSOR_BLACK_LEVEL_PATTERN, TYPE_INT32, 4, &blackLevel) &&
                blackLevel.count == 4) {
                const int64_t staticRange = static_cast<int64_t>(whiteLevel.data.i32[0]) + 1;
                const int64_t vendorRange = static_cast<int64_t>(resolved) + 1;
                for (size_t i = 0; i < 4; ++i) {
                    newBlack[i] = static_cast<int32_t>(
                            (static_cast<int64_t>(blackLevel.data.i32[i]) * vendorRange +
                             staticRange / 2) /
                            staticRange);
                }
                vendorWhite = resolved;
            }
            metadata.unlock(buffer);
        }
    }
    if (vendorWhite <= 0) {
        return;
    }

    CameraMetadata updated(metadata);
    if (!updated.isEmpty() &&
        updated.update(ANDROID_SENSOR_INFO_WHITE_LEVEL, &vendorWhite, 1) == OK &&
        updated.update(ANDROID_SENSOR_BLACK_LEVEL_PATTERN, newBlack, 4) == OK) {
        metadata.swap(updated);
    }
}

void clampLensShadingMap(const camera_metadata_t* rawResult, CameraMetadata* overridenResult,
                         bool* resultOverriden) {
    camera_metadata_ro_entry_t lsmEntry{};
    if (find_camera_metadata_ro_entry(rawResult, ANDROID_STATISTICS_LENS_SHADING_MAP, &lsmEntry) !=
                0 ||
        lsmEntry.type != TYPE_FLOAT || lsmEntry.count == 0) {
        return;
    }

    bool needsClamp = false;
    for (size_t i = 0; i < lsmEntry.count; ++i) {
        const float v = lsmEntry.data.f[i];
        if (!std::isfinite(v) || v < 1.0f) {
            needsClamp = true;
            break;
        }
    }
    if (!needsClamp) {
        return;
    }

    if (!*resultOverriden) {
        overridenResult->clear();
        overridenResult->append(rawResult);
        *resultOverriden = true;
    }
    std::vector<float> clamped(lsmEntry.data.f, lsmEntry.data.f + lsmEntry.count);
    for (float& v : clamped) {
        if (!std::isfinite(v) || v < 1.0f) {
            v = 1.0f;
        }
    }
    overridenResult->update(ANDROID_STATISTICS_LENS_SHADING_MAP, clamped.data(), clamped.size());
}

constexpr float kDefaultZoomMax = 10.0f;
constexpr float kPeriscopeZoomMax = 20.0f;
constexpr float kHardExtendedZoomMax = 100.0f;

float resolveZoomMax(float defaultMax, float minAllowed) {
    char prop[PROPERTY_VALUE_MAX] = {};
    float target = defaultMax;
    if (property_get("persist.vendor.camera.zoom.max_ratio", prop, nullptr) > 0) {
        char* end = nullptr;
        const float parsed = std::strtof(prop, &end);
        if (end != prop && *end == '\0' && std::isfinite(parsed)) {
            target = parsed;
        }
    }
    return std::clamp(target, minAllowed, kHardExtendedZoomMax);
}

void translateZoomRatioRange(CameraMetadata& metadata) {
    // Vendor HAL clamps logical zoomRatioRange to 10x; keep non-periscope
    // cameras at 10x and widen periscope cameras conservatively to 20x
    // unless overridden by persist.vendor.camera.zoom.max_ratio.
    float minZoom = 0.0f;
    float oldMax = 0.0f;
    float mapRatio = 0.0f;
    bool eligible = false;

    const camera_metadata_t* buffer = metadata.getAndLock();
    if (buffer != nullptr) {
        camera_metadata_ro_entry_t range{}, zoomMap{};
        if (readEntry(buffer, ANDROID_CONTROL_ZOOM_RATIO_RANGE, TYPE_FLOAT, 2, &range) &&
            range.count == 2) {
            minZoom = range.data.f[0];
            oldMax = range.data.f[1];
            if (findVendorEntry(buffer, "samsung.android.scaler", "zoomMapRatio", TYPE_FLOAT,
                                &zoomMap) &&
                zoomMap.count == 1) {
                mapRatio = zoomMap.data.f[0];
            }
            eligible = minZoom > 0.0f && minZoom < 1.0f && oldMax >= 10.0f;
        }
        metadata.unlock(buffer);
    }
    if (!eligible) {
        return;
    }

    const float defaultMax = (mapRatio >= 15.0f) ? kPeriscopeZoomMax : kDefaultZoomMax;
    const float newMax = resolveZoomMax(defaultMax, oldMax);
    if (newMax <= oldMax) {
        return;
    }

    const float updatedRange[2] = {minZoom, newMax};
    CameraMetadata updated(metadata);
    if (!updated.isEmpty() &&
        updated.update(ANDROID_CONTROL_ZOOM_RATIO_RANGE, updatedRange, 2) == OK) {
        metadata.swap(updated);
    }
}

}  // namespace

void translateSamsungCharacteristics(CameraMetadata& metadata) {
    translateVideoCharacteristics(metadata);
    translateAwbCharacteristics(metadata);
    translateRawBitDepthCharacteristics(metadata);
    translateZoomRatioRange(metadata);
    // Keep last so any tags removed earlier are also pruned from the advertised key list.
    pruneMissingCharacteristicsKeys(metadata);
}

int32_t resolveVendorRawWhiteLevel(const camera_metadata_t* characteristics) {
    if (!characteristics) {
        return 0;
    }
    camera_metadata_ro_entry_t whiteLevel{}, vendorWhiteLevel{};
    if (!readEntry(characteristics, ANDROID_SENSOR_INFO_WHITE_LEVEL, TYPE_INT32, 1, &whiteLevel) ||
        whiteLevel.count != 1 ||
        !findVendorInt32Entry(characteristics, "samsung.android.sensor.info", "whiteLevel",
                              &vendorWhiteLevel) ||
        vendorWhiteLevel.count != 1) {
        return 0;
    }
    const int32_t staticWhite = whiteLevel.data.i32[0];
    const int32_t vendorWhite = vendorWhiteLevel.data.i32[0];
    return (vendorWhite > 0 && staticWhite > vendorWhite) ? vendorWhite : 0;
}

void sanitizeSamsungCaptureResult(const camera_metadata_t* rawResult,
                                  CameraMetadata* overridenResult, bool* resultOverriden,
                                  int32_t vendorRawWhiteLevel) {
    if (!rawResult || !overridenResult || !resultOverriden) {
        return;
    }

    clampLensShadingMap(rawResult, overridenResult, resultOverriden);

    if (vendorRawWhiteLevel <= 0) {
        return;
    }

    camera_metadata_ro_entry_t dynWhite{}, dynBlack{};
    if (find_camera_metadata_ro_entry(rawResult, ANDROID_SENSOR_DYNAMIC_WHITE_LEVEL, &dynWhite) ==
                0 &&
        dynWhite.type == TYPE_INT32 && dynWhite.count == 1 &&
        dynWhite.data.i32[0] > vendorRawWhiteLevel &&
        find_camera_metadata_ro_entry(rawResult, ANDROID_SENSOR_DYNAMIC_BLACK_LEVEL, &dynBlack) ==
                0 &&
        dynBlack.type == TYPE_FLOAT && dynBlack.count == 4) {
        const float maxExpectedBlack = static_cast<float>(vendorRawWhiteLevel + 1) / 8.0f;
        bool matchesVendorRange = true;
        for (size_t i = 0; i < 4; ++i) {
            const float b = dynBlack.data.f[i];
            if (!std::isfinite(b) || b >= maxExpectedBlack) {
                matchesVendorRange = false;
                break;
            }
        }
        if (matchesVendorRange) {
            if (!*resultOverriden) {
                overridenResult->clear();
                overridenResult->append(rawResult);
                *resultOverriden = true;
            }
            overridenResult->update(ANDROID_SENSOR_DYNAMIC_WHITE_LEVEL, &vendorRawWhiteLevel, 1);
        }
    }
}

}  // namespace android::hardware::camera::device::implementation
