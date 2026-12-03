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
#ifndef OHOS_APPLICATION_FAULT_PARCEL_H
#define OHOS_APPLICATION_FAULT_PARCEL_H
#include "serializer.h"
#include "dfr/application_fault_notification.h"
namespace OHOS {
namespace ApplicationFaultNotification {
bool WritePacket(IpcIo *io, const Packet &packet);
#if defined(APPLICATION_JAVASCRIPT_ERROR_ENABLE) || defined(SMALL_DIAGNOSTICS_APPLICATION_FAULT_ENABLE)
bool WriteJavascriptPayload(IpcIo *io, const JavascriptErrorPayloadView &view);
bool WriteJavascriptPacket(IpcIo *io, const Packet &packet, const JavascriptErrorPayloadView &view);
#endif
bool ReadPacket(IpcIo *io, Packet &packet);
bool WriteResponse(IpcIo *io, const Response &response);
bool ReadResponse(IpcIo *io, Response &response);
} // namespace ApplicationFaultNotification
} // namespace OHOS
#endif
