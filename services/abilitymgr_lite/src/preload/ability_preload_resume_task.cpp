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

#include "ability_preload_resume_task.h"

#include "ability_mgr_context.h"
#include "ability_mission_stack.h"
#include "ability_stack_manager.h"
#include "page_ability_record.h"
#include "util/abilityms_log.h"
#include "want.h"

namespace OHOS {
AbilityPreloadResumeTask::AbilityPreloadResumeTask(AbilityMgrContext *context, const Want *want)
    : AbilityTask(context), want_(want)
{
}

AbilityMsStatus AbilityPreloadResumeTask::Execute()
{
    if (abilityMgrContext_ == nullptr || want_ == nullptr || want_->element == nullptr) {
        return AbilityMsStatus::TaskStatus("resume", "invalid argument");
    }
    PRINTI("AbilityPreloadResumeTask", "bundle=%s ability=%s",
           want_->element->bundleName, want_->element->abilityName);

    AbilityStackManager &stackManager = AbilityStackManager::GetInstance();

    // 1. Find the preloaded app's PageAbilityRecord by Want
    PageAbilityRecord *targetAbility = const_cast<PageAbilityRecord *>(
        stackManager.FindPageAbility(*abilityMgrContext_, *want_));
    if (targetAbility == nullptr) {
        return AbilityMsStatus::TaskStatus("resume", "preloaded ability not found");
    }

    // 2. Capture the CURRENT foreground record BEFORE any stack change.
    //    Read after the mission move the top would be the preloaded ability
    //    itself, and the launcher would never leave the ACTIVE state — the
    //    exit dance (AbilityInactivateTask -> prev walker -> launcher
    //    ActiveAbility) then stalls on "already active" and the app can
    //    never be stopped. Mirror AbilityStartTask: inactive the previous
    //    foreground record first, everything else is receipt driven.
    PageAbilityRecord *topAbility = const_cast<PageAbilityRecord *>(
        stackManager.GetTopPageAbility(*abilityMgrContext_));
    if (topAbility == targetAbility) {
        topAbility = nullptr; // already foreground, nothing to hand over
    }

    // 3. Clear the preload want-data marker
    SetWantData(&targetAbility->GetWant(), nullptr, 0);

    // 4./5. Move the preloaded app's mission to the top of the default
    //      stack and set the default stack as top stack.
    MoveMissionToTop(targetAbility, topAbility);

    // 6. Inactive the previous foreground record and link prev/next.
    return HandOverForeground(targetAbility, topAbility);
}

void AbilityPreloadResumeTask::MoveMissionToTop(PageAbilityRecord *targetAbility, PageAbilityRecord *topAbility)
{
    AbilityMissionRecord *mission = const_cast<AbilityMissionRecord *>(
        targetAbility->GetMissionRecord());
    if (mission == nullptr) {
        return;
    }
    // 4. Move the preloaded app's mission to top of default stack
    AbilityMissionStack *defaultStack = const_cast<AbilityMissionStack *>(
        abilityMgrContext_->GetDefaultMissionStacks());
    if (defaultStack != nullptr) {
        defaultStack->MoveMissionRecordToTop(*mission);
    }
    // 5. Set default stack as top stack
    abilityMgrContext_->SetTopMissionStacks(defaultStack);
    // Link the missions for the exit walker when handing over between
    // two non-launcher apps (same as GeneratePageAbility's
    // "default jumps to default" branch). Launcher hand-over does not
    // need it: the walker falls back to the launcher stack top.
    if (topAbility != nullptr && !topAbility->IsLauncherAbility()) {
        AbilityMissionRecord *topMission = const_cast<AbilityMissionRecord *>(
            topAbility->GetMissionRecord());
        if (topMission != nullptr && topMission != mission) {
            mission->SetPrevMissionRecord(topMission);
        }
    }
}

AbilityMsStatus AbilityPreloadResumeTask::HandOverForeground(PageAbilityRecord *targetAbility,
                                                              PageAbilityRecord *topAbility)
{
    // 6. Mirror AbilityStartTask's hand-over: inactive the previous
    //    foreground record and link prev/next on success. Its INACTIVE
    //    receipt drives AbilityInactivateTask's next branch (target
    //    StartAbility -> ActiveAbility -> ACTIVE transaction), and the
    //    target's ACTIVE receipt drives AbilityActivateTask's prev branch
    //    (launcher -> BACKGROUND). Do NOT force the record state here:
    //    the record becomes ACTIVE through the app's own ACTIVE receipt,
    //    and ActiveAbility above requires the record NOT already ACTIVE.
    if (topAbility == nullptr) {
        return AbilityMsStatus::Ok();
    }
    AbilityMsStatus status = topAbility->InactiveAbility();
    if (status.IsOk()) {
        topAbility->SetNextPageAbility(targetAbility);
        targetAbility->SetPrevPageAbility(topAbility);
    } else {
        RollbackStackChange(topAbility);
    }
    return status;
}

void AbilityPreloadResumeTask::RollbackStackChange(PageAbilityRecord *topAbility)
{
    // Rollback the stack mutations MoveMissionToTop made: the INACTIVE
    // transaction to the previous foreground record failed, so the
    // handover will not complete. Restore the previous foreground mission
    // and top stack so the caller's fallback (standard start path) sees
    // the pre-resume layout — otherwise the target record is already the
    // stack top and GeneratePageAbility returns it as "target == top",
    // dead-ending the fallback start with "generate ability record
    // failure".
    auto *prevMission = const_cast<AbilityMissionRecord *>(topAbility->GetMissionRecord());
    if (prevMission == nullptr) {
        return;
    }
    auto *prevStack = const_cast<AbilityMissionStack *>(prevMission->GetMissionStack());
    if (prevStack != nullptr) {
        prevStack->MoveMissionRecordToTop(*prevMission);
        abilityMgrContext_->SetTopMissionStacks(prevStack);
    }
}
}  // namespace OHOS
