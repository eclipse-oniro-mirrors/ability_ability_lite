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
#include "oh_ability_sys.h"

#include <ability.h>
#include <ability_context.h>
#include <ability_loader.h>
#ifdef ABILITY_WINDOW_SUPPORT
#include <ability_slice.h>
#include <ability_slice_manager.h>
#include <ability_window.h>
#include <common/screen.h>
#include <components/root_view.h>
#endif
#include <ability_manager.h>
#include <ability_connection.h>
#include <element_name.h>
#include <want.h>
#include <ability_env.h>

#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <string>

struct OH_AbilityContext {
    void *adapter;
    OH_AbilityCallbacks callbacks;
    uintptr_t connection;
};

struct OH_AbilityRemoteObject {
    SvcIdentity svc;
};

namespace OHOS {

static OH_AbilityContext *g_bridgeCtx = nullptr;

#ifdef ABILITY_WINDOW_SUPPORT
class NativeBridgeSlice : public OHOS::AbilitySlice {
public:
    NativeBridgeSlice() = default;
    ~NativeBridgeSlice() override = default;

    void OnStart(const Want &want) override
    {
        RootView *root = RootView::GetInstance();
        root->Resize(Screen::GetInstance().GetWidth(), Screen::GetInstance().GetHeight());
        root->SetStyle(STYLE_BACKGROUND_COLOR, Color::Black().full);
        if (g_bridgeCtx != nullptr && g_bridgeCtx->callbacks.OnCreate != nullptr) {
            g_bridgeCtx->callbacks.OnCreate(g_bridgeCtx);
        }
        SetUIContent(root);
        root->Invalidate();
        AbilitySlice::OnStart(want);
    }
};
REGISTER_AS(NativeBridgeSlice)
#endif

class NativeAbilityAdapter : public OHOS::Ability {
public:
    explicit NativeAbilityAdapter(OH_AbilityContext *ctx) : ctx_(ctx)
    {
        ctx_->adapter = this;
    }

    ~NativeAbilityAdapter() override
    {
        if (ctx_->adapter == this) {
            ctx_->adapter = nullptr;
        }
    }

    void OnStart(const Want &want) override
    {
#ifdef ABILITY_WINDOW_SUPPORT
        if (abilitySliceManager_ != nullptr) {
            SetMainRoute("NativeBridgeSlice");
            Ability::OnStart(want);
            return;
        }
#endif
#ifdef ABILITY_WINDOW_SUPPORT
        delete abilitySliceManager_;
        abilitySliceManager_ = nullptr;
        RootView *fallbackRoot = nullptr;
        if (abilityWindow_ != nullptr) {
            fallbackRoot = RootView::GetInstance();
            fallbackRoot->Resize(Screen::GetInstance().GetWidth(), Screen::GetInstance().GetHeight());
            fallbackRoot->SetStyle(STYLE_BACKGROUND_COLOR, Color::Black().full);
        }
#endif
        if (ctx_->callbacks.OnCreate != nullptr) {
            OH_Want ohWant;
            ohWant.ownedWant = nullptr;
            ohWant.ownedElement = nullptr;
            ohWant.internalWant = const_cast<Want *>(&want);
            ctx_->callbacks.OnCreate(ctx_);
        }
#ifdef ABILITY_WINDOW_SUPPORT
        if (fallbackRoot != nullptr) {
            SetUIContent(fallbackRoot);
            fallbackRoot->Invalidate();
            if (!abilityWindow_->HasAttachedRootView()) {
                delete abilityWindow_;
                abilityWindow_ = nullptr;
            }
        }
#endif
        Ability::OnStart(want);
    }

    void OnInactive() override
    {
        if (ctx_->callbacks.OnInactive != nullptr) {
            ctx_->callbacks.OnInactive(ctx_);
        }
        Ability::OnInactive();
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
        if (ctx_->callbacks.OnStop != nullptr) {
            ctx_->callbacks.OnStop(ctx_);
        }
        if (ctx_->callbacks.OnDestroy != nullptr) {
            ctx_->callbacks.OnDestroy(ctx_);
        }
        Ability::OnStop();
    }

    const SvcIdentity *OnConnect(const Want &want) override
    {
        return nullptr;
    }

    void OnDisconnect(const Want &want) override
    {
    }

private:
    OH_AbilityContext *ctx_;
};

} // namespace OHOS

using OHOS::NativeAbilityAdapter;

OH_AbilityErrCode OH_Ability_Register(const OH_Want *want,
                                      const OH_AbilityCallbacks *callbacks,
                                      OH_AbilityContext **ctx)
{
    if (callbacks == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    OH_AbilityContext *context = new (std::nothrow) OH_AbilityContext();
    if (context == nullptr) {
        return OH_ABILITY_ERR_INTERNAL;
    }
    context->callbacks = *callbacks;
    context->connection = 0;

    std::string abilityName = "NativeAbility";
    if (want != nullptr && want->internalWant != nullptr && want->internalWant->element != nullptr &&
        want->internalWant->element->abilityName != nullptr) {
        abilityName = want->internalWant->element->abilityName;
    } else if (want != nullptr && want->ownedWant != nullptr && want->ownedWant->element != nullptr &&
               want->ownedWant->element->abilityName != nullptr) {
        abilityName = want->ownedWant->element->abilityName;
    }
    OHOS::AbilityLoader::GetInstance().RegisterAbility(abilityName,
        [context]() -> OHOS::Ability* { return new (std::nothrow) NativeAbilityAdapter(context); });
    OHOS::g_bridgeCtx = context;

    if (ctx != nullptr) {
        *ctx = context;
    }

    return OH_ABILITY_ERR_OK;
}

OH_AbilityErrCode OH_Ability_Start(OH_AbilityContext *ctx, const OH_Want *want)
{
    if (want == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    Want internalWant;
    if (want->internalWant != nullptr) {
        internalWant = *want->internalWant;
    } else if (want->ownedWant != nullptr) {
        internalWant = *want->ownedWant;
    } else {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    int ret = ::StartAbility(&internalWant);
    return (ret == 0) ? OH_ABILITY_ERR_OK : OH_ABILITY_ERR_INTERNAL;
}

OH_AbilityErrCode OH_Ability_Terminate(OH_AbilityContext *ctx, const OH_Want *want)
{
    if (ctx == nullptr || ctx->adapter == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }

    NativeAbilityAdapter *adapter = static_cast<NativeAbilityAdapter *>(ctx->adapter);
    int ret = adapter->TerminateAbility();
    return (ret == 0) ? OH_ABILITY_ERR_OK : OH_ABILITY_ERR_INTERNAL;
}

OH_AbilityErrCode OH_Ability_GetBundleName(const OH_AbilityContext *context,
                                           const char **bundleName)
{
    if (context == nullptr || bundleName == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }
    const char *name = GetBundleName();
    *bundleName = (name != nullptr) ? name : "";
    return OH_ABILITY_ERR_OK;
}

OH_AbilityErrCode OH_Ability_GetSourcePath(const OH_AbilityContext *context,
                                           const char **sourcePath)
{
    if (context == nullptr || sourcePath == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }
    const char *path = GetSrcPath();
    *sourcePath = (path != nullptr) ? path : "";
    return OH_ABILITY_ERR_OK;
}

OH_AbilityErrCode OH_Ability_GetDataPath(const OH_AbilityContext *context,
                                         const char **dataPath)
{
    if (context == nullptr || dataPath == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }
    const char *path = GetDataPath();
    *dataPath = (path != nullptr) ? path : "";
    return OH_ABILITY_ERR_OK;
}

OH_AbilityErrCode OH_Ability_Stop(OH_AbilityContext *ctx, const OH_Want *want)
{
    if (ctx == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }
    if (want == nullptr) {
        return OH_Ability_Terminate(ctx, nullptr);
    }
    const Want *target = GetWantForQuery(want);
    if (target == nullptr || target->element == nullptr || target->element->bundleName == nullptr ||
        target->element->abilityName == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }
    int ret = ::StopAbility(target);
    return (ret == 0) ? OH_ABILITY_ERR_OK : OH_ABILITY_ERR_INTERNAL;
}

namespace {

struct CApiConnection : public IAbilityConnection {
    OH_AbilityConnectCallback cb {};
    void *userData = nullptr;
    OH_AbilityContext *ctx = nullptr;
    OH_AbilityRemoteObject remote {};
    bool connected = false;
    bool disconnecting = false;
};

using Connection = std::shared_ptr<CApiConnection>;
std::mutex g_connectionMutex;
std::map<uintptr_t, Connection> g_connections;
uintptr_t g_nextConnection = 0;

Connection FindConnection(uintptr_t id, bool remove)
{
    auto it = g_connections.find(id);
    if (it == g_connections.end()) {
        return nullptr;
    }
    auto conn = it->second;
    if (remove) {
        conn->ctx->connection = 0;
        g_connections.erase(it);
    }
    return conn;
}

void CApiOnConnectDone(ElementName *, SvcIdentity *sid, int result, void *data)
{
    Connection conn;
    bool failed = result != 0 || sid == nullptr;
    {
        std::lock_guard<std::mutex> lock(g_connectionMutex);
        conn = FindConnection(reinterpret_cast<uintptr_t>(data), failed);
        if (!conn || (!failed && conn->connected)) {
            return;
        }
        if (!failed) {
            conn->remote.svc = *sid;
            conn->connected = true;
        }
    }
    if (failed) {
        if (conn->cb.OnFailed != nullptr) {
            conn->cb.OnFailed(result != 0 ? result : OH_ABILITY_ERR_INTERNAL, conn->userData);
        }
    } else if (conn->cb.OnConnect != nullptr) {
        conn->cb.OnConnect(&conn->remote, conn->userData);
    }
}

void CApiOnDisconnectDone(ElementName *, int, void *data)
{
    Connection conn;
    {
        std::lock_guard<std::mutex> lock(g_connectionMutex);
        conn = FindConnection(reinterpret_cast<uintptr_t>(data), true);
    }
    if (conn && conn->cb.OnDisconnect != nullptr) {
        conn->cb.OnDisconnect(conn->connected ? &conn->remote : nullptr, conn->userData);
    }
}

} // anonymous namespace

OH_AbilityErrCode OH_Ability_Connect(OH_AbilityContext *ctx, const OH_Want *want,
    const OH_AbilityConnectCallback *callback, void *userData)
{
    const Want *target = GetWantForQuery(want);
    if (ctx == nullptr || target == nullptr || callback == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }
    Connection conn(new (std::nothrow) CApiConnection());
    if (!conn) {
        return OH_ABILITY_ERR_INTERNAL;
    }
    conn->cb = *callback;
    conn->userData = userData;
    conn->ctx = ctx;
    conn->OnAbilityConnectDone = CApiOnConnectDone;
    conn->OnAbilityDisconnectDone = CApiOnDisconnectDone;
    uintptr_t id;
    {
        std::lock_guard<std::mutex> lock(g_connectionMutex);
        if (ctx->connection != 0) {
            return OH_ABILITY_ERR_INVALID_PARAM;
        }
        if (g_nextConnection == UINTPTR_MAX) {
            return OH_ABILITY_ERR_INTERNAL;
        }
        id = ++g_nextConnection;
        g_connections.emplace(id, conn);
        ctx->connection = id;
    }
    int ret = ConnectAbility(target, conn.get(), reinterpret_cast<void *>(id));
    if (ret != 0) {
        CApiOnConnectDone(nullptr, nullptr, ret, reinterpret_cast<void *>(id));
        return OH_ABILITY_ERR_INTERNAL;
    }
    return OH_ABILITY_ERR_OK;
}

OH_AbilityErrCode OH_Ability_Disconnect(OH_AbilityContext *ctx,
    const OH_AbilityConnectCallback *callback)
{
    if (ctx == nullptr) {
        return OH_ABILITY_ERR_INVALID_PARAM;
    }
    Connection conn;
    uintptr_t id;
    {
        std::lock_guard<std::mutex> lock(g_connectionMutex);
        id = ctx->connection;
        conn = FindConnection(id, false);
        if (!conn) {
            return OH_ABILITY_ERR_NOT_FOUND;
        }
        if (conn->disconnecting || !conn->connected) {
            return OH_ABILITY_ERR_INVALID_PARAM;
        }
        conn->disconnecting = true;
    }
    if (DisconnectAbility(conn.get()) != 0) {
        std::lock_guard<std::mutex> lock(g_connectionMutex);
        conn->disconnecting = false;
        return OH_ABILITY_ERR_INTERNAL;
    }
    CApiOnDisconnectDone(nullptr, 0, reinterpret_cast<void *>(id));
    return OH_ABILITY_ERR_OK;
}

