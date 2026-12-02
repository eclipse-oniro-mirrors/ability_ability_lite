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

#include "oh_ability.h"
#include "cmsis_os2.h"
#include "oh_want.h"
#include "oh_want_internal.h"

#include "slite_ability.h"
#include "slite_ability_loader.h"
#include "slite_ability_state.h"
#include "ability_saved_data.h"
#include "ability_inner_message.h"
#include "want.h"

#include <cstring>
#include <new>

struct OH_AbilityContext {
    void *adapter;
    OH_AbilityCallbacks callbacks;
    void *connection;
    bool isConnected;
    osEventFlagsId_t entryEvents = nullptr;
    bool reachedForeground = false;
};

namespace {

class NativeSliteAbility : public OHOS::SliteAbility {
public:
    explicit NativeSliteAbility(const char *bundleName, OH_AbilityContext *ctx)
        : OHOS::SliteAbility(bundleName), ctx_(ctx) {}

    ~NativeSliteAbility() override
    {
        if (ctx_ != nullptr && ctx_->entryEvents != nullptr) {
            ctx_->adapter = nullptr;
        }
    }

    void DetachEntry() { ctx_ = nullptr; }

    void OnCreate(const Want &want) override
    {
        if (ctx_ != nullptr && ctx_->callbacks.OnCreate != nullptr) {
            ctx_->callbacks.OnCreate(ctx_);
        }
    }

    void OnRestoreData(OHOS::AbilitySlite::AbilitySavedData *data) override
    {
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
    }

    void OnDestroy() override
    {
        if (ctx_ != nullptr && ctx_->callbacks.OnDestroy != nullptr) {
            ctx_->callbacks.OnDestroy(ctx_);
        }
        if (ctx_ != nullptr && ctx_->entryEvents != nullptr) {
            osEventFlagsSet(ctx_->entryEvents, 1U);
        }
    }

    void HandleExtraMessage(const OHOS::AbilitySlite::SliteAbilityInnerMsg &innerMsg) override
    {
    }

private:
    OH_AbilityContext *ctx_;
};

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

#ifdef __cplusplus
extern "C" {
#endif

OH_AbilityErrCode OH_Ability_Register(const OH_Want *want,
                                      const OH_AbilityCallbacks *callbacks,
                                      OH_AbilityContext **ctx)
{
    if (callbacks == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    auto *context = new (std::nothrow) OH_AbilityContext();
    if (context == nullptr) {
        return OH_ABILITY_ERR_INTERNAL;
    }
    context->callbacks = *callbacks;
    context->adapter = nullptr;
    context->connection = nullptr;
    context->isConnected = false;

    if (ctx != nullptr) {
        *ctx = context;
    }

    OHOS::AbilitySlite::SliteAbilityLoader::GetInstance().SetAbilityCreatorFunc(
        OHOS::AbilitySlite::SliteAbilityType::NATIVE_ABILITY,
        CreateNativeSliteAbility);

    OHOS::AbilitySlite::SliteAbilityLoader::GetInstance().SetUserData(context);

    return OH_ABILITY_ERR_OK;
}

OH_AbilityErrCode OH_Ability_Start(OH_AbilityContext *ctx, const OH_Want *want)
{
    (void)ctx;
    if (want == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    ::Want internalWant;
    if (want->internalWant != nullptr) {
        internalWant = *want->internalWant;
    } else if (want->ownedWant != nullptr) {
        internalWant = *want->ownedWant;
    } else {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    int ret = ::StartAbility(&internalWant);
    return (ret == 0) ? OH_ABILITY_ERR_OK : OH_ABILITY_ERR_INTERNAL;
}

OH_AbilityErrCode OH_Ability_Terminate(OH_AbilityContext *ctx, const OH_Want *want)
{
    (void)want;
    if (ctx == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    return OH_ABILITY_ERR_OK;
}

OH_AbilityErrCode OH_Ability_GetBundleName(const OH_AbilityContext *context,
                                           const char **bundleName)
{
    if (context == nullptr || bundleName == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }
    auto *ability = static_cast<NativeSliteAbility *>(context->adapter);
    if (ability != nullptr && ability->bundleName_ != nullptr) {
        *bundleName = ability->bundleName_;
        return OH_ABILITY_ERR_OK;
    }
    *bundleName = "";
    return OH_ABILITY_ERR_OK;
}

OH_AbilityErrCode OH_Ability_GetSourcePath(const OH_AbilityContext *context,
                                           const char **sourcePath)
{
    if (context == nullptr || sourcePath == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }
    *sourcePath = "";
    return OH_ABILITY_ERR_OK;
}

OH_AbilityErrCode OH_Ability_GetDataPath(const OH_AbilityContext *context,
                                         const char **dataPath)
{
    if (context == nullptr || dataPath == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }
    *dataPath = "";
    return OH_ABILITY_ERR_OK;
}

OH_AbilityErrCode OH_Ability_Stop(OH_AbilityContext *ctx, const OH_Want *want)
{
    (void)want;
    (void)ctx;
    return OH_ABILITY_ERR_OK;
}

#ifdef __cplusplus
}
#endif

OH_AbilityErrCode RunNativeMiniEntry(const OH_AbilityCallbacks *callbacks)
{
    constexpr uint32_t destroyed = 1U;
    osEventFlagsId_t events = osEventFlagsNew(nullptr);
    if (events == nullptr) {
        return OH_ABILITY_ERR_INTERNAL;
    }
    OH_AbilityContext *ctx = nullptr;
    const int32_t previous = osKernelLock();
    if (previous < 0) {
        osEventFlagsDelete(events);
        return OH_ABILITY_ERR_INTERNAL;
    }
    OH_AbilityErrCode result = OH_Ability_Register(nullptr, callbacks, &ctx);
    if (result == OH_ABILITY_ERR_OK) {
        ctx->entryEvents = events;
    }
    osKernelRestoreLock(previous);
    if (result == OH_ABILITY_ERR_OK) {
        uint32_t flags = osEventFlagsWait(events, destroyed, osFlagsWaitAny, osWaitForever);
        const int32_t locked = osKernelLock();
        auto &loader = OHOS::AbilitySlite::SliteAbilityLoader::GetInstance();
        loader.ClearUserDataIf(ctx);
        if (ctx->adapter != nullptr) {
            static_cast<NativeSliteAbility *>(ctx->adapter)->DetachEntry();
        }
        result = flags == destroyed && ctx->reachedForeground ? OH_ABILITY_ERR_OK : OH_ABILITY_ERR_INTERNAL;
        delete ctx;
        osKernelRestoreLock(locked);
    }
    osEventFlagsDelete(events);
    return result;
}
