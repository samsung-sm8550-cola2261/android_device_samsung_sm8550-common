// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <CameraMetadata.h>
#include <aidl/android/hardware/camera/device/StreamConfiguration.h>
#include <hardware/camera3.h>

namespace android::hardware::camera::device::implementation {

bool validateSamsungStreamConfiguration(
        const ::aidl::android::hardware::camera::device::StreamConfiguration& config,
        const camera_metadata_t* sessionParams,
        common::helper::CameraMetadata& characteristics,
        bool isLogicalMultiCamera);

void configureSamsungParameters(
        const camera3_device_t* device,
        const ::aidl::android::hardware::camera::device::StreamConfiguration& config,
        const camera_metadata_t* metadata, bool isLogicalMultiCamera);

}  // namespace android::hardware::camera::device::implementation
