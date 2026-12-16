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
#include "application_fault_file_writer.h"

#include <algorithm>
#include <climits>
#include <mutex>
#include "fault_log_fd.h"

namespace OHOS {
namespace {
constexpr uint64_t NANOSECONDS_PER_MILLISECOND = 1000000;
constexpr size_t MAX_APPLICATION_REPORT_BYTES = 1024 * 1024;
constexpr uint64_t MAX_TIMESTAMP_MS = 9999999999999ULL;

size_t ReportSizeLimit(int32_t type)
{
    switch (type) {
        case APP_FREEZE:
        case JS_CRASH:
            return MAX_APPLICATION_REPORT_BYTES;
        default:
            return 0;
    }
}

FaultLogFileResult WritePart(FaultLogFileState &state, const std::string &content, int32_t partKind, bool &written,
                             std::string &path)
{
    if (written) {
        return path.empty() ? FaultLogFileResult::FAILED : FaultLogFileResult::COMPLETE;
    }
    FaultLoggerdRequest request = state.request;
    request.minidump = partKind;
    written = HiviewDFX::Lite::FaultLogFd::Persist(request, content, path);
    return written ? FaultLogFileResult::COMPLETE : FaultLogFileResult::FAILED;
}
} // namespace

bool FaultLogFileWriter::Initialize(
    FaultLogFileState &state, int32_t type, pid_t pid, uint32_t tid, uint64_t realtimeNs)
{
    if (state.initialized || pid <= 0 || tid > INT_MAX || realtimeNs == 0 || (type != APP_FREEZE && type != JS_CRASH)) {
        return false;
    }
    // TempFileManager's existing names resolve to milliseconds and omit tid.
    // Assign a unique millisecond slot once, including simultaneous transitions
    // and a backwards wall clock. The report retains the original capture time.
    static std::mutex timestampMutex;
    static uint64_t lastTimestamp = 0;
    uint64_t timestamp = realtimeNs / NANOSECONDS_PER_MILLISECOND;
    {
        std::lock_guard<std::mutex> lock(timestampMutex);
        timestamp = std::max(timestamp, lastTimestamp + 1);
        if (timestamp > MAX_TIMESTAMP_MS) {
            return false;
        }
        lastTimestamp = timestamp;
    }
    state.request.type = type;
    state.request.pid = pid;
    state.request.tid = static_cast<int32_t>(tid);
    state.request.time = timestamp;
    state.initialized = true;
    return true;
}

FaultLogFileResult FaultLogFileWriter::Write(FaultLogFileState &state, const std::string &report)
{
    if (!state.initialized || state.failed || report.empty() || report.size() > ReportSizeLimit(state.request.type)) {
        state.failed = true;
        state.logPath.clear();
        return FaultLogFileResult::FAILED;
    }
    auto result = WritePart(state, report, FAULTLOG_FILE_REPORT, state.reportWritten, state.logPath);
    if (result != FaultLogFileResult::COMPLETE) {
        state.failed = true;
        state.logPath.clear();
    }
    return result;
}

FaultLogFileResult FaultLogFileWriter::WriteWithHalf(FaultLogFileState &state, const std::string &report,
                                                     const std::string &half)
{
    if (!state.initialized || state.failed || report.empty() || half.empty() || state.request.pid <= 0 ||
        state.request.tid < 0 || state.request.time == 0 || state.request.minidump != 0 ||
        state.request.type != APP_FREEZE || report.size() > ReportSizeLimit(state.request.type) ||
        half.size() > ReportSizeLimit(state.request.type)) {
        state.failed = true;
        state.logPath.clear();
        state.halfPath.clear();
        return FaultLogFileResult::FAILED;
    }
    auto result = WritePart(state, half, FAULTLOG_FILE_HALF_STACK, state.halfWritten, state.halfPath);
    if (result == FaultLogFileResult::COMPLETE) {
        result = Write(state, report);
    }
    if (result != FaultLogFileResult::COMPLETE) {
        state.failed = true;
        state.logPath.clear();
        state.halfPath.clear();
    }
    return result;
}
} // end of namespace OHOS
