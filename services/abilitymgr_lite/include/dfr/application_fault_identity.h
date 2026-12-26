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
#ifndef OHOS_APPLICATION_FAULT_IDENTITY_H
#define OHOS_APPLICATION_FAULT_IDENTITY_H

#include <array>
#include <cstdint>

namespace OHOS {
// Copied only from the service-owned AppRecord at authenticated attach.
// Capacities mirror the lite BundleInfo string limits plus one byte for the terminating NUL.
constexpr size_t MAX_BUNDLE_NAME_BYTES = 257;
constexpr size_t MAX_VERSION_NAME_BYTES = 129;
struct ApplicationFaultIdentity {
    std::array<char, MAX_BUNDLE_NAME_BYTES> bundleName{};
    std::array<char, MAX_VERSION_NAME_BYTES> versionName{};
    int32_t versionCode = 0;
    bool hasVersionCode = false;
    bool isSystemApp = false;
};
} // namespace OHOS
#endif // OHOS_APPLICATION_FAULT_IDENTITY_H
