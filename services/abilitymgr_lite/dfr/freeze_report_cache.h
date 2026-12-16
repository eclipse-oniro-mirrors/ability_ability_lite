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
#ifndef OHOS_ABILITY_FREEZE_REPORT_CACHE_H
#define OHOS_ABILITY_FREEZE_REPORT_CACHE_H
#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include "application_fault_file_writer.h"
#ifdef APPLICATION_FAULT_HISYSEVENT_ENABLE
#include "application_fault_event_reporter.h"
#endif

namespace OHOS {
struct FreezeReportKey {
    int32_t pid = 0;
    int32_t uid = -1;
    uint64_t eventId = 0;
    bool operator==(const FreezeReportKey &other) const;
};
static_assert(sizeof(FreezeReportKey) == 16, "FreezeReportKey must remain 16 bytes");

struct FreezeReportDetails {
    size_t bodyOffset = 0;
    std::string halfHeader;
#ifdef APPLICATION_FAULT_HISYSEVENT_ENABLE
    FaultLogEventState event;
#endif
};

enum class FreezeAbandonReason : uint8_t { HALF, FULL, SLOT };

// Bounded 2-slot owner Half/Full freeze pairing cache with single-shot HiSysEvent write.
class FreezeReportCache final {
public:
    static constexpr size_t SLOT_COUNT = 2;
    static constexpr size_t REPORT_BYTES = 192 * 1024;
    static constexpr size_t COMPLETED_COUNT = 32;
    static constexpr size_t MAX_WARNING_FLUSH = 8;
    static constexpr uint64_t WINDOW_NS = 60000000000ULL;
    static constexpr uint32_t PHASE_HALF = 1;
    static constexpr uint32_t PHASE_FULL = 2;
    enum class Result { ACCEPTED, DUPLICATE, FULL_CLAIMED, MISSING, LIMIT, INVALID };
    enum class WriteOutcome { CACHED, COMPLETE, FAILED };

    Result ReceiveHalf(const FreezeReportKey &key, uint64_t receivedNs);
    Result ReceiveFull(const FreezeReportKey &key, uint64_t receivedNs);
    bool StoreHalf(const FreezeReportKey &key, const std::string &report);
    bool CopyHalf(const FreezeReportKey &key, std::string &report) const;
    bool ClaimExpired(uint64_t nowNs, FreezeReportKey &key);
    void DiscardHalf(const FreezeReportKey &key);
    void Release(const FreezeReportKey &key);
    bool Pending() const;
    bool FullClaimed(const FreezeReportKey &key) const;
    uint64_t NextDeadlineNs() const;

    static FreezeReportCache &Owner();
    static Result Receive(const FreezeReportKey &key, bool full, uint64_t receivedNs);
    static WriteOutcome Write(const FreezeReportKey &key,
                              uint32_t phase,
                              FaultLogFileState &files,
                              std::string &report,
                              std::string &half,
                              bool &completePair,
                              const FreezeReportDetails &details);
    static void FlushWarnings(uint64_t nowNs);
    static bool HasPending();
    static uint64_t NextDeadline();
    static void Fail(const FreezeReportKey &key, FreezeAbandonReason reason);

private:
    enum class State : uint8_t { FREE, CAPTURING, FULL, WARNING };
    struct Slot {
        FreezeReportKey key;
        uint64_t deadline = 0;
        State state = State::FREE;
        FaultLogFileState files;
        FreezeReportDetails details;
        std::string report;
    };
    struct HalfPart {
        bool valid = true;
        size_t bodyOffset = 0;
        std::string header;
        std::string text;
    };
    mutable std::mutex mutex_;
    std::array<Slot, SLOT_COUNT> slots_{};
    std::array<FreezeReportKey, COMPLETED_COUNT> completed_{};
    size_t completedCount_ = 0;
    size_t completedNext_ = 0;

    static void ClearSlot(Slot &slot);
    void RetireSlotLocked(Slot &slot);
    bool TakeExpired(uint64_t nowNs,
                     FreezeReportKey &key,
                     FaultLogFileState &files,
                     FreezeReportDetails &details,
                     std::string &report);
    static void PublishCompleted(const FaultLogFileState &files, FreezeReportDetails &details);
    WriteOutcome CacheHalf(const FreezeReportKey &key,
                           const FaultLogFileState &files,
                           const std::string &report,
                           const FreezeReportDetails &details);
    HalfPart TakeHalf(const FreezeReportKey &key);
    WriteOutcome EmitFull(const FreezeReportKey &key,
                          FaultLogFileState &files,
                          std::string &report,
                          std::string &half,
                          bool &completePair,
                          const FreezeReportDetails &details);
    bool FlushOne(uint64_t nowNs, FreezeReportKey &key);
};
} // end of namespace OHOS
#endif
