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
int RunNativeMiniEntry(const OH_AbilityCallbacks *callbacks);
#else
#include "ability_env_impl.h"
__attribute__((visibility("hidden"))) int RunNativeSmallEntry(const OH_AbilityCallbacks *callbacks,
    const std::string *loadingModule);
#endif

extern "C" int OH_Ability_InitUIAbility(const OH_AbilityCallbacks *callbacks)
{
    if (callbacks == nullptr) {
        return OH_ABILITY_RUNTIME_ERROR_CODE_PARAM_INVALID;
    }
#ifndef __LITEOS_M__
    // A constructor can run inside an already active AbilityMain loop.
    const auto *module = OHOS::AbilityEnvImpl::GetLoadingModule();
    if (module != nullptr) {
        return RunNativeSmallEntry(callbacks, module);
    }
#endif
    static std::atomic_flag entryActive = ATOMIC_FLAG_INIT;
    if (entryActive.test_and_set()) {
        return OH_ABILITY_RUNTIME_ERROR_CODE_PARAM_INVALID;
    }
#ifdef __LITEOS_M__
    const int result = RunNativeMiniEntry(callbacks);
#else
    const int result = RunNativeSmallEntry(callbacks, nullptr);
#endif
    entryActive.clear();
    return result;
}
