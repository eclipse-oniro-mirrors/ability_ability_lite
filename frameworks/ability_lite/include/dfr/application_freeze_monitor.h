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
#ifndef OHOS_APPLICATION_FREEZE_MONITOR_H
#define OHOS_APPLICATION_FREEZE_MONITOR_H

#include "dfr/application_fault_notification.h"

#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <pthread.h>
#endif

namespace OHOS {
class AbilityEventHandler;

#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
// Process-owned integration: a posted completion probes the main queue without
// changing EventHandler, timed directly on this worker's condition variable.
class ApplicationFreezeMonitor final {
public:
    static ApplicationFreezeMonitor &GetInstance();
    bool Start(AbilityEventHandler &mainEventHandler);
    void Stop(); // joins the poller before the owner destroys mainEventHandler
    void BeginLifecycle();
    void CompleteLifecycle(bool foreground);

private:
    ApplicationFreezeMonitor() = default;
    struct Probe {
        uint64_t generation = 0;
        uint64_t probeId = 0;
        uint64_t startedNs = 0;
    };
    static void *Run(void *context);
    void CompleteProbe(uint64_t generation, uint64_t probeId);
    void Pause(); // mutex_ held
    bool Stopping(); // locks mutex_
    bool ArmProbeLocked(uint64_t now, Probe &postProbe);
    bool CollectDuePhaseLocked(uint64_t now, Probe &probe, ApplicationFaultNotification::Phase &sendPhase,
                               uint64_t &observedNs);
    void WaitForNextEventLocked(std::unique_lock<std::mutex> &lock, uint64_t now);
    void Loop();

    std::mutex mutex_;
    std::condition_variable cv_;
    AbilityEventHandler *handler_ = nullptr;
    Probe probe_{};
    uint64_t generation_ = 1;
    uint64_t nextProbeId_ = 1;
    uint64_t nextPostNs_ = 0;
    uint32_t pendingLifecycles_ = 0;
    bool paused_ = true;
    bool outstanding_ = false;
    bool warningSent_ = false;
    bool fullSent_ = false;
    pthread_t worker_{};
    bool workerStarted_ = false;
    bool stopping_ = true;
};
#else
class ApplicationFreezeMonitor final {
public:
    static ApplicationFreezeMonitor &GetInstance()
    {
        static ApplicationFreezeMonitor instance;
        return instance;
    }
    bool Start(AbilityEventHandler &)
    {
        return true;
    }
    void Stop() {}
    void BeginLifecycle() {}
    void CompleteLifecycle(bool) {}
};
#endif
} // namespace OHOS
#endif
