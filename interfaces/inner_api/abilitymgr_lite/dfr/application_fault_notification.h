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
#ifndef OHOS_APPLICATION_FAULT_NOTIFICATION_H
#define OHOS_APPLICATION_FAULT_NOTIFICATION_H

#if defined(APPLICATION_FAULT_NOTIFICATION_ENABLE) && !defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
#define SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE 1
#endif

#include <array>
#include <stddef.h>
#include <stdint.h>

namespace OHOS {
namespace ApplicationFaultNotification {
constexpr uint32_t COMMAND = 0x104;
constexpr size_t PACKET_LIMIT = 8192;
// Three bounded IpcIo strings (length + NUL + padding), presence and truncation.
constexpr size_t PAYLOAD_LIMIT = 6304;
constexpr size_t MAX_ERROR_NAME_BYTES = 128;
constexpr size_t MAX_ERROR_MESSAGE_BYTES = 2048;
constexpr size_t MAX_ERROR_STACK_BYTES = 4096;
constexpr uint32_t ERROR_NAME_UNAVAILABLE = 1U;
constexpr uint32_t ERROR_MESSAGE_UNAVAILABLE = 2U;
constexpr uint32_t ERROR_FRAMES_TRUNCATED = 4U;

// Borrowed, immutable strings used only during synchronous JS report submission.
// Wire encoding stays identical to the existing IpcIo ERROR payload.
struct JavascriptErrorPayloadView {
    uint32_t present = 0;
    uint32_t truncation = 0;
    const char *name = nullptr;
    const char *message = nullptr;
    const char *stack = nullptr;
};
#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
struct JavascriptErrorPayload {
    std::array<char, MAX_ERROR_NAME_BYTES + 1> name{};
    std::array<char, MAX_ERROR_MESSAGE_BYTES + 1> message{};
    uint32_t truncation = 0;
    std::array<char, MAX_ERROR_STACK_BYTES + 1> stack{};
    bool hasName = false;
    bool hasMessage = false;
};
bool JavascriptPayloadSize(const JavascriptErrorPayloadView &view, size_t &size);
bool ParseJavascriptPayload(const uint8_t *bytes, size_t length, JavascriptErrorPayload &error);
#endif
enum class FaultType : uint32_t { NONE = 0, JAVASCRIPT_ERROR = 1, THREAD_FREEZE = 2 };
// COMPLETED is lifecycle-internal; the notification protocol accepts only NONE/WARNING/FULL.
enum class Phase : uint32_t { NONE = 0, WARNING = 1, FULL = 2, COMPLETED = 3 };
enum class Status : uint32_t { ACCEPTED = 1, INVALID_ARGUMENT = 10, PERMISSION_DENIED = 11, BUSY = 12 };

// Semantic values (48-byte fixed scalar header + optional trailing JS error payload).
struct Packet {
    FaultType faultType = FaultType::NONE;
    Phase phase = Phase::NONE;
    uint32_t targetTid = 0;
    uint32_t payloadBytes = 0;
    uint64_t bindingToken = 0;
    uint64_t probeId = 0;
    uint64_t startedMonotonicNs = 0; // elapsed is observed - started.
    uint64_t observedMonotonicNs = 0;
    const uint8_t *payload = nullptr; // Borrowed from the input buffer after ReadPacket.
};

struct Response {
    Status status = Status::INVALID_ARGUMENT;
};

} // namespace ApplicationFaultNotification
} // namespace OHOS
#endif // OHOS_APPLICATION_FAULT_NOTIFICATION_H
