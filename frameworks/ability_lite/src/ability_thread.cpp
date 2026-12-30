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
#include <vector>
#include <cstdio>
#include "ability_main.h"
#include <cstring>
#include "cJSON.h"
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
constexpr static char NATIVE_LIB_ABI[] = "arm-linux-ohos";
constexpr static char NATIVE_LIB_ABI_LEGACY[] = "armeabi-v7a";
#elif defined(__aarch64__)
constexpr static char NATIVE_LIB_ABI[] = "aarch64-linux-ohos";
constexpr static char NATIVE_LIB_ABI_LEGACY[] = "arm64-v8a";
#elif defined(__riscv) && (__riscv_xlen == 32)
constexpr static char NATIVE_LIB_ABI[] = "riscv32-linux-ohos";
constexpr static char NATIVE_LIB_ABI_LEGACY[] = "riscv32";
#elif defined(__riscv) && (__riscv_xlen == 64)
constexpr static char NATIVE_LIB_ABI[] = "riscv64-linux-ohos";
constexpr static char NATIVE_LIB_ABI_LEGACY[] = "riscv64";
#else
constexpr static char NATIVE_LIB_ABI[] = "";
constexpr static char NATIVE_LIB_ABI_LEGACY[] = "";
#endif
constexpr static char NATIVE_BIN_SUFFIX[] = ".bin";
constexpr static char NATIVE_APP_ROOT[] = "/storage/app/run/";
constexpr static char NATIVE_APP_PROFILE[] = "config.json";
constexpr static size_t MAX_PROFILE_SIZE = 64 * 1024; // installed config.json size cap
constexpr static char APP_NS_DEFAULT_NAME[] = "default";
constexpr static char APP_NS_INHERIT_ALL_LIBS[] = "allow_all_shared_libs";

bool IsPathComponent(const std::string &value)
{
    return !value.empty() && value != "." && value != ".." && value.find('/') == std::string::npos;
}

// entry .bin candidates: {module}.bin / {ability}.bin / {bundle short name}.bin under both the
// triple abi dir and the legacy abi dir, so the old layout libs/arm-linux-ohos/<module>.bin and the
// new hap layouts libs/armeabi-v7a/<abilityName>.bin and libs/armeabi-v7a/<bundleShort>.bin are
// picked up without re-packaging
std::vector<std::string> GetExecBinCandidates(const std::string &bundle, const std::string &module,
    const std::string &ability)
{
    const std::string base = std::string(NATIVE_APP_ROOT) + bundle + "/" + module + "/libs/";
    const char *abis[] = { NATIVE_LIB_ABI, NATIVE_LIB_ABI_LEGACY };
    // some packing tools name the entry bin after the bundle's last segment (com.ohos.foo -> foo.bin)
    const size_t lastDot = bundle.rfind('.');
    const std::string shortName = lastDot == std::string::npos ? "" : bundle.substr(lastDot + 1);
    std::vector<std::string> candidates;
    for (const char *abi : abis) {
        if (abi == nullptr || *abi == '\0') {
            continue;
        }
        candidates.push_back(base + abi + "/" + module + NATIVE_BIN_SUFFIX);
        if (!ability.empty() && ability != module) {
            candidates.push_back(base + abi + "/" + ability + NATIVE_BIN_SUFFIX);
        }
        if (!shortName.empty() && shortName != module && shortName != ability) {
            candidates.push_back(base + abi + "/" + shortName + NATIVE_BIN_SUFFIX);
        }
    }
    return candidates;
}

// reads the installed config.json and returns the srcPath of the given ability ("" when absent);
// srcPath lets the entry bin keep any file name instead of the {module}/{ability}/{bundleShort}.bin
// naming rule. Runs as root in the spawned child before exec, so the profile is always readable
std::string GetAbilitySrcPath(const std::string &bundle, const std::string &module, const std::string &ability)
{
    const std::string profilePath = std::string(NATIVE_APP_ROOT) + bundle + "/" + module + "/" +
                                    NATIVE_APP_PROFILE;
    FILE *fp = fopen(profilePath.c_str(), "rb");
    if (fp == nullptr) {
        HILOG_ERROR(HILOG_MODULE_APP, "native exec: profile open fail %{public}s errno %{public}d",
            profilePath.c_str(), errno);
        return "";
    }
    std::string content;
    char buf[256];
    size_t nread = 0;
    while ((nread = fread(buf, 1, sizeof(buf), fp)) > 0) {
        content.append(buf, nread);
        if (content.size() > MAX_PROFILE_SIZE) {
            (void)fclose(fp);
            return "";
        }
    }
    (void)fclose(fp);
    cJSON *root = cJSON_Parse(content.c_str());
    if (root == nullptr) {
        HILOG_ERROR(HILOG_MODULE_APP, "native exec: profile parse fail size %{public}zu", content.size());
        return "";
    }
    std::string srcPath;
    const cJSON *abilities = cJSON_GetObjectItem(cJSON_GetObjectItem(root, "module"), "abilities");
    if (abilities == nullptr) {
        HILOG_ERROR(HILOG_MODULE_APP, "native exec: profile has no module.abilities");
    }
    const cJSON *item = nullptr;
    cJSON_ArrayForEach(item, abilities) {
        const cJSON *nameItem = cJSON_GetObjectItem(item, "name");
        if (nameItem == nullptr || !cJSON_IsString(nameItem) ||
            strcmp(nameItem->valuestring, ability.c_str()) != 0) {
            continue;
        }
        const cJSON *srcItem = cJSON_GetObjectItem(item, "srcPath");
        if (srcItem != nullptr && cJSON_IsString(srcItem)) {
            srcPath = srcItem->valuestring;
        }
        break;
    }
    cJSON_Delete(root);
    HILOG_INFO(HILOG_MODULE_APP, "native exec: profile srcPath '%{public}s' for ability %{public}s",
        srcPath.c_str(), ability.c_str());
    return srcPath;
}

// srcPath candidates: packing tools place the native entry bin either under {module}/libs/<abi>/ or
// right beside config.json, both layouts are tried for every usable abi name
void AppendSrcPathCandidates(std::vector<std::string> &candidates, const std::string &bundleRoot,
    const std::string &module, const std::string &srcName)
{
    const char *abis[] = { NATIVE_LIB_ABI, NATIVE_LIB_ABI_LEGACY };
    for (const char *abi : abis) {
        if (abi == nullptr || *abi == '\0') {
            continue;
        }
        candidates.push_back(bundleRoot + PATH_SEPARATOR + module + "/libs/" + abi +
                             PATH_SEPARATOR + srcName);
    }
    candidates.push_back(bundleRoot + PATH_SEPARATOR + module + PATH_SEPARATOR + srcName);
}

// picks the first candidate resolving to a real file strictly inside the bundle root: the realpath
// prefix check rejects symlink or path-component escapes regardless of what the package config
// declared (stronger than a plain candidate==canonical check, which only caught the leaf being a
// symlink). Returns 0 with resolved set, 1 when every candidate misses, -1 on filesystem errors
int FindValidCandidate(const std::vector<std::string> &candidates, const char *rootCanonical,
    std::string &resolved)
{
    char canonical[PATH_MAX] = { 0 };
    const size_t rootLen = strlen(rootCanonical);
    for (const auto &candidate : candidates) {
        if (candidate.size() >= PATH_MAX) {
            continue;
        }
        if (realpath(candidate.c_str(), canonical) == nullptr) {
            if (errno != ENOENT) {
                return -1;
            }
            continue;
        }
        if (strncmp(canonical, rootCanonical, rootLen) == 0 && canonical[rootLen] == PATH_SEPARATOR[0] &&
            canonical[rootLen + 1] != '\0') {
            resolved = canonical;
            return 0;
        }
    }
    return 1;
}

// builds the candidate list (config.json srcPath first, then the {module}/{ability}/{bundleShort}.bin
// naming rules) and resolves the first valid one into resolved; a missing or invalid profile just
// drops the srcPath candidates. Returns 0 with resolved set, 1 when no candidate exists (the caller
// falls back to the legacy dlopen loader), -1 on unexpected filesystem errors
int ResolveExecBinPath(const std::string &bundle, const std::string &module, const std::string &abilityName,
    std::string &resolved)
{
    char rootCanonical[PATH_MAX] = { 0 };
    const std::string bundleRoot = std::string(NATIVE_APP_ROOT) + bundle;
    if (realpath(bundleRoot.c_str(), rootCanonical) == nullptr) {
        return 1;  // bundle root unresolvable: no candidate can be validated
    }
    std::vector<std::string> candidates;
    const std::string srcName = GetAbilitySrcPath(bundle, module, abilityName);
    if (!srcName.empty() && IsPathComponent(srcName)) {
        AppendSrcPathCandidates(candidates, bundleRoot, module, srcName);
    }
    const std::vector<std::string> named = GetExecBinCandidates(bundle, module, abilityName);
    candidates.insert(candidates.end(), named.begin(), named.end());
    const int found = FindValidCandidate(candidates, rootCanonical, resolved);
    if (found == 0) {
        return 0;
    }
    return found;
}

// exports the OHOS_NATIVE_* contract variables and points LD_LIBRARY_PATH at the bin directory so
// the spawned image can load its companion libraries; returns 0 on success
int SetNativeExecEnv(const char *bundle, const char *module, const char *token, const std::string &abilityName,
    const std::string &binPath)
{
    const char *abilityEnv = abilityName.empty() ? module : abilityName.c_str();
    if (setenv("OHOS_NATIVE_TOKEN", token, 1) != 0 || setenv("OHOS_NATIVE_MODULE", module, 1) != 0 ||
        setenv("OHOS_NATIVE_BUNDLE_NAME", bundle, 1) != 0 ||
        setenv("OHOS_NATIVE_ABILITY_NAME", abilityEnv, 1) != 0) {
        return -1;
    }
    const char *prior = getenv("LD_LIBRARY_PATH");
    std::string libPath = binPath.substr(0, binPath.rfind('/'));
    if (prior != nullptr && *prior != 0) {
        libPath = std::string(prior) + ":" + libPath;
    }
    return setenv("LD_LIBRARY_PATH", libPath.c_str(), 1) != 0 ? -1 : 0;
}

class ScopedLoadingModule {
public:
    explicit ScopedLoadingModule(const std::string &module) : previousModule_(AbilityEnvImpl::SetLoadingModule(&module))
    {}
    ~ScopedLoadingModule()
    {
        AbilityEnvImpl::SetLoadingModule(previousModule_);
    }

private:
    const std::string *previousModule_;
};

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
    if (bundle == nullptr || module == nullptr || token == nullptr ||
        !IsPathComponent(bundle) || !IsPathComponent(module)) {
        return -1;
    }
    // an unusable ability name only drops the ability-named candidates, the module-named ones stay valid
    const std::string abilityName = (ability != nullptr && IsPathComponent(ability)) ? ability : "";
    HILOG_INFO(HILOG_MODULE_APP, "native exec: bundle %{public}s module %{public}s ability %{public}s",
        bundle, module, abilityName.c_str());
    std::string path;
    const int resolve = ResolveExecBinPath(bundle, module, abilityName, path);
    if (resolve == -1) {
        return -1;  // unexpected filesystem error: fail closed instead of falling back
    }
    if (resolve == 1) {
        // The shared-library entry needs its registration name too. Only an
        // executable may receive OHOS_NATIVE_TOKEN and start its own event loop.
        if (setenv("OHOS_NATIVE_MODULE", module, 1) != 0 ||
            setenv("OHOS_NATIVE_ABILITY_NAME", abilityName.empty() ? "NativeAbility" : abilityName.c_str(), 1) != 0) {
            return -1;
        }
        return 0;
    }
    if (SetNativeExecEnv(bundle, module, token, abilityName, path) != 0) {
        return -1;
    }
    execl(path.c_str(), bundle, static_cast<char *>(nullptr));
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

void AbilityThread::LoadNativeLibs(const std::string &libDir, bool useNamespace)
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
        void *handle = useNamespace ? dlopen_ns(&appNs_, static_cast<char *>(realPath), RTLD_NOW | RTLD_GLOBAL)
                                    : dlopen(static_cast<char *>(realPath), RTLD_NOW | RTLD_GLOBAL);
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

std::string AbilityThread::BuildNamespaceLibPaths(const AppInfo &appInfo)
{
    // lib paths of all modules: {srcPath}/{module}/libs/{abi}, joined with ':';
    // legacy abi dir appended so DT_NEEDED still resolves for legacy hap deps (one-version fallback)
    std::string libPaths;
    for (const auto &module : appInfo.moduleNames) {
        if (!libPaths.empty()) {
            libPaths.append(":");
        }
        libPaths.append(appInfo.srcPath)
            .append(PATH_SEPARATOR)
            .append(module)
            .append(PATH_SEPARATOR)
            .append(NATIVE_LIB_DIR)
            .append(PATH_SEPARATOR)
            .append(NATIVE_LIB_ABI);
        if (NATIVE_LIB_ABI_LEGACY[0] != '\0') {
            libPaths.append(":")
                .append(appInfo.srcPath)
                .append(PATH_SEPARATOR)
                .append(module)
                .append(PATH_SEPARATOR)
                .append(NATIVE_LIB_DIR)
                .append(PATH_SEPARATOR)
                .append(NATIVE_LIB_ABI_LEGACY);
        }
    }
    return libPaths;
}

bool AbilityThread::CreateAppNamespace(const AppInfo &appInfo)
{
    if (appNsCreated_) {
        return true;
    }
    if (appInfo.bundleName.empty() || appInfo.srcPath.empty()) {
        HILOG_ERROR(HILOG_MODULE_APP, "appInfo is null, fail to create app namespace");
        return false;
    }
    std::string nsName = "ability_" + appInfo.bundleName;
    if (nsName.size() > NS_NAME_MAX) {
        nsName.resize(NS_NAME_MAX);
    }
    std::string libPaths = BuildNamespaceLibPaths(appInfo);
    dlns_init(&appNs_, nsName.c_str());
    // LOCAL_NS_PREFERED: app's so is preferred when it has the same name as a system library
    if (dlns_create2(&appNs_, libPaths.c_str(), LOCAL_NS_PREFERED) != 0) {
        HILOG_ERROR(HILOG_MODULE_APP, "dlns_create2 failed, fallback to default namespace");
        return false;
    }
    // separated namespace: explicit path access is checked against permitted paths
    (void) dlns_set_namespace_separated(nsName.c_str(), true);
    // allow access to the app install directory (covers all module sub-directories)
    (void) dlns_set_namespace_permitted_paths(nsName.c_str(), appInfo.srcPath.c_str());
    // inherit default namespace: system libs (libability/libc etc.) and their
    // already-loaded instances become visible for DT_NEEDED resolution
    Dl_namespace defaultNs;
    dlns_init(&defaultNs, APP_NS_DEFAULT_NAME);
    if (dlns_inherit(&appNs_, &defaultNs, APP_NS_INHERIT_ALL_LIBS) != 0) {
        HILOG_ERROR(HILOG_MODULE_APP, "dlns_inherit failed, fallback to default namespace");
        return false;
    }
    appNsCreated_ = true;
    HILOG_INFO(HILOG_MODULE_APP, "App namespace %{public}s created, lib paths: %{public}s",
        nsName.c_str(), libPaths.c_str());
    return true;
}

std::string AbilityThread::GetNativeBinPath(const std::string &bundleName, const std::string &moduleName,
    const std::string &abi)
{
    // {bundleName}/{moduleName}/libs/{abi}/{moduleName}.bin
    std::string binPath = bundleName;
    binPath.append(PATH_SEPARATOR)
        .append(moduleName)
        .append(PATH_SEPARATOR)
        .append(NATIVE_LIB_DIR)
        .append(PATH_SEPARATOR)
        .append(abi)
        .append(PATH_SEPARATOR)
        .append(moduleName)
        .append(NATIVE_BIN_SUFFIX);
    return binPath;
}

void AbilityThread::LoadModuleDepLibs(const AppInfo &appInfo, const std::string &module, bool useNs)
{
    // load libs/<abi>/*.so first, RTLD_GLOBAL makes symbols visible for later so;
    // probe which abi dir the hap uses and load only that one: triple dir preferred,
    // legacy dir kept for one-version fallback of shipped haps
    std::string libDir = appInfo.srcPath + PATH_SEPARATOR + module + PATH_SEPARATOR + NATIVE_LIB_DIR +
                         PATH_SEPARATOR + NATIVE_LIB_ABI;
    std::string legacyDir = appInfo.srcPath + PATH_SEPARATOR + module + PATH_SEPARATOR + NATIVE_LIB_DIR +
                            PATH_SEPARATOR + NATIVE_LIB_ABI_LEGACY;
    if (libDir.size() > PATH_MAX) {
        libDir = legacyDir;
    }
    if (libDir.size() > PATH_MAX) {
        return;
    }
    char realPath[PATH_MAX] = { 0 };
    if (realpath(libDir.c_str(), realPath) == nullptr) {
        libDir = legacyDir;
    }
    LoadNativeLibs(libDir, useNs);
}

void *AbilityThread::LoadLegacyEntrySo(const AppInfo &appInfo, const std::string &module, bool useNs)
{
    // fallback family: new abi .so -> legacy abi .so -> module root lib{module}.so,
    // kept for one version to run shipped .so haps without re-install
    char realPath[PATH_MAX] = { 0 };
    std::string soCandidates[] = {
        appInfo.srcPath + PATH_SEPARATOR + module + PATH_SEPARATOR + NATIVE_LIB_DIR +
            PATH_SEPARATOR + NATIVE_LIB_ABI + PATH_SEPARATOR + module + LIB_SUFFIX,
        appInfo.srcPath + PATH_SEPARATOR + module + PATH_SEPARATOR + NATIVE_LIB_DIR +
            PATH_SEPARATOR + NATIVE_LIB_ABI_LEGACY + PATH_SEPARATOR + module + LIB_SUFFIX,
        appInfo.srcPath + PATH_SEPARATOR + module + LIB_PREFIX + module + LIB_SUFFIX,
    };
    for (const auto &soPath : soCandidates) {
        if (soPath.size() > PATH_MAX) {
            continue;
        }
        if (realpath(soPath.c_str(), realPath) == nullptr) {
            continue;
        }
        void *handle = useNs ? dlopen_ns(&appNs_, static_cast<char *>(realPath), RTLD_NOW | RTLD_GLOBAL)
                             : dlopen(static_cast<char *>(realPath), RTLD_NOW | RTLD_GLOBAL);
        if (handle == nullptr) {
            HILOG_ERROR(HILOG_MODULE_APP, "Fail to dlopen %{public}s, [%{public}s]",
                soPath.c_str(), dlerror());
            continue;
        }
        HILOG_INFO(HILOG_MODULE_APP, "fallback to legacy .so path: %{public}s", soPath.c_str());
        return handle;
    }
    return nullptr;
}

void *AbilityThread::LoadModuleEntry(const AppInfo &appInfo, const std::string &module,
    const std::string &binPath, bool useNs)
{
    // entry .bin (PIE, dlopen-compatible) preferred; .bin presence decides the channel:
    // dlopen failure of an existing .bin is not rescued by the legacy .so fallback family
    char realPath[PATH_MAX] = { 0 };
    void *handle = nullptr;
    bool binFound = false;
    if (binPath.size() > PATH_MAX) {
        return LoadLegacyEntrySo(appInfo, module, useNs);
    }
    if (realpath(binPath.c_str(), realPath) != nullptr) {
        binFound = true;
        handle = useNs ? dlopen_ns(&appNs_, static_cast<char *>(realPath), RTLD_NOW | RTLD_GLOBAL)
                       : dlopen(static_cast<char *>(realPath), RTLD_NOW | RTLD_GLOBAL);
        if (handle == nullptr) {
            HILOG_ERROR(HILOG_MODULE_APP, "Fail to dlopen %{public}s, [%{public}s]",
                binPath.c_str(), dlerror());
        } else {
            HILOG_INFO(HILOG_MODULE_APP, "Loaded native bin: %{public}s", binPath.c_str());
        }
    }
    if (!binFound && handle == nullptr) {
        handle = LoadLegacyEntrySo(appInfo, module, useNs);
    }
    return handle;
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
    // create app namespace for native app: DT_NEEDED resolves via namespace lib paths,
    // so app modules need no rpath; fall back to plain dlopen on failure
    bool useNs = false;
    if (appInfo.isNativeApp) {
        useNs = CreateAppNamespace(appInfo);
    }

    for (const auto &module : appInfo.moduleNames) {
        if (!appInfo.isNativeApp) {
            continue;
        }
        if (std::getenv("OHOS_NATIVE_TOKEN") != nullptr && std::getenv("OHOS_NATIVE_BUNDLE_NAME") != nullptr &&
            appInfo.bundleName == std::getenv("OHOS_NATIVE_BUNDLE_NAME") &&
            IsExecModule(module)) {
            continue;
        }

        ScopedLoadingModule loadingModule(module);
        LoadModuleDepLibs(appInfo, module, useNs);
        std::string binPath = GetNativeBinPath(appInfo.srcPath, module, NATIVE_LIB_ABI);
        void *handle = LoadModuleEntry(appInfo, module, binPath, useNs);
        // neither native bin nor legacy so: report OH_ABILITY_ERR_NOT_FOUND(16000050) and exit
        if (handle == nullptr) {
            HILOG_ERROR(HILOG_MODULE_APP, "Fail to load native entry %{public}s, err code: 16000050",
                binPath.c_str());
            exit(-1);
        }
        handle_.emplace_front(handle);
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
