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

#ifndef OHOS_ABILITY_PRELOAD_RESUME_TASK_H
#define OHOS_ABILITY_PRELOAD_RESUME_TASK_H

#include "ability_task.h"
#include "want.h"

namespace OHOS {
class PageAbilityRecord;

/**
 * brings a suspended preloaded app back to the
 * foreground: finds its ability record, drops the preload mode, activates
 * it, moves its mission to the top of the default stack and inactivates the
 * previously top ability (usually the launcher).
 */
class AbilityPreloadResumeTask : public AbilityTask {
public:
    AbilityPreloadResumeTask(AbilityMgrContext *context, const Want *want);
    ~AbilityPreloadResumeTask() override = default;

    AbilityMsStatus Execute() override;

private:
    // Steps 4/5 of the resume flow: move the preloaded app's mission to the
    // top of the default stack, set the default stack as top stack and link
    // the missions for the exit walker. No-op when the record has no mission.
    void MoveMissionToTop(PageAbilityRecord *targetAbility, PageAbilityRecord *topAbility);
    // Step 6 of the resume flow: inactive the previous foreground record
    // and link prev/next records on success; roll the stack mutations back
    // when the INACTIVE transaction fails.
    AbilityMsStatus HandOverForeground(PageAbilityRecord *targetAbility, PageAbilityRecord *topAbility);
    void RollbackStackChange(PageAbilityRecord *topAbility);

    const Want *want_ { nullptr };
};
}  // namespace OHOS

#endif  // OHOS_ABILITY_PRELOAD_RESUME_TASK_H
