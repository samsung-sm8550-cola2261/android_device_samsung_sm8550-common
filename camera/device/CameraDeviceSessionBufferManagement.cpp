/*
 * Copyright (C) 2024 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "CamDevSession-impl"

#include "CameraDeviceSession.h"

#include <aidl/android/hardware/camera/device/BufferRequest.h>
#include <aidl/android/hardware/camera/device/BufferRequestStatus.h>
#include <aidl/android/hardware/camera/device/StreamBufferRequestError.h>
#include <aidl/android/hardware/camera/device/StreamBufferRet.h>
#include <aidl/android/hardware/camera/device/StreamBuffersVal.h>
#include <log/log.h>

#include <cstdint>

namespace android {
namespace hardware {
namespace camera {
namespace device {
namespace implementation {

using ::aidl::android::hardware::camera::device::BufferRequest;
using ::aidl::android::hardware::camera::device::BufferRequestStatus;
using ::aidl::android::hardware::camera::device::StreamBufferRequestError;
using ::aidl::android::hardware::camera::device::StreamBufferRet;
using ::aidl::android::hardware::camera::device::StreamBuffersVal;

static camera3_stream_buffer_req_status_t toHalBufferRequestError(
        StreamBufferRequestError error) {
    switch (error) {
        case StreamBufferRequestError::NO_BUFFER_AVAILABLE:
            return CAMERA3_PS_BUF_REQ_NO_BUFFER_AVAILABLE;
        case StreamBufferRequestError::MAX_BUFFER_EXCEEDED:
            return CAMERA3_PS_BUF_REQ_MAX_BUFFER_EXCEEDED;
        case StreamBufferRequestError::STREAM_DISCONNECTED:
            return CAMERA3_PS_BUF_REQ_STREAM_DISCONNECTED;
        case StreamBufferRequestError::UNKNOWN_ERROR:
        default:
            return CAMERA3_PS_BUF_REQ_UNKNOWN_ERROR;
    }
}

camera3_buffer_request_status_t CameraDeviceSession::sRequestStreamBuffers(
        const camera3_callback_ops* cb, uint32_t numRequests,
        const camera3_buffer_request_t* halRequests, uint32_t* numReturnedStreams,
        camera3_stream_buffer_ret_t* halReturns) {
    auto* session = const_cast<CameraDeviceSession*>(static_cast<const CameraDeviceSession*>(cb));
    return session->requestStreamBuffers(numRequests, halRequests, numReturnedStreams, halReturns);
}

void CameraDeviceSession::sReturnStreamBuffers(const camera3_callback_ops* cb,
                                               uint32_t numBuffers,
                                               const camera3_stream_buffer_t* const* buffers) {
    auto* session = const_cast<CameraDeviceSession*>(static_cast<const CameraDeviceSession*>(cb));
    session->returnStreamBuffers(numBuffers, buffers);
}

camera3_buffer_request_status_t CameraDeviceSession::requestStreamBuffers(
        uint32_t numRequests, const camera3_buffer_request_t* halRequests,
        uint32_t* numReturnedStreams, camera3_stream_buffer_ret_t* halReturns) {
    if (numReturnedStreams == nullptr) {
        return CAMERA3_BUF_REQ_FAILED_ILLEGAL_ARGUMENTS;
    }
    *numReturnedStreams = 0;
    if (numRequests == 0 || halRequests == nullptr || halReturns == nullptr) {
        return CAMERA3_BUF_REQ_FAILED_ILLEGAL_ARGUMENTS;
    }
    if (!mUseHalBufferManager) {
        return CAMERA3_BUF_REQ_FAILED_ILLEGAL_ARGUMENTS;
    }
    if (mConfiguring.load()) {
        return CAMERA3_BUF_REQ_FAILED_CONFIGURING;
    }
    std::lock_guard<std::mutex> requestLock(mBufferRequestLock);
    if (mConfiguring.load()) {
        return CAMERA3_BUF_REQ_FAILED_CONFIGURING;
    }

    std::vector<BufferRequest> requests;
    std::unordered_set<int32_t> requestedStreams;
    requests.reserve(numRequests);
    {
        // Do not hold mInflightLock across framework callbacks.
        Mutex::Autolock lock(mInflightLock);
        for (uint32_t i = 0; i < numRequests; ++i) {
            const auto& req = halRequests[i];
            if (req.stream == nullptr || req.num_buffers_requested == 0 ||
                req.num_buffers_requested > INT32_MAX || halReturns[i].output_buffers == nullptr) {
                return CAMERA3_BUF_REQ_FAILED_ILLEGAL_ARGUMENTS;
            }
            auto it = mStreamMap.begin();
            for (; it != mStreamMap.end(); ++it) {
                if (&it->second == req.stream) {
                    break;
                }
            }
            if (it == mStreamMap.end() || it->second.stream_type != CAMERA3_STREAM_OUTPUT ||
                !requestedStreams.insert(it->first).second) {
                return CAMERA3_BUF_REQ_FAILED_ILLEGAL_ARGUMENTS;
            }
            BufferRequest request;
            request.streamId = it->first;
            request.numBuffersRequested = static_cast<int32_t>(req.num_buffers_requested);
            requests.push_back(request);
            halReturns[i].stream = req.stream;
            halReturns[i].status = CAMERA3_PS_BUF_REQ_UNKNOWN_ERROR;
            halReturns[i].num_output_buffers = 0;
        }
    }

    std::vector<StreamBufferRet> response;
    BufferRequestStatus status = BufferRequestStatus::FAILED_UNKNOWN;
    auto transaction = mCallback->requestStreamBuffers(requests, &response, &status);
    if (!transaction.isOk()) {
        ALOGE("%s: requestStreamBuffers transaction failed: %s", __FUNCTION__,
              transaction.getDescription().c_str());
        return CAMERA3_BUF_REQ_FAILED_UNKNOWN;
    }

    // Publish buffers only after validation. On failure, return all granted
    // buffers with their original acquire fences as release fences.
    struct StagedBuffer {
        size_t requestIndex;
        camera3_stream_buffer_t buffer;
        uint64_t id;
    };
    std::vector<StagedBuffer> stagedBuffers;
    auto rollback = [&]() {
        for (const auto& item : stagedBuffers) {
            sHandleImporter.closeFence(item.buffer.acquire_fence);
        }
        std::vector<StreamBuffer> unused;
        for (auto& streamReply : response) {
            if (streamReply.val.getTag() != StreamBuffersVal::Tag::buffers) {
                continue;
            }
            auto& buffers = streamReply.val.get<StreamBuffersVal::Tag::buffers>();
            for (auto& buffer : buffers) {
                StreamBuffer out;
                out.streamId = buffer.streamId;
                out.bufferId = buffer.bufferId;
                out.status = BufferStatus::ERROR;
                out.releaseFence = std::move(buffer.acquireFence);
                unused.push_back(std::move(out));
            }
        }
        if (!unused.empty()) {
            auto ret = mCallback->returnStreamBuffers(unused);
            if (!ret.isOk()) {
                ALOGE("%s: rollback returnStreamBuffers failed", __FUNCTION__);
            }
        }
        for (uint32_t i = 0; i < numRequests; ++i) {
            halReturns[i].num_output_buffers = 0;
            halReturns[i].status = CAMERA3_PS_BUF_REQ_UNKNOWN_ERROR;
        }
        ALOGE("%s: invalid buffer response or import failure", __FUNCTION__);
        return CAMERA3_BUF_REQ_FAILED_UNKNOWN;
    };

    switch (status) {
        case BufferRequestStatus::FAILED_CONFIGURING:
            if (!response.empty()) {
                return rollback();
            }
            return CAMERA3_BUF_REQ_FAILED_CONFIGURING;
        case BufferRequestStatus::FAILED_ILLEGAL_ARGUMENTS:
            if (!response.empty()) {
                return rollback();
            }
            return CAMERA3_BUF_REQ_FAILED_ILLEGAL_ARGUMENTS;
        case BufferRequestStatus::FAILED_UNKNOWN:
            if (response.empty()) {
                return CAMERA3_BUF_REQ_FAILED_UNKNOWN;
            }
            break;
        case BufferRequestStatus::OK:
        case BufferRequestStatus::FAILED_PARTIAL:
            break;
        default:
            return rollback();
    }
    if (response.size() != requests.size()) {
        return rollback();
    }

    std::unordered_set<int32_t> returnedStreams;
    size_t successfulStreams = 0;
    for (const auto& streamReply : response) {
        size_t i = 0;
        for (; i < requests.size(); ++i) {
            if (requests[i].streamId == streamReply.streamId) {
                break;
            }
        }
        if (i == requests.size() || !returnedStreams.insert(streamReply.streamId).second) {
            return rollback();
        }
        if (streamReply.val.getTag() == StreamBuffersVal::Tag::error) {
            halReturns[i].status = toHalBufferRequestError(
                    streamReply.val.get<StreamBuffersVal::Tag::error>());
            continue;
        }
        if (streamReply.val.getTag() != StreamBuffersVal::Tag::buffers) {
            return rollback();
        }
        const auto& buffers = streamReply.val.get<StreamBuffersVal::Tag::buffers>();
        if (buffers.size() != halRequests[i].num_buffers_requested) {
            return rollback();
        }
        for (const auto& buffer : buffers) {
            if (buffer.streamId != streamReply.streamId || buffer.bufferId == BUFFER_ID_NO_BUFFER ||
                buffer.status != BufferStatus::OK) {
                return rollback();
            }
            buffer_handle_t* imported = nullptr;
            if (importAidlBuffer(buffer, &imported, false) != Status::OK) {
                return rollback();
            }

            int fence = -1;
            if (!importAcquireFence(buffer, fence)) {
                return rollback();
            }
            StagedBuffer item{};
            item.requestIndex = i;
            item.id = buffer.bufferId;
            convertFromAidl(imported, buffer.status, halRequests[i].stream, fence, &item.buffer);
            stagedBuffers.push_back(item);
        }
        ++successfulStreams;
        halReturns[i].status = CAMERA3_PS_BUF_REQ_OK;
    }

    if ((status == BufferRequestStatus::OK && successfulStreams != numRequests) ||
        (status == BufferRequestStatus::FAILED_UNKNOWN && successfulStreams != 0)) {
        return rollback();
    }

    // Track outstanding IDs before handing buffers to the HAL. The imported
    // handles remain owned by mCirculatingBuffers.
    bool duplicateBuffer = false;
    {
        std::lock_guard<std::mutex> lock(mBufferIdMapLock);
        std::vector<const StagedBuffer*> inserted;
        for (const auto& item : stagedBuffers) {
            int32_t streamId = requests[item.requestIndex].streamId;
            auto& ids = mBufferIdMaps[streamId];
            if (!ids.emplace(*item.buffer.buffer, item.id).second) {
                duplicateBuffer = true;
                break;
            }
            inserted.push_back(&item);
        }
        if (duplicateBuffer) {
            for (const auto* item : inserted) {
                int32_t streamId = requests[item->requestIndex].streamId;
                auto it = mBufferIdMaps.find(streamId);
                it->second.erase(*item->buffer.buffer);
                if (it->second.empty()) {
                    mBufferIdMaps.erase(it);
                }
            }
        }
    }
    if (duplicateBuffer) {
        return rollback();
    }
    for (const auto& item : stagedBuffers) {
        auto& ret = halReturns[item.requestIndex];
        ret.output_buffers[ret.num_output_buffers++] = item.buffer;
    }
    *numReturnedStreams = numRequests;
    if (successfulStreams == numRequests) {
        return CAMERA3_BUF_REQ_OK;
    }
    if (successfulStreams != 0) {
        return CAMERA3_BUF_REQ_FAILED_PARTIAL;
    }
    return CAMERA3_BUF_REQ_FAILED_UNKNOWN;
}

void CameraDeviceSession::returnStreamBuffers(uint32_t numBuffers,
                                              const camera3_stream_buffer_t* const* buffers) {
    if (buffers == nullptr) {
        return;
    }
    std::vector<StreamBuffer> returned;
    returned.reserve(numBuffers);
    for (uint32_t i = 0; i < numBuffers; ++i) {
        const auto* buffer = buffers[i];
        if (buffer == nullptr) {
            continue;
        }
        StreamBuffer out;
        // Take ownership of the release fence, including on an invalid return.
        if (buffer->release_fence >= 0) {
            out.releaseFence.fds.emplace_back(buffer->release_fence);
        }
        if (buffer->stream == nullptr || buffer->buffer == nullptr || *buffer->buffer == nullptr) {
            ALOGE("%s: invalid returned buffer", __FUNCTION__);
            continue;
        }
        out.streamId = static_cast<Camera3Stream*>(buffer->stream)->mId;
        out.bufferId = popBufferId(*buffer->buffer, out.streamId);
        if (out.bufferId == BUFFER_ID_NO_BUFFER) {
            ALOGE("%s: unknown returned buffer for stream %d", __FUNCTION__, out.streamId);
            continue;
        }
        out.status = BufferStatus::ERROR;
        returned.push_back(std::move(out));
    }
    if (returned.empty()) {
        return;
    }
    auto ret = mCallback->returnStreamBuffers(returned);
    if (!ret.isOk()) {
        ALOGE("%s: returnStreamBuffers transaction failed: %s", __FUNCTION__,
              ret.getDescription().c_str());
    }
}

}  // namespace implementation
}  // namespace device
}  // namespace camera
}  // namespace hardware
}  // namespace android
