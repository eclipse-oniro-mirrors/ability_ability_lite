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
#ifndef OHOS_APPLICATION_PROCESS_CONTEXT_H
#define OHOS_APPLICATION_PROCESS_CONTEXT_H

#include <cstdint>
#include <sys/types.h>

namespace OHOS {
enum class ApplicationProcessContextStatus : uint8_t {
    NOT_REQUESTED,
    AVAILABLE,
    NOT_FOUND,
    PERMISSION_DENIED,
    INVALID,
    STALE,
    UNAVAILABLE,
};

// A service-owned observation. All values are cumulative or instantaneous.
struct ApplicationProcessContext {
    ApplicationProcessContextStatus status = ApplicationProcessContextStatus::NOT_REQUESTED;
    int32_t error = 0;
    uint64_t startTimeTicks = 0;
    uint64_t virtualBytes = 0;
    uint64_t residentBytes = 0;
    char processName[64]{};
};

class ApplicationProcessContextReader final {
public:
    // Called only on the existing ability manager service fault-report worker. The caller must
    // revalidate its saved process instance before and after this proc observation.
    static ApplicationProcessContext Capture(pid_t pid, pid_t mainTid);
};
} // namespace OHOS
#endif // OHOS_APPLICATION_PROCESS_CONTEXT_H
