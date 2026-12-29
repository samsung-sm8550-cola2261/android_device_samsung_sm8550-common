// SPDX-License-Identifier: Apache-2.0

#include "QcomCompat.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace android::hardware::camera::device::implementation {
namespace {

constexpr size_t kStreamConfigSize = 4;

constexpr uint32_t kErasedTags[] = {
        ANDROID_LOGICAL_MULTI_CAMERA_PHYSICAL_IDS,
        ANDROID_LOGICAL_MULTI_CAMERA_SENSOR_SYNC_TYPE,
        ANDROID_REQUEST_AVAILABLE_PHYSICAL_CAMERA_REQUEST_KEYS,
        ANDROID_SCALER_AVAILABLE_INPUT_OUTPUT_FORMATS_MAP,
};

bool readEntry(const camera_metadata_t* metadata, uint32_t tag, uint8_t type, size_t stride,
               camera_metadata_ro_entry_t* entry) {
    return find_camera_metadata_ro_entry(metadata, tag, entry) == 0 && entry->type == type &&
           entry->count != 0 && entry->count % stride == 0;
}

bool isErasedTag(int32_t tag) {
    return std::find(std::begin(kErasedTags), std::end(kErasedTags), static_cast<uint32_t>(tag)) !=
           std::end(kErasedTags);
}

}  // namespace

void stripLogicalMultiCameraCharacteristics(common::helper::CameraMetadata& metadata) {
    // Samsung's logical camera handles lens switching internally; non-Samsung
    // multi-cam clients fail on hidden physical IDs and CameraX ZSL reprocessing
    // deadlocks MultiCameraSATNoGPU on sub-1x zoom.
    std::vector<uint8_t> filteredCaps;
    std::vector<int32_t> filteredResKeys;
    std::vector<int32_t> filteredCharKeys;
    std::vector<int32_t> filteredStreamConfigs;
    bool removedLogicalCap = false;
    bool removedActivePhysResKey = false;
    bool removedErasedCharKey = false;
    bool removedInputStreamConfig = false;

    {
        const camera_metadata_t* buffer = metadata.getAndLock();
        if (buffer != nullptr) {
            camera_metadata_ro_entry_t entry{};
            if (readEntry(buffer, ANDROID_REQUEST_AVAILABLE_CAPABILITIES, TYPE_BYTE, 1, &entry)) {
                filteredCaps.reserve(entry.count);
                for (size_t i = 0; i < entry.count; ++i) {
                    const uint8_t cap = entry.data.u8[i];
                    if (cap == ANDROID_REQUEST_AVAILABLE_CAPABILITIES_LOGICAL_MULTI_CAMERA) {
                        removedLogicalCap = true;
                        continue;
                    }
                    if (cap == ANDROID_REQUEST_AVAILABLE_CAPABILITIES_PRIVATE_REPROCESSING ||
                        cap == ANDROID_REQUEST_AVAILABLE_CAPABILITIES_YUV_REPROCESSING) {
                        continue;
                    }
                    filteredCaps.push_back(cap);
                }
            }
            if (readEntry(buffer, ANDROID_REQUEST_AVAILABLE_RESULT_KEYS, TYPE_INT32, 1, &entry)) {
                filteredResKeys.reserve(entry.count);
                for (size_t i = 0; i < entry.count; ++i) {
                    if (entry.data.i32[i] == ANDROID_LOGICAL_MULTI_CAMERA_ACTIVE_PHYSICAL_ID) {
                        removedActivePhysResKey = true;
                        continue;
                    }
                    filteredResKeys.push_back(entry.data.i32[i]);
                }
            }
            if (readEntry(buffer, ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS, TYPE_INT32, 1,
                          &entry)) {
                filteredCharKeys.reserve(entry.count);
                for (size_t i = 0; i < entry.count; ++i) {
                    if (isErasedTag(entry.data.i32[i])) {
                        removedErasedCharKey = true;
                        continue;
                    }
                    filteredCharKeys.push_back(entry.data.i32[i]);
                }
            }
            if (readEntry(buffer, ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, TYPE_INT32,
                          kStreamConfigSize, &entry)) {
                filteredStreamConfigs.reserve(entry.count);
                for (size_t i = 0; i < entry.count; i += kStreamConfigSize) {
                    if (entry.data.i32[i + 3] ==
                        ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_INPUT) {
                        removedInputStreamConfig = true;
                        continue;
                    }
                    filteredStreamConfigs.insert(filteredStreamConfigs.end(), entry.data.i32 + i,
                                                 entry.data.i32 + i + kStreamConfigSize);
                }
            }
            metadata.unlock(buffer);
        }
    }

    if (!removedLogicalCap) {
        return;
    }

    common::helper::CameraMetadata updated(metadata);
    if (updated.isEmpty()) {
        return;
    }
    bool ok = updated.update(ANDROID_REQUEST_AVAILABLE_CAPABILITIES, filteredCaps.data(),
                             filteredCaps.size()) == OK;
    if (ok && removedActivePhysResKey) {
        ok = updated.update(ANDROID_REQUEST_AVAILABLE_RESULT_KEYS, filteredResKeys.data(),
                            filteredResKeys.size()) == OK;
    }
    if (ok && removedErasedCharKey && !filteredCharKeys.empty()) {
        ok = updated.update(ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS, filteredCharKeys.data(),
                            filteredCharKeys.size()) == OK;
    }
    if (ok && removedInputStreamConfig && !filteredStreamConfigs.empty()) {
        ok = updated.update(ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS,
                            filteredStreamConfigs.data(), filteredStreamConfigs.size()) == OK;
    }
    if (ok && updated.exists(ANDROID_REQUEST_MAX_NUM_INPUT_STREAMS)) {
        constexpr int32_t kZeroInputStreams = 0;
        ok = updated.update(ANDROID_REQUEST_MAX_NUM_INPUT_STREAMS, &kZeroInputStreams, 1) == OK;
    }
    for (uint32_t tag : kErasedTags) {
        if (ok && updated.exists(tag)) {
            ok = updated.erase(tag) == OK;
        }
    }
    if (ok) {
        metadata.swap(updated);
    }
}

void stripActivePhysicalId(const camera_metadata_t* rawResult,
                           common::helper::CameraMetadata* overridenResult,
                           bool* resultOverriden) {
    if (!rawResult || !overridenResult || !resultOverriden) {
        return;
    }
    camera_metadata_ro_entry_t activePhysEntry{};
    if (find_camera_metadata_ro_entry(rawResult, ANDROID_LOGICAL_MULTI_CAMERA_ACTIVE_PHYSICAL_ID,
                                      &activePhysEntry) != 0) {
        return;
    }
    if (!*resultOverriden) {
        overridenResult->clear();
        overridenResult->append(rawResult);
        *resultOverriden = true;
    }
    overridenResult->erase(ANDROID_LOGICAL_MULTI_CAMERA_ACTIVE_PHYSICAL_ID);
}

}  // namespace android::hardware::camera::device::implementation
