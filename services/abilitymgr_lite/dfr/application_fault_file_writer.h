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
#ifndef OHOS_ABILITY_APPLICATION_FAULT_FILE_WRITER_H
#define OHOS_ABILITY_APPLICATION_FAULT_FILE_WRITER_H

#include <cstdint>
#include <string>
#include "dfx_socket_request.h"

namespace OHOS {
// COMPLETE means local write/fsync/close succeeded, not a server commit.
enum class FaultLogFileResult { COMPLETE, FAILED };

// Local state belongs to one immutable prepared report on its existing worker.
// No server-side write session or multi-file atomicity. Each file is granted,
// written, synced and closed once; failed or lost grants are not replayed.
struct FaultLogFileState {
    FaultLoggerdRequest request{};
    bool initialized = false;
    bool failed = false;
    bool reportWritten = false;
    std::string logPath;
    std::string halfPath;
    bool halfWritten = false;
};

class FaultLogFileWriter final {
public:
    static bool Initialize(FaultLogFileState &state, int32_t type, pid_t pid, uint32_t tid, uint64_t realtimeNs);
    static FaultLogFileResult Write(FaultLogFileState &state, const std::string &report);
    static FaultLogFileResult WriteWithHalf(FaultLogFileState &state, const std::string &report,
                                            const std::string &half);
};
} // end of namespace OHOS
#endif
