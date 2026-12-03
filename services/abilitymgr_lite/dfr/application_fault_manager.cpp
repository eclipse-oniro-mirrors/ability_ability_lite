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
#include "dfr/application_fault_manager.h"

#ifdef HICOLLIE_LITE_KERNEL_HEARTBEAT_ENABLE
#include "core_process_kernel_heartbeat.h"
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <ctime>
#include <unistd.h>

#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
#include "ability_state.h"
#include <cerrno>
#include <climits>
#include <exception>
#include "hicollie_fault_reporter.h"
#include "dfr/application_process_context.h"
#endif
#include <system_error>
#if defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE) && defined(APPLICATION_JAVASCRIPT_HISYSEVENT_ENABLE)
#include <fcntl.h>
#endif

namespace OHOS {
namespace {
#if defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE) || defined(HICOLLIE_LITE_KERNEL_HEARTBEAT_ENABLE)
uint64_t ClockNs(clockid_t clock)
{
    timespec value{};
    return clock_gettime(clock, &value) == 0 ? static_cast<uint64_t>(value.tv_sec) * 1000000000ULL + value.tv_nsec : 0;
}

uint64_t NowNs()
{
    return ClockNs(CLOCK_MONOTONIC);
}
#endif

#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
using namespace ApplicationFaultNotification;

// requestId mixes the notification phase into the top bits of the event id.
constexpr int PHASE_REQUEST_ID_SHIFT = 56;

bool ValidProcessOwner(pid_t pid, uid_t uid)
{
    if (pid <= 0) {
        return false;
    }
    const std::string path = "/proc/" + std::to_string(pid) + "/task/" + std::to_string(pid);
    struct stat info {};
    return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode) && info.st_uid == uid;
}
#endif

#if defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE) && defined(APPLICATION_JAVASCRIPT_HISYSEVENT_ENABLE)
void CaptureJavascriptProcessName(pid_t pid, uid_t uid, std::array<char, EVENT_PROCESS_NAME_BYTES> &name)
{
    name.fill(0);
    if (!ValidProcessOwner(pid, uid)) {
        return;
    }
    const std::string path = "/proc/" + std::to_string(pid) + "/comm";
    const int descriptor = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (descriptor < 0) {
        return;
    }
    const ssize_t bytes = read(descriptor, name.data(), name.size() - 1);
    close(descriptor);
    if (bytes <= 0 || !ValidProcessOwner(pid, uid)) {
        name.fill(0);
        return;
    }
    if (name[static_cast<size_t>(bytes) - 1] == '\n') {
        name[static_cast<size_t>(bytes) - 1] = 0;
    }
}
#endif

#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
uint64_t FreezeCaptureDeadline(uint64_t observedNs)
{
    constexpr uint64_t budget = 3000000000ULL;
    return observedNs != 0 && observedNs <= UINT64_MAX - budget ? observedNs + budget : 0;
}

void CaptureFreeze(pid_t pid,
                   uid_t uid,
                   uint32_t tid,
                   uint64_t observedNs,
                   uint64_t realtimeNs,
                   uint64_t eventId,
                   Phase phase,
                   bool lifecycle,
                   std::string &raw,
                   ApplicationFreezeCaptureEvidence &capture)
{
    auto &input = capture.input;
    input.pid = pid;
    input.uid = uid;
    input.tid = tid;
    input.observedMonotonicNs = observedNs;
    input.reportedRealtimeNs = realtimeNs;
    input.captureDeadlineNs = FreezeCaptureDeadline(observedNs);
    const char *label = lifecycle ? "application-lifecycle" : "application-main-queue";
    input.name.fill(0);
    std::copy(label, label + std::strlen(label), input.name.begin());
    input.requestId = eventId ^ (static_cast<uint64_t>(phase) << PHASE_REQUEST_ID_SHIFT);
    if (input.requestId == 0) {
        input.requestId = observedNs;
    }
    capture.process.status = -ESRCH;
    if (ValidProcessOwner(pid, uid)) {
        capture.process = phase == Phase::FULL
                              ? HiviewDFX::Lite::HiCollieFaultReporter::CaptureProcessAndBinder(input)
                              : HiviewDFX::Lite::HiCollieFaultReporter::CaptureProcessStack(input);
        raw = capture.process.text;
        if (!ValidProcessOwner(pid, uid)) {
            capture.process = {};
            raw.clear();
            capture.process.status = -ESTALE;
        }
    }
}

void CaptureApplicationFreeze(FreezeFaultReportInput &input,
                              std::string &stack,
                              ApplicationFreezeCaptureEvidence &capture)
{
    CaptureFreeze(input.pid, input.uid, input.targetTid, input.observedMonotonicNs, input.receivedRealtimeNs,
                  input.eventId, input.phase, input.lifecycle, stack, capture);
    input.captureResult = capture.process.status;
    input.captureComplete = capture.process.complete;
    input.captureStartedMonotonicNs = capture.process.beginNs;
    input.captureEndedMonotonicNs = capture.process.endNs;
}

bool SameProcessThread(pid_t pid, uint32_t tid)
{
    if (tid == 0 || tid > INT_MAX) {
        return false;
    }
    if (syscall(SYS_tgkill, pid, static_cast<pid_t>(tid), 0) == 0) {
        return true;
    }
    // Linux 5.10/6.6 resolve the TID and compare its TGID before the signal-0
    // permission check. EPERM therefore still proves membership for an ability
    // manager service UID that cannot signal an application UID.
    return errno == EPERM;
}

Status AdmitFreeze(const HiviewDFX::Lite::FreezeReportKey &key, bool full, uint64_t receivedNs)
{
    using Result = HiviewDFX::Lite::FreezeReportCache::Result;
    const auto result = HiviewDFX::Lite::FreezeReportCache::Receive(key, full, receivedNs);
    if ((!full && result == Result::ACCEPTED) ||
        (full && (result == Result::FULL_CLAIMED || result == Result::MISSING))) {
        return Status::ACCEPTED;
    }
    return result == Result::LIMIT ? Status::BUSY : Status::INVALID_ARGUMENT;
}

ApplicationProcessContext CaptureProcessContext(pid_t pid, uid_t uid)
{
    ApplicationProcessContext context;
    if (!ValidProcessOwner(pid, uid)) {
        context.status = ApplicationProcessContextStatus::NOT_FOUND;
        return context;
    }
    context = ApplicationProcessContextReader::Capture(pid, pid);
    if (!ValidProcessOwner(pid, uid)) {
        context = {};
        context.status = ApplicationProcessContextStatus::STALE;
    }
    return context;
}
#endif
} // namespace

#if defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE) || defined(HICOLLIE_LITE_KERNEL_HEARTBEAT_ENABLE)
ApplicationFaultManager::ApplicationFaultManager()
{
#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
    // Construct the worker dependency first so it outlives Stop/join at exit.
    (void)HiviewDFX::Lite::FreezeReportCache::HasPending();
#endif
#ifdef HICOLLIE_LITE_KERNEL_HEARTBEAT_ENABLE
    std::lock_guard<std::mutex> lock(mutex_);
    (void)EnsureWorkerLocked();
#endif
}

ApplicationFaultManager &ApplicationFaultManager::GetInstance()
{
    static ApplicationFaultManager instance;
    return instance;
}

ApplicationFaultManager::~ApplicationFaultManager()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    jobsReady_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
#ifdef HICOLLIE_LITE_KERNEL_HEARTBEAT_ENABLE
    HiviewDFX::Lite::StopCoreProcessKernelHeartbeat();
#endif
}

bool ApplicationFaultManager::EnsureWorkerLocked()
{
    if (stopping_) {
        return false;
    }
    if (workerReady_) {
        return true;
    }
    try {
        worker_ = std::thread(&ApplicationFaultManager::Work, this);
        workerReady_ = true;
    } catch (const std::system_error &) {
        workerReady_ = false;
    }
    return workerReady_;
}
#endif

#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
bool ApplicationFaultManager::Bind(uint64_t bindingToken,
                                   pid_t pid,
                                   uid_t uid,
                                   const char *bundleName,
                                   const char *versionName,
                                   int32_t versionCode,
                                   bool isSystemApp)
{
    if (bindingToken == 0 || pid <= 0) {
        return false;
    }
    constexpr size_t maxBundleBytes = sizeof(ApplicationFaultIdentity::bundleName);
    constexpr size_t maxVersionBytes = sizeof(ApplicationFaultIdentity::versionName);
    if (bundleName == nullptr || bundleName[0] == '\0' || strnlen(bundleName, maxBundleBytes) >= maxBundleBytes ||
        (versionName != nullptr && strnlen(versionName, maxVersionBytes) >= maxVersionBytes)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    Session *freeSlot = nullptr;
    for (auto &session : sessions_) {
        if (session.bindingToken == bindingToken ||
            (session.bindingToken != 0 && session.pid == pid && session.uid == uid)) {
            return false;
        }
        if (freeSlot == nullptr && session.bindingToken == 0) {
            freeSlot = &session;
        }
    }
    if (freeSlot == nullptr) {
        return false;
    }
    const uint64_t epoch = ++nextEpoch_ != 0 ? nextEpoch_ : ++nextEpoch_;
    *freeSlot = Session();
    freeSlot->epoch = epoch;
    freeSlot->bindingToken = bindingToken;
    freeSlot->pid = pid;
    freeSlot->uid = uid;
    const size_t bundleLen = std::strlen(bundleName) + 1;
    std::copy(bundleName, bundleName + bundleLen, freeSlot->identity.bundleName.begin());
    if (versionName != nullptr) {
        const size_t versionLen = std::strlen(versionName) + 1;
        std::copy(versionName, versionName + versionLen, freeSlot->identity.versionName.begin());
    }
    freeSlot->identity.versionCode = versionCode;
    freeSlot->identity.hasVersionCode = versionCode >= 0;
    freeSlot->identity.isSystemApp = isSystemApp;
    if (!EnsureWorkerLocked()) {
        *freeSlot = Session();
        return false;
    }
    return true;
}

Response ApplicationFaultManager::Handle(IpcIo *request, pid_t pid, uid_t uid)
{
    Response response;
    const uint64_t receivedNs = NowNs();
    Packet packet;
    if (!ReadPacket(request, packet)) {
        return response;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &session : sessions_) {
        if (session.bindingToken == packet.bindingToken) {
            if (session.pid != pid || session.uid != uid) {
                response.status = Status::PERMISSION_DENIED;
                return response;
            }
            if (packet.faultType == FaultType::THREAD_FREEZE) {
                response = HandleThreadFreeze(session, packet, receivedNs);
            } else {
                response = HandleJavascript(session, packet, receivedNs);
            }
            return response;
        }
    }
    response.status = Status::PERMISSION_DENIED;
    return response;
}

void ApplicationFaultManager::Unbind(uint64_t bindingToken)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &session : sessions_) {
        if (session.bindingToken == bindingToken) {
            session = Session();
        }
    }
}

void ApplicationFaultManager::BeginLifecycle(uint64_t bindingToken, uint64_t abilityToken)
{
    if (bindingToken == 0 || abilityToken == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &session : sessions_) {
        if (session.bindingToken != bindingToken) {
            continue;
        }
        Session::AbilityState *freeState = nullptr;
        Session::AbilityState *target = nullptr;
        for (auto &ability : session.abilityStates) {
            if (ability.abilityToken == abilityToken) {
                target = &ability;
                break;
            }
            if (freeState == nullptr && ability.abilityToken == 0) {
                freeState = &ability;
            }
        }
        if (target == nullptr) {
            target = freeState;
        }
        if (target == nullptr || target->pendingCount == UINT8_MAX || session.stateCoverageLost) {
            session.stateCoverageLost = true;
            return;
        }
        const bool firstPending = target->pendingCount == 0;
        target->abilityToken = abilityToken;
        ++target->pendingCount;
        if (firstPending && workerReady_ && !stopping_) {
            const uint64_t started = ClockNs(CLOCK_MONOTONIC);
            const uint64_t warningNs = static_cast<uint64_t>(APPLICATION_LIFECYCLE_WARNING_MS) * 1000000ULL;
            const uint64_t timeoutNs = static_cast<uint64_t>(APPLICATION_LIFECYCLE_TIMEOUT_MS) * 1000000ULL;
            if (started != 0 && started <= UINT64_MAX - timeoutNs) {
                target->lifecycleArmed = true;
                target->lifecycleStartedNs = started;
                target->lifecycleWarningDeadlineNs = started + warningNs;
                target->lifecycleTimeoutDeadlineNs = started + timeoutNs;
                target->lifecycleEventId = ++nextEventId_ != 0 ? nextEventId_ : ++nextEventId_;
                target->lifecycleLaunching = target->state < 0;
                target->lifecyclePhase = Phase::NONE;
                ++wakeSeq_;
                jobsReady_.notify_all();
            }
        }
        return;
    }
}

ApplicationFaultManager::Session *ApplicationFaultManager::FindSessionLocked(uint64_t bindingToken)
{
    for (auto &session : sessions_) {
        if (session.bindingToken == bindingToken) {
            return &session;
        }
    }
    return nullptr;
}

void ApplicationFaultManager::CompleteLifecycle(uint64_t bindingToken, uint64_t abilityToken, int32_t state)
{
    if (bindingToken == 0 || abilityToken == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    Session *session = FindSessionLocked(bindingToken);
    if (session == nullptr) {
        return;
    }
    CompleteLifecycleOnSession(*session, abilityToken, state);
}

void ApplicationFaultManager::CompleteLifecycleOnSession(Session &session, uint64_t abilityToken, int32_t state)
{
    for (auto &ability : session.abilityStates) {
        if (ability.abilityToken != abilityToken) {
            continue;
        }
        const bool completedTransition = ability.pendingCount != 0;
        if (completedTransition) {
            --ability.pendingCount;
        }
        if (completedTransition && ability.pendingCount == 0) {
            ability.lifecycleArmed = false;
            ability.lifecyclePhase = Phase::COMPLETED;
        }
        if (state == STATE_INITIAL && ability.pendingCount == 0) {
            ability = Session::AbilityState{};
        } else {
            ability.state = state;
        }
        return;
    }
    if (state == STATE_INITIAL) {
        return;
    }
    for (auto &ability : session.abilityStates) {
        if (ability.abilityToken == 0) {
            ability.abilityToken = abilityToken;
            ability.state = state;
            ability.pendingCount = 0;
            return;
        }
    }
    session.stateCoverageLost = true;
}

void ApplicationFaultManager::RemoveAbility(uint64_t bindingToken, uint64_t abilityToken)
{
    if (bindingToken == 0 || abilityToken == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    Session *session = FindSessionLocked(bindingToken);
    if (session == nullptr) {
        return;
    }
    for (auto &ability : session->abilityStates) {
        if (ability.abilityToken == abilityToken) {
            ability = Session::AbilityState{};
            return;
        }
    }
}

int8_t ApplicationFaultManager::Foreground(const Session &session)
{
    if (session.stateCoverageLost) {
        return -1;
    }
    bool foreground = false;
    bool background = false;
    bool unknown = false;
    for (const auto &ability : session.abilityStates) {
        if (ability.abilityToken == 0) {
            continue;
        }
        if (ability.pendingCount != 0) {
            return -1;
        }
        if (ability.state == STATE_ACTIVE || ability.state == STATE_INACTIVE) {
            foreground = true;
        } else if (ability.state == STATE_BACKGROUND) {
            background = true;
        } else {
            unknown = true;
        }
    }
    if (unknown) {
        return -1;
    }
    if (foreground) {
        return 1;
    }
    return background ? 0 : -1;
}

size_t ApplicationFaultManager::TotalJobsLocked() const
{
    return jobs_.size() + (hasActiveJob_ ? 1U : 0U);
}

void ApplicationFaultManager::InitializeJob(Job &job, const Session &session)
{
    job.bindingToken = session.bindingToken;
    job.epoch = session.epoch;
}

bool ApplicationFaultManager::TakeNextJobLocked(Job &out)
{
    if (jobs_.empty()) {
        return false;
    }
    auto full = jobs_.end();
    auto warning = jobs_.end();
    auto js = jobs_.end();
    std::array<uint64_t, MAX_JOBS> warningEvents{};
    size_t warningCount = 0;
    for (auto it = jobs_.begin(); it != jobs_.end(); ++it) {
        if (!it->freezeJob) {
            if (js == jobs_.end()) {
                js = it;
            }
            continue;
        }
        if (it->freezeInput.phase == Phase::WARNING) {
            if (warningCount < warningEvents.size()) {
                warningEvents[warningCount++] = it->freezeInput.eventId;
            }
            if (warning == jobs_.end()) {
                warning = it;
            }
            continue;
        }
        bool blockedByWarning = false;
        for (size_t i = 0; i < warningCount; ++i) {
            if (warningEvents[i] == it->freezeInput.eventId) {
                blockedByWarning = true;
                break;
            }
        }
        if (!blockedByWarning && full == jobs_.end()) {
            full = it;
        }
    }
    auto chosen = full != jobs_.end() ? full : (warning != jobs_.end() ? warning : js);
    out = std::move(*chosen);
    jobs_.erase(chosen);
    hasActiveJob_ = true;
    activeBindingToken_ = out.bindingToken;
    activeEpoch_ = out.epoch;
    activeThreadFreeze_ = out.freezeJob && !out.freezeInput.lifecycle;
    return true;
}

void ApplicationFaultManager::QueueLifecycleJobLocked(Session &session, Session::AbilityState &ability,
                                                      Phase targetPhase, uint64_t deadline, uint64_t nowNs,
                                                      uint64_t realtimeNs)
{
    HiviewDFX::Lite::FreezeReportKey key;
    key.pid = session.pid;
    key.uid = session.uid;
    key.eventId = ability.lifecycleEventId;
    if (AdmitFreeze(key, targetPhase == Phase::FULL, nowNs) != Status::ACCEPTED) {
        ability.lifecycleArmed = false;
        ability.lifecyclePhase = Phase::COMPLETED;
        return;
    }
    Job job;
    auto &input = job.freezeInput;
    input.lifecycle = true;
    input.cacheKey = key;
    input.identity = session.identity;
    input.eventId = ability.lifecycleEventId;
    input.startedMonotonicNs = ability.lifecycleStartedNs;
    input.deadlineMonotonicNs = deadline;
    input.observedMonotonicNs = nowNs;
    input.receivedRealtimeNs = realtimeNs;
    input.probeId = ability.abilityToken;
    input.launching = ability.lifecycleLaunching;
    input.foreground = Foreground(session);
    input.pid = session.pid;
    input.uid = session.uid;
    input.targetTid = static_cast<uint32_t>(session.pid);
    input.phase = targetPhase;
    InitializeJob(job, session);
    job.freezeJob = true;
    jobs_.push_back(std::move(job));
    ability.lifecyclePhase = targetPhase;
    if (targetPhase == Phase::FULL) {
        ability.lifecycleArmed = false;
    }
}

uint64_t ApplicationFaultManager::CheckLifecycleAbilityLocked(Session &session, Session::AbilityState &ability,
                                                              uint64_t nowNs)
{
    uint64_t earliest = UINT64_MAX;
    while (ability.lifecycleArmed && ability.pendingCount != 0 && ability.lifecyclePhase != Phase::COMPLETED &&
           ability.lifecyclePhase != Phase::FULL) {
        const Phase targetPhase = ability.lifecyclePhase == Phase::NONE ? Phase::WARNING : Phase::FULL;
        const uint64_t deadline = targetPhase == Phase::WARNING ? ability.lifecycleWarningDeadlineNs
                                                                : ability.lifecycleTimeoutDeadlineNs;
        if (deadline == 0 || nowNs < deadline) {
            if (deadline != 0) {
                earliest = std::min(earliest, deadline);
            }
            break;
        }
        if (TotalJobsLocked() >= MAX_JOBS) {
            earliest = std::min(earliest, deadline);
            break;
        }
        const uint64_t realtimeNs = ClockNs(CLOCK_REALTIME);
        if (realtimeNs == 0) {
            break;
        }
        QueueLifecycleJobLocked(session, ability, targetPhase, deadline, nowNs, realtimeNs);
    }
    return earliest;
}

uint64_t ApplicationFaultManager::CheckLifecycleDeadlinesLocked(uint64_t nowNs)
{
    uint64_t earliest = UINT64_MAX;
    if (stopping_ || !workerReady_ || nowNs == 0) {
        return earliest;
    }
    for (auto &session : sessions_) {
        if (session.bindingToken == 0) {
            continue;
        }
        for (auto &ability : session.abilityStates) {
            earliest = std::min(earliest, CheckLifecycleAbilityLocked(session, ability, nowNs));
        }
    }
    return earliest;
}
void ApplicationFaultManager::InitializeThreadFreezeInput(const Session &session,
                                                          const Packet &packet,
                                                          uint64_t receivedNs,
                                                          FreezeFaultReportInput &input)
{
    input = FreezeFaultReportInput();
    input.lifecycle = false;
    input.identity = session.identity;
    input.eventId = session.freezeEventId;
    input.phase = packet.phase;
    input.pid = session.pid;
    input.uid = session.uid;
    input.targetTid = packet.targetTid;
    input.foreground = Foreground(session);
    input.probeId = packet.probeId;
    input.observedMonotonicNs = packet.observedMonotonicNs;
    input.notificationDelayNs = receivedNs > packet.observedMonotonicNs ? receivedNs - packet.observedMonotonicNs : 0;
    input.lateCapture =
        input.notificationDelayNs > static_cast<uint64_t>(APPLICATION_THREAD_FREEZE_MAX_ACTIONABLE_LAG_MS) * 1000000ULL;
}

Status ApplicationFaultManager::ValidateThreadFreezePacket(const Session &session, const Packet &packet,
                                                           uint64_t receivedNs)
{
    if (packet.targetTid != static_cast<uint32_t>(session.pid) || packet.probeId == 0 ||
        packet.startedMonotonicNs == 0 || packet.observedMonotonicNs < packet.startedMonotonicNs ||
        packet.observedMonotonicNs > receivedNs + 1000000000ULL ||
        (packet.phase != Phase::WARNING && packet.phase != Phase::FULL) || packet.payloadBytes != 0 ||
        !SameProcessThread(session.pid, packet.targetTid)) {
        return Status::INVALID_ARGUMENT;
    }
    return Status::ACCEPTED;
}

Status ApplicationFaultManager::GateNewThreadFreezeLocked(const Session &session, const Packet &packet,
                                                          uint64_t receivedNs)
{
    if (hasActiveJob_ && activeBindingToken_ == session.bindingToken && activeEpoch_ == session.epoch &&
        activeThreadFreeze_) {
        return Status::BUSY;
    }
    for (const auto &job : jobs_) {
        if (job.bindingToken == session.bindingToken && job.epoch == session.epoch && job.freezeJob &&
            !job.freezeInput.lifecycle) {
            return Status::BUSY;
        }
    }
    if (session.freezeLastPhase != Phase::NONE && receivedNs >= session.lastFreezeEventNs &&
        receivedNs - session.lastFreezeEventNs < 60000000000ULL) {
        return Status::BUSY;
    }
    return Status::ACCEPTED;
}

Status ApplicationFaultManager::CheckThreadFreezePhase(Phase lastPhase, Phase packetPhase)
{
    const bool valid = (packetPhase == Phase::WARNING && lastPhase == Phase::NONE) ||
                       (packetPhase == Phase::FULL && (lastPhase == Phase::NONE || lastPhase == Phase::WARNING));
    return valid ? Status::ACCEPTED : Status::INVALID_ARGUMENT;
}

Status ApplicationFaultManager::AdmitAndEnqueueThreadFreezeLocked(Session &session, const Packet &packet,
                                                                  uint64_t eventId, uint64_t receivedNs)
{
    const uint64_t realtimeNs = ClockNs(CLOCK_REALTIME);
    if (realtimeNs == 0) {
        return Status::BUSY;
    }
    HiviewDFX::Lite::FreezeReportKey key;
    key.pid = session.pid;
    key.uid = session.uid;
    key.eventId = eventId;
    const Status admission = AdmitFreeze(key, packet.phase == Phase::FULL, receivedNs);
    if (admission != Status::ACCEPTED) {
        return admission;
    }
    Job job;
    InitializeThreadFreezeInput(session, packet, receivedNs, job.freezeInput);
    job.freezeInput.startedMonotonicNs = packet.startedMonotonicNs;
    job.freezeInput.cacheKey = key;
    job.freezeInput.receivedRealtimeNs = realtimeNs;
    InitializeJob(job, session);
    job.freezeJob = true;
    jobs_.push_back(std::move(job));
    session.freezeLastPhase = packet.phase;
    session.lastFreezeEventNs = receivedNs;
    ++wakeSeq_;
    jobsReady_.notify_all();
    return Status::ACCEPTED;
}

Response ApplicationFaultManager::HandleThreadFreeze(Session &session, const Packet &packet, uint64_t receivedNs)
{
    Response response;
    if (!workerReady_) {
        response.status = Status::BUSY;
        return response;
    }
    response.status = ValidateThreadFreezePacket(session, packet, receivedNs);
    if (response.status != Status::ACCEPTED) {
        return response;
    }
    const bool newEvent = session.freezeProbeId != packet.probeId;
    response.status = newEvent ? GateNewThreadFreezeLocked(session, packet, receivedNs)
                               : CheckThreadFreezePhase(session.freezeLastPhase, packet.phase);
    if (response.status != Status::ACCEPTED) {
        return response;
    }
    if (TotalJobsLocked() >= MAX_JOBS) {
        response.status = Status::BUSY;
        return response;
    }
    const uint64_t eventId = newEvent ? (++nextEventId_ != 0 ? nextEventId_ : ++nextEventId_) : session.freezeEventId;
    if (newEvent) {
        session.freezeProbeId = packet.probeId;
        session.freezeEventId = eventId;
    }
    response.status = AdmitAndEnqueueThreadFreezeLocked(session, packet, eventId, receivedNs);
    return response;
}

Response ApplicationFaultManager::HandleJavascript(Session &session, const Packet &packet, uint64_t receivedNs)
{
    (void)receivedNs;
    Response response;
    if (!workerReady_) {
        response.status = Status::BUSY;
        return response;
    }
    Job job;
    if (packet.faultType != FaultType::JAVASCRIPT_ERROR || packet.phase != Phase::FULL ||
        !SameProcessThread(session.pid, packet.targetTid) ||
        !ApplicationFaultNotification::ParseJavascriptPayload(packet.payload, packet.payloadBytes, job.input.error)) {
        response.status = Status::INVALID_ARGUMENT;
        return response;
    }
    const uint64_t realtimeNs = ClockNs(CLOCK_REALTIME);
    if (TotalJobsLocked() >= MAX_JOBS || realtimeNs == 0) {
        response.status = Status::BUSY;
        return response;
    }
    job.input.identity = session.identity;
    job.input.pid = session.pid;
    job.input.uid = session.uid;
    job.input.targetTid = packet.targetTid;
    job.input.foreground = Foreground(session);
    job.input.receivedRealtimeNs = realtimeNs;
    InitializeJob(job, session);
    job.freezeJob = false;
    jobs_.push_back(std::move(job));
    response.status = Status::ACCEPTED;
    ++wakeSeq_;
    jobsReady_.notify_all();
    return response;
}

ApplicationFaultWriteResult ApplicationFaultManager::ProcessFreezeJob(Job &job)
{
    if (!job.freezeInput.lifecycle && !FreezeJobStillValid(job)) {
        return ApplicationFaultWriteResult::FAILED;
    }
    if (job.freezeInput.lifecycle) {
        job.freezeInput.lateCapture |= !FreezeJobStillValid(job);
    }

    std::string stack;
    ApplicationFreezeCaptureEvidence capture;
    job.freezeInput.processContext = CaptureProcessContext(job.freezeInput.pid, job.freezeInput.uid);
    CaptureApplicationFreeze(job.freezeInput, stack, capture);

    if (job.freezeInput.lifecycle) {
        job.freezeInput.lateCapture |= !FreezeJobStillValid(job);
    } else if (!FreezeJobStillValid(job)) {
        return ApplicationFaultWriteResult::FAILED;
    }

    return ApplicationFaultReportWriter::WriteFreeze(job.freezeInput, stack,
                                                     job.freezeInput.phase == Phase::FULL ? &capture : nullptr);
}

bool ApplicationFaultManager::FreezeJobStillValid(const Job &job)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &session : sessions_) {
        if (session.bindingToken != job.bindingToken || session.epoch != job.epoch) {
            continue;
        }
        return job.freezeInput.lifecycle ? LifecycleStillValid(session, job.freezeInput)
                                         : (session.freezeProbeId == job.freezeInput.probeId &&
                                            session.freezeEventId == job.freezeInput.eventId);
    }
    // Accepted thread freeze evidence remains service-owned after detach.
    return !job.freezeInput.lifecycle;
}

bool ApplicationFaultManager::LifecycleStillValid(const Session &session, const FreezeFaultReportInput &input)
{
    for (const auto &ability : session.abilityStates) {
        if (ability.abilityToken == input.probeId && ability.lifecycleEventId == input.eventId &&
            ability.pendingCount != 0 && ability.lifecyclePhase != Phase::COMPLETED) {
            return true;
        }
    }
    return false;
}

ApplicationFaultWriteResult ApplicationFaultManager::ProcessJavascriptJob(Job &job)
{
#ifdef APPLICATION_JAVASCRIPT_HISYSEVENT_ENABLE
    CaptureJavascriptProcessName(job.input.pid, job.input.uid, job.input.eventProcessName);
#endif
    return ApplicationFaultReportWriter::WriteJavascriptError(job.input);
}

void ApplicationFaultManager::FinishJobLocked(const Job &job, ApplicationFaultWriteResult result)
{
    if (result == ApplicationFaultWriteResult::FAILED && job.freezeJob) {
        HiviewDFX::Lite::FreezeReportCache::Fail(job.freezeInput.cacheKey,
                                                 job.freezeInput.phase == Phase::WARNING
                                                     ? HiviewDFX::Lite::FreezeAbandonReason::HALF
                                                     : HiviewDFX::Lite::FreezeAbandonReason::FULL);
    }
    hasActiveJob_ = false;
    activeBindingToken_ = 0;
    activeEpoch_ = 0;
    activeThreadFreeze_ = false;
}

void ApplicationFaultManager::RunJob(Job &job)
{
    ApplicationFaultWriteResult result = ApplicationFaultWriteResult::FAILED;
    try {
        result = job.freezeJob ? ProcessFreezeJob(job) : ProcessJavascriptJob(job);
    } catch (const std::exception &) {
        result = ApplicationFaultWriteResult::FAILED;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    FinishJobLocked(job, result);
}
#endif // SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE

#if defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE) || defined(HICOLLIE_LITE_KERNEL_HEARTBEAT_ENABLE)
bool ApplicationFaultManager::IdleWaitLocked(std::unique_lock<std::mutex> &lock, uint64_t seenWakeSeq,
                                             uint64_t earliestNs)
{
    if (stopping_) {
        return true;
    }
    if (wakeSeq_ != seenWakeSeq) {
        return false;
    }
    uint64_t wakeAtNs = earliestNs;
#ifdef HICOLLIE_LITE_KERNEL_HEARTBEAT_ENABLE
    wakeAtNs = std::min(wakeAtNs, HiviewDFX::Lite::NextCoreProcessKernelHeartbeatDeadline());
#endif
#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
    wakeAtNs = std::min(wakeAtNs, HiviewDFX::Lite::FreezeReportCache::NextDeadline());
#endif
    const uint64_t now = NowNs();
    if (wakeAtNs == UINT64_MAX) {
        jobsReady_.wait(lock);
    } else if (wakeAtNs > now) {
        jobsReady_.wait_for(lock, std::chrono::nanoseconds(wakeAtNs - now));
    }
    return stopping_;
}

void ApplicationFaultManager::Work()
{
    for (;;) {
        uint64_t seenWakeSeq = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            seenWakeSeq = wakeSeq_;
        }
#ifdef HICOLLIE_LITE_KERNEL_HEARTBEAT_ENABLE
        HiviewDFX::Lite::PollCoreProcessKernelHeartbeat(NowNs());
#endif
#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
        HiviewDFX::Lite::FreezeReportCache::FlushWarnings(NowNs());
        Job next;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (!TakeNextJobLocked(next)) {
                if (IdleWaitLocked(lock, seenWakeSeq, CheckLifecycleDeadlinesLocked(NowNs()))) {
                    return;
                }
                continue;
            }
        }
        RunJob(next);
#else
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (IdleWaitLocked(lock, seenWakeSeq, UINT64_MAX)) {
                return;
            }
        }
#endif
    }
}
#endif
} // namespace OHOS
