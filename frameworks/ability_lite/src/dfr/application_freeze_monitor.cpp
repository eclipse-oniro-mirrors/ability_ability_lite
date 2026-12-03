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
#include "dfr/application_freeze_monitor.h"
#include "dfr/application_fault_client.h"
#include "ability_event_handler.h"
#include <chrono>
#include <ctime>

namespace OHOS {
namespace {
using Phase = ApplicationFaultNotification::Phase;
constexpr uint64_t WARNING_NS = static_cast<uint64_t>(APPLICATION_THREAD_FREEZE_WARNING_MS) * 1000000ULL;
constexpr uint64_t TIMEOUT_NS = static_cast<uint64_t>(APPLICATION_THREAD_FREEZE_TIMEOUT_MS) * 1000000ULL;
constexpr int CLOCK_RETRY_MS = 10; // pause between clock_gettime retries
constexpr size_t WORKER_STACK_BYTES = 128 * 1024;

uint64_t NowNs()
{
    timespec now{};
    return clock_gettime(CLOCK_MONOTONIC, &now) == 0 ? static_cast<uint64_t>(now.tv_sec) * 1000000000ULL + now.tv_nsec
                                                     : 0;
}
} // namespace

ApplicationFreezeMonitor &ApplicationFreezeMonitor::GetInstance()
{
    static ApplicationFreezeMonitor instance;
    return instance;
}

bool ApplicationFreezeMonitor::Start(AbilityEventHandler &mainEventHandler)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (workerStarted_) {
        return false; // only the process integration owns Start/Stop
    }
    handler_ = &mainEventHandler;
    stopping_ = false;
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, WORKER_STACK_BYTES);
    const int started = pthread_create(&worker_, &attributes, Run, this);
    pthread_attr_destroy(&attributes);
    if (started != 0) {
        stopping_ = true;
        handler_ = nullptr;
        return false;
    }
    workerStarted_ = true;
    return true;
}

void ApplicationFreezeMonitor::Pause()
{
    paused_ = true;
    outstanding_ = false;
    warningSent_ = false;
    fullSent_ = false;
}

bool ApplicationFreezeMonitor::Stopping()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return stopping_;
}

void ApplicationFreezeMonitor::BeginLifecycle()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (pendingLifecycles_++ == 0) {
        ++generation_;
    }
    Pause();
    cv_.notify_all();
}

void ApplicationFreezeMonitor::CompleteLifecycle(bool foreground)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (pendingLifecycles_ == 0) {
        return;
    }
    --pendingLifecycles_;
    paused_ = stopping_ || pendingLifecycles_ != 0 || !foreground;
    if (!paused_) {
        nextPostNs_ = 0; // start a fresh interval after the real callback
    }
    cv_.notify_all();
}

void ApplicationFreezeMonitor::CompleteProbe(uint64_t generation, uint64_t probeId)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (paused_ || stopping_ || !outstanding_ || generation != generation_ || probeId != probe_.probeId) {
        return;
    }
    outstanding_ = false;
    warningSent_ = false;
    fullSent_ = false;
    cv_.notify_all();
}

void *ApplicationFreezeMonitor::Run(void *context)
{
    static_cast<ApplicationFreezeMonitor *>(context)->Loop();
    return nullptr;
}

bool ApplicationFreezeMonitor::ArmProbeLocked(uint64_t now, Probe &postProbe)
{
    if (paused_ || outstanding_ || now < nextPostNs_) {
        return false;
    }
    if (now > UINT64_MAX - TIMEOUT_NS || nextProbeId_ == UINT64_MAX) {
        nextPostNs_ = UINT64_MAX;
        return false;
    }
    probe_ = {};
    probe_.generation = generation_;
    probe_.probeId = nextProbeId_++;
    probe_.startedNs = now;
    warningSent_ = false;
    fullSent_ = false;
    outstanding_ = true;
    nextPostNs_ = now + WARNING_NS;
    postProbe = probe_;
    return true;
}

bool ApplicationFreezeMonitor::CollectDuePhaseLocked(uint64_t now, Probe &probe, Phase &sendPhase,
                                                     uint64_t &observedNs)
{
    if (paused_ || !outstanding_) {
        return false;
    }
    if (!warningSent_ && now >= probe_.startedNs + WARNING_NS) {
        warningSent_ = true;
        probe = probe_;
        sendPhase = Phase::WARNING;
        observedNs = now;
        return true;
    }
    if (warningSent_ && !fullSent_ && now >= probe_.startedNs + TIMEOUT_NS) {
        fullSent_ = true;
        probe = probe_;
        sendPhase = Phase::FULL;
        observedNs = now;
        return true;
    }
    return false;
}

void ApplicationFreezeMonitor::WaitForNextEventLocked(std::unique_lock<std::mutex> &lock, uint64_t now)
{
    uint64_t wakeAtNs = UINT64_MAX;
    if (!paused_) {
        if (!outstanding_) {
            wakeAtNs = nextPostNs_;
        } else if (!warningSent_) {
            wakeAtNs = probe_.startedNs + WARNING_NS;
        } else if (!fullSent_) {
            wakeAtNs = probe_.startedNs + TIMEOUT_NS;
        }
    }
    if (wakeAtNs == UINT64_MAX) {
        cv_.wait(lock);
        return;
    }
    const uint64_t waitNs = wakeAtNs > now ? wakeAtNs - now : 1;
    cv_.wait_for(lock, std::chrono::nanoseconds(waitNs));
}

void ApplicationFreezeMonitor::Loop()
{
    while (!Stopping()) {
        Probe probe{};
        Phase sendPhase = Phase::NONE;
        uint64_t observedNs = 0;
        Probe postProbe{};
        bool doPost = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            while (!stopping_) {
                const uint64_t now = NowNs();
                if (now == 0) {
                    cv_.wait_for(lock, std::chrono::milliseconds(CLOCK_RETRY_MS));
                    continue;
                }
                if (ArmProbeLocked(now, postProbe)) {
                    doPost = true;
                    break;
                }
                if (CollectDuePhaseLocked(now, probe, sendPhase, observedNs)) {
                    break;
                }
                WaitForNextEventLocked(lock, now);
            }
        }
        if (doPost) {
            // Public PostTask has no admission result. A dropped/full queue and a stalled
            // queue are both non-responses; no new queue interface or task metadata.
            handler_->PostTask([this, postProbe] { CompleteProbe(postProbe.generation, postProbe.probeId); });
        } else if (sendPhase != Phase::NONE) {
            (void)ApplicationFaultClient::GetInstance().SubmitThreadFreeze(sendPhase, probe.probeId, probe.startedNs,
                                                                           observedNs);
        }
    }
}

void ApplicationFreezeMonitor::Stop()
{
    pthread_t worker{};
    bool join = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        ++generation_;
        pendingLifecycles_ = 0;
        Pause();
        cv_.notify_all();
        if (workerStarted_) {
            worker = worker_;
            workerStarted_ = false;
            join = true;
        }
    }
    if (join) {
        pthread_join(worker, nullptr);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    handler_ = nullptr;
}
} // namespace OHOS
