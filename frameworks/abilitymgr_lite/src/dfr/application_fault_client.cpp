/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#include "dfr/application_fault_client.h"

#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
#include <climits>
#ifdef __APPLE__
#include <pthread.h>
#endif
#include <sys/syscall.h>
#include <ctime>
#include <unistd.h>
#endif

#include "abilityms_client.h"
#include "dfr/application_fault_notification.h"
#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
#include "ability_errors.h"
#include "dfr/application_fault_parcel.h"
#include "ipc_skeleton.h"
#endif

namespace OHOS {
namespace {
using namespace ApplicationFaultNotification;

#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
uint64_t NowNs()
{
    timespec time{};
    return clock_gettime(CLOCK_MONOTONIC, &time) == 0
               ? static_cast<uint64_t>(time.tv_sec) * 1000000000ULL + time.tv_nsec
               : 0;
}

uint64_t CurrentTid()
{
#ifdef __APPLE__
    uint64_t tid = 0;
    return pthread_threadid_np(nullptr, &tid) == 0 ? tid : 0;
#else
    const long tid = syscall(SYS_gettid);
    return tid > 0 ? static_cast<uint64_t>(tid) : 0;
#endif
}
#endif
} // namespace

ApplicationFaultClient &ApplicationFaultClient::GetInstance()
{
    static ApplicationFaultClient instance;
    return instance;
}

void ApplicationFaultClient::Configure(uint64_t bindingToken, uint32_t mainTid)
{
    std::lock_guard<std::mutex> lock(mutex_);
    bindingToken_ = bindingToken != 0 && mainTid != 0 ? bindingToken : 0;
    mainTid_ = bindingToken_ != 0 ? mainTid : 0;
}

void ApplicationFaultClient::Clear(uint64_t bindingToken)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (bindingToken_ != bindingToken) {
        return;
    }
    bindingToken_ = 0;
    mainTid_ = 0;
}

#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
ApplicationFaultClient::Result ApplicationFaultClient::SubmitThreadFreeze(Phase phase,
                                                                          uint64_t probeId,
                                                                          uint64_t startedMonotonicNs,
                                                                          uint64_t observedMonotonicNs)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (bindingToken_ == 0 || mainTid_ == 0) {
        return Result::NOT_CONFIGURED;
    }
    if (probeId == 0 || startedMonotonicNs == 0 || observedMonotonicNs < startedMonotonicNs ||
        (phase != Phase::WARNING && phase != Phase::FULL)) {
        return Result::REJECTED;
    }
    Packet packet;
    packet.faultType = FaultType::THREAD_FREEZE;
    packet.phase = phase;
    packet.bindingToken = bindingToken_;
    packet.probeId = probeId;
    packet.startedMonotonicNs = startedMonotonicNs;
    packet.observedMonotonicNs = observedMonotonicNs;
    packet.targetTid = mainTid_;
    Response response;
    if (AbilityMsClient::GetInstance().NotifyAppFault(packet, response) != 0) {
        return Result::OUTCOME_UNKNOWN;
    }
    return response.status == Status::ACCEPTED ? Result::ACCEPTED : Result::REJECTED;
}
#endif

#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
ApplicationFaultClient::Result ApplicationFaultClient::SubmitJavascriptError(const JavascriptErrorPayloadView &view,
                                                                             uint8_t *workspace,
                                                                             size_t workspaceBytes,
                                                                             uint64_t observedMonotonicNs)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (bindingToken_ == 0 || mainTid_ == 0) {
        return Result::NOT_CONFIGURED;
    }
    size_t size = 0;
    if (workspace == nullptr || workspaceBytes < PACKET_LIMIT ||
        reinterpret_cast<uintptr_t>(workspace) % alignof(uint64_t) != 0 || !JavascriptPayloadSize(view, size)) {
        return Result::REJECTED;
    }
    const uint64_t tid = CurrentTid();
    if (tid == 0 || tid > UINT32_MAX) {
        return Result::REJECTED;
    }
    if (observedMonotonicNs == 0) {
        observedMonotonicNs = NowNs();
    }
    if (observedMonotonicNs == 0) {
        return Result::REJECTED;
    }

    Response response;
    Packet packet;
    packet.faultType = FaultType::JAVASCRIPT_ERROR;
    packet.phase = Phase::FULL;
    packet.bindingToken = bindingToken_;
    packet.targetTid = static_cast<uint32_t>(tid);
    packet.observedMonotonicNs = observedMonotonicNs;
    packet.payloadBytes = static_cast<uint32_t>(size);
    if (AbilityMsClient::GetInstance().NotifyAppFault(packet, response, view, workspace, workspaceBytes) != 0) {
        return Result::OUTCOME_UNKNOWN;
    }
    return response.status == Status::ACCEPTED ? Result::ACCEPTED : Result::REJECTED;
}
#endif

#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
struct ApplicationFaultReply {
    ApplicationFaultNotification::Response response;
    bool valid = false;
};
static int32_t NotifyAppFaultReply(void *owner, int code, IpcIo *reply)
{
    auto *result = static_cast<ApplicationFaultReply *>(owner);
    if (result != nullptr && code == 0) {
        result->valid = ApplicationFaultNotification::ReadResponse(reply, result->response);
    }
    return 0;
}

static int InvokeAppFault(IClientProxy *proxy, IpcIo &request, ApplicationFaultNotification::Response &response)
{
    ApplicationFaultReply result;
    const int status =
        proxy->Invoke(proxy, ApplicationFaultNotification::COMMAND, &request, &result, NotifyAppFaultReply);
    if (status != 0) {
        return status;
    }
    if (!result.valid) {
        return SERIALIZE_ERROR;
    }
    response = result.response;
    return 0;
}

int AbilityMsClient::NotifyAppFault(const ApplicationFaultNotification::Packet &packet,
                                    ApplicationFaultNotification::Response &response) const
{
    using namespace ApplicationFaultNotification;
    response = Response();
    if (amsProxy_ == nullptr) {
        return PARAM_NULL_ERROR;
    }
    // Freeze carries scalar fields only; JS uses the structured overload.
    if (packet.payloadBytes != 0) {
        return SERIALIZE_ERROR;
    }
    IpcIo request;
    alignas(uint64_t) uint8_t requestBytes[128]{};
    IpcIoInit(&request, requestBytes, sizeof(requestBytes), 0);
    if (!WritePacket(&request, packet)) {
        return SERIALIZE_ERROR;
    }
    return InvokeAppFault(amsProxy_, request, response);
}
#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
int AbilityMsClient::NotifyAppFault(const ApplicationFaultNotification::Packet &packet,
                                    ApplicationFaultNotification::Response &response,
                                    const ApplicationFaultNotification::JavascriptErrorPayloadView &view,
                                    uint8_t *workspace,
                                    size_t workspaceBytes) const
{
    using namespace ApplicationFaultNotification;
    response = Response();
    if (amsProxy_ == nullptr) {
        return PARAM_NULL_ERROR;
    }
    if (workspace == nullptr || workspaceBytes < PACKET_LIMIT ||
        reinterpret_cast<uintptr_t>(workspace) % alignof(uint64_t) != 0) {
        return SERIALIZE_ERROR;
    }
    IpcIo request{};
    IpcIoInit(&request, workspace, PACKET_LIMIT, 0);
    if (!WriteJavascriptPacket(&request, packet, view)) {
        return SERIALIZE_ERROR;
    }
    return InvokeAppFault(amsProxy_, request, response);
}
#endif
#endif
} // namespace OHOS
