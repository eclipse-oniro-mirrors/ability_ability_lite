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

#ifndef OH_WANT_CAPI_INTERNAL_H
#define OH_WANT_CAPI_INTERNAL_H

#include "oh_want.h"
#include <map>
#include <string>
#include <want.h>

// Lite callers may reuse their buffers immediately after setting the target.
struct LiteWantElement {
    std::string bundleName;
    std::string moduleName;
    std::string abilityName;

    LiteWantElement &operator=(const AbilityBase_Element &element)
    {
        bundleName = element.bundleName ? element.bundleName : "";
        moduleName = element.moduleName ? element.moduleName : "";
        abilityName = element.abilityName ? element.abilityName : "";
        return *this;
    }
};

struct AbilityBase_Want {
    LiteWantElement element;
    std::map<std::string, std::string> params;
};

bool BuildLiteWant(const AbilityBase_Want &source, ::Want &target);

#endif /* OH_WANT_CAPI_INTERNAL_H */
