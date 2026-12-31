/*
 * Copyright 2018 The Android Open Source Project
 * Copyright 2026 The LineageOS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define LOG_TAG "vendor.dolby.media.c2-service"

#include <android-base/logging.h>
#include <binder/ProcessState.h>
#include <codec2/hidl/1.0/ComponentStore.h>
#include <hidl/HidlTransportSupport.h>
#include <minijail.h>
#include <signal.h>

static constexpr char kBaseSeccompPolicyPath[] =
        "/vendor/etc/seccomp_policy/"
        "android.software.media.c2-default-seccomp_policy";

static constexpr char kExtSeccompPolicyPath[] =
        "/vendor/etc/seccomp_policy/"
        "android.software.media.c2-extended-seccomp_policy";

static constexpr int kThreadCount = 8;

namespace android {
std::shared_ptr<C2ComponentStore> GetCodec2DolbyComponentStore();
}

int main(int /* argc */, char** /* argv */) {
    using namespace ::android;
    LOG(DEBUG) << "vendor.dolby.media.c2-service starting...";

    signal(SIGPIPE, SIG_IGN);
    android::SetUpMinijail(kBaseSeccompPolicyPath, kExtSeccompPolicyPath);

    ProcessState::initWithDriver("/dev/vndbinder");
    ProcessState::self()->startThreadPool();
    hardware::configureRpcThreadpool(kThreadCount, true /* callerWillJoin */);

    sp<hardware::media::c2::V1_0::utils::ComponentStore> store =
            new hardware::media::c2::V1_0::utils::ComponentStore(
                    GetCodec2DolbyComponentStore());
    CHECK_EQ(store->registerAsService("default1"), OK)
            << "Failed to register Dolby Codec2 store as default1";

    hardware::joinRpcThreadpool();
    return 0;
}
