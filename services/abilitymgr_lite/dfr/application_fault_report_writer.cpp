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
#include "dfr/application_fault_report_writer.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <ctime>

namespace OHOS {
#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
namespace {
constexpr char HEX[] = "0123456789abcdef";
constexpr int NIBBLE_SHIFT_BITS = 4;
constexpr unsigned char NIBBLE_MASK = 0x0f;
constexpr size_t MAX_REPORT_BYTES = 1024 * 1024;
constexpr unsigned DECIMAL_BASE = 10U;
constexpr int BASE_YEAR = 1900;  // struct tm tm_year counts years since 1900
constexpr int TIMESTAMP_DIGIT_SLOTS = 10;  // maximum decimal digits of an unsigned value
constexpr int TIMESTAMP_YEAR_DIGITS = 4;
constexpr int TIMESTAMP_FIELD_DIGITS = 2;
constexpr int TIMESTAMP_MS_DIGITS = 3;

std::string LogText(const char *value)
{
    std::string result;
    if (value == nullptr) {
        return result;
    }
    for (const unsigned char *current = reinterpret_cast<const unsigned char *>(value); *current != 0; ++current) {
        const unsigned char byte = *current;
        if (byte == '\n') {
            result += "\\n";
        } else if (byte == '\r') {
            result += "\\r";
        } else if (byte == '\t') {
            result += "\\t";
        } else if (byte < 0x20 || byte == 0x7f) {
            result += "\\x";
            result += HEX[byte >> NIBBLE_SHIFT_BITS];
            result += HEX[byte & NIBBLE_MASK];
        } else {
            result += static_cast<char>(byte);
        }
    }
    return result;
}

#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
const char *ContextStatus(ApplicationProcessContextStatus status)
{
    switch (status) {
        case ApplicationProcessContextStatus::NOT_REQUESTED:
            return "NOT_REQUESTED";
        case ApplicationProcessContextStatus::AVAILABLE:
            return "AVAILABLE";
        case ApplicationProcessContextStatus::NOT_FOUND:
            return "NOT_FOUND";
        case ApplicationProcessContextStatus::PERMISSION_DENIED:
            return "PERMISSION_DENIED";
        case ApplicationProcessContextStatus::INVALID:
            return "INVALID";
        case ApplicationProcessContextStatus::STALE:
            return "STALE";
        case ApplicationProcessContextStatus::UNAVAILABLE:
            return "UNAVAILABLE";
    }
    return "INVALID";
}

void AppendProcessContext(std::string &report, const ApplicationProcessContext &sample)
{
    report += "Process context: memory=" + std::string(ContextStatus(sample.status)) +
              ", errno=" + std::to_string(sample.error) + ", startTicks=" + std::to_string(sample.startTimeTicks) +
              "\n";
    if (sample.status == ApplicationProcessContextStatus::AVAILABLE) {
        report += "Memory: virtualBytes=" + std::to_string(sample.virtualBytes) +
                  ", residentBytes=" + std::to_string(sample.residentBytes) + "\n";
    }
}
#endif

size_t AppendPaddedNumber(char *out, size_t pos, unsigned value, int width)
{
    char digits[TIMESTAMP_DIGIT_SLOTS];
    int count = 0;
    do {
        digits[count++] = static_cast<char>('0' + value % DECIMAL_BASE);
        value /= DECIMAL_BASE;
    } while (value != 0U);
    while (count < width) {
        digits[count++] = '0';
    }
    while (count > 0) {
        out[pos++] = digits[--count];
    }
    return pos;
}

bool Timestamp(uint64_t realtimeNs, std::string &value)
{
    if (realtimeNs == 0) {
        return false;
    }
    const time_t seconds = static_cast<time_t>(realtimeNs / 1000000000ULL);
    tm calendar{};
    if (localtime_r(&seconds, &calendar) == nullptr) {
        return false;
    }
    char buffer[32]{};
    size_t pos = 0;
    pos = AppendPaddedNumber(buffer, pos, static_cast<unsigned>(calendar.tm_year + BASE_YEAR), TIMESTAMP_YEAR_DIGITS);
    buffer[pos++] = '-';
    pos = AppendPaddedNumber(buffer, pos, static_cast<unsigned>(calendar.tm_mon + 1), TIMESTAMP_FIELD_DIGITS);
    buffer[pos++] = '-';
    pos = AppendPaddedNumber(buffer, pos, static_cast<unsigned>(calendar.tm_mday), TIMESTAMP_FIELD_DIGITS);
    buffer[pos++] = ' ';
    pos = AppendPaddedNumber(buffer, pos, static_cast<unsigned>(calendar.tm_hour), TIMESTAMP_FIELD_DIGITS);
    buffer[pos++] = ':';
    pos = AppendPaddedNumber(buffer, pos, static_cast<unsigned>(calendar.tm_min), TIMESTAMP_FIELD_DIGITS);
    buffer[pos++] = ':';
    pos = AppendPaddedNumber(buffer, pos, static_cast<unsigned>(calendar.tm_sec), TIMESTAMP_FIELD_DIGITS);
    buffer[pos++] = '.';
    pos = AppendPaddedNumber(buffer, pos, static_cast<unsigned>((realtimeNs % 1000000000ULL) / 1000000ULL),
                             TIMESTAMP_MS_DIGITS);
    value = buffer;
    return true;
}

void BuildApplicationHeader(const ApplicationFaultIdentity &identity,
                            int8_t foreground,
                            pid_t pid,
                            uid_t uid,
                            const std::string &timestamp,
                            const char *processName,
                            std::string &report)
{
    report = "Generated by HiviewDFX@OpenHarmony\n";
    report += "================================================================\n";
    report += "Timestamp:" + timestamp + "\n";
    report += "Module name:" + LogText(identity.bundleName.data()) + "\n";
    if (processName != nullptr && processName[0] != 0) {
        report += "Process name:" + LogText(processName) + "\n";
    }
    if (identity.versionName[0] != 0) {
        report += "Version:" + LogText(identity.versionName.data()) + "\n";
    }
    if (identity.hasVersionCode) {
        report += "VersionCode:" + std::to_string(identity.versionCode) + "\n";
    }
    report += "IsSystemApp:" + std::string(identity.isSystemApp ? "1" : "0") + "\n";
    if (foreground >= 0) {
        report += std::string("Foreground:") + (foreground == 1 ? "Yes" : "No") + "\n";
    }
    report += "Pid:" + std::to_string(pid) + "\nUid:" + std::to_string(uid) + "\n";
}

#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
bool Build(const JavascriptFaultReportInput &input, std::string &report)
{
    if (input.pid <= 0 || input.targetTid == 0 || input.identity.bundleName[0] == '\0' ||
        std::memchr(input.error.stack.data(), 0, input.error.stack.size()) == nullptr ||
        std::memchr(input.identity.bundleName.data(), 0, input.identity.bundleName.size()) == nullptr ||
        std::memchr(input.identity.versionName.data(), 0, input.identity.versionName.size()) == nullptr ||
        input.foreground < -1 || input.foreground > 1) {
        return false;
    }
    std::string timestamp;
    if (!Timestamp(input.receivedRealtimeNs, timestamp)) {
        return false;
    }
    const std::string name = input.error.hasName ? LogText(input.error.name.data()) : "JavaScriptError";
    const std::string message = input.error.hasMessage ? LogText(input.error.message.data()) : "";

    BuildApplicationHeader(input.identity, input.foreground, input.pid, input.uid, timestamp, nullptr, report);
    report += "Reason:" + name;
    if (input.error.hasMessage && !message.empty()) {
        report += ": " + message;
    }
    report += "\n";
    if (input.error.hasName) {
        report += "Error name:" + name + "\n";
    }
    if (input.error.hasMessage) {
        report += "Error message:" + message + "\n";
    }
    if (input.error.stack[0] != 0) {
        report += "Stacktrace:\n" + std::string(input.error.stack.data());
    }
    if (report.size() > MAX_REPORT_BYTES) {
        return false;
    }
    if ((input.error.truncation & ApplicationFaultNotification::ERROR_FRAMES_TRUNCATED) != 0) {
        report += "JavaScript stack truncated:Yes\n";
    }
    if (input.error.truncation != 0) {
        report += "JavaScript error truncation:" + std::to_string(input.error.truncation) + "\n";
    }
    return report.size() <= MAX_REPORT_BYTES;
}
#endif

#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
struct PreparedFreezeRevision {
    std::string half;
    HiviewDFX::Lite::FreezeReportDetails details;
    std::string report;
    HiviewDFX::FaultLogFileState files;
};

void PrepareFreezeDetails(const FreezeFaultReportInput &input,
                          const char *reason,
                          const std::string &timestamp,
                          PreparedFreezeRevision &prepared)
{
    (void)input;
    auto &details = prepared.details;
    details.bodyOffset = prepared.report.size();
    details.halfHeader = "Timestamp:" + timestamp + "\nReason:" + reason + "\n";
#ifdef HICOLLIE_FREEZE_HISYSEVENT_ENABLE
    const bool warning = input.phase == ApplicationFaultNotification::Phase::WARNING;
    const std::string process = LogText(input.processContext.processName);
    (void)HiviewDFX::FaultLogEventReporter::Initialize(
        details.event,
        warning ? HiviewDFX::FaultLogEventKind::APPFREEZE_WARNING : HiviewDFX::FaultLogEventKind::APP_FREEZE, input.pid,
        input.uid, LogText(input.identity.bundleName.data()), process, reason,
        warning ? "Half observation expired without matching Full" : "Half and Full combined", input.foreground,
        input.receivedRealtimeNs / 1000000ULL);
#endif
}

bool ValidFreezeInput(const FreezeFaultReportInput &input, const std::string &rawStack)
{
    using ApplicationFaultNotification::Phase;
    if (input.eventId == 0 || input.pid <= 0 || input.targetTid == 0 || input.identity.bundleName[0] == '\0' ||
        input.probeId == 0 || input.observedMonotonicNs == 0 || input.startedMonotonicNs == 0 ||
        input.startedMonotonicNs > input.observedMonotonicNs || input.foreground < -1 || input.foreground > 1 ||
        std::memchr(input.identity.bundleName.data(), 0, input.identity.bundleName.size()) == nullptr ||
        std::memchr(input.identity.versionName.data(), 0, input.identity.versionName.size()) == nullptr ||
        (input.phase != Phase::WARNING && input.phase != Phase::FULL) || rawStack.size() > MAX_REPORT_BYTES) {
        return false;
    }
    return !(input.lifecycle && (input.deadlineMonotonicNs < input.startedMonotonicNs ||
                                 input.observedMonotonicNs < input.deadlineMonotonicNs));
}

void FreezeReasonAndBudgets(const FreezeFaultReportInput &input,
                            const char *&reason,
                            unsigned &halfMs,
                            unsigned &fullMs)
{
    using ApplicationFaultNotification::Phase;
    if (input.lifecycle) {
        reason = input.phase == Phase::WARNING
                     ? (input.launching ? "APP_START_HALF_TIMEOUT" : "APP_SWITCH_HALF_TIMEOUT")
                     : (input.launching ? "APP_START_TIMEOUT" : "APP_SWITCH_TIMEOUT");
        halfMs = APPLICATION_LIFECYCLE_WARNING_MS;
        fullMs = APPLICATION_LIFECYCLE_TIMEOUT_MS;
        return;
    }
    reason = input.phase == Phase::WARNING ? "THREAD_BLOCK_3S" : "THREAD_BLOCK_6S";
    halfMs = APPLICATION_THREAD_FREEZE_WARNING_MS;
    fullMs = APPLICATION_THREAD_FREEZE_TIMEOUT_MS;
}

void AppendFreezeCaptureStatus(const FreezeFaultReportInput &input,
                               const std::string &rawStack,
                               unsigned halfMs,
                               unsigned fullMs,
                               std::string &report)
{
    const bool allThreadsCaptured = input.captureComplete && input.captureResult == 0 && !rawStack.empty() &&
                                    input.captureStartedMonotonicNs != 0 &&
                                    input.captureEndedMonotonicNs >= input.captureStartedMonotonicNs;
    report += "Monitor: halfMs=" + std::to_string(halfMs) + ", fullMs=" + std::to_string(fullMs) + "\n";
    report += "Capture status: result=" + std::to_string(input.captureResult) +
              ", completeness=" + (allThreadsCaptured ? "COMPLETE" : "PARTIAL") +
              ", late=" + (input.lateCapture ? "1" : "0");
    if (!input.lifecycle) {
        report += ", notificationDelayNs=" + std::to_string(input.notificationDelayNs);
    }
    report += ", beginNs=" + std::to_string(input.captureStartedMonotonicNs) +
              ", endNs=" + std::to_string(input.captureEndedMonotonicNs) + "\n";
}

void AppendFreezeEvidence(const std::string &binderPeers, const std::string &rawStack, std::string &report)
{
    if (!binderPeers.empty()) {
        report += "Binder transaction info:\n";
        report += binderPeers;
    }
    if (!rawStack.empty()) {
        report += "Process stacktrace:\n";
        report += rawStack;
    }
}

bool BuildFreeze(const FreezeFaultReportInput &input,
                 const std::string &binderPeers,
                 const std::string &rawStack,
                 PreparedFreezeRevision &prepared)
{
    if (!ValidFreezeInput(input, rawStack)) {
        return false;
    }
    std::string timestamp;
    if (!Timestamp(input.receivedRealtimeNs, timestamp)) {
        return false;
    }

    const char *reason = nullptr;
    unsigned halfMs = 0;
    unsigned fullMs = 0;
    FreezeReasonAndBudgets(input, reason, halfMs, fullMs);

    auto &report = prepared.report;
    BuildApplicationHeader(input.identity, input.foreground, input.pid, input.uid, timestamp,
                           input.processContext.processName, report);
    report += "Reason:" + std::string(reason) + "\n";
    PrepareFreezeDetails(input, reason, timestamp, prepared);
    AppendFreezeCaptureStatus(input, rawStack, halfMs, fullMs, report);
    AppendProcessContext(report, input.processContext);
    AppendFreezeEvidence(binderPeers, rawStack, report);
    return report.size() <= MAX_REPORT_BYTES;
}
#endif

ApplicationFaultWriteResult ManagedResult(HiviewDFX::FaultLogFileResult result)
{
    if (result == HiviewDFX::FaultLogFileResult::COMPLETE) {
        return ApplicationFaultWriteResult::PERSISTED;
    }
    return ApplicationFaultWriteResult::FAILED;
}

#ifdef APPLICATION_JAVASCRIPT_HISYSEVENT_ENABLE
std::string JavascriptEventText(const char *text, size_t maximum)
{
    std::string value = LogText(text);
    if (value.size() > maximum) {
        // Do not split a UTF-8 code point when projecting the full error to SUMMARY.
        size_t end = maximum;
        while (end != 0 && (static_cast<unsigned char>(value[end]) & 0xc0U) == 0x80U) {
            --end;
        }
        value.resize(end);
    }
    return value;
}
#endif
} // namespace
#endif

#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
ApplicationFaultWriteResult ApplicationFaultReportWriter::WriteJavascriptError(const JavascriptFaultReportInput &input)
{
    std::string report;
    HiviewDFX::FaultLogFileState files;
    if (!Build(input, report) || !HiviewDFX::FaultLogFileWriter::Initialize(files, JS_CRASH, input.pid, input.targetTid,
                                                                            input.receivedRealtimeNs)) {
        return ApplicationFaultWriteResult::FAILED;
    }
#ifdef APPLICATION_JAVASCRIPT_HISYSEVENT_ENABLE
    HiviewDFX::FaultLogEventState event;
    const std::string process = JavascriptEventText(input.eventProcessName.data(), 64);
    const std::string reason = JavascriptEventText(input.error.hasName ? input.error.name.data() : "", 128);
    const std::string summary = JavascriptEventText(input.error.hasMessage ? input.error.message.data() : "", 256);
    const bool eventInitialized = HiviewDFX::FaultLogEventReporter::Initialize(
        event, HiviewDFX::FaultLogEventKind::JAVASCRIPT_ERROR, input.pid, input.uid, input.identity.bundleName.data(),
        process, reason, summary, input.foreground, files.request.time);
#endif
    const auto result = HiviewDFX::FaultLogFileWriter::Write(files, report);
#ifdef APPLICATION_JAVASCRIPT_HISYSEVENT_ENABLE
    if (eventInitialized && result == HiviewDFX::FaultLogFileResult::COMPLETE) {
        (void)HiviewDFX::FaultLogEventReporter::Send(event, files, result);
    }
#endif
    return ManagedResult(result);
}
#endif

#ifdef SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE
ApplicationFaultWriteResult ApplicationFaultReportWriter::WriteFreeze(const FreezeFaultReportInput &input,
                                                                      const std::string &rawStack,
                                                                      const ApplicationFreezeCaptureEvidence *capture)
{
    FreezeFaultReportInput observed = input;
    std::string binderPeers;
    if (capture != nullptr) {
        if (input.phase != ApplicationFaultNotification::Phase::FULL) {
            return ApplicationFaultWriteResult::FAILED;
        }
        const auto &ci = capture->input;
        if (ci.pid != observed.pid || ci.uid != observed.uid || ci.tid != observed.targetTid ||
            ci.observedMonotonicNs != observed.observedMonotonicNs || ci.requestId == 0 ||
            ci.captureDeadlineNs == 0) {
            return ApplicationFaultWriteResult::FAILED;
        }
        observed.captureComplete = capture->process.complete;
        // Preserve each peer's collector-owned Native/JavaScript body in place.
        binderPeers = HiviewDFX::Lite::HiCollieFaultReporter::BinderPeerReport(capture->process.binderPeers);
    }
    PreparedFreezeRevision prepared;
    if (!BuildFreeze(observed, binderPeers, rawStack, prepared) ||
        !HiviewDFX::FaultLogFileWriter::Initialize(prepared.files, APP_FREEZE, observed.pid, observed.targetTid,
                                                   observed.receivedRealtimeNs)) {
        return ApplicationFaultWriteResult::FAILED;
    }
    if (observed.cacheKey.eventId == 0) {
        return ManagedResult(HiviewDFX::FaultLogFileWriter::Write(prepared.files, prepared.report));
    }
    using Cache = HiviewDFX::Lite::FreezeReportCache;
    bool completePair = false;
    const auto result = Cache::Write(observed.cacheKey, static_cast<uint32_t>(observed.phase), prepared.files,
                                     prepared.report, prepared.half, completePair, prepared.details);
    if (result == Cache::WriteOutcome::CACHED) {
        return ApplicationFaultWriteResult::CACHED;
    }
    if (result == Cache::WriteOutcome::COMPLETE) {
        return ApplicationFaultWriteResult::PERSISTED;
    }
    return ApplicationFaultWriteResult::FAILED;
}
#endif
} // namespace OHOS
