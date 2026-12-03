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
#include "dfr/application_fault_parcel.h"
#include <algorithm>
#include <cstring>

namespace OHOS {
namespace ApplicationFaultNotification {
namespace {
bool ValidPacket(const Packet &packet, bool fieldsFollow = false)
{
    const auto type = static_cast<uint32_t>(packet.faultType);
    const auto phase = static_cast<uint32_t>(packet.phase);
    if (type > static_cast<uint32_t>(FaultType::THREAD_FREEZE) || phase > static_cast<uint32_t>(Phase::FULL) ||
        packet.bindingToken == 0 || packet.payloadBytes > PAYLOAD_LIMIT ||
        (packet.payloadBytes != 0 && packet.payload == nullptr && !fieldsFollow)) {
        return false;
    }
    if (packet.faultType == FaultType::JAVASCRIPT_ERROR) {
        return packet.phase == Phase::FULL && packet.targetTid != 0 && packet.observedMonotonicNs != 0 &&
               packet.payloadBytes != 0 && packet.probeId == 0 && packet.startedMonotonicNs == 0;
    }
    return packet.faultType == FaultType::THREAD_FREEZE &&
           (packet.phase == Phase::WARNING || packet.phase == Phase::FULL) && packet.targetTid != 0 &&
           packet.probeId != 0 && packet.startedMonotonicNs != 0 &&
           packet.observedMonotonicNs >= packet.startedMonotonicNs && packet.payloadBytes == 0;
}

bool ValidStatus(uint32_t value)
{
    return value == static_cast<uint32_t>(Status::ACCEPTED) ||
           (value >= static_cast<uint32_t>(Status::INVALID_ARGUMENT) && value <= static_cast<uint32_t>(Status::BUSY));
}

bool WritePacketHeader(IpcIo *io, const Packet &packet, bool fieldsFollow)
{
    return ValidPacket(packet, fieldsFollow) && WriteUint32(io, static_cast<uint32_t>(packet.faultType)) &&
           WriteUint32(io, static_cast<uint32_t>(packet.phase)) && WriteUint32(io, packet.targetTid) &&
           WriteUint32(io, packet.payloadBytes) && WriteUint64(io, packet.bindingToken) &&
           WriteUint64(io, packet.probeId) && WriteUint64(io, packet.startedMonotonicNs) &&
           WriteUint64(io, packet.observedMonotonicNs);
}
} // namespace

bool WritePacket(IpcIo *io, const Packet &packet)
{
    return WritePacketHeader(io, packet, false) &&
           (packet.payloadBytes == 0 || WriteBuffer(io, packet.payload, packet.payloadBytes));
}

#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
// The payload begins with the present/truncation words; strings are 4-byte aligned in IpcIo.
constexpr size_t PAYLOAD_HEADER_U32_COUNT = 2;
constexpr size_t IPC_STRING_ALIGN_BYTES = 4;
bool JavascriptPayloadSize(const JavascriptErrorPayloadView &view, size_t &size)
{
    size = 0;
    if ((view.present & ~3U) || (view.truncation & ~7U) || view.stack == nullptr ||
        (((view.present & 1U) != 0) == ((view.truncation & 1U) != 0)) ||
        (((view.present & 2U) != 0) == ((view.truncation & 2U) != 0))) {
        return false;
    }
    auto stringBytes = [](const char *text, size_t capacity, size_t &bytes) {
        if (text == nullptr) {
            return false;
        }
        const size_t length = strnlen(text, capacity);
        if (length == capacity) {
            return false;
        }
        // IpcIo WriteString emits u32 length plus 4-byte aligned NUL-terminated bytes.
        bytes = sizeof(uint32_t) + ((length + 4U) & ~size_t(3));
        return true;
    };
    size_t nameBytes = 0;
    size_t messageBytes = 0;
    size_t stackBytes = 0;
    if (((view.present & 1U) && !stringBytes(view.name, MAX_ERROR_NAME_BYTES + 1, nameBytes)) ||
        ((view.present & 2U) && !stringBytes(view.message, MAX_ERROR_MESSAGE_BYTES + 1, messageBytes)) ||
        !stringBytes(view.stack, MAX_ERROR_STACK_BYTES + 1, stackBytes)) {
        return false;
    }
    size = PAYLOAD_HEADER_U32_COUNT * sizeof(uint32_t) + nameBytes + messageBytes + stackBytes;
    return size <= PAYLOAD_LIMIT;
}

bool WriteJavascriptPayload(IpcIo *io, const JavascriptErrorPayloadView &view)
{
    size_t size = 0;
    return JavascriptPayloadSize(view, size) && WriteUint32(io, view.present) && WriteUint32(io, view.truncation) &&
           (!(view.present & 1U) || WriteString(io, view.name)) &&
           (!(view.present & 2U) || WriteString(io, view.message)) && WriteString(io, view.stack);
}

bool WriteJavascriptPacket(IpcIo *io, const Packet &packet, const JavascriptErrorPayloadView &view)
{
    if (packet.faultType != FaultType::JAVASCRIPT_ERROR || packet.payload != nullptr) {
        return false;
    }
    return WritePacketHeader(io, packet, true) && WriteJavascriptPayload(io, view);
}

namespace {
constexpr size_t UTF8_2BYTE_LEN = 2;
constexpr size_t UTF8_3BYTE_LEN = 3;
constexpr size_t UTF8_4BYTE_LEN = 4;
constexpr int UTF8_CONTINUATION_BITS = 6;
bool Utf8(const uint8_t *bytes, size_t length)
{
    for (size_t index = 0; index < length;) {
        const uint8_t first = bytes[index];
        if (first == 0) {
            return false;
        }
        if (first < 0x80) {
            ++index;
            continue;
        }
        size_t count = 0;
        uint32_t value = 0;
        uint32_t minimum = 0;
        if (first >= 0xc2 && first <= 0xdf) {
            count = UTF8_2BYTE_LEN;
            value = first & 0x1f;
            minimum = 0x80;
        } else if (first >= 0xe0 && first <= 0xef) {
            count = UTF8_3BYTE_LEN;
            value = first & 0x0f;
            minimum = 0x800;
        } else if (first >= 0xf0 && first <= 0xf4) {
            count = UTF8_4BYTE_LEN;
            value = first & 0x07;
            minimum = 0x10000;
        } else {
            return false;
        }
        if (count > length - index) {
            return false;
        }
        for (size_t continuation = 1; continuation < count; ++continuation) {
            const uint8_t next = bytes[index + continuation];
            if ((next & 0xc0) != 0x80) {
                return false;
            }
            value = (value << UTF8_CONTINUATION_BITS) | (next & 0x3f);
        }
        if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) {
            return false;
        }
        index += count;
    }
    return true;
}

template <size_t N> bool CopyText(IpcIo &io, std::array<char, N> &destination)
{
    size_t length = 0;
    const uint8_t *bytes = ReadString(&io, &length);
    if (bytes == nullptr || length >= N || bytes[length] != 0 || !Utf8(bytes, length)) {
        return false;
    }
    std::copy(bytes, bytes + length, destination.data());
    destination[length] = '\0';
    return true;
}
} // namespace

bool ParseJavascriptPayload(const uint8_t *bytes, size_t length, JavascriptErrorPayload &error)
{
    if (bytes == nullptr || length == 0 || length > PAYLOAD_LIMIT || length % IPC_STRING_ALIGN_BYTES != 0) {
        return false;
    }
    error = {};
    IpcIo io;
    IpcIoInit(&io, const_cast<uint8_t *>(bytes), length, 0);
    uint32_t present = 0;
    if (!ReadUint32(&io, &present) || !ReadUint32(&io, &error.truncation) || (present & ~3U) != 0 ||
        (error.truncation & ~7U) != 0) {
        return false;
    }
    error.hasName = (present & 1U) != 0;
    error.hasMessage = (present & 2U) != 0;
    if (error.hasName == ((error.truncation & ERROR_NAME_UNAVAILABLE) != 0) ||
        error.hasMessage == ((error.truncation & ERROR_MESSAGE_UNAVAILABLE) != 0)) {
        return false;
    }
    return (!error.hasName || CopyText(io, error.name)) && (!error.hasMessage || CopyText(io, error.message)) &&
           CopyText(io, error.stack) && io.bufferLeft == 0 && (io.flag & IPC_IO_OVERFLOW) == 0;
}
#endif

bool ReadPacket(IpcIo *io, Packet &packet)
{
    if (io == nullptr || io->offsetsLeft != 0 || io->bufferLeft > PACKET_LIMIT) {
        return false;
    }
    Packet decoded;
    uint32_t faultType = 0;
    uint32_t phase = 0;
    if (!(ReadUint32(io, &faultType) && ReadUint32(io, &phase) && ReadUint32(io, &decoded.targetTid) &&
          ReadUint32(io, &decoded.payloadBytes) && ReadUint64(io, &decoded.bindingToken) &&
          ReadUint64(io, &decoded.probeId) && ReadUint64(io, &decoded.startedMonotonicNs) &&
          ReadUint64(io, &decoded.observedMonotonicNs))) {
        return false;
    }
    decoded.faultType = static_cast<FaultType>(faultType);
    decoded.phase = static_cast<Phase>(phase);
    if (decoded.payloadBytes > PAYLOAD_LIMIT || io->bufferLeft != ((decoded.payloadBytes + 3U) & ~3U)) {
        return false;
    }
    if (decoded.payloadBytes != 0) {
        decoded.payload = ReadBuffer(io, decoded.payloadBytes);
    }
    if (!ValidPacket(decoded) || (io->flag & IPC_IO_OVERFLOW) != 0 || io->bufferLeft != 0) {
        return false;
    }
    packet = decoded;
    return true;
}

bool WriteResponse(IpcIo *io, const Response &response)
{
    return ValidStatus(static_cast<uint32_t>(response.status)) &&
           WriteUint32(io, static_cast<uint32_t>(response.status));
}

bool ReadResponse(IpcIo *io, Response &response)
{
    if (io == nullptr || io->offsetsLeft != 0) {
        return false;
    }
    Response decoded;
    uint32_t status = 0;
    if (!ReadUint32(io, &status) || !ValidStatus(status) || io->bufferLeft != 0) {
        return false;
    }
    decoded.status = static_cast<Status>(status);
    response = decoded;
    return true;
}

} // namespace ApplicationFaultNotification
} // namespace OHOS
