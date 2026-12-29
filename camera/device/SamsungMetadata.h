// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <CameraMetadata.h>
#include <system/camera_metadata.h>

#include <cstdint>

namespace android::hardware::camera::device::implementation {

void translateSamsungCharacteristics(common::helper::CameraMetadata& metadata);

int32_t resolveVendorRawWhiteLevel(const camera_metadata_t* characteristics);

void sanitizeSamsungCaptureResult(const camera_metadata_t* rawResult,
                                  common::helper::CameraMetadata* overridenResult,
                                  bool* resultOverriden,
                                  int32_t vendorRawWhiteLevel);

}  // namespace android::hardware::camera::device::implementation
