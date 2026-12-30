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
#include "oh_want.h"
#include "oh_want_internal.h"
#include "ability_resource_context.h"

#include <ability.h>
#include <ability_context.h>
#include <ability_loader.h>
#include "ability_main.h"
#ifdef ABILITY_WINDOW_SUPPORT
#include <ability_slice_manager.h>
#include <ability_window.h>
#include <common/screen.h>
#include <components/root_view.h>
#endif
#include <ability_manager.h>
#include <element_name.h>
#include <want.h>
#include <ability_env.h>
#include <ability_env_impl.h>

#include <atomic>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>

/*
 * Define the opaque OH_AbilityContext.
 * Holds per-ability state so that multiple abilities can coexist in one
 * process without global-variable collisions.
 *   callbacks   — C callback function pointers registered by the user
 */
struct OH_AbilityContext {
    OH_AbilityCallbacks callbacks;
    std::string moduleName;
    mutable std::mutex resourceMutex;
    OHOS::AbilityResourceRef resource;
};

namespace OHOS {
namespace {
std::atomic<PrepareAbilityResource> g_prepareResource {nullptr};

void ClearAbilityResource(OH_AbilityContext *ctx)
{
    AbilityResourceRef resource;
    {
        std::lock_guard<std::mutex> guard(ctx->resourceMutex);
        resource = ctx->resource;
        ctx->resource = {};
    }
    if (resource.state != nullptr) {
        resource.release(resource.state);
    }
}

void PrepareResource(OH_AbilityContext *ctx)
{
    auto prepare = g_prepareResource.load();
    if (prepare == nullptr) {
        return;
    }
    const auto &module = ctx->moduleName.empty() ? AbilityEnvImpl::GetInstance().GetModuleName() : ctx->moduleName;
    ClearAbilityResource(ctx);
    auto resource = prepare({GetBundleName(), GetSrcPath(), module.c_str()});
    std::lock_guard<std::mutex> guard(ctx->resourceMutex);
    ctx->resource = resource;
}
} // namespace

void RegisterAbilityResourceProvider(PrepareAbilityResource prepare)
{
    g_prepareResource.store(prepare);
}

AbilityResourceRef AcquireAbilityResource(const OH_AbilityContext *context)
{
    if (context == nullptr) {
        return {};
    }
    std::lock_guard<std::mutex> guard(context->resourceMutex);
    auto resource = context->resource;
    if (resource.state != nullptr) {
        resource.retain(resource.state);
    }
    return resource;
}

/*
 * NativeAbilityAdapter inherits from OHOS::Ability and bridges lifecycle
 * callbacks to the C function pointers stored in the OH_AbilityContext
 * passed to its constructor.
 *
 * Mapping from C++ Ability lifecycle to the SDD-defined C callbacks:
 *   C++ OnStart      -> C OnCreate  (ability is being created)
 *   C++ OnActive     -> C OnForeground (ability becomes visible)
 *   C++ OnBackground -> C OnBackground
 *   C++ OnStop       -> C OnDestroy  (ability is being destroyed)
 */
class NativeAbilityAdapter : public OHOS::Ability {
public:
    explicit NativeAbilityAdapter(OH_AbilityContext *ctx) : ctx_(ctx) {}
    ~NativeAbilityAdapter() override
    {
        ClearAbilityResource(ctx_);
    }

    void OnStart(const Want &want) override
    {
        PrepareResource(ctx_);
        if (ctx_->callbacks.OnCreate != nullptr) {
            ctx_->callbacks.OnCreate(ctx_);
        }
#ifdef ABILITY_WINDOW_SUPPORT
        // C API pages use the UI RootView directly and have no AbilitySlice route.
        delete abilitySliceManager_;
        abilitySliceManager_ = nullptr;
        if (abilityWindow_ != nullptr) {
            RootView *root = RootView::GetInstance();
            if (root->GetWidth() <= 0 || root->GetHeight() <= 0) {
                root->Resize(Screen::GetInstance().GetWidth(), Screen::GetInstance().GetHeight());
            }
            if (root->GetWidth() > 0 && root->GetHeight() > 0) {
                SetUIContent(root);
            }
            if (!abilityWindow_->HasAttachedRootView()) {
                delete abilityWindow_;
                abilityWindow_ = nullptr;
            }
        }
#endif
        Ability::OnStart(want);
    }

    void OnActive(const Want &want) override
    {
        if (ctx_->callbacks.OnForeground != nullptr) {
            ctx_->callbacks.OnForeground(ctx_);
        }
        Ability::OnActive(want);
#ifdef ABILITY_WINDOW_SUPPORT
        if (abilityWindow_ != nullptr) {
            RootView::GetInstance()->Invalidate();
        }
#endif
    }

    void OnBackground() override
    {
        if (ctx_->callbacks.OnBackground != nullptr) {
            ctx_->callbacks.OnBackground(ctx_);
        }
        Ability::OnBackground();
    }

    void OnStop() override
    {
        if (ctx_->callbacks.OnDestroy != nullptr) {
            ctx_->callbacks.OnDestroy(ctx_);
        }
        ClearAbilityResource(ctx_);
        Ability::OnStop();
    }

private:
    OH_AbilityContext *ctx_;
};

} // namespace OHOS

using OHOS::NativeAbilityAdapter;

namespace {
// The scheduler dispatches these callbacks on the AbilityMain event loop.
OH_AbilityCallbacks g_applicationCallbacks;
bool g_enteredForeground;
bool g_destroyed;

void OnEntryForeground(OH_AbilityContext *ctx)
{
    g_enteredForeground = true;
    if (g_applicationCallbacks.OnForeground != nullptr) {
        g_applicationCallbacks.OnForeground(ctx);
    }
}

void OnEntryDestroy(OH_AbilityContext *ctx)
{
    if (g_applicationCallbacks.OnDestroy != nullptr) {
        g_applicationCallbacks.OnDestroy(ctx);
    }
    g_destroyed = true;
}

OH_AbilityRuntime_ErrorCode RegisterNativeAbilityByName(const char *abilityName,
    const OH_AbilityCallbacks *callbacks, OH_AbilityContext **ctx)
{
    if (abilityName == nullptr || *abilityName == '\0' || callbacks == nullptr) {
        return OH_ABILITY_RUNTIME_ERROR_CODE_PARAM_INVALID;
    }

    OH_AbilityContext *context = new (std::nothrow) OH_AbilityContext();
    if (context == nullptr) {
        return OH_ABILITY_RUNTIME_ERROR_CODE_INTERNAL;
    }
    context->callbacks = *callbacks;
    auto *adapter = new (std::nothrow) NativeAbilityAdapter(context);
    if (adapter == nullptr) {
        delete context;
        return OH_ABILITY_RUNTIME_ERROR_CODE_INTERNAL;
    }

    const std::string *loadingModule = OHOS::AbilityEnvImpl::GetLoadingModule();
    if (loadingModule != nullptr) {
        context->moduleName = *loadingModule;
    } else {
        const char *module = std::getenv("OHOS_NATIVE_MODULE");
        if (module != nullptr) {
            context->moduleName = module;
        }
    }
    OHOS::AbilityLoader::GetInstance().RegisterAbility(abilityName,
        [adapter]() -> OHOS::Ability * { return adapter; });
    if (ctx != nullptr) {
        *ctx = context;
    }
    return OH_ABILITY_RUNTIME_ERROR_CODE_NO_ERROR;
}
} // namespace

#ifdef __cplusplus
extern "C" {
#endif

OH_AbilityRuntime_ErrorCode RegisterNativeAbility(const AbilityBase_Want *want,
                                                  const OH_AbilityCallbacks *callbacks,
                                                  OH_AbilityContext **ctx)
{
    std::string abilityName = "NativeAbility";
    if (want != nullptr && !want->element.abilityName.empty()) {
        abilityName = want->element.abilityName;
    }
    return RegisterNativeAbilityByName(abilityName.c_str(), callbacks, ctx);
}

#ifdef __cplusplus
}
#endif

__attribute__((visibility("hidden"))) int RunNativeSmallEntry(const OH_AbilityCallbacks *callbacks,
    const std::string *loadingModule)
{
    const char *module = std::getenv("OHOS_NATIVE_MODULE");
    const char *ability = std::getenv("OHOS_NATIVE_ABILITY_NAME");
    const char *token = std::getenv("OHOS_NATIVE_TOKEN");
    if (loadingModule == nullptr) {
        const char *bundle = std::getenv("OHOS_NATIVE_BUNDLE_NAME");
        if (bundle == nullptr || *bundle == '\0' || ability == nullptr || *ability == '\0' ||
            token == nullptr || *token == '\0') {
            std::fprintf(stderr, "OH_Ability_InitUIAbility: missing appspawn identity\n");
            return OH_ABILITY_RUNTIME_ERROR_CODE_INTERNAL;
        }
    } else if (token != nullptr || module == nullptr || *loadingModule != module ||
        ability == nullptr || *ability == '\0') {
        // Never borrow another module's launch identity.
        ability = "NativeAbility";
    }

    AbilityBase_Want want {};
    want.element.abilityName = (ability != nullptr) ? ability : "NativeAbility";
    if (loadingModule == nullptr) {
        g_applicationCallbacks = *callbacks;
        OH_AbilityCallbacks registered = *callbacks;
        registered.OnForeground = OnEntryForeground;
        registered.OnDestroy = OnEntryDestroy;
        g_enteredForeground = false;
        g_destroyed = false;
        if (RegisterNativeAbility(&want, &registered, nullptr) != OH_ABILITY_RUNTIME_ERROR_CODE_NO_ERROR) {
            return OH_ABILITY_RUNTIME_ERROR_CODE_INTERNAL;
        }
        const int status = AbilityMain(token);
        return status == 0 && g_enteredForeground && g_destroyed ?
            OH_ABILITY_RUNTIME_ERROR_CODE_NO_ERROR : OH_ABILITY_RUNTIME_ERROR_CODE_INTERNAL;
    }
    if (RegisterNativeAbility(&want, callbacks, nullptr) != OH_ABILITY_RUNTIME_ERROR_CODE_NO_ERROR) {
        return OH_ABILITY_RUNTIME_ERROR_CODE_INTERNAL;
    }
    return OH_ABILITY_RUNTIME_ERROR_CODE_NO_ERROR;
}

#ifdef __cplusplus
extern "C" {
#endif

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

#ifdef __cplusplus
}
#endif
