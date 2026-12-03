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
#ifndef OHOS_APPLICATION_FAULT_MANAGER_H
#define OHOS_APPLICATION_FAULT_MANAGER_H

#if defined(APPLICATION_FAULT_NOTIFICATION_ENABLE) && !defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
#define SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE 1
#endif

#include <cstdint>
#include <sys/types.h>
#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
#include <array>
#include <deque>
#include <mutex>
#include "dfr/application_fault_parcel.h"
#include "dfr/application_fault_identity.h"
#include "dfr/application_fault_notification.h"
#include "dfr/application_fault_report_writer.h"
#endif
#if defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE) || defined(HICOLLIE_LITE_KERNEL_HEARTBEAT_ENABLE)
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

namespace OHOS {
class ApplicationFaultManager final {
public:
#if defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE) || defined(HICOLLIE_LITE_KERNEL_HEARTBEAT_ENABLE)
    static ApplicationFaultManager &GetInstance();
    ~ApplicationFaultManager();
#else
    static ApplicationFaultManager &GetInstance()
    {
        static ApplicationFaultManager instance;
        return instance;
    }
    ~ApplicationFaultManager() = default;
#endif
#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
    // Called after the queued attach has matched the service-owned AppRecord.
    bool Bind(uint64_t bindingToken,
              pid_t pid,
              uid_t uid,
              const char *bundleName,
              const char *versionName,
              int32_t versionCode,
              bool isSystemApp);
    ApplicationFaultNotification::Response Handle(IpcIo *request, pid_t pid, uid_t uid);
    void Unbind(uint64_t bindingToken);
    // Service-owned lifecycle observations. A pending switch makes the state
    // unknown until the ability manager service receives its completion, even if another page was
    // previously active. These calls never accept state from the application.
    void BeginLifecycle(uint64_t bindingToken, uint64_t abilityToken);
    void CompleteLifecycle(uint64_t bindingToken, uint64_t abilityToken, int32_t state);
    void RemoveAbility(uint64_t bindingToken, uint64_t abilityToken);
#else
    bool Bind(uint64_t, pid_t, uid_t, const char *, const char *, int32_t, bool)
    {
        return true;
    }
    void Unbind(uint64_t) {}
    void BeginLifecycle(uint64_t, uint64_t) {}
    void CompleteLifecycle(uint64_t, uint64_t, int32_t) {}
    void RemoveAbility(uint64_t, uint64_t) {}
#endif

private:
#if defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE) || defined(HICOLLIE_LITE_KERNEL_HEARTBEAT_ENABLE)
    ApplicationFaultManager();
    bool EnsureWorkerLocked();
    std::mutex mutex_;
#else
    ApplicationFaultManager() = default;
#endif
#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
    static constexpr size_t MAX_SESSIONS = 32;        // tracked fault sessions
    static constexpr size_t MAX_ABILITY_STATES = 16;  // ability states per session
    struct Session {
        uint64_t bindingToken = 0;
        uint64_t epoch = 0;
        pid_t pid = 0;
        uid_t uid = 0;
        ApplicationFaultIdentity identity;
        struct AbilityState {
            uint64_t abilityToken = 0;
            int32_t state = -1;
            uint8_t pendingCount = 0;
            uint64_t lifecycleEventId = 0;
            uint64_t lifecycleStartedNs = 0;
            uint64_t lifecycleWarningDeadlineNs = 0;
            uint64_t lifecycleTimeoutDeadlineNs = 0;
            bool lifecycleArmed = false;
            bool lifecycleLaunching = false;
            ApplicationFaultNotification::Phase lifecyclePhase = ApplicationFaultNotification::Phase::NONE;
        };
        std::array<AbilityState, MAX_ABILITY_STATES> abilityStates{};
        bool stateCoverageLost = false;
        uint64_t freezeProbeId = 0;
        uint64_t lastFreezeEventNs = 0;
        uint64_t freezeEventId = 0;
        ApplicationFaultNotification::Phase freezeLastPhase = ApplicationFaultNotification::Phase::NONE;
    };
    std::array<Session, MAX_SESSIONS> sessions_{};
    uint64_t nextEpoch_ = 0;
    uint64_t nextEventId_ = 0;
    static int8_t Foreground(const Session &session);

    static constexpr size_t MAX_JOBS = 4;
    struct Job {
        uint64_t bindingToken = 0;
        uint64_t epoch = 0;
        JavascriptFaultReportInput input;
        bool freezeJob = false;
        FreezeFaultReportInput freezeInput;
    };
    size_t TotalJobsLocked() const;
    void InitializeJob(Job &job, const Session &session);
    bool TakeNextJobLocked(Job &out);
    void FinishJobLocked(const Job &job, ApplicationFaultWriteResult result);
    ApplicationFaultWriteResult ProcessFreezeJob(Job &job);
    ApplicationFaultWriteResult ProcessJavascriptJob(Job &job);
    ApplicationFaultNotification::Response
    HandleJavascript(Session &session, const ApplicationFaultNotification::Packet &packet, uint64_t receivedNs);
    uint64_t CheckLifecycleDeadlinesLocked(uint64_t nowNs);
    static void InitializeThreadFreezeInput(const Session &session,
                                            const ApplicationFaultNotification::Packet &packet,
                                            uint64_t receivedNs,
                                            FreezeFaultReportInput &input);
    ApplicationFaultNotification::Response
    HandleThreadFreeze(Session &session, const ApplicationFaultNotification::Packet &packet, uint64_t receivedNs);
    Session *FindSessionLocked(uint64_t bindingToken);
    bool FreezeJobStillValid(const Job &job);
    static bool LifecycleStillValid(const Session &session, const FreezeFaultReportInput &input);
    void CompleteLifecycleOnSession(Session &session, uint64_t abilityToken, int32_t state);
    void QueueLifecycleJobLocked(Session &session,
                                 Session::AbilityState &ability,
                                 ApplicationFaultNotification::Phase targetPhase,
                                 uint64_t deadline,
                                 uint64_t nowNs,
                                 uint64_t realtimeNs);
    uint64_t CheckLifecycleAbilityLocked(Session &session, Session::AbilityState &ability, uint64_t nowNs);
    static ApplicationFaultNotification::Status ValidateThreadFreezePacket(
        const Session &session, const ApplicationFaultNotification::Packet &packet, uint64_t receivedNs);
    ApplicationFaultNotification::Status
    GateNewThreadFreezeLocked(const Session &session, const ApplicationFaultNotification::Packet &packet,
                              uint64_t receivedNs);
    static ApplicationFaultNotification::Status CheckThreadFreezePhase(
        ApplicationFaultNotification::Phase lastPhase, ApplicationFaultNotification::Phase packetPhase);
    ApplicationFaultNotification::Status
    AdmitAndEnqueueThreadFreezeLocked(Session &session, const ApplicationFaultNotification::Packet &packet,
                                      uint64_t eventId, uint64_t receivedNs);
    void RunJob(Job &job);
    std::deque<Job> jobs_;
    bool hasActiveJob_ = false;
    uint64_t activeBindingToken_ = 0;
    uint64_t activeEpoch_ = 0;
    bool activeThreadFreeze_ = false;
#endif // SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
#if defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE) || defined(HICOLLIE_LITE_KERNEL_HEARTBEAT_ENABLE)
    void Work();
    bool IdleWaitLocked(std::unique_lock<std::mutex> &lock, uint64_t seenWakeSeq, uint64_t earliestNs);
    std::condition_variable jobsReady_;
    std::thread worker_;
    uint64_t wakeSeq_ = 0;
    bool workerReady_ = false;
    bool stopping_ = false;
#endif
};
} // namespace OHOS
#endif // OHOS_APPLICATION_FAULT_MANAGER_H
