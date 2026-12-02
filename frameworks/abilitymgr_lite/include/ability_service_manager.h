/*
 * Copyright (c) 2020 Huawei Device Co., Ltd.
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

#ifndef OHOS_ABILITY_SERVICE_MANAGER_H
#define OHOS_ABILITY_SERVICE_MANAGER_H

#include "ability_connection.h"

#include <list>
#include <mutex>
#include <memory>

#include "nocopyable.h"
#include "want.h"

namespace OHOS {
typedef struct {
    const IAbilityConnection *conn;
    void *storeArg;
    IAbilityConnection callbacks;
    IpcIo endpoint;
    uintptr_t endpointBuffer[16];
    IpcObjectStub stub;
    uintptr_t id;
} StoreArgs;

class AbilityServiceManager {
public:
    static AbilityServiceManager &GetInstance()
    {
        static AbilityServiceManager instance;
        return instance;
    }
    ~AbilityServiceManager();
    int ConnectAbility(const Want &want, const IAbilityConnection &conn, uint64_t token, void *storeArg);
    int DisconnectAbility(const IAbilityConnection &conn, uint64_t token);

private:
    AbilityServiceManager() = default;
    using Store = std::shared_ptr<StoreArgs>;
    Store AddStoreArgs(const IAbilityConnection &conn, void *arg);
    Store FindStore(const IAbilityConnection &conn);
    Store FindById(uintptr_t id, bool remove);
    static int32_t ConnectAbilityCallBack(uint32_t code, IpcIo *data, IpcIo *reply, MessageOption option);
    std::list<Store> storeList_;
    std::mutex mutex_;
    uintptr_t nextId_ = 0;

    DISALLOW_COPY_AND_MOVE(AbilityServiceManager);
};
} // namespace OHOS

#endif // OHOS_ABILITY_SERVICE_MANAGER_H
