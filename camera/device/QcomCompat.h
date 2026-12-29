// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "convert.h"

#include <CameraMetadata.h>
#include <aidl/android/hardware/camera/device/CaptureResult.h>
#include <aidl/android/hardware/camera/device/NotifyMsg.h>
#include <aidl/android/hardware/camera/device/StreamBuffer.h>
#include <hardware/camera3.h>
#include <system/camera_metadata.h>

#include <cstdint>
#include <map>
#include <vector>

namespace android::hardware::camera::device::implementation {

void stripLogicalMultiCameraCharacteristics(common::helper::CameraMetadata& metadata);

void stripActivePhysicalId(const camera_metadata_t* rawResult,
                           common::helper::CameraMetadata* overridenResult,
                           bool* resultOverriden);

bool isRawFormat(int format);

void adjustQcomMcxStreams(std::vector<camera3_stream_t*>& streams, uint32_t operationMode,
                          bool isLogicalMultiCamera);

bool shouldWarmupDropQcomMcxRaw(
        bool isLogicalMultiCamera, uint32_t configuredRequestCount,
        const std::vector<::aidl::android::hardware::camera::device::StreamBuffer>& outputBuffers,
        const std::map<int, Camera3Stream>& streamMap);

::aidl::android::hardware::camera::device::NotifyMsg makeDroppedRawNotifyMsg(uint32_t frameNumber,
                                                                           int streamId);

::aidl::android::hardware::camera::device::CaptureResult makeDroppedRawCaptureResult(
        uint32_t frameNumber, int streamId);

}  // namespace android::hardware::camera::device::implementation
