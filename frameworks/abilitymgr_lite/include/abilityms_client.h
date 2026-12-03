/*
 * Copyright (c) 2020 Huawei Device Co., Ltd.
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

#ifndef OHOS_ABILITYMS_CLIENT_H
#define OHOS_ABILITYMS_CLIENT_H

#include "iproxy_client.h"
#include "nocopyable.h"
#include "want.h"
#if defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE) || defined(APPLICATION_FAULT_NOTIFICATION_ENABLE) || \
    defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE)
#include "dfr/application_fault_notification.h"
#endif

namespace OHOS {
class AbilityMsClient {
public:
    static AbilityMsClient &GetInstance()
    {
        static AbilityMsClient instance;
        return instance;
    }

    ~AbilityMsClient() = default;

    bool Initialize() const;

    int SchedulerLifecycleDone(uint64_t token, int state) const;

    int ScheduleAms(const Want *want, uint64_t token, const SvcIdentity *sid, int commandType) const;

#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
    // Scalar REGISTER/Freeze requests; JS fields use the private structured overload.
    int NotifyAppFault(const ApplicationFaultNotification::Packet &packet,
        ApplicationFaultNotification::Response &response) const;
#endif

private:
    AbilityMsClient() = default;

#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
    friend class ApplicationFaultClient;
    // Internal synchronous path; workspace remains owned by the reporting thread.
    int NotifyAppFault(const ApplicationFaultNotification::Packet &packet,
        ApplicationFaultNotification::Response &response,
        const ApplicationFaultNotification::JavascriptErrorPayloadView &view,
        uint8_t *workspace, size_t workspaceBytes) const;
#endif
    IClientProxy *amsProxy_ { nullptr };

    DISALLOW_COPY_AND_MOVE(AbilityMsClient);
};
} // namespace OHOS

#endif // OHOS_ABILITYMS_CLIENT_H
