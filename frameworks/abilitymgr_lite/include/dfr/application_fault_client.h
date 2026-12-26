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
#ifndef OHOS_APPLICATION_FAULT_CLIENT_H
#define OHOS_APPLICATION_FAULT_CLIENT_H

#include <cstddef>
#include <cstdint>
#include <mutex>
#include "dfr/application_fault_notification.h"

namespace OHOS {

// One process-owned sender. It performs no background polling and owns no
// thread; exception handlers submit through the existing application thread.
class ApplicationFaultClient final {
public:
    enum class Result { NOT_CONFIGURED, ACCEPTED, REJECTED, OUTCOME_UNKNOWN };

    static ApplicationFaultClient &GetInstance();
    void Configure(uint64_t bindingToken, uint32_t mainTid);
    void Clear(uint64_t bindingToken);
#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
    Result SubmitThreadFreeze(ApplicationFaultNotification::Phase phase,
                              uint64_t probeId,
                              uint64_t startedMonotonicNs,
                              uint64_t observedMonotonicNs);
#endif
#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
    // ACCEPTED means copied to the service job, not persisted or uploaded.
    // Serialize fields directly into the caller-owned parcel workspace.
    Result SubmitJavascriptError(const ApplicationFaultNotification::JavascriptErrorPayloadView &view,
                                 uint8_t *workspace,
                                 size_t workspaceBytes,
                                 uint64_t observedMonotonicNs);
#endif

    ApplicationFaultClient(const ApplicationFaultClient &) = delete;
    ApplicationFaultClient &operator=(const ApplicationFaultClient &) = delete;

private:
    ApplicationFaultClient() = default;

    std::mutex mutex_;
    uint64_t bindingToken_ = 0;
    uint32_t mainTid_ = 0;
};
} // namespace OHOS
#endif // OHOS_APPLICATION_FAULT_CLIENT_H
