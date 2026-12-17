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
#include "appspawn_timeout.h"

#include "util/abilityms_log.h"
#include "xcollie.h"

namespace OHOS {
int StartAppSpawnTimer()
{
    constexpr unsigned int spawnTimeoutSeconds = 6;
    const int id = HiviewDFX::XCollie::GetInstance().SetTimer("AbilityManager.SpawnProcess", spawnTimeoutSeconds,
        nullptr, nullptr, HiviewDFX::XCOLLIE_FLAG_LOG);
    if (id <= 0) {
        PRINTW("AppManager", "cannot start AppSpawn timeout monitor");
    }
    return id;
}

void CancelAppSpawnTimer(int timerId)
{
    if (timerId > 0) {
        HiviewDFX::XCollie::GetInstance().CancelTimer(timerId);
    }
}
} // namespace OHOS
