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
#include "application_fault_event_reporter.h"
#include "fault_log_file_return.h"
#include "util/abilityms_log.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstring>
#include <ctime>
#include <string>
#include <unistd.h>
#include "hisysevent_c.h"

namespace OHOS {
namespace {
constexpr size_t MAX_MODULE_BYTES = 256;
constexpr size_t MAX_PROCESS_BYTES = 64;
constexpr size_t MAX_REASON_BYTES = 128;
constexpr size_t MAX_MESSAGE_BYTES = 256;
constexpr size_t MAX_PATH_BYTES = 4095;
constexpr size_t MAX_PARAMETERS = 12;
constexpr unsigned char MIN_PRINTABLE_BYTE = 0x20;
constexpr unsigned char DELETE_BYTE = 0x7F;
constexpr uint64_t NANOS_PER_SECOND = 1000000000ULL;
constexpr char PATH_SEPARATOR = '/';
constexpr int8_t FOREGROUND_UNKNOWN = -1;
constexpr int8_t FOREGROUND_FOREGROUND = 1;

bool BoundedText(const std::string &value, size_t maximum)
{
    if (value.size() > maximum) {
        return false;
    }
    for (unsigned char byte : value) {
        if (byte < MIN_PRINTABLE_BYTE || byte == DELETE_BYTE) {
            return false;
        }
    }
    return true;
}

bool SetName(HiSysEventParam &parameter, const char *key)
{
    const size_t length = std::strlen(key);
    if (length >= sizeof(parameter.name)) {
        return false;
    }
    std::copy_n(key, length, parameter.name);
    parameter.name[length] = '\0';
    return true;
}

bool String(HiSysEventParam &parameter, const char *key, const std::string &value)
{
    if (!SetName(parameter, key)) {
        return false;
    }
    parameter.t = HISYSEVENT_STRING;
    parameter.v.s = const_cast<char *>(value.c_str()); // Caller retains storage through synchronous encoding.
    return true;
}

bool Integer(HiSysEventParam &parameter, const char *key, int32_t value)
{
    if (!SetName(parameter, key)) {
        return false;
    }
    parameter.t = HISYSEVENT_INT32;
    parameter.v.i32 = value;
    return true;
}

uint64_t MonotonicNs()
{
    timespec time{};
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
        return 0;
    }
    return static_cast<uint64_t>(time.tv_sec) * NANOS_PER_SECOND + static_cast<uint64_t>(time.tv_nsec);
}

const char *Name(FaultLogEventKind kind)
{
    switch (kind) {
        case FaultLogEventKind::APP_FREEZE:
            return "APP_FREEZE";
        case FaultLogEventKind::JAVASCRIPT_ERROR:
            return "JS_ERROR";
        case FaultLogEventKind::APPFREEZE_WARNING:
            return "APPFREEZE_WARNING";
        default:
            return nullptr;
    }
}

bool AppendInteger(std::array<HiSysEventParam, MAX_PARAMETERS> &parameters, size_t &count, const char *key,
                   int32_t value)
{
    if (count >= parameters.size() || !Integer(parameters[count], key, value)) {
        return false;
    }
    ++count;
    return true;
}

bool AppendString(std::array<HiSysEventParam, MAX_PARAMETERS> &parameters, size_t &count, const char *key,
                  const std::string &value)
{
    if (count >= parameters.size() || !String(parameters[count], key, value)) {
        return false;
    }
    ++count;
    return true;
}

bool Valid(const FaultLogEventState &event, const FaultLogFileState &files, bool freeze)
{
    return files.initialized && !files.failed && files.reportWritten && files.request.pid == event.pid &&
           files.request.type == (freeze ? APP_FREEZE : JS_CRASH) && !files.logPath.empty() &&
           files.logPath[0] == PATH_SEPARATOR;
}

bool ResolvePath(FaultLogEventState &event, const FaultLogFileState &files)
{
    const std::string &path = files.logPath;
    if (!BoundedText(path, MAX_PATH_BYTES) || (event.resolved && event.logPath != path)) {
        return false;
    }
    if (event.resolved) {
        return true;
    }
    event.logPath = path;
    event.resolvedMonotonicNs = MonotonicNs();
    event.resolved = true;
    return true;
}

bool BuildBaseParameters(std::array<HiSysEventParam, MAX_PARAMETERS> &parameters, size_t &count,
                         const FaultLogEventState &event)
{
    const int32_t pid = static_cast<int32_t>(event.pid);
    const int32_t uid = static_cast<int32_t>(event.uid);
    return AppendInteger(parameters, count, "PID", pid) && AppendInteger(parameters, count, "UID", uid) &&
           AppendString(parameters, count, "LOG_PATH", event.logPath);
}

bool BuildJavaScriptParameters(std::array<HiSysEventParam, MAX_PARAMETERS> &parameters, size_t &count,
                               const FaultLogEventState &event)
{
    // PANME is the existing ACE JS_ERROR field name; preserve the event contract.
    return AppendString(parameters, count, "PACKAGE_NAME", event.module) &&
           AppendString(parameters, count, "REASON", event.reason) &&
           AppendString(parameters, count, "SUMMARY", event.message) &&
           AppendString(parameters, count, "PANME", event.process);
}

bool BuildFreezeParameters(std::array<HiSysEventParam, MAX_PARAMETERS> &parameters, size_t &count,
                           const FaultLogEventState &event, const std::string &eventTime,
                           const std::string &foreground)
{
    if (!AppendString(parameters, count, "MODULE", event.module) ||
        !AppendString(parameters, count, "PROCESS_NAME", event.process) ||
        !AppendString(parameters, count, "REASON", event.reason) ||
        !AppendString(parameters, count, "MSG", event.message) ||
        !AppendString(parameters, count, "EVENT_TIME", eventTime) ||
        !AppendString(parameters, count, "SUB_EVENT_TYPE", event.reason) ||
        !AppendString(parameters, count, "PACKAGE_NAME", event.module)) {
        return false;
    }
    return event.foreground < 0 || AppendString(parameters, count, "FOREGROUND", foreground);
}

void LogSend(const FaultLogEventState &event, uint64_t sendNs)
{
    PRINTI("ApplicationFault",
        "SMALL_FAULT_EVENT_SEND name=%{public}s targetPid=%{public}d targetUid=%{public}u attempts=1 "
        "resolved_ns=%{public}llu send_ns=%{public}llu status=%{public}d LOG_PATH=%{public}s upload=NOT_IMPLEMENTED",
        Name(event.kind), event.pid, event.uid, static_cast<unsigned long long>(event.resolvedMonotonicNs),
        static_cast<unsigned long long>(sendNs), event.lastStatus, event.logPath.c_str());
}
} // namespace

bool FaultLogEventReporter::Initialize(FaultLogEventState &event,
                                       FaultLogEventKind kind,
                                       pid_t pid,
                                       uid_t uid,
                                       const std::string &module,
                                       const std::string &process,
                                       const std::string &reason,
                                       const std::string &message,
                                       int8_t foreground,
                                       uint64_t happenTimeMs)
{
    if (event.initialized || Name(kind) == nullptr || pid <= 0 || uid > INT32_MAX ||
        foreground < FOREGROUND_UNKNOWN || foreground > FOREGROUND_FOREGROUND ||
        !BoundedText(module, MAX_MODULE_BYTES) || !BoundedText(process, MAX_PROCESS_BYTES) ||
        (reason.empty() && kind != FaultLogEventKind::JAVASCRIPT_ERROR) || !BoundedText(reason, MAX_REASON_BYTES) ||
        !BoundedText(message, MAX_MESSAGE_BYTES) || happenTimeMs > INT64_MAX || module.empty()) {
        return false;
    }
    event.kind = kind;
    event.pid = pid;
    event.uid = uid;
    event.foreground = foreground;
    event.module = module;
    event.process = process;
    event.reason = reason;
    event.message = message;
    event.happenTimeMs = happenTimeMs;
    event.initialized = true;
    return true;
}

bool FaultLogEventReporter::Send(FaultLogEventState &event, const FaultLogFileState &files, FaultLogFileResult result)
{
    if (event.sent) {
        return true;
    }
    if (!event.initialized || result != FaultLogFileResult::COMPLETE) {
        return false;
    }
    const bool freeze =
        event.kind == FaultLogEventKind::APP_FREEZE || event.kind == FaultLogEventKind::APPFREEZE_WARNING;
    const bool javascript = event.kind == FaultLogEventKind::JAVASCRIPT_ERROR;
    if ((!freeze && !javascript) || !HiviewDFX::IsSmallFaultLogBroker(getuid()) ||
        !Valid(event, files, freeze) || !ResolvePath(event, files)) {
        return false;
    }
    std::array<HiSysEventParam, MAX_PARAMETERS> parameters{};
    size_t count = 0;
    if (!BuildBaseParameters(parameters, count, event)) {
        return false;
    }
    const std::string eventTime = std::to_string(event.happenTimeMs);
    // HiSysEventParam holds borrowed pointers through the synchronous write.
    const std::string foreground = event.foreground == FOREGROUND_FOREGROUND ? "Yes" : "No";
    const bool built = javascript ? BuildJavaScriptParameters(parameters, count, event)
                                  : BuildFreezeParameters(parameters, count, event, eventTime, foreground);
    if (!built) {
        return false;
    }
    const uint64_t sendNs = MonotonicNs();
    event.lastStatus = HiSysEvent_Write(__FUNCTION__, __LINE__, javascript ? "ACE" : "RELIABILITY", Name(event.kind),
                                        HISYSEVENT_FAULT, parameters.data(), count);
    LogSend(event, sendNs);
    event.sent = (event.lastStatus == 0);
    return event.sent;
}
} // end of namespace OHOS
