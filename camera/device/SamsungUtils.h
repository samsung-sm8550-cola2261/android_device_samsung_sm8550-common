// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>
#include <cstring>

#include <system/camera_metadata.h>

namespace android::hardware::camera::device::implementation {

inline bool findVendorEntry(const camera_metadata_t* metadata, const char* section,
                            const char* name, uint8_t type,
                            camera_metadata_ro_entry_t* entry) {
    if (!metadata) {
        return false;
    }
    for (size_t i = 0; i < get_camera_metadata_entry_count(metadata); ++i) {
        camera_metadata_ro_entry_t candidate{};
        if (get_camera_metadata_ro_entry(metadata, i, &candidate) != 0 ||
            candidate.tag < static_cast<uint32_t>(VENDOR_SECTION_START) ||
            candidate.type != type || candidate.count == 0) {
            continue;
        }
        const char* tagSection = get_camera_metadata_section_name(candidate.tag);
        if (!tagSection || std::strcmp(tagSection, section) != 0) {
            continue;
        }
        const char* tagName = get_camera_metadata_tag_name(candidate.tag);
        if (tagName && std::strcmp(tagName, name) == 0) {
            *entry = candidate;
            return true;
        }
    }
    return false;
}

inline bool findVendorInt32Entry(const camera_metadata_t* metadata, const char* section,
                                 const char* name, camera_metadata_ro_entry_t* entry) {
    return findVendorEntry(metadata, section, name, TYPE_INT32, entry);
}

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
