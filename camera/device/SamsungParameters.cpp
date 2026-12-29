// SPDX-License-Identifier: Apache-2.0

#define LOG_TAG "CamDevSession-params"

#include "SamsungParameters.h"
#include "SamsungUtils.h"

#include <cutils/properties.h>
#include <log/log.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace android::hardware::camera::device::implementation {
namespace {

class SamsungParameters {
  public:
    void add(std::string_view key, std::string_view value);
    void apply(const camera3_device_t* device) const;

  private:
    std::string mParameters;
};

void SamsungParameters::add(std::string_view key, std::string_view value) {
    if (!mParameters.empty()) {
        mParameters += ';';
    }
    mParameters.append(key);
    mParameters += '=';
    mParameters.append(value);
}

void SamsungParameters::apply(const camera3_device_t* device) const {
    if (mParameters.empty()) {
        return;
    }
    if (!device->ops->set_parameter) {
        ALOGE("set_parameter is unavailable");
        return;
    }

    char overrideParameters[PROPERTY_VALUE_MAX] = {};
    const char* parameters = mParameters.c_str();
    if (property_get("debug.vendor.camera.set_parameter", overrideParameters, nullptr) > 0) {
        parameters = overrideParameters;
    }

    ALOGI("%s: Applying parameters: %s", __FUNCTION__, parameters);
    const int ret = device->ops->set_parameter(device, parameters);
    if (ret != 0) {
        ALOGE("set_parameter failed: %d", ret);
    }
}

int32_t getRecordingFps(const camera_metadata_t* metadata) {
    camera_metadata_ro_entry_t entry{};
    if (metadata && find_camera_metadata_ro_entry(metadata, ANDROID_CONTROL_AE_TARGET_FPS_RANGE,
                                                  &entry) == 0 &&
        entry.type == TYPE_INT32 && entry.count == 2 && entry.data.i32[0] > 0 &&
        entry.data.i32[1] >= entry.data.i32[0]) {
        return entry.data.i32[1];
    }
    return 30;
}

void addVdisParameters(SamsungParameters& parameters, const camera_metadata_t* metadata) {
    const bool enabled = isVideoStabilizationEnabled(metadata);
    parameters.add("sw-vdis", enabled ? "true" : "false");
    parameters.add("sw-super_vdis", "false");
    if (enabled) {
        parameters.add("recording-fps", std::to_string(getRecordingFps(metadata)));
    }
}

}  // namespace

void configureSamsungParameters(const camera3_device_t* device, const camera_metadata_t* metadata) {
    SamsungParameters parameters;
    // Select Samsung's 3rd-party camera pipeline.
    parameters.add("samsungcamera", "false");
    addVdisParameters(parameters, metadata);
    parameters.apply(device);
}

}  // namespace android::hardware::camera::device::implementation
