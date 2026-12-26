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
#include "dfr/application_process_context.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>

namespace OHOS {
namespace {
bool IsSpace(char ch)
{
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
}

bool UnsignedRange(const char *begin, const char *end, uint64_t &value)
{
    if (begin == nullptr || begin >= end) {
        return false;
    }
    uint64_t parsed = 0;
    for (const char *p = begin; p < end; ++p) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        const uint64_t digit = static_cast<uint64_t>(*p - '0');
        if (parsed > (UINT64_MAX - digit) / 10ULL) {
            return false;
        }
        parsed = parsed * 10ULL + digit;
    }
    value = parsed;
    return true;
}

bool NextToken(const char *&cursor, const char *&begin, const char *&end)
{
    while (*cursor != '\0' && IsSpace(*cursor)) {
        ++cursor;
    }
    if (*cursor == '\0') {
        return false;
    }
    begin = cursor;
    while (*cursor != '\0' && !IsSpace(*cursor)) {
        ++cursor;
    }
    end = cursor;
    return true;
}

// /proc/<pid>/task/<tid>/stat layout: "pid (comm) state ..." where utime is the
// 20th field after the closing parenthesis (field 14 overall, 1-based).
constexpr int STAT_DELIMITER_LEN = 2;        // length of " (" before comm and ") " after it
constexpr int STAT_TOKENS_BEFORE_UTIME = 20; // fields skipped after comm to reach utime
constexpr size_t MIN_READ_CAPACITY = 2;      // at least one payload byte plus the terminating NUL

int ReadProc(pid_t pid, const char *suffix, char *buffer, size_t capacity, size_t &length)
{
    length = 0;
    if (pid <= 0 || suffix == nullptr || buffer == nullptr || capacity < MIN_READ_CAPACITY) {
        return -EINVAL;
    }
    const std::string path = "/proc/" + std::to_string(pid) + "/" + suffix;
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return -errno;
    }
    ssize_t count = 0;
    do {
        count = read(fd, buffer, capacity - 1);
    } while (count < 0 && errno == EINTR);
    const int saved = errno;
    close(fd);
    if (count < 0) {
        return -saved;
    }
    if (count == 0 || static_cast<size_t>(count) >= capacity - 1) {
        return -EOVERFLOW;
    }
    buffer[count] = '\0';
    length = static_cast<size_t>(count);
    return 0;
}

int ReadMainThread(pid_t pid, ApplicationProcessContext &context)
{
    const std::string suffix = "task/" + std::to_string(pid) + "/stat";
    char raw[512]{};
    size_t rawLen = 0;
    if (ReadProc(pid, suffix.c_str(), raw, sizeof(raw), rawLen) != 0) {
        return EIO;
    }
    const char *openParen = std::strstr(raw, " (");
    const char *closeParen = nullptr;
    for (const char *p = raw; (p = std::strstr(p, ") ")) != nullptr; ++p) {
        closeParen = p;
    }
    uint64_t tid = 0;
    if (openParen == nullptr || closeParen == nullptr || closeParen <= openParen + 1 ||
        !UnsignedRange(raw, openParen, tid) || tid != static_cast<uint64_t>(pid)) {
        return EIO;
    }
    const char *cursor = closeParen + STAT_DELIMITER_LEN;
    const char *tokBegin = nullptr;
    const char *tokEnd = nullptr;
    for (int index = 0; index < STAT_TOKENS_BEFORE_UTIME; ++index) {
        if (!NextToken(cursor, tokBegin, tokEnd)) {
            return EIO;
        }
    }
    uint64_t ticks = 0;
    if (!UnsignedRange(tokBegin, tokEnd, ticks)) {
        return EIO;
    }
    context.startTimeTicks = ticks;
    const size_t nameLen = static_cast<size_t>(closeParen - (openParen + STAT_DELIMITER_LEN));
    const size_t copyLen = nameLen < sizeof(context.processName) - 1 ? nameLen : sizeof(context.processName) - 1;
    std::copy(openParen + STAT_DELIMITER_LEN, openParen + STAT_DELIMITER_LEN + copyLen, context.processName);
    context.processName[copyLen] = '\0';
    return 0;
}

ApplicationProcessContextStatus Failure(int error)
{
    if (error == -EACCES || error == -EPERM) {
        return ApplicationProcessContextStatus::PERMISSION_DENIED;
    }
    if (error == -ENOENT || error == -ESRCH) {
        return ApplicationProcessContextStatus::UNAVAILABLE;
    }
    return ApplicationProcessContextStatus::INVALID;
}

bool ParseMemory(const char *text, ApplicationProcessContext &context)
{
    const char *cursor = text;
    const char *vBegin = nullptr;
    const char *vEnd = nullptr;
    const char *rBegin = nullptr;
    const char *rEnd = nullptr;
    uint64_t virtualPages = 0;
    uint64_t residentPages = 0;
    const long pageBytes = sysconf(_SC_PAGESIZE);
    if (!NextToken(cursor, vBegin, vEnd) || !NextToken(cursor, rBegin, rEnd) ||
        !UnsignedRange(vBegin, vEnd, virtualPages) || !UnsignedRange(rBegin, rEnd, residentPages) || pageBytes <= 0 ||
        virtualPages > UINT64_MAX / static_cast<uint64_t>(pageBytes) ||
        residentPages > UINT64_MAX / static_cast<uint64_t>(pageBytes)) {
        return false;
    }
    context.virtualBytes = virtualPages * static_cast<uint64_t>(pageBytes);
    context.residentBytes = residentPages * static_cast<uint64_t>(pageBytes);
    return true;
}
} // namespace

ApplicationProcessContext ApplicationProcessContextReader::Capture(pid_t pid, pid_t mainTid)
{
    ApplicationProcessContext context;
    if (pid <= 0 || mainTid != pid) {
        context.status = ApplicationProcessContextStatus::INVALID;
        context.error = EINVAL;
        return context;
    }
    const int first = ReadMainThread(pid, context);
    if (first != 0) {
        context.status = ApplicationProcessContextStatus::UNAVAILABLE;
        context.error = first;
        return context;
    }
    char memory[512]{};
    size_t memLen = 0;
    const int memoryResult = ReadProc(pid, "statm", memory, sizeof(memory), memLen);
    if (memoryResult != 0 || !ParseMemory(memory, context)) {
        context.status = memoryResult != 0 ? Failure(memoryResult) : ApplicationProcessContextStatus::INVALID;
        context.error = memoryResult != 0 ? -memoryResult : EPROTO;
    } else {
        context.status = ApplicationProcessContextStatus::AVAILABLE;
    }
    return context;
}
} // namespace OHOS
