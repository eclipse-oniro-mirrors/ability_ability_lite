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

#include "ability_preload_manager.h"

#include <atomic>
#include <pthread.h>
#include <cstring>
#include <unistd.h>
#include "ace_preload_api.h"
#include "ability_message_id.h"
#include "ability_mgr_handler.h"
#include "app_manager.h"
#include "element_name.h"
#include "samgr_lite.h"
#include "util/abilityms_log.h"

namespace OHOS {
namespace {
/**
 * The PRELOAD_IDLE_CHECK request is fire-and-forget: the real work happens in
 * AbilityMgrHandler::ServiceMsgProcess. This handler only satisfies the
 * SAMGR_SendRequest callback contract.
 */
void IdleCheckReqHandler(const Request *request, const Response *response)
{
    (void)request;
    (void)response;
}
} // namespace

/**
 * Linux implementation of the preload manager seam.
 *
 * This translation unit replaces the H2 null binding: the manager is always
 * compiled (ADR-17, no GN switch) and drives the real preload pipeline. When
 * the app preload feature is disabled, libace_preload answers every Ace*
 * call inertly (stub), and AcePreloadInit() returns false — the runtime
 * gates below keep the ability manager service on its upstream behavior:
 *
 *   - OnServiceInited: no stale-state cleanup, no idle detection thread;
 *   - ShouldRestartOnQueryFail: plain return, exactly like upstream;
 *   - OnStartAbility / OnAppRestart: never resume, never unregister.
 */
class LinuxPreloadManager final : public PreloadManager {
public:
    LinuxPreloadManager() = default;
    ~LinuxPreloadManager() override = default;

    void Init(AbilityWorker *worker, BundleMsClient *client) override
    {
        worker_ = worker;
        client_ = client;
    }

    void OnServiceInited() override
    {
        // One-shot guard. This entry is reached through the exported
        // AmsInnerInterface::StartKeepAliveApps proxy (invoked by BMS on
        // BUNDLE_SERVICE_INITED), so it is IPC-reachable in principle. A second
        // run would re-run CleanupAll — deleting state files of apps this boot
        // has already suspended — and spawn a duplicate heartbeat thread. The
        // normal boot sequence delivers it exactly once.
        static std::atomic<bool> serviced { false };
        if (serviced.exchange(true)) {
            PRINTE("PreloadManager", "OnServiceInited called twice, ignore");
            return;
        }
        // Runtime feature gate (replaces the original compile-time feature
        // switch): with the feature disabled the stub
        // answers false and the service stays on its upstream behavior —
        // no timer thread, no cleanup.
        if (!AcePreloadInit()) {
            PRINTI("PreloadManager", "preload config not available, feature inert");
            return;
        }
        // Clean up stale preload state files from a previous boot before
        // anything can register again (behavior asset 5-10). Restart story:
        // the ability manager lives in the foundation process, whose death
        // reboots the whole system (init.cfg importance=1 ->
        // SERVICE_ATTR_IMPORTANT -> init ReapService -> StopAllServices +
        // RebootSystem). No same-boot restart exists; the residue removed
        // here is always from a previous boot, never from live apps.
        AcePreloadCleanupAll();
        StartIdleDetectionTimer();
    }

    void OnIdleCheck() override
    {
        // resource gating: while available memory stays
        // below the configured watermark or the CPU busy ratio stays above
        // the threshold, skip this idle round. Stateless by design — the
        // next heartbeat re-evaluates and preloading resumes on its own;
        // already-suspended tasks are kept untouched.
        if (!AcePreloadResourceOk()) {
            PRINTI("PreloadManager", "resource low (mem/cpu), defer preload");
            return;
        }
        if (!HasUnpreloadedTargets()) {
            return;
        }
        const char *bundleName = GetNextUnpreloadedTarget();
        if (bundleName == nullptr) {
            return;
        }

        // Note: the original artinchip manager also queried
        // AceBytecodeCacheIsFull() here. On Linux the ability manager process
        // does not link libace_lite (the cache lives in each app process),
        // and the app-side page preload loop already stops at IsFull — the
        // check is intentionally omitted in the Linux path.

        // Check if app is already running
        if (AppManager::GetInstance().GetAppRecordByBundleName(bundleName) != nullptr) {
            PRINTI("PreloadManager", "%s already running, skip preload", bundleName);
            return;
        }

        PRINTI("PreloadManager", "idle trigger: preloading %s", bundleName);
        PreloadApp(bundleName);
    }

    bool OnStartAbility(const Want &want) override
    {
        if ((worker_ == nullptr) || (want.element == nullptr) || (want.element->bundleName == nullptr)) {
            return false;
        }
        const char *bundleName = want.element->bundleName;
        // Resume fast-path (Hook #1): when the clicked app was preloaded and
        // is suspended, resume it instead of walking the standard start path.
        // The preload's own launch cannot re-enter this hook: PreloadApp goes
        // through worker_->StartAbilityForPreload, which runs the start task
        // directly and never sends an AMS_START_ABILITY message. (The
        // AcePreloadSetLaunching flag serves the single-process LiteOS-M
        // variant, where both paths share one entry; on Linux it has no
        // caller.)
        if (!AceIsAppPreloaded(bundleName) || !AceResumePreloadedApp(bundleName)) {
            return false;
        }
        PRINTI("AbilityMgrHandler", "app %s was preloaded, resuming", bundleName);
        AbilityMsStatus resumeStatus = worker_->ResumePreloadAbility(want);
        if (resumeStatus.IsOk()) {
            return true;
        }
        // resume failed: fall back to the standard start path
        PRINTI("AbilityMgrHandler", "app %s resume failed, normal start", bundleName);
        return false;
    }

    void OnAppRestart(const char *bundleName) override
    {
        AcePreloadUnregister(bundleName);
    }

    bool ShouldRestartOnQueryFail(const char *bundleName) override
    {
        (void)bundleName;
        // Dead-app stack-cleanup defense (FIX?⑤): rides the feature, so an
        // inert feature keeps the upstream plain-return behavior.
        return AcePreloadInit();
    }

private:
    void StartIdleDetectionTimer()
    {
        pthread_t tid;
        int ret = pthread_create(&tid, nullptr, IdleTimerThread, this);
        if (ret != 0) {
            PRINTE("PreloadManager", "failed to create idle timer thread");
            return;
        }
        pthread_detach(tid);
        PRINTI("PreloadManager", "idle detection timer started");
    }

    static void *IdleTimerThread(void *arg)
    {
        auto *manager = static_cast<LinuxPreloadManager *>(arg);
        if (manager == nullptr) {
            return nullptr;
        }
        int interval = AcePreloadGetIdleInterval();
        PRINTI("PreloadManager", "idle timer running, interval=%ds", interval);
        // The heartbeat lives as long as the process: the thread is created
        // when the service initializes and is torn down with the process.
        // The exit condition is the process identity itself, so the loop
        // terminates when the process goes away.
        while (getpid() > 0) {
            sleep(interval);
            Request request = {};
            request.msgId = PRELOAD_IDLE_CHECK;
            const Identity *identity = AbilityMgrHandler::GetInstance().GetFeatureIdentity();
            if (identity == nullptr) {
                PRINTI("PreloadManager", "idle timer: identity is nullptr, skip");
                continue;
            }
            int32_t ret = SAMGR_SendRequest(identity, &request, IdleCheckReqHandler);
            PRINTI("PreloadManager", "idle timer: SAMGR_SendRequest ret=%d", ret);
        }
        return nullptr;
    }

    bool HasUnpreloadedTargets()
    {
        int count = AcePreloadGetTargetCount();
        for (int i = 0; i < count; i++) {
            const char *bundleName = AcePreloadGetTargetAt(i);
            if (bundleName == nullptr) {
                continue;
            }
            if (!AceIsAppPreloaded(bundleName)) {
                return true;
            }
        }
        return false;
    }

    const char *GetNextUnpreloadedTarget()
    {
        int count = AcePreloadGetTargetCount();
        for (int i = 0; i < count; i++) {
            const char *bundleName = AcePreloadGetTargetAt(i);
            if (bundleName == nullptr) {
                continue;
            }
            if (!AceIsAppPreloaded(bundleName)) {
                return bundleName;
            }
        }
        return nullptr;
    }

    void PreloadApp(const char *bundleName)
    {
        if (bundleName == nullptr) {
            return;
        }
        if (!AcePreloadInit()) {
            PRINTE("PreloadManager", "preload init failed: invalid config, parse failed");
            return;
        }

        // Query BundleInfo → worker_->StartAbilityForPreload (appspawn IPC)
        BundleInfo bundleInfo = {};
        AbilityMsStatus status = client_->QueryBundleInfo(bundleName, &bundleInfo);
        if (!status.IsOk()) {
            status.LogStatus();
            PRINTE("PreloadManager", "PreloadApp: query bundleInfo failed for %s", bundleName);
            return;
        }
        if (bundleInfo.numOfAbility <= 0 || bundleInfo.abilityInfos[0].name == nullptr) {
            PRINTE("PreloadManager", "PreloadApp: no ability found for %s", bundleName);
            return;
        }
        if (!AcePreloadRegister(bundleName)) {
            PRINTE("PreloadManager", "PreloadApp: register failed for %s, abort", bundleName);
            return;
        }
        ElementName element = {};
        SetElementBundleName(&element, bundleName);
        SetElementAbilityName(&element, bundleInfo.abilityInfos[0].name);
        Want want = {};
        SetWantElement(&want, element);
        AbilityInfo target = {};
        status = client_->QueryAbilityInfo(&want, &target);
        if (!status.IsOk()) {
            PRINTE("PreloadManager", "PreloadApp: query abilityInfo failed for %s", bundleName);
            ClearWant(&want);
            ClearElement(&element);
            AcePreloadUnregister(bundleName);
            return;
        }
        status = worker_->StartAbilityForPreload(want, target, bundleInfo);
        ClearAbilityInfo(&target);
        ClearWant(&want);
        ClearElement(&element);
        if (!status.IsOk()) {
            PRINTE("PreloadManager", "PreloadApp: StartAbilityForPreload failed for %s, unregistering", bundleName);
            AcePreloadUnregister(bundleName);
            return;
        }
        PRINTI("PreloadManager", "PreloadApp: created task for %s", bundleName);
    }

    AbilityWorker *worker_ { nullptr };
    BundleMsClient *client_ { nullptr };
};

PreloadManager &PreloadManager::GetInstance()
{
    static LinuxPreloadManager instance;
    return instance;
}
}  // namespace OHOS
