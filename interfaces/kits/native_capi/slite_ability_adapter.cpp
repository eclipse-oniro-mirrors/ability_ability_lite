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

/**
 * @file slite_ability_adapter.cpp
 * @brief Bridges the C API OH_AbilityCallbacks to SliteAbility on mini systems (LiteOS-M).
 *
 * On mini systems, the ability lifecycle uses 4 states (OnCreate/OnForeground/
 * OnBackground/OnDestroy) as on small systems. This adapter:
 *   1. Creates a NativeSliteAbility that inherits from SliteAbility
 *   2. Maps SliteAbility lifecycle -> C API callbacks stored in OH_AbilityContext
 *   3. Registers the ability creator with SliteAbilityLoader
 *
 * @since 6.0
 */

#include "oh_ability.h"
#include "cmsis_os2.h"
#include "oh_want.h"
#include "oh_want_internal.h"

#include "slite_ability.h"
#include "slite_ability_loader.h"
#include "slite_ability_state.h"
#include "ability_saved_data.h"
#include "ability_inner_message.h"
#include "ability_resource_context.h"
#include "want.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <new>

struct OH_AbilityContext {
    void *adapter;
    OH_AbilityCallbacks callbacks;
    osEventFlagsId_t entryEvents = nullptr;
    bool reachedForeground = false;
    OHOS::AbilityResourceRef resource;
};

namespace {
std::atomic<OHOS::PrepareAbilityResource> g_prepareResource {nullptr};

void ClearAbilityResource(OH_AbilityContext *ctx)
{
    if (ctx == nullptr) {
        return;
    }
    const int32_t previous = osKernelLock();
    if (previous < 0) {
        return;
    }
    auto resource = ctx->resource;
    ctx->resource = {};
    osKernelRestoreLock(previous);
    if (resource.state != nullptr) {
        resource.release(resource.state);
    }
}

void PrepareResource(OH_AbilityContext *ctx, const char *bundleName)
{
    auto prepare = g_prepareResource.load();
    if (ctx == nullptr || prepare == nullptr) {
        return;
    }
    ClearAbilityResource(ctx);
    auto resource = prepare({bundleName, nullptr, nullptr});
    const int32_t previous = osKernelLock();
    if (previous < 0) {
        if (resource.state != nullptr) {
            resource.release(resource.state);
        }
        return;
    }
    ctx->resource = resource;
    osKernelRestoreLock(previous);
}

/**
 * @brief NativeSliteAbility bridges SliteAbility 4-state lifecycle to C callbacks.
 *
 * Lifecycle mapping (mini system):
 *   C++ OnCreate      -> C OnCreate    (ability created)
 *   C++ OnForeground  -> C OnForeground (ability visible)
 *   C++ OnBackground  -> C OnBackground  (ability hidden)
 *   C++ OnDestroy     -> C OnDestroy     (ability destroyed)
 */
class NativeSliteAbility : public OHOS::SliteAbility {
public:
    explicit NativeSliteAbility(const char *bundleName, OH_AbilityContext *ctx)
        : OHOS::SliteAbility(bundleName), ctx_(ctx) {}

    ~NativeSliteAbility() override
    {
        ClearAbilityResource(ctx_);
        if (ctx_ != nullptr && ctx_->entryEvents != nullptr) {
            ctx_->adapter = nullptr;
        }
    }

    void DetachEntry()
    {
        ClearAbilityResource(ctx_);
        ctx_ = nullptr;
    }

    void OnCreate(const Want &want) override
    {
        PrepareResource(ctx_, bundleName_);
        if (ctx_ != nullptr && ctx_->callbacks.OnCreate != nullptr) {
            ctx_->callbacks.OnCreate(ctx_);
        }
    }

    void OnRestoreData(OHOS::AbilitySlite::AbilitySavedData *data) override
    {
        // Data restoration is not exposed through the C API on mini systems.
    }

    void OnForeground(const Want &want) override
    {
        if (ctx_ != nullptr && ctx_->entryEvents != nullptr) {
            ctx_->reachedForeground = true;
        }
        if (ctx_ != nullptr && ctx_->callbacks.OnForeground != nullptr) {
            ctx_->callbacks.OnForeground(ctx_);
        }
    }

    void OnBackground() override
    {
        if (ctx_ != nullptr && ctx_->callbacks.OnBackground != nullptr) {
            ctx_->callbacks.OnBackground(ctx_);
        }
    }

    void OnSaveData(OHOS::AbilitySlite::AbilitySavedData *data) override
    {
        // Data saving is not exposed through the C API on mini systems.
    }

    void OnDestroy() override
    {
        if (ctx_ != nullptr && ctx_->callbacks.OnDestroy != nullptr) {
            ctx_->callbacks.OnDestroy(ctx_);
        }
        ClearAbilityResource(ctx_);
        if (ctx_ != nullptr && ctx_->entryEvents != nullptr) {
            osEventFlagsSet(ctx_->entryEvents, 1U);
        }
    }

    void HandleExtraMessage(const OHOS::AbilitySlite::SliteAbilityInnerMsg &innerMsg) override
    {
        // Extra message handling is not exposed through the C API on mini systems.
    }

private:
    OH_AbilityContext *ctx_;
};

/**
 * @brief Ability creator function for SliteAbilityLoader.
 * The userData parameter carries the OH_AbilityContext pointer set by
 * RunNativeMiniEntry() via SliteAbilityLoader::SetUserData().
 */
OHOS::SliteAbility *CreateNativeSliteAbility(const char *bundleName, void *userData)
{
    auto *ctx = static_cast<OH_AbilityContext *>(userData);

    if (ctx != nullptr && ctx->entryEvents != nullptr && ctx->adapter != nullptr) {
        return nullptr;
    }
    auto *ability = new (std::nothrow) NativeSliteAbility(bundleName, ctx);
    if (ability == nullptr) {
        return nullptr;
    }
    if (ctx != nullptr) {
        ctx->adapter = ability;
    }
    return ability;
}

} // anonymous namespace

extern "C" {
OH_AbilityRuntime_ErrorCode OH_AbilityRuntime_StartSelfUIAbility(AbilityBase_Want *want)
{
    if (want == nullptr) {
        return OH_ABILITY_RUNTIME_ERROR_CODE_PARAM_INVALID;
    }

    ::Want internalWant {};
    if (!BuildLiteWant(*want, internalWant)) {
        ::ClearWant(&internalWant);
        return OH_ABILITY_RUNTIME_ERROR_CODE_PARAM_INVALID;
    }
    int ret = ::StartAbility(&internalWant);
    ::ClearWant(&internalWant);
    return (ret == 0) ? OH_ABILITY_RUNTIME_ERROR_CODE_NO_ERROR : OH_ABILITY_RUNTIME_ERROR_CODE_INTERNAL;
}

} // extern "C"

// The LiteOS-M scheduler lock protects publication and withdrawal of the
// registration on the single-core mini targets. Callbacks run on the native task.
int RunNativeMiniEntry(const OH_AbilityCallbacks *callbacks)
{
    constexpr uint32_t destroyed = 1U;
    osEventFlagsId_t events = osEventFlagsNew(nullptr);
    if (events == nullptr) {
        return OH_ABILITY_RUNTIME_ERROR_CODE_INTERNAL;
    }
    auto *ctx = new (std::nothrow) OH_AbilityContext();
    if (ctx == nullptr) {
        osEventFlagsDelete(events);
        return OH_ABILITY_RUNTIME_ERROR_CODE_INTERNAL;
    }
    ctx->callbacks = *callbacks;
    ctx->adapter = nullptr;
    ctx->entryEvents = events;

    const int32_t previous = osKernelLock();
    if (previous < 0) {
        delete ctx;
        osEventFlagsDelete(events);
        return OH_ABILITY_RUNTIME_ERROR_CODE_INTERNAL;
    }
    auto &loader = OHOS::AbilitySlite::SliteAbilityLoader::GetInstance();
    loader.SetAbilityCreatorFunc(OHOS::AbilitySlite::SliteAbilityType::NATIVE_ABILITY, CreateNativeSliteAbility);
    loader.SetUserData(ctx);
    osKernelRestoreLock(previous);

    const uint32_t flags = osEventFlagsWait(events, destroyed, osFlagsWaitAny, osWaitForever);
    const int32_t locked = osKernelLock();
    loader.ClearUserDataIf(ctx);
    if (ctx->adapter != nullptr) {
        static_cast<NativeSliteAbility *>(ctx->adapter)->DetachEntry();
    }
    const auto result = flags == destroyed && ctx->reachedForeground ?
        OH_ABILITY_RUNTIME_ERROR_CODE_NO_ERROR : OH_ABILITY_RUNTIME_ERROR_CODE_INTERNAL;
    delete ctx;
    osKernelRestoreLock(locked);
    osEventFlagsDelete(events);
    return result;
}

namespace OHOS {
void RegisterAbilityResourceProvider(PrepareAbilityResource prepare)
{
    g_prepareResource.store(prepare);
}

AbilityResourceRef AcquireAbilityResource(const OH_AbilityContext *context)
{
    if (context == nullptr) {
        return {};
    }
    const int32_t previous = osKernelLock();
    if (previous < 0) {
        return {};
    }
    auto resource = context->resource;
    if (resource.state != nullptr) {
        resource.retain(resource.state);
    }
    osKernelRestoreLock(previous);
    return resource;
}
} // namespace OHOS
