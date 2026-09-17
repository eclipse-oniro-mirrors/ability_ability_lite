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

#include "ability_service_manager.h"

#include <log.h>

#include "ability_kit_command.h"
#include "ability_service_interface.h"
#include "abilityms_client.h"
#include "ohos_errno.h"
#include "rpc_errno.h"
#include "securec.h"
#include "utils.h"
#include "want.h"

namespace OHOS {

namespace {
    constexpr static uint16_t STORE_LIST_CAPACITY = 10240;
}

AbilityServiceManager::~AbilityServiceManager() = default;

int AbilityServiceManager::ConnectAbility(const Want &want, const IAbilityConnection &conn,
                                          uint64_t token, void *storeArg)
{
    if (conn.OnAbilityDisconnectDone == nullptr || conn.OnAbilityConnectDone == nullptr) {
        HILOG_INFO(HILOG_MODULE_APP, "IAbilityConnection callback func is null");
        return ERR_INVALID_PARAM;
    }

    auto storeArgs = AddStoreArgs(conn, storeArg);
    if (storeArgs == nullptr) {
        return ERR_INVALID_PARAM;
    }
    AbilityMsClient::GetInstance().Initialize();

    int32_t result = AbilityMsClient::GetInstance().ScheduleConnection(&want, token,
        storeArgs->endpoint, CONNECT_ABILITY);
    if (result != EC_SUCCESS) {
        FindById(storeArgs->id, true);
    }
    return result;
}

int AbilityServiceManager::DisconnectAbility(const IAbilityConnection &conn, uint64_t token)
{
    auto store = FindStore(conn);
    if (!store) {
        return ERR_INVALID_PARAM;
    }
    int result = AbilityMsClient::GetInstance().ScheduleConnection(nullptr, token, store->endpoint, DISCONNECT_ABILITY);
    if (result == EC_SUCCESS) {
        FindById(store->id, true);
    }
    return result;
}

AbilityServiceManager::Store AbilityServiceManager::AddStoreArgs(const IAbilityConnection &conn, void *arg)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &store : storeList_) {
        if (store->conn == &conn) {
            return nullptr;
        }
    }
    if (storeList_.size() >= STORE_LIST_CAPACITY || nextId_ == UINTPTR_MAX) {
        return nullptr;
    }
    auto store = std::make_shared<StoreArgs>();
    store->conn = &conn;
    store->callbacks = conn;
    store->storeArg = arg;
    store->id = ++nextId_;
    store->stub.func = ConnectAbilityCallBack;
    store->stub.args = reinterpret_cast<void *>(store->id);
    store->stub.isRemote = false;
    SvcIdentity sid {IPC_INVALID_HANDLE, SERVICE_TYPE_ANONYMOUS, reinterpret_cast<uintptr_t>(&store->stub)};
    IpcIoInit(&store->endpoint, store->endpointBuffer, sizeof(store->endpointBuffer), 1);
    if (!WriteRemoteObject(&store->endpoint, &sid)) {
        return nullptr;
    }
    storeList_.push_back(store);
    return store;
}

AbilityServiceManager::Store AbilityServiceManager::FindStore(const IAbilityConnection &conn)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &store : storeList_) {
        if (store->conn == &conn) {
            return store;
        }
    }
    return nullptr;
}

AbilityServiceManager::Store AbilityServiceManager::FindById(uintptr_t id, bool remove)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = storeList_.begin(); it != storeList_.end(); ++it) {
        auto store = *it;
        if (store->id == id) {
            if (remove) {
                storeList_.erase(it);
            }
            return store;
        }
    }
    return nullptr;
}

int32_t AbilityServiceManager::ConnectAbilityCallBack(uint32_t code, IpcIo *data, IpcIo *reply, MessageOption option)
{
    if (data == nullptr || (code != SCHEDULER_ABILITY_CONNECT && code != SCHEDULER_ABILITY_CONNECT_FAIL &&
        code != SCHEDULER_ABILITY_DISCONNECT)) {
        return ERR_INVALID_PARAM;
    }
    int resultCode = (code != SCHEDULER_ABILITY_CONNECT_FAIL) ? 0 : -1;

    SvcIdentity *serviceSid = nullptr;
    SvcIdentity svc;
    if (code == SCHEDULER_ABILITY_CONNECT) {
        // parse service sid
        bool ret = ReadRemoteObject(data, &svc);
        if (ret) {
            serviceSid = &svc;
        }
    }

    if ((code == SCHEDULER_ABILITY_CONNECT) && (serviceSid == nullptr)) {
        resultCode = -1;
    }
    // parse element
    ElementName elementName = { nullptr };
    if (!DeserializeElement(&elementName, data)) {
        resultCode = -1;
    }
    bool terminal = code != SCHEDULER_ABILITY_CONNECT || resultCode != 0;
    auto store = GetInstance().FindById(reinterpret_cast<uintptr_t>(option.args), terminal);
    if (store && code == SCHEDULER_ABILITY_DISCONNECT) {
        store->callbacks.OnAbilityDisconnectDone(&elementName, resultCode, store->storeArg);
    } else if (store) {
        store->callbacks.OnAbilityConnectDone(&elementName, serviceSid, resultCode, store->storeArg);
    }
    ClearElement(&elementName);
    return ERR_NONE;
}

} // namespace OHOS
