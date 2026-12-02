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

#include "ability_thread.h"

#include <ability.h>
#include <ability_kit_command.h>
#include <ability_service_interface.h>
#include <ability_state.h>
#include <cerrno>
#include <cstdlib>
#include <climits>
#include <unistd.h>
#include "ability_main.h"
#include <cstring>
#ifdef ABILITY_WINDOW_SUPPORT
#include <common/graphic_startup.h>
#include <common/task_manager.h>
#include <dock/screen_device_proxy.h>
#include <font/ui_font_header.h>
#include <sys/prctl.h>
#endif
#include <dlfcn.h>
#include <dirent.h>
#include <kvstore_env.h>

#include "ability_env.h"
#include "ability_env_impl.h"
#include "ability_info.h"
#include "ability_loader.h"
#include "ability_service_interface.h"
#include "adapter.h"
#include "element_name_utils.h"
#include "ipc_skeleton.h"
#include "log.h"
#include "rpc_errno.h"

namespace OHOS {
namespace {
constexpr static char PATH_SEPARATOR[] = "/";
constexpr static char LIB_PREFIX[] = "/lib";
constexpr static char LIB_SUFFIX[] = ".so";
#if defined(__arm__)
constexpr static char NATIVE_LIB_ABI[] = "armeabi-v7a";
#elif defined(__aarch64__)
constexpr static char NATIVE_LIB_ABI[] = "arm64-v8a";
#elif defined(__riscv) && (__riscv_xlen == 32)
constexpr static char NATIVE_LIB_ABI[] = "riscv32";
#elif defined(__riscv) && (__riscv_xlen == 64)
constexpr static char NATIVE_LIB_ABI[] = "riscv64";
#else
constexpr static char NATIVE_LIB_ABI[] = "";
#endif
#if defined(__arm__)
constexpr char EXEC_ABI[] = "arm-linux-ohos";
#elif defined(__aarch64__)
constexpr char EXEC_ABI[] = "aarch64-linux-ohos";
#elif defined(__riscv) && (__riscv_xlen == 32)
constexpr char EXEC_ABI[] = "riscv32-linux-ohos";
#elif defined(__riscv) && (__riscv_xlen == 64)
constexpr char EXEC_ABI[] = "riscv64-linux-ohos";
#else
constexpr char EXEC_ABI[] = "";
#endif

bool IsPathComponent(const std::string &value)
{
    return !value.empty() && value != "." && value != ".." && value.find('/') == std::string::npos;
}

std::string GetNativeBinPath(const std::string &bundle, const std::string &module)
{
    return "/storage/app/run/" + bundle + "/" + module + "/libs/" + EXEC_ABI + "/" + module + ".bin";
}

bool IsExecModule(const std::string &module)
{
    const char *launched = getenv("OHOS_NATIVE_MODULE");
    return launched != nullptr && module == launched;
}
constexpr static char NATIVE_LIB_DIR[] = "libs";
constexpr static char ACE_ABILITY_NAME[] = "AceAbility";
#ifdef ABILITY_WINDOW_SUPPORT
#ifdef OPENHARMONY_FONT_PATH
constexpr static char FONT_PATH[] = "/storage/data/";
#else
constexpr static char FONT_PATH[] = "/sdcard/data/";
#endif
constexpr static int UI_TASK_HANDLER_PERIOD = 10 * 1000; // UI task execute period is 10ms
constexpr static char UI_TASK_THREAD_NAME[] = "UITaskPost";
static uint32_t g_fontPsramBaseAddr[MIN_FONT_PSRAM_LENGTH / 4];
#endif
}
extern "C" int TryExecNativeAbility(const char *bundle, const char *module, const char *ability, const char *token)
{
    if (bundle == nullptr || module == nullptr || ability == nullptr || token == nullptr ||
        !IsPathComponent(bundle) || !IsPathComponent(module)) {
        return -1;
    }
    std::string path = GetNativeBinPath(bundle, module);
    char canonical[PATH_MAX];
    if (realpath(path.c_str(), canonical) == nullptr) {
        return errno == ENOENT ? 0 : -1;
    }
    if (path != canonical || setenv("OHOS_NATIVE_TOKEN", token, 1) != 0 || setenv("OHOS_NATIVE_MODULE", module, 1) != 0 ||
        setenv("OHOS_NATIVE_BUNDLE_NAME", bundle, 1) != 0 || setenv("OHOS_NATIVE_ABILITY_NAME", ability, 1) != 0) {
        return -1;
    }
    const char *prior = getenv("LD_LIBRARY_PATH");
    std::string libPath = path.substr(0, path.rfind('/'));
    if (prior != nullptr && *prior != 0) {
        libPath = std::string(prior) + ":" + libPath;
    }
    if (setenv("LD_LIBRARY_PATH", libPath.c_str(), 1) != 0) {
        return -1;
    }
    execl(canonical, bundle, static_cast<char *>(nullptr));
    return -1;
}
std::atomic<bool> AbilityThread::isAppRunning_ { true };
bool AbilityThread::isNativeApp_ = true;
bool AbilityThread::isDisplayInited_ = false;

AbilityThread::~AbilityThread()
{
#ifdef ABILITY_WINDOW_SUPPORT
    if (uiThreadStarted_) {
        isAppRunning_ = false;
        pthread_join(uiThread_, nullptr);
    }
#endif
    AdapterFree(identity_);
    delete abilityScheduler_;
    abilityScheduler_ = nullptr;
    delete eventHandler_;
    eventHandler_ = nullptr;
}

int AbilityThread::ThreadMain(uint64_t token)
{
    HILOG_INFO(HILOG_MODULE_APP, "AbilityThread::ThreadMain enter");

    AbilityThread abilityThread;
    if (!abilityThread.AttachBundle(token)) {
        return -1;
    }

    HILOG_INFO(HILOG_MODULE_APP, "AbilityThread::ThreadMain start loop");
    abilityThread.Run();
    return 0;
}

#ifdef ABILITY_WINDOW_SUPPORT
void *AbilityThread::UITaskPost(void *arg)
{
    prctl(PR_SET_NAME, UI_TASK_THREAD_NAME);

    auto handler = static_cast<AbilityEventHandler *>(arg);
    if (handler == nullptr) {
        HILOG_ERROR(HILOG_MODULE_APP, "EventHandler is nullptr, fail to start loop");
        return nullptr;
    }


    HILOG_INFO(HILOG_MODULE_APP, "start UITaskPost loop");
    while (isAppRunning_) {
        handler->PostTask([] {
            TaskManager::GetInstance()->TaskHandler();
        });
        usleep(UI_TASK_HANDLER_PERIOD);
    }
    return nullptr;
}

void AbilityThread::InitUITaskEnv()
{
    if (isDisplayInited_) {
        return;
    }

    HILOG_INFO(HILOG_MODULE_APP, "Hal and UI init");
    GraphicStartUp::Init();
    GraphicStartUp::InitFontEngine(reinterpret_cast<uintptr_t>(g_fontPsramBaseAddr), MIN_FONT_PSRAM_LENGTH,
        const_cast<char *>(FONT_PATH), DEFAULT_VECTOR_FONT_FILENAME);
    auto screenDevice = new ScreenDevice();
    ScreenDeviceProxy::GetInstance()->SetDevice(screenDevice);

    HILOG_INFO(HILOG_MODULE_APP, "Create UITaskPost thread");
    int ret = pthread_create(&uiThread_, nullptr, AbilityThread::UITaskPost, eventHandler_);
    if (ret != 0) {
        HILOG_ERROR(HILOG_MODULE_APP, "create UI post thread error, %{public}d", ret);
        exit(-1);
    }
    uiThreadStarted_ = true;
    isDisplayInited_ = true;
}
#endif

void AbilityThread::StartAbilityCallback(const Want &want)
{
    if ((want.sid == nullptr) || (want.element == nullptr)) {
        return;
    }
    HILOG_INFO(HILOG_MODULE_APP, "start ability callback");
    IpcIo io;
    char data[MAX_IO_SIZE];
    IpcIoInit(&io, data, MAX_IO_SIZE, 0);
    if (!SerializeElement(&io, want.element)) {
        return;
    }
    WriteInt32(&io, EC_SUCCESS);
    MessageOption option;
    MessageOptionInit(&option);
    option.flags = TF_OP_ASYNC;
    if (SendRequest(*(want.sid), SCHEDULER_APP_INIT, &io, nullptr, option, nullptr) != ERR_NONE) {
        HILOG_ERROR(HILOG_MODULE_APP, "start ability callback failed, ipc error");
    }
}

void AbilityThread::LoadNativeLibs(const std::string &libDir)
{
    if (libDir.empty() || libDir.size() > PATH_MAX) {
        return;
    }
    char realDirPath[PATH_MAX] = { 0 };
    if (realpath(libDir.c_str(), realDirPath) == nullptr) {
        return;
    }
    DIR *dir = opendir(realDirPath);
    if (dir == nullptr) {
        HILOG_ERROR(HILOG_MODULE_APP, "Fail to opendir %{public}s", realDirPath);
        return;
    }
    struct dirent *entry = nullptr;
    while ((entry = readdir(dir)) != nullptr) {
        std::string fileName(entry->d_name);
        if (fileName == "." || fileName == "..") {
            continue;
        }
        if (fileName.size() <= sizeof(LIB_SUFFIX) - 1) {
            continue;
        }
        if (fileName.compare(fileName.size() - (sizeof(LIB_SUFFIX) - 1),
                             sizeof(LIB_SUFFIX) - 1, LIB_SUFFIX) != 0) {
            continue;
        }
        std::string libPath = std::string(realDirPath) + PATH_SEPARATOR + fileName;
        if (libPath.size() > PATH_MAX) {
            continue;
        }
        char realPath[PATH_MAX] = { 0 };
        if (realpath(libPath.c_str(), realPath) == nullptr) {
            HILOG_ERROR(HILOG_MODULE_APP, "Fail to get realpath of %{public}s", libPath.c_str());
            continue;
        }
        void *handle = dlopen(static_cast<char *>(realPath), RTLD_NOW | RTLD_GLOBAL);
        if (handle == nullptr) {
            HILOG_ERROR(HILOG_MODULE_APP, "Fail to dlopen %{public}s, [%{public}s]", libPath.c_str(), dlerror());
            closedir(dir);
            exit(-1);
        }
        handle_.emplace_front(handle);
        HILOG_INFO(HILOG_MODULE_APP, "Loaded native lib: %{public}s", libPath.c_str());
    }
    closedir(dir);
}

void AbilityThread::PerformAppInit(const AppInfo &appInfo)
{
    HILOG_INFO(HILOG_MODULE_APP, "Start app init");
    if ((appInfo.bundleName.empty()) || (appInfo.srcPath.empty())) {
        HILOG_ERROR(HILOG_MODULE_APP, "appInfo is null");
        return;
    }
    if (!appInfo.isNativeApp && (appInfo.moduleNames.size() != 1)) {
        HILOG_ERROR(HILOG_MODULE_APP, "only native app support multi hap");
        return;
    }
    AbilityEnvImpl::GetInstance().SetAppInfo(appInfo);
    AbilityThread::isNativeApp_ = appInfo.isNativeApp;

    for (const auto &module : appInfo.moduleNames) {
        if (appInfo.isNativeApp) {
            std::string libDir = appInfo.srcPath + PATH_SEPARATOR + module + PATH_SEPARATOR +
                                 NATIVE_LIB_DIR + PATH_SEPARATOR + NATIVE_LIB_ABI;
            if (std::getenv("OHOS_NATIVE_TOKEN") != nullptr && std::getenv("OHOS_NATIVE_BUNDLE_NAME") != nullptr &&
                appInfo.bundleName == std::getenv("OHOS_NATIVE_BUNDLE_NAME") &&
                IsExecModule(module)) {
                continue;
            }

            LoadNativeLibs(libDir);
            std::string modulePath = appInfo.srcPath + PATH_SEPARATOR + module + LIB_PREFIX + module + LIB_SUFFIX;
            if (modulePath.size() > PATH_MAX) {
                continue;
            }
            char realPath[PATH_MAX] = { 0 };
            if (realpath(modulePath.c_str(), realPath) == nullptr) {
                HILOG_ERROR(HILOG_MODULE_APP, "Fail to get realpath of %{public}s", modulePath.c_str());
                continue;
            }
            void *handle = dlopen(static_cast<char *>(realPath), RTLD_NOW | RTLD_GLOBAL);
            if (handle == nullptr) {
                HILOG_ERROR(HILOG_MODULE_APP, "Fail to dlopen %{public}s, [%{public}s]", modulePath.c_str(), dlerror());
                exit(-1);
            }
            handle_.emplace_front(handle);
        }
    }

    int ret = UtilsSetEnv(GetDataPath());
    HILOG_INFO(HILOG_MODULE_APP, "Set env ret: %{public}d, App init end", ret);
}

void AbilityThread::PerformAppExit()
{
    HILOG_INFO(HILOG_MODULE_APP, "perform app exit");
    if (eventHandler_ == nullptr) {
        return;
    }

    eventHandler_->PostTask([] {
        AbilityThread::isAppRunning_ = false;
    });
    for (auto handle : handle_) {
        dlclose(handle);
    }
    eventHandler_->PostQuit();
    handle_.clear();
}

void AbilityThread::PerformTransactAbilityState(const Want &want, int state, uint64_t token, int abilityType)
{
    HILOG_INFO(HILOG_MODULE_APP, "perform transact ability state to [%{public}d]", state);
    Ability *ability = nullptr;
    auto iter = abilities_.find(token);
    if ((iter == abilities_.end()) || (iter->second == nullptr)) {
        if (want.element == nullptr) {
            HILOG_ERROR(HILOG_MODULE_APP, "element name is null, fail to load ability");
            AbilityMsClient::GetInstance().SchedulerLifecycleDone(token, STATE_INITIAL);
            return;
        }
        auto abilityName = isNativeApp_ ? want.element->abilityName : ACE_ABILITY_NAME;
        ability = AbilityLoader::GetInstance().GetAbilityByName(abilityName);
        if (ability == nullptr) {
            HILOG_ERROR(HILOG_MODULE_APP, "fail to load ability: %{public}s", abilityName);
            AbilityMsClient::GetInstance().SchedulerLifecycleDone(token, STATE_INITIAL);
            return;
        }
        HILOG_INFO(HILOG_MODULE_APP, "Create ability success [%{public}s]", want.element->abilityName);

        // Only page ability need to init display
#ifdef ABILITY_WINDOW_SUPPORT
        if (abilityType == PAGE) {
            InitUITaskEnv();
        }
#endif
        ability->Init(token, abilityType, AbilityThread::isNativeApp_);
        abilities_[token] = ability;
    } else {
        ability = iter->second;
    }

    if (ability->GetState() != state) {
        HandleLifecycleTransaction(*ability, want, state);
    }

    HILOG_INFO(HILOG_MODULE_APP, "perform transact ability state done [%{public}d]", ability->GetState());
    const int doneState = ability->GetState();
    AbilityMsClient::GetInstance().SchedulerLifecycleDone(token, doneState);
    if (doneState == STATE_ACTIVE) {
        StartAbilityCallback(want);
    }

    if (doneState == STATE_INITIAL) {
        abilities_.erase(token);
        delete ability;
        if (abilities_.empty() && std::getenv("OHOS_NATIVE_TOKEN") != nullptr) {
            PerformAppExit();
        }
    }
}

void AbilityThread::PerformConnectAbility(const Want &want, uint64_t token)
{
    auto iter = abilities_.find(token);
    if (iter == abilities_.end() || iter->second == nullptr) {
        HILOG_ERROR(HILOG_MODULE_APP, "app has been stopped");
        return;
    }
    const SvcIdentity *sid = iter->second->OnConnect(want);
    AbilityMsClient::GetInstance().ScheduleAms(nullptr, token, sid, CONNECT_ABILITY_DONE);
}

void AbilityThread::PerformDisconnectAbility(const Want &want, uint64_t token)
{
    auto iter = abilities_.find(token);
    if (iter == abilities_.end() || iter->second == nullptr) {
        HILOG_ERROR(HILOG_MODULE_APP, "app has been stopped");
        return;
    }
    iter->second->OnDisconnect(want);
    AbilityMsClient::GetInstance().ScheduleAms(nullptr, token, nullptr, DISCONNECT_ABILITY_DONE);
}

void AbilityThread::PerformDumpAbility(const Want &want, uint64_t token)
{
    auto iter = abilities_.find(token);
    if (iter == abilities_.end() || iter->second == nullptr) {
        HILOG_ERROR(HILOG_MODULE_APP, "app has been stopped");
        return;
    }
    if (want.sid == nullptr) {
        HILOG_ERROR(HILOG_MODULE_APP, "SvcIdentity is null, dump failed");
        return;
    }
    std::string extra("");
    if (want.data != nullptr) {
        auto str = static_cast<char *>(want.data);
        if (want.dataLength == strlen(str) + 1) {
            extra = str;
        }
    }
    iter->second->Dump(extra);
    std::string dumpInfo = iter->second->GetDumpInfo();
    IpcIo io;
    char data[MAX_IO_SIZE];
    IpcIoInit(&io, data, MAX_IO_SIZE, 1);
    WriteString(&io, dumpInfo.c_str());
    MessageOption option;
    MessageOptionInit(&option);
    option.flags = TF_OP_ASYNC;
    if (SendRequest(*(want.sid), SCHEDULER_DUMP_ABILITY, &io, nullptr, option, nullptr) != ERR_NONE) {
        HILOG_ERROR(HILOG_MODULE_APP, "dump ability failed, ipc error");
    }
    ReleaseSvc(*(want.sid));
}

void AbilityThread::HandleLifecycleTransaction(Ability &ability, const Want &want, int state)
{
    // Switch INITIAL state to INACTIVE state
    if (ability.GetState() == STATE_INITIAL) {
        ability.OnStart(want);
    }

    // Switch ACTIVE state to INACTIVE state
    if (ability.GetState() == STATE_ACTIVE) {
        ability.OnInactive();
    }

    switch (state) {
        case STATE_INITIAL: {
            if (ability.GetState() == STATE_INACTIVE) {
                ability.OnBackground();
            }
            ability.OnStop();
            break;
        }
        case STATE_INACTIVE: {
            // Not support transact from BACKGROUND to INACTIVE state
            break;
        }
        case STATE_ACTIVE: {
            ability.OnActive(want);
            break;
        }
        case STATE_BACKGROUND: {
            if (ability.GetState() == STATE_INACTIVE) {
                ability.OnBackground();
            }
            break;
        }
        default: {
            HILOG_ERROR(HILOG_MODULE_APP, "Unknown target state: %{public}d", state);
            break;
        }
    }
}

bool AbilityThread::AttachBundle(uint64_t token)
{
    eventHandler_ = new AbilityEventHandler();
    abilityScheduler_ = new AbilityScheduler(*eventHandler_, *this);
    if (!AbilityMsClient::GetInstance().Initialize()) {
        HILOG_ERROR(HILOG_MODULE_APP, "ams feature is null");
        return false;
    }

    identity_ = static_cast<SvcIdentity *>(AdapterMalloc(sizeof(SvcIdentity)));
    if (identity_ == nullptr) {
        HILOG_ERROR(HILOG_MODULE_APP, "ams identity is null");
        return false;
    }

    objectStub_.func = AbilityScheduler::AmsCallback;
    objectStub_.args = (void*)abilityScheduler_;
    objectStub_.isRemote = false;
    identity_->handle = IPC_INVALID_HANDLE;
    identity_->token = SERVICE_TYPE_ANONYMOUS;
    identity_->cookie = reinterpret_cast<uintptr_t>(&objectStub_);
    return AbilityMsClient::GetInstance().ScheduleAms(nullptr, token, identity_, ATTACH_BUNDLE) == EC_SUCCESS;
}

void AbilityThread::Run()
{
    if (eventHandler_) {
        eventHandler_->Run();
    }
}
} //  namespace OHOS
