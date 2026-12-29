// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>

#include <system/camera_metadata.h>

namespace android::hardware::camera::device::implementation {

inline bool isVideoStabilizationEnabled(const camera_metadata_t* metadata) {
    camera_metadata_ro_entry_t entry{};
    if (!metadata || find_camera_metadata_ro_entry(metadata, ANDROID_CONTROL_VIDEO_STABILIZATION_MODE,
                                                   &entry) != 0 ||
        entry.type != TYPE_BYTE || entry.count != 1) {
        return false;
    }

    return entry.data.u8[0] == ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_ON ||
           entry.data.u8[0] == ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_PREVIEW_STABILIZATION;
}

inline bool isTenBitHdrProfile(int64_t profile) {
    switch (profile) {
        case ANDROID_REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES_MAP_HLG10:
        case ANDROID_REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES_MAP_HDR10:
        case ANDROID_REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES_MAP_HDR10_PLUS:
            return true;
        default:
            return false;
    }
}

}  // namespace android::hardware::camera::device::implementation
