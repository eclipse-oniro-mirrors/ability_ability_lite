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
#ifndef OHOS_ABILITY_APPLICATION_FAULT_EVENT_REPORTER_H
#define OHOS_ABILITY_APPLICATION_FAULT_EVENT_REPORTER_H

#include "application_fault_file_writer.h"

namespace OHOS {
enum class FaultLogEventKind {
    APP_FREEZE = 3,
    JAVASCRIPT_ERROR = 4,
    APPFREEZE_WARNING = 6,
};

// Private Small/Linux service API; single-shot HiSysEvent write after local file completion.
struct FaultLogEventState {
    FaultLogEventKind kind = FaultLogEventKind::APP_FREEZE;
    pid_t pid = 0;
    uid_t uid = 0;
    int8_t foreground = -1;
    std::string module;
    std::string process;
    std::string reason;
    std::string message;
    uint64_t happenTimeMs = 0;
    bool initialized = false;
    bool resolved = false;
    bool sent = false;
    int32_t lastStatus = 0;
    uint64_t resolvedMonotonicNs = 0;
    std::string logPath;
};

class FaultLogEventReporter final {
public:
    static bool Initialize(FaultLogEventState &event,
                           FaultLogEventKind kind,
                           pid_t pid,
                           uid_t uid,
                           const std::string &module,
                           const std::string &process,
                           const std::string &reason,
                           const std::string &message,
                           int8_t foreground = -1,
                           uint64_t happenTimeMs = 0);
    static bool Send(FaultLogEventState &event, const FaultLogFileState &files, FaultLogFileResult result);
};
} // end of namespace OHOS
#endif
