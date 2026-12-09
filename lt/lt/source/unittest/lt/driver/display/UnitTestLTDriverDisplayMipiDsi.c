/*******************************************************************************
 * LT Unit Test for LTDriverDisplayMipiDsi
 *
 * Runs LTDeviceDisplay unit DISPLAY1 (LTDriverDisplayMipiDsi) over a mock DSI driver and
 * checks the calls the display driver makes: bring-up order, the command lists from the
 * unit config, brightness, flush, and power off.  See MockLinuxDriverMipiDsiImpl.c for
 * the event encoding.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTStdlib.h>
#include <lt/device/display/LTDeviceDisplay.h>
#include <lt/device/mipidsi/LTDeviceMipiDsi.h>
#include <tilt/JiltEngine.h>

enum {
    kEvent_Configure = 1, kEvent_PowerOn, kEvent_PowerOff, kEvent_SetFrameBuffer,
    kEvent_ClearFrameBuffer, kEvent_StartVideo, kEvent_StopVideo, kEvent_Dcs,
    kMaxEvents = 64,
};
#define EV(type)                    ((u32)(type) << 24)
#define EV_DCS(cmd, nParams, first) (EV(kEvent_Dcs) | ((u32)(cmd) << 16) | ((u32)(nParams) << 8) | (u32)(first))

static JiltEngine      *s_engine;
static LTDeviceDisplay *s_pDisplay;
static LTDeviceMipiDsi *s_pDsiProbe;    /* only used to read the mock's event record back */
static u32              s_nFlushDoneCount;
static bool             s_bFlushDoneSuccess;

typedef struct { u32 events[kMaxEvents]; u32 nCount; } EventLog;

static void CollectEvent(const char *pName, u32 nAddress, u32 nValue, void *pClientData) {
    LT_UNUSED(pName);
    EventLog *pLog = (EventLog *)pClientData;
    if ((nAddress < kMaxEvents) && (nAddress == pLog->nCount)) { pLog->events[pLog->nCount++] = nValue; }
}

static void ReadEvents(EventLog *pLog) {
    pLog->nCount = 0;
    s_pDsiProbe->API->DumpRegisters(s_pDsiProbe, &CollectEvent, pLog);
}

/* checks that the events recorded since nFrom match the expected list exactly */
static bool CheckEvents(Tilt *tilt, const char *pWhat, u32 nFrom, const u32 *pExpected, u32 nExpected) {
    EventLog log;
    ReadEvents(&log);
    u32 nGot = log.nCount - nFrom;
    bool bOK = (log.nCount >= nFrom) && (nGot == nExpected);
    for (u32 i = 0; bOK && i < nExpected; i++) bOK = (log.events[nFrom + i] == pExpected[i]);
    if (! bOK) {
        TILT_REPORT_FAILURE(tilt, "%s: expected %lu events, got %lu", pWhat, LT_Pu32(nExpected), LT_Pu32(nGot));
        for (u32 i = nFrom; i < log.nCount; i++) TILT_INFO(tilt, "  event %lu = 0x%08lx", LT_Pu32(i - nFrom), LT_Pu32(log.events[i]));
    }
    return bOK;
}

static u32 EventCount(void) {
    EventLog log;
    ReadEvents(&log);
    return log.nCount;
}

static void FlushDoneProc(bool bSuccess, void *pClientData) {
    LT_UNUSED(pClientData);
    s_nFlushDoneCount++;
    s_bFlushDoneSuccess = bSuccess;
    s_engine->API->SignalTestCompletion(s_engine, "Flush");
}

/* Test Procs */

static void InfoTestProc(Tilt *tilt) {
    LTDeviceDisplay_Info info;
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->GetInfo(s_pDisplay, &info), "GetInfo failed");
    TILT_ASSERT_TRUE(tilt, 16 == info.nWidth && 8 == info.nHeight, "unexpected size %lux%lu", LT_Pu32(info.nWidth), LT_Pu32(info.nHeight));
    TILT_ASSERT_TRUE(tilt, kLTDeviceDisplay_PixelFormat_RGB565 == info.pixelFormat, "unexpected pixel format");
}

static void PowerOnTestProc(Tilt *tilt) {
    u32 nFrom = EventCount();
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->PowerOn(s_pDisplay), "PowerOn failed");
    /* init list, then the frame buffer and video start, then the postVideo list */
    const u32 expected[] = {
        EV(kEvent_Configure), EV(kEvent_PowerOn),
        EV_DCS(0x11, 0, 0), EV_DCS(0x53, 1, 0x20), EV_DCS(0x29, 0, 0),
        EV(kEvent_SetFrameBuffer), EV(kEvent_StartVideo),
        EV_DCS(0x2c, 3, 0x01),
    };
    CheckEvents(tilt, "bring-up", nFrom, expected, sizeof(expected) / sizeof(expected[0]));
}

static void BrightnessTestProc(Tilt *tilt) {
    u32 nFrom = EventCount();
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->SetBacklight(s_pDisplay, 50), "SetBacklight(50) failed");
    const u32 expected[] = { EV_DCS(0x51, 1, 128) };    /* 50% of 255, rounded */
    CheckEvents(tilt, "brightness", nFrom, expected, 1);
}

static void FlushTestProc(Tilt *tilt) {
    u16 pixels[4] = { 0x1111, 0x2222, 0x3333, 0x4444 };
    LTDeviceDisplay_Area area = { 3, 2, 2, 2 };
    s_nFlushDoneCount = 0;
    s_pDisplay->API->OnFlushDone(s_pDisplay, &FlushDoneProc, NULL, tilt);
    s_engine->API->DeferTestCompletion(s_engine, LTTime_Seconds(5), NULL, NULL);
    if (! s_pDisplay->API->Flush(s_pDisplay, &area, pixels, 0)) {
        TILT_REPORT_FAILURE(tilt, "Flush rejected");
        s_engine->API->SignalTestCompletion(s_engine, "Flush");
        return;
    }
}

static void FlushCheckTestProc(Tilt *tilt) {
    s_pDisplay->API->NoFlushDone(s_pDisplay, &FlushDoneProc);
    TILT_ASSERT_TRUE(tilt, 1 == s_nFlushDoneCount && s_bFlushDoneSuccess, "flush-done count=%lu success=%d", LT_Pu32(s_nFlushDoneCount), (int)s_bFlushDoneSuccess);
    u16 shown[4] = { 0 };
    LTDeviceDisplay_Area area = { 3, 2, 2, 2 };
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->ReadBack(s_pDisplay, &area, shown, 0), "ReadBack failed");
    TILT_ASSERT_TRUE(tilt, 0x1111 == shown[0] && 0x2222 == shown[1] && 0x3333 == shown[2] && 0x4444 == shown[3], "frame buffer does not hold the flushed pixels");
    u16 corner = 0xffff;
    LTDeviceDisplay_Area origin = { 0, 0, 1, 1 };
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->ReadBack(s_pDisplay, &origin, &corner, 0) && 0 == corner, "pixels outside the flush were disturbed");
    /* the flush must have handed the frame buffer to the DSI host so it is written back */
    EventLog log;
    ReadEvents(&log);
    TILT_ASSERT_TRUE(tilt, log.nCount > 0 && EV(kEvent_SetFrameBuffer) == log.events[log.nCount - 1], "flush did not re-submit the frame buffer");
}

static void PowerOffTestProc(Tilt *tilt) {
    u32 nFrom = EventCount();
    s_pDisplay->API->PowerOff(s_pDisplay);
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->IsPoweredOn(s_pDisplay), "still powered on");
    const u32 expected[] = {
        EV(kEvent_StopVideo), EV_DCS(0x28, 0, 0), EV_DCS(0x10, 0, 0),
        EV(kEvent_ClearFrameBuffer), EV(kEvent_PowerOff),
    };
    CheckEvents(tilt, "power off", nFrom, expected, sizeof(expected) / sizeof(expected[0]));
}

static void BeforeAllTests(Tilt *tilt) {
    s_pDisplay = lt_createdeviceobject(LTDeviceDisplay, DISPLAY1);
    TILT_ASSERT_TRUE(tilt, s_pDisplay, "Couldn't create LTDeviceDisplay DISPLAY1");
    s_pDsiProbe = lt_createdeviceobject(LTDeviceMipiDsi);
    TILT_ASSERT_TRUE(tilt, s_pDsiProbe, "Couldn't create LTDeviceMipiDsi");
}

static void AfterAllTests(Tilt *tilt) {
    LT_UNUSED(tilt);
    lt_destroyobject(s_pDisplay);
    lt_destroyobject(s_pDsiProbe);
    s_pDisplay = NULL;
    s_pDsiProbe = NULL;
}

static const TiltEngineTestHooks s_hooks = {
    .BeforeAllTests = BeforeAllTests,
    .AfterAllTests  = AfterAllTests
};

static const TiltEngineTest s_tests[] = {
    { InfoTestProc,       "Info",       "Geometry comes from the unit config",                          0 },
    { PowerOnTestProc,    "Power On",   "Bring-up order and command lists",                             0 },
    { BrightnessTestProc, "Brightness", "SetBacklight sends the brightness command",                    0 },
    { FlushTestProc,      "Flush",      "Flush copies pixels and completes",                            0 },
    { FlushCheckTestProc, "Flush Check","The frame buffer holds the pixels and was re-submitted",       0 },
    { PowerOffTestProc,   "Power Off",  "Exit list and teardown order",                                 0 },
};

static int UnitTestLTDriverDisplayMipiDsiImpl_Run(int argc, const char **argv) {
    s_engine->API->ConfigureTestSuite(s_engine, s_tests, sizeof(s_tests) / sizeof(s_tests[0]), &s_hooks);
    return s_engine->API->RunTestSuite(s_engine, argc, argv);
}

static bool UnitTestLTDriverDisplayMipiDsiImpl_LibInit(void) {
    s_engine = lt_createobject(JiltEngine);
    return s_engine != NULL;
}

static void UnitTestLTDriverDisplayMipiDsiImpl_LibFini(void) {
    lt_destroyobject(s_engine);
}

typedef_LTLIBRARY_ROOT_INTERFACE(UnitTestLTDriverDisplayMipiDsi, 1) LTLIBRARY_EMPTY_INTERFACE;

define_LTLIBRARY_ROOT_INTERFACE(UnitTestLTDriverDisplayMipiDsi, UnitTestLTDriverDisplayMipiDsiImpl_Run, 2048) LTLIBRARY_DEFINITION;

/******************************************************************************
 *  LOG
 ******************************************************************************
 *  23-Nov-26   dwoodward   created
 */
