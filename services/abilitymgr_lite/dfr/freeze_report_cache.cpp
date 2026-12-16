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
#include "freeze_report_cache.h"
#include "util/abilityms_log.h"
#include <algorithm>
#include <cstring>

namespace OHOS {
namespace {
void Composition(std::string &report, const char *category, const char *state)
{
    report += std::string("\nFreeze composition: category=") + category + ", half=" + state + ", windowMs=60000\n";
}

void ComposeFullReport(std::string &report, bool hasHalf, const std::string &halfHeader, size_t bodyOffset,
                       const std::string &halfText)
{
    if (!hasHalf) {
        Composition(report, "appfreeze", "missing_or_expired");
        return;
    }
    Composition(report, "appfreeze", "included");
    report += "\nHalf stack info:\n";
    report += halfHeader;
    report.append(halfText, bodyOffset, std::string::npos);
}

void LogFullResult(const FreezeReportKey &key, const FaultLogFileState &files, bool completePair,
                   FaultLogFileResult result)
{
    PRINTI("ApplicationFault", "FREEZE_FINAL category=appfreeze pair=%{public}u status=%{public}u pid=%{public}d "
                        "log_path=%{public}s half_path=%{public}s",
                        completePair ? 1U : 0U, static_cast<unsigned>(result), key.pid, files.logPath.c_str(),
                        files.halfPath.c_str());
}
} // namespace

bool FreezeReportKey::operator==(const FreezeReportKey &other) const
{
    return pid == other.pid && uid == other.uid && eventId == other.eventId;
}

FreezeReportCache::Result FreezeReportCache::ReceiveHalf(const FreezeReportKey &key, uint64_t receivedNs)
{
    if (key.pid <= 0 || key.uid < 0 || key.eventId == 0 || receivedNs == 0 || receivedNs > UINT64_MAX - WINDOW_NS) {
        return Result::INVALID;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 0; i < completedCount_; ++i) {
        if (completed_[i] == key) {
            return Result::DUPLICATE;
        }
    }
    for (const auto &slot : slots_) {
        if (slot.state != State::FREE && slot.key == key) {
            return Result::DUPLICATE;
        }
    }
    for (auto &slot : slots_) {
        if (slot.state != State::FREE) {
            continue;
        }
        FreezeReportCache::ClearSlot(slot);
        slot.key = key;
        slot.deadline = receivedNs + WINDOW_NS;
        slot.state = State::CAPTURING;
        return Result::ACCEPTED;
    }
    return Result::LIMIT;
}

FreezeReportCache::Result FreezeReportCache::ReceiveFull(const FreezeReportKey &key, uint64_t receivedNs)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 0; i < completedCount_; ++i) {
        if (completed_[i] == key) {
            return Result::DUPLICATE;
        }
    }
    for (auto &slot : slots_) {
        if (slot.state == State::FREE || !(slot.key == key)) {
            continue;
        }
        if (slot.state == State::FULL) {
            return Result::DUPLICATE;
        }
        if (receivedNs < slot.deadline - WINDOW_NS || receivedNs >= slot.deadline || slot.state == State::WARNING) {
            return Result::MISSING;
        }
        slot.state = State::FULL;
        return Result::FULL_CLAIMED;
    }
    return Result::MISSING;
}

bool FreezeReportCache::StoreHalf(const FreezeReportKey &key, const std::string &report)
{
    if (report.empty() || report.size() > REPORT_BYTES) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &slot : slots_) {
        if (slot.state == State::FREE || !(slot.key == key)) {
            continue;
        }
        if (!slot.report.empty()) {
            return false;
        }
        slot.report = report;
        return true;
    }
    return false;
}

bool FreezeReportCache::CopyHalf(const FreezeReportKey &key, std::string &report) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &slot : slots_) {
        if (slot.state != State::FREE && slot.key == key && !slot.report.empty()) {
            report = slot.report;
            return true;
        }
    }
    return false;
}

bool FreezeReportCache::ClaimExpired(uint64_t nowNs, FreezeReportKey &key)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &slot : slots_) {
        if (slot.state == State::FREE || slot.state == State::FULL || slot.state == State::WARNING ||
            slot.report.empty() || nowNs < slot.deadline) {
            continue;
        }
        slot.state = State::WARNING;
        key = slot.key;
        return true;
    }
    return false;
}

void FreezeReportCache::ClearSlot(Slot &slot)
{
    slot.state = State::FREE;
    std::string().swap(slot.report);
    slot.files = {};
    slot.details = {};
}

void FreezeReportCache::RetireSlotLocked(Slot &slot)
{
    completed_[completedNext_] = slot.key;
    completedNext_ = (completedNext_ + 1) % completed_.size();
    if (completedCount_ < completed_.size()) {
        ++completedCount_;
    }
    ClearSlot(slot);
}

bool FreezeReportCache::TakeExpired(uint64_t nowNs,
                                    FreezeReportKey &key,
                                    FaultLogFileState &files,
                                    FreezeReportDetails &details,
                                    std::string &report)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &slot : slots_) {
        if (slot.state != State::CAPTURING || slot.report.empty() || nowNs < slot.deadline) {
            continue;
        }
        key = slot.key;
        files = std::move(slot.files);
        details = std::move(slot.details);
        report = std::move(slot.report);
        slot.state = State::WARNING;
        std::string().swap(slot.report);
        slot.files = {};
        slot.details = {};
        return true;
    }
    return false;
}

void FreezeReportCache::DiscardHalf(const FreezeReportKey &key)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &slot : slots_) {
        if (slot.state == State::CAPTURING && slot.report.empty() && slot.key == key) {
            ClearSlot(slot);
        }
    }
}

void FreezeReportCache::Release(const FreezeReportKey &key)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &slot : slots_) {
        if (slot.state == State::FREE || !(slot.key == key)) {
            continue;
        }
        RetireSlotLocked(slot);
    }
}

bool FreezeReportCache::Pending() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &slot : slots_) {
        if (slot.state != State::FREE) {
            return true;
        }
    }
    return false;
}

bool FreezeReportCache::FullClaimed(const FreezeReportKey &key) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &slot : slots_) {
        if (slot.state == State::FULL && slot.key == key) {
            return true;
        }
    }
    return false;
}

uint64_t FreezeReportCache::NextDeadlineNs() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    uint64_t next = UINT64_MAX;
    for (const auto &slot : slots_) {
        if (slot.state == State::CAPTURING && !slot.report.empty()) {
            next = std::min(next, slot.deadline);
        }
    }
    return next;
}

FreezeReportCache &FreezeReportCache::Owner()
{
    static FreezeReportCache owner;
    return owner;
}

FreezeReportCache::Result FreezeReportCache::Receive(const FreezeReportKey &key, bool full, uint64_t receivedNs)
{
    auto &owner = Owner();
    return full ? owner.ReceiveFull(key, receivedNs) : owner.ReceiveHalf(key, receivedNs);
}

bool FreezeReportCache::HasPending()
{
    return Owner().Pending();
}

uint64_t FreezeReportCache::NextDeadline()
{
    return Owner().NextDeadlineNs();
}

void FreezeReportCache::PublishCompleted(const FaultLogFileState &files, FreezeReportDetails &details)
{
#ifdef APPLICATION_FAULT_HISYSEVENT_ENABLE
    (void)FaultLogEventReporter::Send(details.event, files, FaultLogFileResult::COMPLETE);
#else
    (void)files;
    (void)details;
#endif
}

void FreezeReportCache::Fail(const FreezeReportKey &key, FreezeAbandonReason reason)
{
    auto &owner = Owner();
    if (reason == FreezeAbandonReason::HALF) {
        owner.DiscardHalf(key);
        return;
    }
    if (reason == FreezeAbandonReason::FULL && !owner.FullClaimed(key)) {
        return;
    }
    owner.Release(key);
}

FreezeReportCache::WriteOutcome FreezeReportCache::CacheHalf(const FreezeReportKey &key,
                                                             const FaultLogFileState &files,
                                                             const std::string &report,
                                                             const FreezeReportDetails &details)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &slot : slots_) {
        if (slot.state == State::FREE || !(slot.key == key)) {
            continue;
        }
        if (report.empty() || report.size() > REPORT_BYTES || !slot.report.empty()) {
            if (slot.state == State::CAPTURING && slot.report.empty()) {
                ClearSlot(slot);
            }
            return WriteOutcome::FAILED;
        }
        slot.report = report;
        slot.files = files;
        slot.details = details;
        return WriteOutcome::CACHED;
    }
    return WriteOutcome::FAILED;
}

FreezeReportCache::HalfPart FreezeReportCache::TakeHalf(const FreezeReportKey &key)
{
    HalfPart part;
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &slot : slots_) {
        if (slot.state != State::FULL || !(slot.key == key)) {
            continue;
        }
        if (!slot.report.empty()) {
            if (slot.details.bodyOffset > slot.report.size()) {
                part.valid = false;
                return part;
            }
            part.text = slot.report;
            part.bodyOffset = slot.details.bodyOffset;
            part.header = slot.details.halfHeader;
        }
        break;
    }
    return part;
}

FreezeReportCache::WriteOutcome FreezeReportCache::EmitFull(const FreezeReportKey &key,
                                                            FaultLogFileState &files,
                                                            std::string &report,
                                                            std::string &half,
                                                            bool &completePair,
                                                            const FreezeReportDetails &details)
{
    if (files.reportWritten) {
        completePair = !half.empty();
        return WriteOutcome::COMPLETE;
    }
    half.clear();
    const HalfPart part = TakeHalf(key);
    if (!part.valid) {
        return WriteOutcome::FAILED;
    }
    half = part.text;
    ComposeFullReport(report, !half.empty(), part.header, part.bodyOffset, part.text);
    completePair = !half.empty();
    const auto result = half.empty() ? FaultLogFileWriter::Write(files, report)
                                     : FaultLogFileWriter::WriteWithHalf(files, report, half);
    if (result == FaultLogFileResult::COMPLETE && completePair) {
        FreezeReportDetails mutableDetails = details;
        PublishCompleted(files, mutableDetails);
    }
    if (FullClaimed(key)) {
        Fail(key, FreezeAbandonReason::SLOT);
    }
    LogFullResult(key, files, completePair, result);
    return result == FaultLogFileResult::COMPLETE ? WriteOutcome::COMPLETE : WriteOutcome::FAILED;
}

FreezeReportCache::WriteOutcome FreezeReportCache::Write(const FreezeReportKey &key,
                                                         uint32_t phase,
                                                         FaultLogFileState &files,
                                                         std::string &report,
                                                         std::string &half,
                                                         bool &completePair,
                                                         const FreezeReportDetails &details)
{
    auto &owner = Owner();
    completePair = false;
    if (details.bodyOffset > report.size()) {
        return WriteOutcome::FAILED;
    }
    if (phase == PHASE_HALF) {
        return owner.CacheHalf(key, files, report, details);
    }
    if (phase != PHASE_FULL || files.failed) {
        return WriteOutcome::FAILED;
    }
    return owner.EmitFull(key, files, report, half, completePair, details);
}

bool FreezeReportCache::FlushOne(uint64_t nowNs, FreezeReportKey &key)
{
    FaultLogFileState files;
    FreezeReportDetails details;
    std::string report;
    if (!TakeExpired(nowNs, key, files, details, report)) {
        return false;
    }
    Composition(report, "appfreeze_warning", "half_only");
    const auto result = FaultLogFileWriter::Write(files, report);
    PRINTI("ApplicationFault", "FREEZE_FINAL category=appfreeze_warning status=%{public}u pid=%{public}d "
                        "log_path=%{public}s",
                        static_cast<unsigned>(result), key.pid, files.logPath.c_str());
    if (result == FaultLogFileResult::COMPLETE) {
        PublishCompleted(files, details);
    }
    Fail(key, FreezeAbandonReason::SLOT);
    return true;
}

void FreezeReportCache::FlushWarnings(uint64_t nowNs)
{
    auto &owner = Owner();
    FreezeReportKey key;
    for (size_t processed = 0; processed < MAX_WARNING_FLUSH; ++processed) {
        if (!owner.FlushOne(nowNs, key)) {
            return;
        }
    }
}
} // end of namespace OHOS
