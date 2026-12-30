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

#include "oh_want_internal.h"
#include <memory>

// The standard logger depends on the full AbilityBase runtime.
#define ABILITYBASE_LOGE(...) ((void)0)

AbilityBase_Want* OH_AbilityBase_CreateWant(AbilityBase_Element element)
{
    std::unique_ptr<AbilityBase_Want> want(new AbilityBase_Want());
    want->element = element;
    return want.release();
}

AbilityBase_ErrorCode OH_AbilityBase_DestroyWant(AbilityBase_Want* want)
{
    if (want == nullptr) {
        ABILITYBASE_LOGE("null want");
        return ABILITY_BASE_ERROR_CODE_PARAM_INVALID;
    }

    delete want;
    return ABILITY_BASE_ERROR_CODE_NO_ERROR;
}

AbilityBase_ErrorCode OH_AbilityBase_SetWantElement(AbilityBase_Want* want, AbilityBase_Element element)
{
    if (want == nullptr) {
        ABILITYBASE_LOGE("null want");
        return ABILITY_BASE_ERROR_CODE_PARAM_INVALID;
    }
    want->element = element;
    return ABILITY_BASE_ERROR_CODE_NO_ERROR;
}

AbilityBase_ErrorCode OH_AbilityBase_SetWantCharParam(AbilityBase_Want* want, const char* key, const char* value)
{
    if (want == nullptr || key == nullptr || value == nullptr) {
        ABILITYBASE_LOGE("null want");
        return ABILITY_BASE_ERROR_CODE_PARAM_INVALID;
    }
    want->params[std::string(key)] = std::string(value);
    return ABILITY_BASE_ERROR_CODE_NO_ERROR;
}

#undef ABILITYBASE_LOGE

bool BuildLiteWant(const AbilityBase_Want &source, ::Want &target)
{
    if (source.element.bundleName.empty() || source.element.abilityName.empty()) {
        return false;
    }
    ElementName element {};
    element.bundleName = const_cast<char *>(source.element.bundleName.c_str());
    element.abilityName = const_cast<char *>(source.element.abilityName.c_str());
    if (!::SetWantElement(&target, element) || target.element == nullptr ||
        target.element->bundleName == nullptr || target.element->abilityName == nullptr) {
        return false;
    }
    // Key, value and pair each have a two-byte TLV header. The pair length is uint8_t.
    constexpr size_t maxPairPayload = UINT8_MAX - 6;
    for (const auto &param : source.params) {
        const auto &key = param.first;
        const auto &value = param.second;
        if (key.empty() || value.empty() || key.size() > maxPairPayload ||
            value.size() > maxPairPayload - key.size() ||
            target.dataLength > UINT16_MAX - 6 - key.size() - value.size() ||
            !::SetStrParam(&target, key.c_str(), static_cast<uint8_t>(key.size()),
                value.c_str(), static_cast<uint8_t>(value.size())) || target.data == nullptr) {
            return false;
        }
    }
    return true;
}
