// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <CameraMetadata.h>

namespace android::hardware::camera::device::implementation {

void translateSamsungCharacteristics(common::helper::CameraMetadata& metadata);

}  // namespace android::hardware::camera::device::implementation
