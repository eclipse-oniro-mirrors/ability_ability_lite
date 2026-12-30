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

#ifndef OHOS_ABILITY_RESOURCE_CONTEXT_H
#define OHOS_ABILITY_RESOURCE_CONTEXT_H

struct OH_AbilityContext;

namespace OHOS {
struct AbilityResourceMetadata {
    const char *bundleName;
    const char *codePath;
    const char *moduleName;
};

struct AbilityResourceRef {
    AbilityResourceRef() = default;
    AbilityResourceRef(void *state, void (*retain)(void *), void (*release)(void *))
        : state(state), retain(retain), release(release)
    {}

    void *state = nullptr;
    void (*retain)(void *) = nullptr;
    void (*release)(void *) = nullptr;
};

using PrepareAbilityResource = AbilityResourceRef (*)(const AbilityResourceMetadata &);

// The resource backend registers at load time and lives for the application lifetime.
void RegisterAbilityResourceProvider(PrepareAbilityResource prepare);
// Returns a retained reference. The context must be live for the duration of the call.
AbilityResourceRef AcquireAbilityResource(const OH_AbilityContext *context);
} // namespace OHOS

#endif
