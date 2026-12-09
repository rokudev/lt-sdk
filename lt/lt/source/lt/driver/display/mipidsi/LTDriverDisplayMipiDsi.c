/*******************************************************************************
 * lt/source/lt/driver/display/mipidsi/LTDriverDisplayMipiDsi.c
 *
 * LT Display Driver for a video mode panel on a MIPI-DSI link.  It is built on
 * LTDeviceMipiDsi alone, so it runs on any platform that has a DSI device.
 *
 * The driver owns one frame buffer that the DSI host scans out.  Flush copies the
 * rectangle into it and then re-submits it with SetFrameBuffer, which is how a host
 * that reads the buffer by DMA gets the cache written back.  Command mode panels
 * are not supported.
 *
 * Unit config in LTDeviceConfig.json (all numbers are decimal integers):
 *
 *  "config": {
 *      "width": 466, "height": 466, "format": "RGB565",
 *      "mode": "VideoBurst",               -- VideoBurst, VideoSyncPulse or VideoSyncEvent
 *      "lanes": 1, "laneRateMbps": 500,    -- laneRateMbps optional, 0 derives it from the timing
 *      "vc": 0, "continuousClock": 0, "eotPacket": 1,       -- all optional
 *      "fps": 60,
 *      "hsync": 4, "hbp": 20, "hfp": 20, "vsync": 4, "vbp": 20, "vfp": 20,
 *      "fbRegion": "psram",                -- optional memory region for the frame buffer
 *      "reset": { "gpio": 12, "activeLow": 1, "holdMs": 10, "releaseMs": 120 },   -- optional
 *      "brightnessCommand": 81,            -- optional DCS command that takes 0..255 brightness
 *      "init":      [ { "cmd": 17, "delayMs": 120 }, { "cmd": 83, "params": "20" }, { "cmd": 41 } ],
 *      "postVideo": [ ... ],               -- optional, sent after the pixel stream has started
 *      "exit":      [ { "cmd": 40 }, { "cmd": 16, "delayMs": 120 } ]   -- optional, sent at power off
 *  }
 *
 * Each command entry is a DCS command byte "cmd", optional hex "params" ("2f 00 1f"), and an
 * optional "delayMs" to wait after it; an entry with only "delayMs" is a pure delay.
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
#include <lt/device/gpio/LTDeviceGpio.h>
#include <lt/device/mipidsi/LTDeviceMipiDsi.h>
#include <lt/driver/display/LTDriverDisplay.h>

/*__________________________________
  LTDriverDisplayMipiDsi #defines */
DEFINE_LTLOG_SECTION("lt.drv.dispdsi");

enum {
    kSwapRetryCount     = 100,      /* SetFrameBuffer is refused while an earlier submission is still pending */
    kSwapRetryDelayMs   = 1,
    kDefaultFrameRateHz = 60,
};

/*_________________________________________________
  typedef_LTObjectImpl with private data members */
typedef_LTObjectImpl(LTDriverDisplay, LTDriverDisplayMipiDsi) {
    LTDeviceMipiDsi_Config           dsiConfig;
    LTDeviceDisplay_Info             info;
    LTDeviceMipiDsi                 *dsi;
    LTDeviceGpio                    *gpio;              /* only when a reset pin is configured */
    u8                              *pFrameBuffer;
    u32                              nFrameBufferBytes;
    u32                              nConfigSection;
    s32                              nBrightnessCommand;/* -1 when the panel has no brightness command */
    LTDriverDisplay_FlushDoneProc   *pFlushDoneProc;
    void                            *pFlushDoneClientData;
    bool                             bPoweredOn;
} LTOBJECT_API;

/*_______________
  library state */
static LTDeviceKonfig *s_pDeviceKonfig = NULL;

/*______________________________________
  LTDriverDisplayMipiDsi private fns  */

static void LTDriverDisplayMipiDsi_SleepMs(u32 nMilliseconds) {
    if (nMilliseconds) LT_GetCore()->GetCurrentThreadObject()->API->Sleep(LTTime_Milliseconds(nMilliseconds));
}

/* reads an optional integer; nDefault when the key is absent or not an integer */
static s64 LTDriverDisplayMipiDsi_ReadInt(u32 nSection, const char *pKey, s64 nDefault) {
    if (kLTResourceValueType_Integer != s_pDeviceKonfig->API->ReadValueType(s_pDeviceKonfig, nSection, pKey)) return nDefault;
    return s_pDeviceKonfig->API->ReadInteger(s_pDeviceKonfig, nSection, pKey);
}

static bool LTDriverDisplayMipiDsi_HexNibble(char c, u8 *pOut) {
    if ((c >= '0') && (c <= '9')) { *pOut = (u8)(c - '0');      return true; }
    if ((c >= 'a') && (c <= 'f')) { *pOut = (u8)(c - 'a' + 10); return true; }
    if ((c >= 'A') && (c <= 'F')) { *pOut = (u8)(c - 'A' + 10); return true; }
    return false;
}

/* parses "2f 00 1F" (spaces, commas and 0x prefixes are ignored) into pOut; returns the byte count or -1 if malformed */
static s32 LTDriverDisplayMipiDsi_ParseHex(const char *pText, u8 *pOut, u32 nMax) {
    u32 nBytes = 0;
    u8 hi, lo;
    while (*pText) {
        if ((' ' == *pText) || (',' == *pText)) { pText++; continue; }
        if (('0' == pText[0]) && (('x' == pText[1]) || ('X' == pText[1]))) { pText += 2; continue; }
        if (! LTDriverDisplayMipiDsi_HexNibble(pText[0], &hi) || ! LTDriverDisplayMipiDsi_HexNibble(pText[1], &lo)) return -1;
        if (nBytes >= nMax) return -1;
        pOut[nBytes++] = (u8)((hi << 4) | lo);
        pText += 2;
    }
    return (s32)nBytes;
}

/* sends one command list from the unit config; an absent list is an empty list */
static bool LTDriverDisplayMipiDsi_RunCommands(LTDriverDisplayMipiDsi *drv, const char *pArrayKey) {
    u32 nCount = s_pDeviceKonfig->API->GetNumArrayElements(s_pDeviceKonfig, drv->nConfigSection, pArrayKey);
    for (u32 i = 0; i < nCount; i++) {
        u32 nEntry = s_pDeviceKonfig->API->GetArraySubObjectSectionByIndex(s_pDeviceKonfig, drv->nConfigSection, pArrayKey, i);
        if (! nEntry) {
            LTLOG_REDALERT("cmds.badentry", "%s[%lu] is not an object", pArrayKey, LT_Pu32(i));
            return false;
        }
        if (kLTResourceValueType_Integer == s_pDeviceKonfig->API->ReadValueType(s_pDeviceKonfig, nEntry, "cmd")) {
            s64 nCommand = s_pDeviceKonfig->API->ReadInteger(s_pDeviceKonfig, nEntry, "cmd");
            const char *pParams = s_pDeviceKonfig->API->ReadString(s_pDeviceKonfig, nEntry, "params");
            u32 nMaxParams = pParams ? (u32)lt_strlen(pParams) / 2 + 1 : 0;
            u8 *pBytes = nMaxParams ? (u8 *)lt_malloc(nMaxParams) : NULL;
            s32 nParams = 0;
            if ((nCommand < 0) || (nCommand > 255) || (pParams && ! pBytes)
                || (pParams && (0 > (nParams = LTDriverDisplayMipiDsi_ParseHex(pParams, pBytes, nMaxParams))))) {
                LTLOG_REDALERT("cmds.badcmd", "%s[%lu] has a bad cmd or params", pArrayKey, LT_Pu32(i));
                lt_free(pBytes);
                return false;
            }
            bool bOK = drv->dsi->API->DcsWrite(drv->dsi, (u8)nCommand, pBytes, (u32)nParams);
            lt_free(pBytes);
            if (! bOK) {
                LTLOG_REDALERT("cmds.write.fail", "%s[%lu] DCS 0x%02lx failed", pArrayKey, LT_Pu32(i), LT_Pu32((u32)nCommand));
                return false;
            }
        }
        LTDriverDisplayMipiDsi_SleepMs((u32)LTDriverDisplayMipiDsi_ReadInt(nEntry, "delayMs", 0));
    }
    return true;
}

static bool LTDriverDisplayMipiDsi_ParseMode(const char *pMode, LTDeviceMipiDsi_Mode *pOut) {
    if (! pMode) return false;
    if (0 == lt_strcmp(pMode, "VideoBurst"))      { *pOut = kLTDeviceMipiDsi_Mode_VideoBurst;     return true; }
    if (0 == lt_strcmp(pMode, "VideoSyncPulse"))  { *pOut = kLTDeviceMipiDsi_Mode_VideoSyncPulse; return true; }
    if (0 == lt_strcmp(pMode, "VideoSyncEvent"))  { *pOut = kLTDeviceMipiDsi_Mode_VideoSyncEvent; return true; }
    return false;
}

/* pulses the reset line if the unit config names one */
static bool LTDriverDisplayMipiDsi_ResetPanel(LTDriverDisplayMipiDsi *drv) {
    u32 nReset = s_pDeviceKonfig->API->GetObjectSection(s_pDeviceKonfig, drv->nConfigSection, "reset");
    if (! nReset) return true;
    s64 nGpio = LTDriverDisplayMipiDsi_ReadInt(nReset, "gpio", -1);
    if (nGpio < 0) {
        LTLOG_REDALERT("reset.nogpio", "reset has no gpio");
        return false;
    }
    bool bActiveLow = LTDriverDisplayMipiDsi_ReadInt(nReset, "activeLow", 1) ? true : false;
    if (! drv->gpio && (NULL == (drv->gpio = lt_createdeviceobject(LTDeviceGpio)))) {
        LTLOG_REDALERT("reset.gpio.create", "Failed to create LTDeviceGpio");
        return false;
    }
    LTDeviceGpio *gpio = drv->gpio;
    if (! gpio->API->SetGpioModeFromIndex(gpio, (u16)nGpio, kLTDeviceGpio_ModeType_Output)
        || ! gpio->API->SetOutputValue(gpio, (u16)nGpio, bActiveLow)) {          /* start released */
        LTLOG_REDALERT("reset.gpio.fail", "gpio %ld", (long)nGpio);
        return false;
    }
    LTDriverDisplayMipiDsi_SleepMs(1);
    gpio->API->SetOutputValue(gpio, (u16)nGpio, ! bActiveLow);                    /* assert reset */
    LTDriverDisplayMipiDsi_SleepMs((u32)LTDriverDisplayMipiDsi_ReadInt(nReset, "holdMs", 10));
    gpio->API->SetOutputValue(gpio, (u16)nGpio, bActiveLow);                      /* release reset */
    LTDriverDisplayMipiDsi_SleepMs((u32)LTDriverDisplayMipiDsi_ReadInt(nReset, "releaseMs", 120));
    return true;
}

/* hands the frame buffer to the DSI host; the host refuses while an earlier submission is pending */
static bool LTDriverDisplayMipiDsi_PublishFrameBuffer(LTDriverDisplayMipiDsi *drv) {
    for (u32 nTry = 0; nTry < kSwapRetryCount; nTry++) {
        if (drv->dsi->API->SetFrameBuffer(drv->dsi, drv->pFrameBuffer, drv->nFrameBufferBytes)) return true;
        LTDriverDisplayMipiDsi_SleepMs(kSwapRetryDelayMs);
    }
    return false;
}

static u8 *LTDriverDisplayMipiDsi_PixelAddress(LTDriverDisplayMipiDsi *drv, const LTDeviceDisplay_Area *pArea) {
    return drv->pFrameBuffer + ((pArea->nY * drv->info.nWidth) + pArea->nX) * LTDeviceDisplay_BytesPerPixel(drv->info.pixelFormat);
}

static void LTDriverDisplayMipiDsi_CopyRows(u8 *pDest, u32 nDestStride, const u8 *pSource, u32 nSourceStride, u32 nRowBytes, u32 nHeight) {
    for (u32 row = 0; row < nHeight; row++) {
        lt_memcpy(pDest, pSource, nRowBytes);
        pDest   += nDestStride;
        pSource += nSourceStride;
    }
}

/* reads the panel description from the unit config into info and dsiConfig */
static bool LTDriverDisplayMipiDsi_ReadConfig(LTDriverDisplayMipiDsi *drv) {
    u32 nSection = drv->nConfigSection;
    LTDeviceMipiDsi_Config *c = &drv->dsiConfig;
    s64 nWidth  = LTDriverDisplayMipiDsi_ReadInt(nSection, "width", 0);
    s64 nHeight = LTDriverDisplayMipiDsi_ReadInt(nSection, "height", 0);
    const char *pFormat = s_pDeviceKonfig->API->ReadString(s_pDeviceKonfig, nSection, "format");
    if ((nWidth <= 0) || (nWidth > 4096) || (nHeight <= 0) || (nHeight > 4096)) {
        LTLOG_REDALERT("config.size", "width=%ld height=%ld", (long)nWidth, (long)nHeight);
        return false;
    }
    if (! pFormat || (0 != lt_strcmp(pFormat, "RGB565"))) {
        LTLOG_REDALERT("config.format", "Only RGB565 is supported");
        return false;
    }
    drv->info.nWidth      = (u32)nWidth;
    drv->info.nHeight     = (u32)nHeight;
    drv->info.pixelFormat = kLTDeviceDisplay_PixelFormat_RGB565;

    lt_memset(c, 0, sizeof(*c));
    if (! LTDriverDisplayMipiDsi_ParseMode(s_pDeviceKonfig->API->ReadString(s_pDeviceKonfig, nSection, "mode"), &c->mode)) {
        LTLOG_REDALERT("config.mode", "mode must be VideoBurst, VideoSyncPulse or VideoSyncEvent");
        return false;
    }
    c->pixelFormat      = kLTDeviceMipiDsi_PixelFormat_RGB565;
    c->nDataLanes       = (u32)LTDriverDisplayMipiDsi_ReadInt(nSection, "lanes", 0);
    c->nVirtualChannel  = (u32)LTDriverDisplayMipiDsi_ReadInt(nSection, "vc", 0);
    c->nLaneRateMbps    = (u32)LTDriverDisplayMipiDsi_ReadInt(nSection, "laneRateMbps", 0);
    c->bContinuousClock = LTDriverDisplayMipiDsi_ReadInt(nSection, "continuousClock", 0) ? true : false;
    c->bEnableEotPacket = LTDriverDisplayMipiDsi_ReadInt(nSection, "eotPacket", 1) ? true : false;
    c->timing.nHorizontalActive     = drv->info.nWidth;
    c->timing.nVerticalActive       = drv->info.nHeight;
    c->timing.nHorizontalSyncWidth  = (u32)LTDriverDisplayMipiDsi_ReadInt(nSection, "hsync", 0);
    c->timing.nHorizontalBackPorch  = (u32)LTDriverDisplayMipiDsi_ReadInt(nSection, "hbp", 0);
    c->timing.nHorizontalFrontPorch = (u32)LTDriverDisplayMipiDsi_ReadInt(nSection, "hfp", 0);
    c->timing.nVerticalSyncWidth    = (u32)LTDriverDisplayMipiDsi_ReadInt(nSection, "vsync", 0);
    c->timing.nVerticalBackPorch    = (u32)LTDriverDisplayMipiDsi_ReadInt(nSection, "vbp", 0);
    c->timing.nVerticalFrontPorch   = (u32)LTDriverDisplayMipiDsi_ReadInt(nSection, "vfp", 0);
    c->timing.nFrameRateHz          = (u32)LTDriverDisplayMipiDsi_ReadInt(nSection, "fps", kDefaultFrameRateHz);
    drv->nBrightnessCommand = (s32)LTDriverDisplayMipiDsi_ReadInt(nSection, "brightnessCommand", -1);
    if ((drv->nBrightnessCommand < -1) || (drv->nBrightnessCommand > 255)) {
        LTLOG_REDALERT("config.brightness", "brightnessCommand out of range");
        return false;
    }
    return true;
}

/*______________________________________
  LTDriverDisplayMipiDsi constructors */

static void LTDriverDisplayMipiDsi_DestructObject(LTDriverDisplayMipiDsi *drv) {
    if (drv->bPoweredOn) {
        drv->dsi->API->StopVideo(drv->dsi);
        drv->dsi->API->SetFrameBuffer(drv->dsi, NULL, 0);
        drv->dsi->API->PowerOff(drv->dsi);
        drv->bPoweredOn = false;
    }
    lt_destroyobject(drv->dsi);
    lt_destroyobject(drv->gpio);
    lt_free(drv->pFrameBuffer);
    drv->pFrameBuffer = NULL;
}

static bool LTDriverDisplayMipiDsi_ConstructObject(LTDriverDisplayMipiDsi *drv) {
    if (! s_pDeviceKonfig) return false;
    drv->nConfigSection = s_pDeviceKonfig->API->GetDeviceUnitConfigSectionForDeviceOrDriverObject(s_pDeviceKonfig, (LTObject *)drv);
    if (! drv->nConfigSection) {
        LTLOG_REDALERT("construct.fail.config", "No unit config section");
        return false;
    }
    if (! LTDriverDisplayMipiDsi_ReadConfig(drv)) return false;

    /* the host reads the frame buffer in whole 64-bit words, so round the size up to a multiple of eight */
    u32 nBytes = drv->info.nWidth * drv->info.nHeight * LTDeviceDisplay_BytesPerPixel(drv->info.pixelFormat);
    drv->nFrameBufferBytes = (nBytes + 7) & ~(u32)7;
    const char *pRegionName = s_pDeviceKonfig->API->ReadString(s_pDeviceKonfig, drv->nConfigSection, "fbRegion");
    LTMemoryRegion region = LT_GetCore()->GetNamedMemoryRegion(pRegionName ? pRegionName : "psram");
    if (NULL == (drv->pFrameBuffer = (u8 *)lt_malloc_from_region(region, drv->nFrameBufferBytes))) {
        LTLOG_REDALERT("construct.fail.alloc", "frame buffer of %lu bytes", LT_Pu32(drv->nFrameBufferBytes));
        return false;
    }
    lt_memset(drv->pFrameBuffer, 0, drv->nFrameBufferBytes);

    if (NULL == (drv->dsi = lt_createdeviceobject(LTDeviceMipiDsi))) {
        LTLOG_REDALERT("construct.fail.dsi", "Failed to create LTDeviceMipiDsi");
        lt_free(drv->pFrameBuffer);
        drv->pFrameBuffer = NULL;
        return false;
    }
    return true;
}

/*______________________________________
  LTDriverDisplayMipiDsi API functions */

static bool LTDriverDisplayMipiDsi_GetInfo(LTDriverDisplayMipiDsi *drv, LTDeviceDisplay_Info *pInfoOut) {
    *pInfoOut = drv->info;
    return true;
}

static void LTDriverDisplayMipiDsi_PowerOff(LTDriverDisplayMipiDsi *drv) {
    if (! drv->bPoweredOn) return;
    drv->dsi->API->StopVideo(drv->dsi);
    LTDriverDisplayMipiDsi_RunCommands(drv, "exit");
    drv->dsi->API->SetFrameBuffer(drv->dsi, NULL, 0);
    drv->dsi->API->PowerOff(drv->dsi);
    drv->bPoweredOn = false;
}

static bool LTDriverDisplayMipiDsi_PowerOn(LTDriverDisplayMipiDsi *drv) {
    if (drv->bPoweredOn) return true;
    if (! drv->dsi->API->Configure(drv->dsi, &drv->dsiConfig)) {
        LTLOG_REDALERT("poweron.configure", "DSI rejected the panel configuration");
        return false;
    }
    if (! LTDriverDisplayMipiDsi_ResetPanel(drv)) return false;
    if (! drv->dsi->API->PowerOn(drv->dsi)) {
        LTLOG_REDALERT("poweron.dsi", "DSI link did not power on");
        return false;
    }
    drv->bPoweredOn = true;
    if (! LTDriverDisplayMipiDsi_RunCommands(drv, "init")
        || ! drv->dsi->API->SetFrameBuffer(drv->dsi, drv->pFrameBuffer, drv->nFrameBufferBytes)
        || ! drv->dsi->API->StartVideo(drv->dsi)
        || ! LTDriverDisplayMipiDsi_RunCommands(drv, "postVideo")) {
        LTLOG_REDALERT("poweron.fail", "Panel bring-up failed");
        LTDriverDisplayMipiDsi_PowerOff(drv);
        return false;
    }
    return true;
}

static bool LTDriverDisplayMipiDsi_Flush(LTDriverDisplayMipiDsi *drv, const LTDeviceDisplay_Area *pArea, const void *pPixels, u32 nStrideBytes) {
    u32 nBytesPerPixel = LTDeviceDisplay_BytesPerPixel(drv->info.pixelFormat);
    u32 nRowBytes      = pArea->nWidth * nBytesPerPixel;
    LTDriverDisplayMipiDsi_CopyRows(LTDriverDisplayMipiDsi_PixelAddress(drv, pArea), drv->info.nWidth * nBytesPerPixel,
                                    (const u8 *)pPixels, nStrideBytes ? nStrideBytes : nRowBytes, nRowBytes, pArea->nHeight);
    bool bPublished = LTDriverDisplayMipiDsi_PublishFrameBuffer(drv);
    if (! bPublished) LTLOG_YELLOWALERT("flush.publish", "DSI host did not take the frame buffer in time");
    if (drv->pFlushDoneProc) drv->pFlushDoneProc(bPublished, drv->pFlushDoneClientData);   /* the caller's pixels are no longer needed */
    return true;
}

static void LTDriverDisplayMipiDsi_SetFlushDoneProc(LTDriverDisplayMipiDsi *drv, LTDriverDisplay_FlushDoneProc *pFlushDoneProc, void *pClientData) {
    drv->pFlushDoneClientData = pClientData;
    drv->pFlushDoneProc       = pFlushDoneProc;
}

static bool LTDriverDisplayMipiDsi_SetBacklight(LTDriverDisplayMipiDsi *drv, u32 nPercent) {
    if ((drv->nBrightnessCommand < 0) || ! drv->bPoweredOn) return false;
    u8 nBrightness = (u8)((nPercent * 255 + 50) / 100);
    return drv->dsi->API->DcsWrite(drv->dsi, (u8)drv->nBrightnessCommand, &nBrightness, 1);
}

static bool LTDriverDisplayMipiDsi_ReadBack(LTDriverDisplayMipiDsi *drv, const LTDeviceDisplay_Area *pArea, void *pPixelsOut, u32 nStrideBytes) {
    u32 nBytesPerPixel = LTDeviceDisplay_BytesPerPixel(drv->info.pixelFormat);
    u32 nRowBytes      = pArea->nWidth * nBytesPerPixel;
    LTDriverDisplayMipiDsi_CopyRows((u8 *)pPixelsOut, nStrideBytes ? nStrideBytes : nRowBytes,
                                    LTDriverDisplayMipiDsi_PixelAddress(drv, pArea), drv->info.nWidth * nBytesPerPixel, nRowBytes, pArea->nHeight);
    return true;
}

/*________________________________
  LTDriverDisplay api binding   */
define_LTObjectImplPublic(LTDriverDisplay, LTDriverDisplayMipiDsi,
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
static bool LTDriverDisplayMipiDsi_LibInit(void) {
    s_pDeviceKonfig = lt_createobject(LTDeviceKonfig);
    return s_pDeviceKonfig ? true : false;
}

static void LTDriverDisplayMipiDsi_LibFini(void) {
    lt_destroyobject(s_pDeviceKonfig);
    s_pDeviceKonfig = NULL;
}

/*____________________
  LTLibrary binding */
define_LTObjectLibrary(1, LTDriverDisplayMipiDsi_LibInit, LTDriverDisplayMipiDsi_LibFini);

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  23-Nov-26   dwoodward   created
 */
