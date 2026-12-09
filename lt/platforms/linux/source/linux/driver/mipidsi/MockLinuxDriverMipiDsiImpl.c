/*******************************************************************************
 * MockLinuxDriverMipiDsiImpl.c
 *
 * A mock LTDriverMipiDsi for host unit tests.  It drives no hardware; it records the
 * calls made to it and replays the record through DumpRegisters, one register per
 * event named "ev" with the event index as its address and the event word as its value:
 *
 *     bits 31..24  event type (the kEvent_ constants below)
 *     bits 23..16  DCS command byte, for kEvent_Dcs
 *     bits 15..8   number of DCS parameter bytes, for kEvent_Dcs
 *     bits  7..0   first DCS parameter byte, for kEvent_Dcs
 *
 * The record is shared by every instance and is cleared when the library loads.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTStdlib.h>
#include <lt/driver/mipidsi/LTDriverMipiDsi.h>

enum {
    kEvent_Configure = 1,
    kEvent_PowerOn,
    kEvent_PowerOff,
    kEvent_SetFrameBuffer,      /* a non-NULL frame buffer */
    kEvent_ClearFrameBuffer,    /* SetFrameBuffer(NULL) */
    kEvent_StartVideo,
    kEvent_StopVideo,
    kEvent_Dcs,
    kMaxEvents = 64,
};

static u32 s_events[kMaxEvents];
static u32 s_nEvents;

static void MockLinuxDriverMipiDsi_Record(u32 nType, u32 nPayload) {
    if (s_nEvents < kMaxEvents) s_events[s_nEvents++] = (nType << 24) | (nPayload & 0xffffff);
}

typedef_LTObjectImpl(LTDriverMipiDsi, MockLinuxDriverMipiDsi) {
    int unused;
} LTOBJECT_API;

static bool MockLinuxDriverMipiDsi_ConstructObject(MockLinuxDriverMipiDsi *m) { LT_UNUSED(m); return true; }
static void MockLinuxDriverMipiDsi_DestructObject(MockLinuxDriverMipiDsi *m)  { LT_UNUSED(m); }

static bool MockLinuxDriverMipiDsi_Configure(MockLinuxDriverMipiDsi *m, const LTDeviceMipiDsi_Config *pConfig) {
    LT_UNUSED(m); LT_UNUSED(pConfig);
    MockLinuxDriverMipiDsi_Record(kEvent_Configure, 0);
    return true;
}
static bool MockLinuxDriverMipiDsi_PowerOn(MockLinuxDriverMipiDsi *m) {
    LT_UNUSED(m);
    MockLinuxDriverMipiDsi_Record(kEvent_PowerOn, 0);
    return true;
}
static void MockLinuxDriverMipiDsi_PowerOff(MockLinuxDriverMipiDsi *m) {
    LT_UNUSED(m);
    MockLinuxDriverMipiDsi_Record(kEvent_PowerOff, 0);
}
static bool MockLinuxDriverMipiDsi_SetFrameBuffer(MockLinuxDriverMipiDsi *m, const void *pPixels, u32 nBytes) {
    LT_UNUSED(m); LT_UNUSED(nBytes);
    MockLinuxDriverMipiDsi_Record(pPixels ? kEvent_SetFrameBuffer : kEvent_ClearFrameBuffer, 0);
    return true;
}
static bool MockLinuxDriverMipiDsi_StartVideo(MockLinuxDriverMipiDsi *m) {
    LT_UNUSED(m);
    MockLinuxDriverMipiDsi_Record(kEvent_StartVideo, 0);
    return true;
}
static void MockLinuxDriverMipiDsi_StopVideo(MockLinuxDriverMipiDsi *m) {
    LT_UNUSED(m);
    MockLinuxDriverMipiDsi_Record(kEvent_StopVideo, 0);
}
static bool MockLinuxDriverMipiDsi_WriteFrame(MockLinuxDriverMipiDsi *m, const void *pPixels, u32 nBytes) {
    LT_UNUSED(m); LT_UNUSED(pPixels); LT_UNUSED(nBytes);
    return false;
}
static bool MockLinuxDriverMipiDsi_SendPacket(MockLinuxDriverMipiDsi *m, const LTDriverMipiDsi_Packet *pPacket) {
    LT_UNUSED(m);
    if ((kLTDriverMipiDsi_PacketType_DcsShort == pPacket->packetType) || (kLTDriverMipiDsi_PacketType_DcsLong == pPacket->packetType)) {
        u32 nParams = pPacket->nPayloadBytes - 1;
        u32 nFirst  = nParams ? pPacket->pPayload[1] : 0;
        MockLinuxDriverMipiDsi_Record(kEvent_Dcs, ((u32)pPacket->pPayload[0] << 16) | ((nParams & 0xff) << 8) | nFirst);
    }
    return true;
}
static s32 MockLinuxDriverMipiDsi_ReceivePacket(MockLinuxDriverMipiDsi *m, const LTDriverMipiDsi_Packet *pRequest, u8 *pReadBuffer, u32 nReadBufferBytes) {
    LT_UNUSED(m); LT_UNUSED(pRequest); LT_UNUSED(pReadBuffer); LT_UNUSED(nReadBufferBytes);
    return -1;
}
static bool MockLinuxDriverMipiDsi_SetUltraLowPowerState(MockLinuxDriverMipiDsi *m, bool bEnter) {
    LT_UNUSED(m); LT_UNUSED(bEnter);
    return true;
}
static LTDeviceMipiDsi_LaneState MockLinuxDriverMipiDsi_GetClockLaneState(MockLinuxDriverMipiDsi *m) {
    LT_UNUSED(m);
    return kLTDeviceMipiDsi_LaneState_Stop;
}
static LTDeviceMipiDsi_LaneState MockLinuxDriverMipiDsi_GetDataLaneState(MockLinuxDriverMipiDsi *m, u32 nLane) {
    LT_UNUSED(m); LT_UNUSED(nLane);
    return kLTDeviceMipiDsi_LaneState_Stop;
}
static void MockLinuxDriverMipiDsi_SetErrorProc(MockLinuxDriverMipiDsi *m, LTDriverMipiDsi_ErrorProc *pErrorProc, void *pErrorClientData) {
    LT_UNUSED(m); LT_UNUSED(pErrorProc); LT_UNUSED(pErrorClientData);
}
static void MockLinuxDriverMipiDsi_DumpRegisters(MockLinuxDriverMipiDsi *m, LTDeviceMipiDsi_RegisterProc *pRegisterProc, void *pClientData) {
    LT_UNUSED(m);
    for (u32 i = 0; i < s_nEvents; i++) pRegisterProc("ev", i, s_events[i], pClientData);
}

define_LTObjectImplPublic(LTDriverMipiDsi, MockLinuxDriverMipiDsi,
    Configure,
    PowerOn,
    PowerOff,
    SetFrameBuffer,
    StartVideo,
    StopVideo,
    WriteFrame,
    SendPacket,
    ReceivePacket,
    SetUltraLowPowerState,
    GetClockLaneState,
    GetDataLaneState,
    SetErrorProc,
    DumpRegisters);

define_LTObjectLibrary(1, NULL, NULL);

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  23-Nov-26   dwoodward   created
 */
