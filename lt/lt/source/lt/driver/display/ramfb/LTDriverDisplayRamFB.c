/*******************************************************************************
 * lt/source/lt/driver/display/ramfb/LTDriverDisplayRamFB.c
 *
 * LT Display Driver that renders into a frame buffer in RAM.  It has no hardware;
 * it lets LTDeviceDisplay and the graphics stack above it run, and be tested, on
 * hosts without a panel.
 *
 * Unit config in LTDeviceConfig.json:
 *     "config": { "width": 240, "height": 135, "format": "RGB565" }
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTStdlib.h>
#include <lt/device/config/LTDeviceKonfig.h>
#include <lt/driver/display/LTDriverDisplay.h>

/*______________________________
  LTDriverDisplayRamFB #defines */
DEFINE_LTLOG_SECTION("lt.drv.dispramfb");

#define kKey_Width      "width"
#define kKey_Height     "height"
#define kKey_Format     "format"
#define kFormat_RGB565  "RGB565"

/*_________________________________________________
  typedef_LTObjectImpl with private data members */
typedef_LTObjectImpl(LTDriverDisplay, LTDriverDisplayRamFB) {
    LTDeviceDisplay_Info             info;
    u8                              *pFrameBuffer;      /* nWidth * nHeight pixels, tightly packed */
    LTDriverDisplay_FlushDoneProc   *pFlushDoneProc;
    void                            *pFlushDoneClientData;
    u32                              nBacklightPercent;
    bool                             bPoweredOn;
} LTOBJECT_API;

/*_______________
  library state */
static LTDeviceKonfig *s_pDeviceKonfig = NULL;

/*_________________________________
  LTDriverDisplayRamFB private fns */

/* copies nHeight rows of nRowBytes, with independent source and destination strides */
static void LTDriverDisplayRamFB_CopyRows(u8 *pDest, u32 nDestStride, const u8 *pSource, u32 nSourceStride, u32 nRowBytes, u32 nHeight) {
    for (u32 row = 0; row < nHeight; row++) {
        lt_memcpy(pDest, pSource, nRowBytes);
        pDest   += nDestStride;
        pSource += nSourceStride;
    }
}

static u8 *LTDriverDisplayRamFB_PixelAddress(LTDriverDisplayRamFB *ramfb, const LTDeviceDisplay_Area *pArea) {
    u32 nBytesPerPixel = LTDeviceDisplay_BytesPerPixel(ramfb->info.pixelFormat);
    return ramfb->pFrameBuffer + ((pArea->nY * ramfb->info.nWidth) + pArea->nX) * nBytesPerPixel;
}

/*___________________________________
  LTDriverDisplayRamFB constructors */

static bool LTDriverDisplayRamFB_ConstructObject(LTDriverDisplayRamFB *ramfb) {
    if (! s_pDeviceKonfig) return false;
    u32 section = s_pDeviceKonfig->API->GetDeviceUnitConfigSectionForDeviceOrDriverObject(s_pDeviceKonfig, (LTObject *)ramfb);
    if (! section) {
        LTLOG_REDALERT("construct.fail.config", "No unit config section");
        return false;
    }
    s64 nWidth  = s_pDeviceKonfig->API->ReadInteger(s_pDeviceKonfig, section, kKey_Width);
    s64 nHeight = s_pDeviceKonfig->API->ReadInteger(s_pDeviceKonfig, section, kKey_Height);
    const char *pFormat = s_pDeviceKonfig->API->ReadString(s_pDeviceKonfig, section, kKey_Format);
    if ((nWidth <= 0) || (nWidth > 4096) || (nHeight <= 0) || (nHeight > 4096)) {
        LTLOG_REDALERT("construct.fail.size", "width=%ld height=%ld", (long)nWidth, (long)nHeight);
        return false;
    }
    if (! pFormat || (0 != lt_strcmp(pFormat, kFormat_RGB565))) {
        LTLOG_REDALERT("construct.fail.format", "Only " kFormat_RGB565 " is supported");
        return false;
    }
    ramfb->info.nWidth      = (u32)nWidth;
    ramfb->info.nHeight     = (u32)nHeight;
    ramfb->info.pixelFormat = kLTDeviceDisplay_PixelFormat_RGB565;

    u32 nBytes = ramfb->info.nWidth * ramfb->info.nHeight * LTDeviceDisplay_BytesPerPixel(ramfb->info.pixelFormat);
    if (NULL == (ramfb->pFrameBuffer = (u8 *)lt_malloc(nBytes))) {
        LTLOG_REDALERT("construct.fail.alloc", "frame buffer of %lu bytes", LT_Pu32(nBytes));
        return false;
    }
    lt_memset(ramfb->pFrameBuffer, 0, nBytes);
    ramfb->nBacklightPercent = 100;
    return true;
}

static void LTDriverDisplayRamFB_DestructObject(LTDriverDisplayRamFB *ramfb) {
    lt_free(ramfb->pFrameBuffer);
    ramfb->pFrameBuffer = NULL;
}

/*___________________________________
  LTDriverDisplayRamFB API functions */

static bool LTDriverDisplayRamFB_GetInfo(LTDriverDisplayRamFB *ramfb, LTDeviceDisplay_Info *pInfoOut) {
    *pInfoOut = ramfb->info;
    return true;
}

static bool LTDriverDisplayRamFB_PowerOn(LTDriverDisplayRamFB *ramfb)  { ramfb->bPoweredOn = true;  return true; }
static void LTDriverDisplayRamFB_PowerOff(LTDriverDisplayRamFB *ramfb) { ramfb->bPoweredOn = false; }

static bool LTDriverDisplayRamFB_Flush(LTDriverDisplayRamFB *ramfb, const LTDeviceDisplay_Area *pArea, const void *pPixels, u32 nStrideBytes) {
    u32 nBytesPerPixel = LTDeviceDisplay_BytesPerPixel(ramfb->info.pixelFormat);
    u32 nRowBytes      = pArea->nWidth * nBytesPerPixel;
    LTDriverDisplayRamFB_CopyRows(LTDriverDisplayRamFB_PixelAddress(ramfb, pArea), ramfb->info.nWidth * nBytesPerPixel,
                                  (const u8 *)pPixels, nStrideBytes ? nStrideBytes : nRowBytes, nRowBytes, pArea->nHeight);
    if (ramfb->pFlushDoneProc) ramfb->pFlushDoneProc(true, ramfb->pFlushDoneClientData);     /* a copy completes before it returns */
    return true;
}

static void LTDriverDisplayRamFB_SetFlushDoneProc(LTDriverDisplayRamFB *ramfb, LTDriverDisplay_FlushDoneProc *pFlushDoneProc, void *pClientData) {
    ramfb->pFlushDoneClientData = pClientData;
    ramfb->pFlushDoneProc       = pFlushDoneProc;
}

static bool LTDriverDisplayRamFB_SetBacklight(LTDriverDisplayRamFB *ramfb, u32 nPercent) {
    ramfb->nBacklightPercent = nPercent;
    return true;
}

static bool LTDriverDisplayRamFB_ReadBack(LTDriverDisplayRamFB *ramfb, const LTDeviceDisplay_Area *pArea, void *pPixelsOut, u32 nStrideBytes) {
    u32 nBytesPerPixel = LTDeviceDisplay_BytesPerPixel(ramfb->info.pixelFormat);
    u32 nRowBytes      = pArea->nWidth * nBytesPerPixel;
    LTDriverDisplayRamFB_CopyRows((u8 *)pPixelsOut, nStrideBytes ? nStrideBytes : nRowBytes,
                                  LTDriverDisplayRamFB_PixelAddress(ramfb, pArea), ramfb->info.nWidth * nBytesPerPixel, nRowBytes, pArea->nHeight);
    return true;
}

/*_______________________________
  LTDriverDisplay api binding  */
define_LTObjectImplPublic(LTDriverDisplay, LTDriverDisplayRamFB,
    GetInfo,
    PowerOn,
    PowerOff,
    Flush,
    SetFlushDoneProc,
    SetBacklight,
    ReadBack
);

/*_____________________
  library lifecycle  */
static bool LTDriverDisplayRamFB_LibInit(void) {
    s_pDeviceKonfig = lt_createobject(LTDeviceKonfig);
    return s_pDeviceKonfig ? true : false;
}

static void LTDriverDisplayRamFB_LibFini(void) {
    lt_destroyobject(s_pDeviceKonfig);
    s_pDeviceKonfig = NULL;
}

/*____________________
  LTLibrary binding */
define_LTObjectLibrary(1, LTDriverDisplayRamFB_LibInit, LTDriverDisplayRamFB_LibFini);

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  23-Nov-26   dwoodward   created
 */
