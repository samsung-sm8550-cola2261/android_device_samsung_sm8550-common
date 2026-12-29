// SPDX-License-Identifier: Apache-2.0

#include "QcomCompat.h"

#include <aidl/android/hardware/camera/device/ErrorMsg.h>
#include <aidl/android/hardware/graphics/common/BufferUsage.h>
#include <system/graphics.h>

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

namespace {

using ::aidl::android::hardware::camera::device::BufferStatus;
using ::aidl::android::hardware::camera::device::CaptureResult;
using ::aidl::android::hardware::camera::device::ErrorCode;
using ::aidl::android::hardware::camera::device::ErrorMsg;
using ::aidl::android::hardware::camera::device::NotifyMsg;
using ::aidl::android::hardware::camera::device::StreamBuffer;
using ::aidl::android::hardware::graphics::common::BufferUsage;

// Measured warmup window for MultiCameraSATNoGPU before attaching RAW buffers.
constexpr uint32_t kMcxWarmupFrames = 2;
// Leave <= 1080p YUV analysis streams untouched; mark larger snapshot YUV outputs GPU_TEXTURE.
constexpr uint32_t kMaxPreviewWidth = 1920;
constexpr uint32_t kMaxPreviewHeight = 1080;

}  // namespace

bool isRawFormat(int format) {
    return format == HAL_PIXEL_FORMAT_RAW16 || format == HAL_PIXEL_FORMAT_RAW10 ||
           format == HAL_PIXEL_FORMAT_RAW12 || format == HAL_PIXEL_FORMAT_RAW_OPAQUE;
}

void adjustQcomMcxStreams(std::vector<camera3_stream_t*>& streams, uint32_t operationMode,
                          bool isLogicalMultiCamera) {
    if (!isLogicalMultiCamera || operationMode != CAMERA3_STREAM_CONFIGURATION_NORMAL_MODE) {
        return;
    }

    bool hasRawOutput = false;
    for (const auto* s : streams) {
        if (s->stream_type == CAMERA3_STREAM_OUTPUT && isRawFormat(s->format)) {
            hasRawOutput = true;
            break;
        }
    }
    if (!hasRawOutput) {
        return;
    }

    // CHI UsecaseSelector::IsYUVSnapshotStream classifies non-video/non-preview/non-depth
    // YCbCr_420_888 outputs as snapshot streams and attaches MFNR, which deadlocks
    // MultiCameraSATNoGPU when RAW is co-configured; mark >1080p YUV outputs GPU_TEXTURE.
    constexpr uint64_t kPreviewUsageMask =
            static_cast<uint64_t>(BufferUsage::GPU_TEXTURE) |
            static_cast<uint64_t>(BufferUsage::COMPOSER_OVERLAY);
    constexpr uint64_t kExcludedUsageMask =
            static_cast<uint64_t>(BufferUsage::VIDEO_ENCODER) | kPreviewUsageMask;
    for (auto* s : streams) {
        if (s->stream_type == CAMERA3_STREAM_OUTPUT &&
            s->format == HAL_PIXEL_FORMAT_YCbCr_420_888 &&
            s->data_space != HAL_DATASPACE_DEPTH &&
            (static_cast<uint64_t>(s->usage) & kExcludedUsageMask) == 0 &&
            (s->width > kMaxPreviewWidth || s->height > kMaxPreviewHeight)) {
            s->usage |= static_cast<decltype(s->usage)>(BufferUsage::GPU_TEXTURE);
        }
    }
}

bool shouldWarmupDropQcomMcxRaw(bool isLogicalMultiCamera, uint32_t configuredRequestCount,
                                const std::vector<StreamBuffer>& outputBuffers,
                                const std::map<int, Camera3Stream>& streamMap) {
    // MultiCameraSATNoGPU stalls if RAW is attached on the first 2 requests after
    // configure_streams; drop RAW buffers on those frames when a non-RAW output exists.
    if (!isLogicalMultiCamera || configuredRequestCount >= kMcxWarmupFrames ||
        outputBuffers.size() <= 1) {
        return false;
    }
    for (const auto& buf : outputBuffers) {
        auto it = streamMap.find(buf.streamId);
        if (it != streamMap.end() && !isRawFormat(it->second.format)) {
            return true;
        }
    }
    return false;
}

NotifyMsg makeDroppedRawNotifyMsg(uint32_t frameNumber, int streamId) {
    NotifyMsg msg;
    ErrorMsg errorMsg{};
    errorMsg.frameNumber = static_cast<int32_t>(frameNumber);
    errorMsg.errorStreamId = streamId;
    errorMsg.errorCode = ErrorCode::ERROR_BUFFER;
    msg.set<NotifyMsg::Tag::error>(errorMsg);
    return msg;
}

CaptureResult makeDroppedRawCaptureResult(uint32_t frameNumber, int streamId) {
    CaptureResult dropResult{};
    dropResult.frameNumber = static_cast<int32_t>(frameNumber);
    dropResult.fmqResultSize = 0;
    dropResult.partialResult = 0;
    dropResult.inputBuffer.streamId = -1;
    dropResult.outputBuffers.resize(1);
    dropResult.outputBuffers[0].streamId = streamId;
    dropResult.outputBuffers[0].bufferId = 0;
    dropResult.outputBuffers[0].buffer = makeToAidlIfNotNull(nullptr);
    dropResult.outputBuffers[0].status = BufferStatus::ERROR;
    dropResult.outputBuffers[0].acquireFence = makeToAidlIfNotNull(nullptr);
    dropResult.outputBuffers[0].releaseFence = makeToAidlIfNotNull(nullptr);
    return dropResult;
}

}  // namespace android::hardware::camera::device::implementation
