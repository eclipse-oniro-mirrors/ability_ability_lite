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

#include "ability_preload_start_task.h"

#include <string.h>
#include "ability_mgr_context.h"
#include "ability_mission_record.h"
#include "ability_mission_stack.h"
#include "page_ability_record.h"
#include "util/abilityms_log.h"
#include "want.h"

namespace OHOS {
AbilityPreloadStartTask::AbilityPreloadStartTask(AbilityMgrContext *context, const Want *want,
                                                 const AbilityInfo *target, const BundleInfo *bundleInfo)
    : AbilityTask(context), want_(want), target_(target), bundleInfo_(bundleInfo)
{
}

AbilityMsStatus AbilityPreloadStartTask::Execute()
{
    if (abilityMgrContext_ == nullptr || want_ == nullptr || target_ == nullptr || bundleInfo_ == nullptr) {
        return AbilityMsStatus::TaskStatus("prelaunch", "invalid argument");
    }
    PRINTI("AbilityPreloadStartTask", "start: %s", target_->bundleName);

    // Encode preloadMode into Want.data for IPC transport to app process
    Want prelaunchWant = *want_;
    SetWantData(&prelaunchWant, "preload", strlen("preload") + 1);

    // 1. Create PageAbilityRecord directly (not through GeneratePageAbility)
    auto *targetAbility = new PageAbilityRecord(*target_, prelaunchWant);
    if (targetAbility == nullptr) {
        return AbilityMsStatus::TaskStatus("prelaunch", "create ability record failed");
    }
    targetAbility->SetBundleInfo(*bundleInfo_);
    targetAbility->SetPreloadMode(true);
    targetAbility->SetCurrentState(STATE_BACKGROUND);

    // 2. Find or create mission record, push ability to it
    AbilityMissionStack *defaultStack = const_cast<AbilityMissionStack *>(
        abilityMgrContext_->GetDefaultMissionStacks());
    if (defaultStack == nullptr) {
        delete targetAbility;
        return AbilityMsStatus::TaskStatus("prelaunch", "default stack is null");
    }
    AbilityMissionRecord *targetMission = const_cast<AbilityMissionRecord *>(
        defaultStack->GetTargetMissionRecord(target_->bundleName));
    if (targetMission == nullptr) {
        targetMission = new AbilityMissionRecord(defaultStack, target_->bundleName);
        if (targetMission == nullptr) {
            delete targetAbility;
            return AbilityMsStatus::TaskStatus("prelaunch", "create mission record failed");
        }
        defaultStack->PushTopMissionRecord(*targetMission);
    }
    targetMission->PushPageAbility(*targetAbility);
    PRINTI("AbilityPreloadStartTask", "pushed ability record, bundle=%s ability=%s, mission=%p",
           target_->bundleName, target_->name, targetMission);
    // Do NOT call SetTopMissionStacks — launcher stack remains top

    // 3. Start app process (same as PageAbilityRecord::StartAbility)
    AbilityMsStatus status = targetAbility->StartAbility();
    if (status.IsProcessError() || status.IsTransactError()) {
        defaultStack->RemoveMissionRecord(*targetMission);
        return status;
    }
    PRINTI("AbilityPreloadStartTask", "app process started for %s", target_->bundleName);
    return status;
}
}  // namespace OHOS
