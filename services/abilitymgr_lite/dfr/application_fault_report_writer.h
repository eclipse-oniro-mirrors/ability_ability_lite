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
#ifndef OHOS_APPLICATION_FAULT_REPORT_WRITER_H
#define OHOS_APPLICATION_FAULT_REPORT_WRITER_H

#if defined(APPLICATION_FAULT_NOTIFICATION_ENABLE) && !defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
#define SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE 1
#endif

#include <array>
#include <cstdint>
#include <string>
#include <sys/types.h>

#include "dfr/application_fault_identity.h"
#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
#include "freeze_report_cache.h"
#include "dfr/application_fault_notification.h"
#include "hicollie_fault_reporter.h"
#include "dfr/application_process_context.h"
#elif defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE)
#include "dfr/application_fault_notification.h"
#endif
#include "fault_log_file_writer.h"
#ifdef APPLICATION_JAVASCRIPT_HISYSEVENT_ENABLE
#include "fault_log_event_reporter.h"
#endif

namespace OHOS {
#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
// Worker-local evidence. Prepare copies it into the immutable log bytes;
// no capture object is retained in an incoming Job or Session.
struct ApplicationFreezeCaptureEvidence {
    HiviewDFX::Lite::HiCollieFaultReportInput input;
    HiviewDFX::Lite::HiCollieProcessStack process;
};

struct FreezeFaultReportInput {
    bool lifecycle = false;
    HiviewDFX::Lite::FreezeReportKey cacheKey;
    ApplicationFaultIdentity identity;
    uint64_t eventId = 0;
    uint64_t startedMonotonicNs = 0;
    uint64_t deadlineMonotonicNs = 0;
    uint64_t observedMonotonicNs = 0;
    uint64_t receivedRealtimeNs = 0;
    uint64_t notificationDelayNs = 0;
    bool lateCapture = false;
    uint64_t probeId = 0; // thread freeze probeId or lifecycle abilityToken
    bool launching = false;
    int8_t foreground = -1;
    pid_t pid = 0;
    uid_t uid = 0;
    uint32_t targetTid = 0;
    bool captureComplete = false;
    int32_t captureResult = 0;
    uint64_t captureStartedMonotonicNs = 0;
    uint64_t captureEndedMonotonicNs = 0;
    ApplicationProcessContext processContext;
    ApplicationFaultNotification::Phase phase = ApplicationFaultNotification::Phase::NONE;
};
#endif

#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
// /proc/<pid>/comm of the service process (service-owned, never client metadata).
constexpr size_t EVENT_PROCESS_NAME_BYTES = 64;
struct JavascriptFaultReportInput {
    ApplicationFaultIdentity identity;
    ApplicationFaultNotification::JavascriptErrorPayload error;
    uint64_t receivedRealtimeNs = 0;
    int8_t foreground = -1; // -1 unknown or switching, 0 background, 1 foreground.
    pid_t pid = 0;
    uid_t uid = 0;
    uint32_t targetTid = 0;
#ifdef APPLICATION_JAVASCRIPT_HISYSEVENT_ENABLE
    std::array<char, EVENT_PROCESS_NAME_BYTES> eventProcessName{}; // Service-owned /proc comm, never client metadata.
#endif
};
#endif

enum class ApplicationFaultWriteResult { PERSISTED, FAILED, CACHED };

class ApplicationFaultReportWriter final {
public:
#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
    static ApplicationFaultWriteResult WriteJavascriptError(const JavascriptFaultReportInput &input);
#endif
#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
    static ApplicationFaultWriteResult WriteFreeze(const FreezeFaultReportInput &input,
                                                   const std::string &rawStack,
                                                   const ApplicationFreezeCaptureEvidence *capture = nullptr);
#endif
};
} // namespace OHOS
#endif // OHOS_APPLICATION_FAULT_REPORT_WRITER_H
