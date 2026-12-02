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
#include <atomic>

#ifdef __LITEOS_M__
OH_AbilityErrCode RunNativeMiniEntry(const OH_AbilityCallbacks *callbacks);
#else
#include <cstdio>
#include <cstdlib>
#include "ability_main.h"
#include "oh_want.h"
#endif

namespace {
std::atomic_flag g_entryActive = ATOMIC_FLAG_INIT;
#ifndef __LITEOS_M__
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

OH_AbilityErrCode RunNativeSmallEntry(const OH_AbilityCallbacks *callbacks)
{
    const char *bundle = std::getenv("OHOS_NATIVE_BUNDLE_NAME");
    const char *ability = std::getenv("OHOS_NATIVE_ABILITY_NAME");
    const char *token = std::getenv("OHOS_NATIVE_TOKEN");
    if (bundle == nullptr || *bundle == '\0' || ability == nullptr || *ability == '\0' ||
        token == nullptr || *token == '\0') {
        std::fprintf(stderr, "initUIAbility: missing appspawn identity\n");
        return OH_ABILITY_ERR_INTERNAL;
    }
    OH_Want *want = OH_Want_New();
    if (want == nullptr) {
        return OH_ABILITY_ERR_INTERNAL;
    }
    OH_AbilityErrCode result = OH_Want_SetElement(want, bundle, ability);
    if (result == OH_ABILITY_ERR_OK) {
        g_applicationCallbacks = *callbacks;
        OH_AbilityCallbacks registered = *callbacks;
        registered.OnForeground = OnEntryForeground;
        registered.OnDestroy = OnEntryDestroy;
        g_enteredForeground = false;
        g_destroyed = false;
        result = OH_Ability_Register(want, &registered, nullptr);
    }
    OH_Want_Delete(want);
    if (result != OH_ABILITY_ERR_OK) {
        return result;
    }
    const int status = AbilityMain(token);
    return status == 0 && g_enteredForeground && g_destroyed ? OH_ABILITY_ERR_OK : OH_ABILITY_ERR_INTERNAL;
}
#endif
} // namespace

extern "C" OH_AbilityErrCode OH_Ability_InitUIAbility(const OH_AbilityCallbacks *callbacks)
{
    if (callbacks == nullptr || g_entryActive.test_and_set()) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }
#ifdef __LITEOS_M__
    const OH_AbilityErrCode result = RunNativeMiniEntry(callbacks);
#else
    const OH_AbilityErrCode result = RunNativeSmallEntry(callbacks);
#endif
    g_entryActive.clear();
    return result;
}

extern "C" int initUIAbility(const OH_AbilityCallbacks *callbacks)
{
    return OH_Ability_InitUIAbility(callbacks);
}
