// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <hardware/camera3.h>

namespace android::hardware::camera::device::implementation {

void configureSamsungParameters(const camera3_device_t* device, const camera_metadata_t* metadata);

}  // namespace android::hardware::camera::device::implementation
