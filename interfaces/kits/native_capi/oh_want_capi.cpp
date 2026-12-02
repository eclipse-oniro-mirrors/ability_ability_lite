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

#include "oh_want.h"
#include "oh_want_internal.h"

#include <want.h>
#include <element_name.h>
#include <adapter.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>

#ifdef __cplusplus
extern "C" {
#endif

OH_Want *OH_Want_New(void)
{
    OH_Want *ohWant = new (std::nothrow) OH_Want();
    if (ohWant == nullptr) {
        return nullptr;
    }
    ohWant->internalWant = nullptr;
    ohWant->ownedElement = nullptr;
    ohWant->ownedWant = nullptr;

    ohWant->ownedWant = new (std::nothrow) ::Want();
    if (ohWant->ownedWant == nullptr) {
        delete ohWant;
        return nullptr;
    }
    return ohWant;
}

void OH_Want_Delete(OH_Want *want)
{
    if (want == nullptr) {
        return;
    }

    if (want->ownedWant != nullptr) {
        ::ClearWant(want->ownedWant);
        want->ownedElement = nullptr;
        delete want->ownedWant;
        want->ownedWant = nullptr;
    }

    delete want;
}

OH_AbilityErrCode OH_Want_SetElement(OH_Want *want, const char *bundleName, const char *abilityName)
{
    if (want == nullptr || bundleName == nullptr || abilityName == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    ::Want *internal = want->ownedWant;
    if (internal == nullptr) {
        return OH_ABILITY_ERR_INTERNAL;
    }

    ElementName element = {};
    element.bundleName = const_cast<char *>(bundleName);
    element.abilityName = const_cast<char *>(abilityName);

    bool ok = ::SetWantElement(internal, element);
    want->ownedElement = internal->element;
    return ok ? OH_ABILITY_ERR_OK : OH_ABILITY_ERR_INTERNAL;
}

OH_AbilityErrCode OH_Want_SetParam(OH_Want *want, const char *key, const char *value)
{
    if (want == nullptr || key == nullptr || value == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    ::Want *internal = want->ownedWant;
    if (internal == nullptr) {
        return OH_ABILITY_ERR_INTERNAL;
    }

    constexpr size_t maxPayload = UINT8_MAX - 3 * 2;
    size_t keyLen = std::strlen(key);
    size_t valueLen = std::strlen(value);
    if (keyLen == 0 || valueLen == 0 || keyLen > maxPayload || valueLen > maxPayload - keyLen) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }
    bool ok = ::SetStrParam(internal, key, static_cast<uint8_t>(keyLen), value, static_cast<uint8_t>(valueLen));
    return ok ? OH_ABILITY_ERR_OK : OH_ABILITY_ERR_INTERNAL;
}

OH_AbilityErrCode OH_Want_Clear(OH_Want *want)
{
    if (want == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    ::Want *internal = want->ownedWant;
    if (internal != nullptr) {
        ::ClearWant(internal);
        *internal = {};
    }
    want->ownedElement = nullptr;
    return OH_ABILITY_ERR_OK;
}

OH_AbilityErrCode OH_Want_ToUri(const OH_Want *want, char **uri)
{
    if (want == nullptr || uri == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    ::Want *internal = want->ownedWant;
    if (internal == nullptr) {
        return OH_ABILITY_ERR_INTERNAL;
    }

#ifdef OHOS_APPEXECFWK_BMS_BUNDLEMANAGER
    const char *result = ::WantToUri(*internal);
    if (result == nullptr) {
        return OH_ABILITY_ERR_INTERNAL;
    }
    size_t len = std::strlen(result) + 1;
    char *buf = static_cast<char *>(std::malloc(len));
    if (buf == nullptr) {
        char *tmp = const_cast<char *>(result);
        AdapterFree(tmp);
        return OH_ABILITY_ERR_INTERNAL;
    }
    std::copy(result, result + len, buf);
    char *tmp = const_cast<char *>(result);
    AdapterFree(tmp);
    *uri = buf;
    return OH_ABILITY_ERR_OK;
#else
    (void)internal;
    return OH_ABILITY_ERR_NOT_SUPPORTED;
#endif
}

void OH_Want_FreeUri(char *uri)
{
    if (uri != nullptr) {
        std::free(uri);
    }
}

OH_AbilityErrCode OH_Want_ParseUri(OH_Want *want, const char *uri)
{
    if (want == nullptr || uri == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    ::Want *internal = want->ownedWant;
    if (internal == nullptr) {
        return OH_ABILITY_ERR_INTERNAL;
    }

#ifdef OHOS_APPEXECFWK_BMS_BUNDLEMANAGER
    ::ClearWant(internal);
    *internal = {};
    want->ownedElement = nullptr;

    ::Want *parsed = ::WantParseUri(uri);
    if (parsed == nullptr) {
        return OH_ABILITY_ERR_INTERNAL;
    }

    if (parsed->element != nullptr) {
        bool ok = ::SetWantElement(internal, *parsed->element);
        want->ownedElement = internal->element;
        if (!ok) {
            ::ClearWant(parsed);
            delete parsed;
            return OH_ABILITY_ERR_INTERNAL;
        }
    }

    if (parsed->data != nullptr && parsed->dataLength > 0 &&
        !::SetWantData(internal, parsed->data, parsed->dataLength)) {
        ::ClearWant(parsed);
        delete parsed;
        ::ClearWant(internal);
        *internal = {};
        want->ownedElement = nullptr;
        return OH_ABILITY_ERR_INTERNAL;
    }

    ::ClearWant(parsed);
    delete parsed;
    return OH_ABILITY_ERR_OK;
#else
    (void)internal;
    return OH_ABILITY_ERR_NOT_SUPPORTED;
#endif
}

#ifdef __cplusplus
}
#endif
