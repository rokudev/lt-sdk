/*******************************************************************************
 * LT Unit Test for LTDriverDisplayQspi
 *
 * Runs the QSPI display driver (unit DISPLAY2) over MockLinuxDriverSPI, which acts
 * as the panel and records what it was sent.  The test checks the bring-up order,
 * brightness, flush alignment, the window and pixels of a flush, and power off.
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
#include <linux/MockLinuxDriverSPI.h>
#include <tilt/JiltEngine.h>

/* the DISPLAY2 unit config in x86_minimal/LTDeviceConfig.json */
enum { kColOffset = 2, kRowOffset = 1, kWidth = 16, kHeight = 8, kOpcodeRegister = 0x02, kOpcodePixels = 0x32 };

static JiltEngine           *s_engine;
static LTDeviceDisplay      *s_pDisplay;
static LTLibrary            *s_pMockLib;
static IMockLinuxSPIProbe   *s_pProbe;
static u32                   s_nFlushDoneCount;
static bool                  s_bFlushDoneSuccess;

/* a pixel value that identifies the source position it came from */
static u16 PixelFor(u32 x, u32 y) { return (u16)(0x1000 + (y * 16) + x); }

/* expects the next register write at index *pnIndex to be dcs with nBytes of data, the first being nFirst */
static bool ExpectRegister(Tilt *tilt, u32 *pnIndex, u8 nDcs, u32 nBytes, u8 nFirst) {
    MockLinuxSPI_Event e;
    u32 i = (*pnIndex)++;
    if (! s_pProbe->GetEvent(i, &e) || (kOpcodeRegister != e.nOpcode) || (nDcs != e.nDcsCommand) || (1 != e.nDataLines)
        || (nBytes != e.nDataBytes) || (nBytes && (nFirst != e.nFirstByte))) {
        TILT_REPORT_FAILURE(tilt, "event %lu: expected register 0x%02lx (%lu bytes, first 0x%02lx); got opcode 0x%02lx dcs 0x%02lx lines %lu bytes %lu first 0x%02lx",
                            LT_Pu32(i), LT_Pu32(nDcs), LT_Pu32(nBytes), LT_Pu32(nFirst), LT_Pu32(e.nOpcode), LT_Pu32(e.nDcsCommand),
                            LT_Pu32(e.nDataLines), LT_Pu32(e.nDataBytes), LT_Pu32(e.nFirstByte));
        return false;
    }
    return true;
}

/* expects pixel transactions (RAMWR then RAMWRC) from *pnIndex that total nBytes; nChunkBytes is the bounce size */
static bool ExpectPixels(Tilt *tilt, u32 *pnIndex, u32 nBytes, u32 nChunkBytes) {
    for (u32 sent = 0, nChunk = 0; sent < nBytes; nChunk++) {
        MockLinuxSPI_Event e;
        u32 nExpected = LT_MIN(nChunkBytes, nBytes - sent);
        u8 nDcs = nChunk ? 0x3C : 0x2C;
        if (! s_pProbe->GetEvent((*pnIndex)++, &e) || (kOpcodePixels != e.nOpcode) || (nDcs != e.nDcsCommand) || (4 != e.nDataLines) || (nExpected != e.nDataBytes)) {
            TILT_REPORT_FAILURE(tilt, "pixel chunk %lu: expected dcs 0x%02lx x%lu bytes on 4 lines; got dcs 0x%02lx lines %lu bytes %lu",
                                LT_Pu32(nChunk), LT_Pu32(nDcs), LT_Pu32(nExpected), LT_Pu32(e.nDcsCommand), LT_Pu32(e.nDataLines), LT_Pu32(e.nDataBytes));
            return false;
        }
        sent += nExpected;
    }
    return true;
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
    TILT_ASSERT_TRUE(tilt, kWidth == info.nWidth && kHeight == info.nHeight, "unexpected size %lux%lu", LT_Pu32(info.nWidth), LT_Pu32(info.nHeight));
    TILT_ASSERT_TRUE(tilt, kLTDeviceDisplay_PixelFormat_RGB565 == info.pixelFormat, "unexpected pixel format");
    TILT_ASSERT_TRUE(tilt, 2 == info.nFlushAlignX && 2 == info.nFlushAlignY, "unexpected alignment %lux%lu", LT_Pu32(info.nFlushAlignX), LT_Pu32(info.nFlushAlignY));
}

static void PowerOnTestProc(Tilt *tilt) {
    s_pProbe->Reset();
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->PowerOn(s_pDisplay), "PowerOn failed");
    u32 nFrom = 0, nFreq = 0;
    TILT_ASSERT_TRUE(tilt, s_pProbe->IsConfigured(&nFreq) && 20000000 == nFreq, "SPI bus not configured for 20 MHz (got %lu)", LT_Pu32(nFreq));
    /* init list, then the whole panel is blanked: window, then 16 x 8 pixels in 64 byte chunks */
    TILT_ASSERT_TRUE(tilt, ExpectRegister(tilt, &nFrom, 0x11, 0, 0), "init 0x11");
    TILT_ASSERT_TRUE(tilt, ExpectRegister(tilt, &nFrom, 0x53, 1, 0x20), "init 0x53");
    TILT_ASSERT_TRUE(tilt, ExpectRegister(tilt, &nFrom, 0x29, 0, 0), "init 0x29");
    TILT_ASSERT_TRUE(tilt, ExpectRegister(tilt, &nFrom, 0x2A, 4, 0), "clear window columns");
    TILT_ASSERT_TRUE(tilt, ExpectRegister(tilt, &nFrom, 0x2B, 4, 0), "clear window rows");
    TILT_ASSERT_TRUE(tilt, ExpectPixels(tilt, &nFrom, kWidth * kHeight * 2, 64), "clear pixels");
    TILT_ASSERT_TRUE(tilt, nFrom == s_pProbe->GetEventCount(), "unexpected extra events (%lu, expected %lu)", LT_Pu32(s_pProbe->GetEventCount()), LT_Pu32(nFrom));
}

static void BrightnessTestProc(Tilt *tilt) {
    u32 nFrom = s_pProbe->GetEventCount();
    TILT_ASSERT_TRUE(tilt, s_pDisplay->API->SetBacklight(s_pDisplay, 50), "SetBacklight(50) failed");
    TILT_ASSERT_TRUE(tilt, ExpectRegister(tilt, &nFrom, 0x51, 1, 128), "brightness");    /* 50% of 255, rounded */
}

static void AlignmentTestProc(Tilt *tilt) {
    u16 pixels[16] = { 0 };
    u32 nBefore = s_pProbe->GetEventCount();
    LTDeviceDisplay_Area oddX = { 3, 2, 2, 2 }, oddHeight = { 2, 2, 2, 3 };
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->Flush(s_pDisplay, &oddX, pixels, 0), "flush at an odd x was accepted");
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->Flush(s_pDisplay, &oddHeight, pixels, 0), "flush of an odd height was accepted");
    TILT_ASSERT_TRUE(tilt, nBefore == s_pProbe->GetEventCount(), "rejected flushes still sent data");
}

static void FlushTestProc(Tilt *tilt) {
    /* a 6 x 4 area at (2,2) from a source 8 pixels wide, to exercise the stride */
    static u16 s_source[8 * 4];
    for (u32 y = 0; y < 4; y++) for (u32 x = 0; x < 8; x++) s_source[y * 8 + x] = PixelFor(x, y);
    LTDeviceDisplay_Area area = { 2, 2, 6, 4 };
    s_nFlushDoneCount = 0;
    s_pProbe->Reset();
    s_pDisplay->API->OnFlushDone(s_pDisplay, &FlushDoneProc, NULL, tilt);
    s_engine->API->DeferTestCompletion(s_engine, LTTime_Seconds(5), NULL, NULL);
    if (! s_pDisplay->API->Flush(s_pDisplay, &area, s_source, 8 * sizeof(u16))) {
        TILT_REPORT_FAILURE(tilt, "Flush rejected");
        s_engine->API->SignalTestCompletion(s_engine, "Flush");
    }
}

static void FlushCheckTestProc(Tilt *tilt) {
    s_pDisplay->API->NoFlushDone(s_pDisplay, &FlushDoneProc);
    TILT_ASSERT_TRUE(tilt, 1 == s_nFlushDoneCount && s_bFlushDoneSuccess, "flush-done count=%lu success=%d", LT_Pu32(s_nFlushDoneCount), (int)s_bFlushDoneSuccess);

    /* window (2+2 .. 7+2, 2+1 .. 5+1), then 6 x 4 x 2 = 48 bytes in one chunk */
    u32 nIndex = 0;
    MockLinuxSPI_Event e;
    TILT_ASSERT_TRUE(tilt, ExpectRegister(tilt, &nIndex, 0x2A, 4, 0), "CASET");
    TILT_ASSERT_TRUE(tilt, s_pProbe->GetEvent(0, &e), "no CASET event");
    TILT_ASSERT_TRUE(tilt, ExpectRegister(tilt, &nIndex, 0x2B, 4, 0), "PASET");
    TILT_ASSERT_TRUE(tilt, ExpectPixels(tilt, &nIndex, 6 * 4 * 2, 64), "pixels");
    TILT_ASSERT_TRUE(tilt, nIndex == s_pProbe->GetEventCount(), "unexpected extra events");

    u32 nWrong = 0;
    for (u32 y = 0; y < kHeight; y++) {
        for (u32 x = 0; x < kWidth; x++) {
            bool bInside = (x >= 2) && (x < 8) && (y >= 2) && (y < 6);
            u16 expected = bInside ? PixelFor(x - 2, y - 2) : 0;
            u16 shown = 0xFFFF;
            if (! s_pProbe->GetPixel(x + kColOffset, y + kRowOffset, &shown) || (shown != expected)) nWrong++;
        }
    }
    TILT_ASSERT_TRUE(tilt, 0 == nWrong, "%lu panel pixels differ from expected", LT_Pu32(nWrong));
}

static void ReadBackTestProc(Tilt *tilt) {
    u16 pixel;
    LTDeviceDisplay_Area one = { 0, 0, 1, 1 };
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->ReadBack(s_pDisplay, &one, &pixel, 0), "a write-only panel claimed to read back");
}

static void PowerOffTestProc(Tilt *tilt) {
    s_pProbe->Reset();
    s_pDisplay->API->PowerOff(s_pDisplay);
    TILT_ASSERT_TRUE(tilt, ! s_pDisplay->API->IsPoweredOn(s_pDisplay), "still powered on");
    u32 nIndex = 0;
    TILT_ASSERT_TRUE(tilt, ExpectRegister(tilt, &nIndex, 0x28, 0, 0), "exit 0x28");
    TILT_ASSERT_TRUE(tilt, ExpectRegister(tilt, &nIndex, 0x10, 0, 0), "exit 0x10");
    TILT_ASSERT_TRUE(tilt, nIndex == s_pProbe->GetEventCount(), "unexpected extra events");
}

static void BeforeAllTests(Tilt *tilt) {
    s_pMockLib = LT_GetCore()->OpenLibrary("MockLinuxDriverSPI");
    TILT_ASSERT_TRUE(tilt, s_pMockLib, "Couldn't open MockLinuxDriverSPI");
    s_pProbe = lt_getlibraryinterface(IMockLinuxSPIProbe, s_pMockLib);
    TILT_ASSERT_TRUE(tilt, s_pProbe, "MockLinuxDriverSPI has no probe interface");
    s_pDisplay = lt_createdeviceobject(LTDeviceDisplay, DISPLAY2);
    TILT_ASSERT_TRUE(tilt, s_pDisplay, "Couldn't create LTDeviceDisplay DISPLAY2");
}

static void AfterAllTests(Tilt *tilt) {
    LT_UNUSED(tilt);
    lt_destroyobject(s_pDisplay);
    s_pDisplay = NULL;
    if (s_pMockLib) lt_closelibrary(s_pMockLib);
    s_pMockLib = NULL;
    s_pProbe = NULL;
}

static const TiltEngineTestHooks s_hooks = {
    .BeforeAllTests = BeforeAllTests,
    .AfterAllTests  = AfterAllTests
};

static const TiltEngineTest s_tests[] = {
    { InfoTestProc,       "Info",       "Geometry and alignment come from the unit config",       0 },
    { PowerOnTestProc,    "Power On",   "Bus setup, init list, then the panel is blanked",        0 },
    { BrightnessTestProc, "Brightness", "SetBacklight sends the brightness command",              0 },
    { AlignmentTestProc,  "Alignment",  "Unaligned flush areas are rejected",                     0 },
    { FlushTestProc,      "Flush",      "Flush sets the window and streams the pixels",           0 },
    { FlushCheckTestProc, "Flush Check","The panel memory holds exactly the flushed pixels",      0 },
    { ReadBackTestProc,   "Read Back",  "A write-only panel does not read back",                  0 },
    { PowerOffTestProc,   "Power Off",  "Exit list is sent",                                      0 },
};

static int UnitTestLTDriverDisplayQspiImpl_Run(int argc, const char **argv) {
    s_engine->API->ConfigureTestSuite(s_engine, s_tests, sizeof(s_tests) / sizeof(s_tests[0]), &s_hooks);
    return s_engine->API->RunTestSuite(s_engine, argc, argv);
}

static bool UnitTestLTDriverDisplayQspiImpl_LibInit(void) {
    s_engine = lt_createobject(JiltEngine);
    return s_engine != NULL;
}

static void UnitTestLTDriverDisplayQspiImpl_LibFini(void) {
    lt_destroyobject(s_engine);
}

typedef_LTLIBRARY_ROOT_INTERFACE(UnitTestLTDriverDisplayQspi, 1) LTLIBRARY_EMPTY_INTERFACE;

define_LTLIBRARY_ROOT_INTERFACE(UnitTestLTDriverDisplayQspi, UnitTestLTDriverDisplayQspiImpl_Run, 2048) LTLIBRARY_DEFINITION;

/******************************************************************************
 *  LOG
 ******************************************************************************
 *  02-Dec-26   dwoodward   created
 */
