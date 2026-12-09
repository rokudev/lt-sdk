/*******************************************************************************
 * LT Unit Test for LTDeviceDisplay
 *
 * Exercises LTDeviceDisplay and the display driver bound to DISPLAY0 in
 * LTDeviceConfig.json.  Pixels are checked by reading them back, so the driver
 * must support ReadBack (LTDriverDisplayRamFB does).
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTStdlib.h>
#include <lt/core/LTThread.h>
#include <lt/device/display/LTDeviceDisplay.h>
#include <tilt/JiltEngine.h>

enum { kAreaX = 5, kAreaY = 3, kAreaW = 8, kAreaH = 4, kSourceW = 12 };

static JiltEngine      *s_engine;
static LTDeviceDisplay *s_pDisplay;
static u32              s_nFlushDoneCount;
static bool             s_bFlushDoneSuccess;

/* a pixel value that identifies the source position it came from */
static u16 PixelFor(u32 x, u32 y) { return (u16)(0x1000 + (y * 16) + x); }

static void FlushDoneProc(bool bSuccess, void *pClientData) {
    Tilt *tilt = (Tilt *)pClientData;
    s_nFlushDoneCount++;
    s_bFlushDoneSuccess = bSuccess;

    /* read the whole display back and compare against what should be there */
    LTDeviceDisplay_Info info;
    s_pDisplay->API->GetInfo(s_pDisplay, &info);
    u16 *pShown = (u16 *)lt_malloc(info.nWidth * info.nHeight * sizeof(u16));
    if (! pShown) {
        TILT_REPORT_FAILURE(tilt, "out of memory");
        s_engine->API->SignalTestCompletion(s_engine, "Flush And Read Back");
        return;
    }
    LTDeviceDisplay_Area whole = { 0, 0, info.nWidth, info.nHeight };
    bool bRead = s_pDisplay->API->ReadBack(s_pDisplay, &whole, pShown, 0);
    u32 nWrong = 0;
    if (bRead) {
        for (u32 y = 0; y < info.nHeight; y++) {
            for (u32 x = 0; x < info.nWidth; x++) {
                bool bInside = (x >= kAreaX) && (x < kAreaX + kAreaW) && (y >= kAreaY) && (y < kAreaY + kAreaH);
                u16 expected = bInside ? PixelFor(x - kAreaX, y - kAreaY) : 0;
                if (pShown[y * info.nWidth + x] != expected) nWrong++;
            }
        }
    }
    lt_free(pShown);
    if (! bRead)         TILT_REPORT_FAILURE(tilt, "ReadBack failed");
    if (nWrong)          TILT_REPORT_FAILURE(tilt, "%lu pixels differ from expected", LT_Pu32(nWrong));
    if (! bSuccess)      TILT_REPORT_FAILURE(tilt, "flush reported failure");
    if (1 != s_nFlushDoneCount) TILT_REPORT_FAILURE(tilt, "flush-done called %lu times", LT_Pu32(s_nFlushDoneCount));
    s_engine->API->SignalTestCompletion(s_engine, "Flush And Read Back");
}

static void FlushCleanupProc(Tilt *tilt, void *clientData) {
    LT_UNUSED(tilt);
    LT_UNUSED(clientData);
    s_pDisplay->API->NoFlushDone(s_pDisplay, &FlushDoneProc);
}

/* Test Procs */

static void InfoAndPowerTestProc(Tilt *tilt) {
    LTDeviceDisplay_Info info;
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->GetInfo(s_pDisplay, &info), "GetInfo failed");
    TILT_ASSERT_TRUE(tilt, info.nWidth > 0 && info.nHeight > 0, "empty display %lux%lu", LT_Pu32(info.nWidth), LT_Pu32(info.nHeight));
    TILT_ASSERT_TRUE(tilt, kLTDeviceDisplay_PixelFormat_RGB565 == info.pixelFormat, "unexpected pixel format");
    TILT_ASSERT_TRUE(tilt, info.nWidth >= kAreaX + kAreaW && info.nHeight >= kAreaY + kAreaH, "display too small for the tests");
    TILT_INFO(tilt, "display is %lux%lu", LT_Pu32(info.nWidth), LT_Pu32(info.nHeight));
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->GetInfo(s_pDisplay, NULL), "GetInfo accepted NULL");

    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->IsPoweredOn(s_pDisplay), "powered on before PowerOn");
    u16 pixel = 1;
    LTDeviceDisplay_Area one = { 0, 0, 1, 1 };
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->Flush(s_pDisplay, &one, &pixel, 0), "flush accepted while powered off");
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->PowerOn(s_pDisplay), "PowerOn failed");
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->IsPoweredOn(s_pDisplay), "not powered on after PowerOn");
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->PowerOn(s_pDisplay), "second PowerOn failed");
    s_pDisplay->API->PowerOff(s_pDisplay);
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->IsPoweredOn(s_pDisplay), "still powered on after PowerOff");
    s_pDisplay->API->PowerOff(s_pDisplay);
}

static void ArgumentValidationTestProc(Tilt *tilt) {
    LTDeviceDisplay_Info info;
    s_pDisplay->API->GetInfo(s_pDisplay, &info);
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->PowerOn(s_pDisplay), "PowerOn failed");

    u16 pixels[16] = { 0 };
    LTDeviceDisplay_Area ok       = { 0, 0, 2, 2 };
    LTDeviceDisplay_Area zeroW    = { 0, 0, 0, 2 };
    LTDeviceDisplay_Area zeroH    = { 0, 0, 2, 0 };
    LTDeviceDisplay_Area offRight = { info.nWidth, 0, 1, 1 };
    LTDeviceDisplay_Area overW    = { info.nWidth - 1, 0, 2, 1 };
    LTDeviceDisplay_Area overH    = { 0, info.nHeight - 1, 1, 2 };
    LTDeviceDisplay_Area wrap     = { 1, 0, 0xFFFFFFFFu, 1 };

    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->Flush(s_pDisplay, NULL, pixels, 0),      "flush accepted NULL area");
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->Flush(s_pDisplay, &ok, NULL, 0),         "flush accepted NULL pixels");
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->Flush(s_pDisplay, &zeroW, pixels, 0),    "flush accepted zero width");
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->Flush(s_pDisplay, &zeroH, pixels, 0),    "flush accepted zero height");
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->Flush(s_pDisplay, &offRight, pixels, 0), "flush accepted x off the display");
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->Flush(s_pDisplay, &overW, pixels, 0),    "flush accepted width past the edge");
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->Flush(s_pDisplay, &overH, pixels, 0),    "flush accepted height past the edge");
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->Flush(s_pDisplay, &wrap, pixels, 0),     "flush accepted an overflowing width");
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->Flush(s_pDisplay, &ok, pixels, 2),       "flush accepted a stride under one row");

    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->ReadBack(s_pDisplay, &overW, pixels, 0), "ReadBack accepted width past the edge");
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->ReadBack(s_pDisplay, &ok, NULL, 0),      "ReadBack accepted NULL buffer");

    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->SetBacklight(s_pDisplay, 101), "SetBacklight accepted 101");
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->SetBacklight(s_pDisplay, 0),     "SetBacklight(0) failed");
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->SetBacklight(s_pDisplay, 100),   "SetBacklight(100) failed");
    s_pDisplay->API->PowerOff(s_pDisplay);
}

static void FlushAndReadBackTestProc(Tilt *tilt) {
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->PowerOn(s_pDisplay), "PowerOn failed");

    /* a source wider than the area, so the stride matters; only the kAreaW x kAreaH corner is sent */
    u16 source[kSourceW * kAreaH];
    for (u32 y = 0; y < kAreaH; y++) {
        for (u32 x = 0; x < kSourceW; x++) source[y * kSourceW + x] = PixelFor(x, y);
    }
    LTDeviceDisplay_Area area = { kAreaX, kAreaY, kAreaW, kAreaH };

    s_nFlushDoneCount = 0;
    s_pDisplay->API->OnFlushDone(s_pDisplay, &FlushDoneProc, NULL, tilt);
    s_engine->API->DeferTestCompletion(s_engine, LTTime_Seconds(5), FlushCleanupProc, NULL);
    if (! s_pDisplay->API->Flush(s_pDisplay, &area, source, kSourceW * sizeof(u16))) {
        TILT_REPORT_FAILURE(tilt, "Flush rejected");
        s_engine->API->SignalTestCompletion(s_engine, "Flush And Read Back");
    }
}

static void BeforeAllTests(Tilt *tilt) {
    s_pDisplay = lt_createdeviceobject(LTDeviceDisplay);
    TILT_ASSERT_TRUE(tilt, s_pDisplay, "Couldn't create LTDeviceDisplay");
}

static void AfterAllTests(Tilt *tilt) {
    LT_UNUSED(tilt);
    lt_destroyobject(s_pDisplay);
    s_pDisplay = NULL;
}

static const TiltEngineTestHooks s_hooks = {
    .BeforeAllTests = BeforeAllTests,
    .AfterAllTests  = AfterAllTests
};

static const TiltEngineTest s_tests[] = {
    { InfoAndPowerTestProc,       "Info And Power",       "GetInfo, PowerOn, PowerOff and flush while off", 0 },
    { ArgumentValidationTestProc, "Argument Validation",  "Flush and ReadBack reject bad arguments",        0 },
    { FlushAndReadBackTestProc,   "Flush And Read Back",  "Flush a strided rectangle, read it back, flush-done fires once", 0 },
};

static int UnitTestLTDeviceDisplayImpl_Run(int argc, const char **argv) {
    s_engine->API->ConfigureTestSuite(s_engine, s_tests, sizeof(s_tests) / sizeof(s_tests[0]), &s_hooks);
    return s_engine->API->RunTestSuite(s_engine, argc, argv);
}

static bool UnitTestLTDeviceDisplayImpl_LibInit(void) {
    s_engine = lt_createobject(JiltEngine);
    return s_engine != NULL;
}

static void UnitTestLTDeviceDisplayImpl_LibFini(void) {
    lt_destroyobject(s_engine);
}

typedef_LTLIBRARY_ROOT_INTERFACE(UnitTestLTDeviceDisplay, 1) LTLIBRARY_EMPTY_INTERFACE;

define_LTLIBRARY_ROOT_INTERFACE(UnitTestLTDeviceDisplay, UnitTestLTDeviceDisplayImpl_Run, 2048) LTLIBRARY_DEFINITION;

/******************************************************************************
 *  LOG
 ******************************************************************************
 *  23-Nov-26   dwoodward   created
 */
