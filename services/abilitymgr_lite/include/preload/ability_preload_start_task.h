/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef OHOS_ABILITY_PRELOAD_START_TASK_H
#define OHOS_ABILITY_PRELOAD_START_TASK_H

#include "ability_task.h"
#include "ability_info.h"
#include "bundle_info.h"
#include "want.h"

namespace OHOS {
/**
 * FEAT-20260729-001: creates the background ability record of a preload
 * launch. Encodes the preload launch marker into Want.data ("preload") for the
 * IPC transport to the app process, keeps the launcher stack on top and
 * starts the app process through the standard appspawn path.
 */
class AbilityPreloadStartTask : public AbilityTask {
public:
    AbilityPreloadStartTask(AbilityMgrContext *context, const Want *want, const AbilityInfo *target,
                            const BundleInfo *bundleInfo);
    ~AbilityPreloadStartTask() override = default;

    AbilityMsStatus Execute() override;

private:
    const Want *want_ { nullptr };
    const AbilityInfo *target_ { nullptr };
    const BundleInfo *bundleInfo_ { nullptr };
};
}  // namespace OHOS

#endif  // OHOS_ABILITY_PRELOAD_START_TASK_H
