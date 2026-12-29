// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <CameraMetadata.h>
#include <system/camera_metadata.h>

namespace android::hardware::camera::device::implementation {

void stripLogicalMultiCameraCharacteristics(common::helper::CameraMetadata& metadata);

void stripActivePhysicalId(const camera_metadata_t* rawResult,
                           common::helper::CameraMetadata* overridenResult,
                           bool* resultOverriden);

}  // namespace android::hardware::camera::device::implementation
