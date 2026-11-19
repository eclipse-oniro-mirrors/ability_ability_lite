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

#ifndef OHOS_ABILITY_PRELOAD_MANAGER_H
#define OHOS_ABILITY_PRELOAD_MANAGER_H

#include "nocopyable.h"
#include "want.h"

namespace OHOS {
class AbilityWorker;
class BundleMsClient;

/**
 * FEAT-20260729-001: app preload manager seam (Null-Object pattern).
 *
 * The ability manager core calls into this interface at its integration
 * points instead of using preprocessor switches. This base class is
 * compiled unconditionally and every virtual method has an inline no-op
 * default, so while no implementation is linked (or the runtime config
 * disables the feature), the ability manager service behaves exactly like
 * the upstream code. The Linux feature implementation (TASK-H4) replaces
 * the GetInstance translation unit and overrides the methods that drive
 * the real preload pipeline: idle detection timer, background preloading
 * and resume of suspended apps.
 */
class PreloadManager : public NoCopyable {
public:
    static PreloadManager &GetInstance();
    ~PreloadManager() = default;

    /**
     * Hands over the collaborators owned by the handler. Called once the
     * ability manager service has been initialized.
     */
    virtual void Init(AbilityWorker *worker, BundleMsClient *client)
    {
        (void)worker;
        (void)client;
    }

    /**
     * Recovers the preload state after an ability manager service restart
     * (stale state files and registrations are cleaned up here).
     */
    virtual void OnServiceInited() {}

    /**
     * Idle check tick: decides whether the next configured target should
     * be preloaded in the background.
     */
    virtual void OnIdleCheck() {}

    /**
     * Delegation for StartAbility: returns true when the feature fully
     * served the request by resuming an already preloaded and suspended
     * app (mission moved to top, launcher inactivated); false keeps the
     * standard start ability path.
     */
    virtual bool OnStartAbility(const Want &want)
    {
        (void)want;
        return false;
    }

    /**
     * Cleanup hook when an app is about to be restarted: drops its preload
     * registration.
     */
    virtual void OnAppRestart(const char *bundleName)
    {
        (void)bundleName;
    }

    /**
     * Decides whether an app whose BundleInfo query failed should still be
     * cleaned off the ability stack (dead app blocking defense); the caller
     * performs the cleanup when true is returned.
     */
    virtual bool ShouldRestartOnQueryFail(const char *bundleName)
    {
        (void)bundleName;
        return false;
    }

protected:
    PreloadManager() = default;
};
} // namespace OHOS

#endif // OHOS_ABILITY_PRELOAD_MANAGER_H
