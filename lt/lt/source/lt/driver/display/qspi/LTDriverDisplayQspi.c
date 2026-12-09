/*******************************************************************************
 * lt/source/lt/driver/display/qspi/LTDriverDisplayQspi.c
 *
 * LT Display Driver for command mode panels on a quad SPI link (CO5300, SH8601 and
 * the like).  It is built on LTDeviceSPI alone, so it runs on any platform that has
 * an SPI driver supporting SPIMasterTransaction with four data lines.
 *
 * Every access is one chip-select cycle of an 8 bit opcode, a 24 bit address that
 * carries the DCS command (00 CC 00), and data.  Registers go out with the write
 * opcode on one data line; pixels go out with the pixel opcode on four.  Flush sets
 * the window, then streams the rectangle through two bounce buffers - byte swapped
 * to the panel's order - so one chunk is being sent while the next is prepared.  It
 * returns when the last chunk has gone, and the panel's own memory holds the image
 * after that, so there is no frame buffer here and ReadBack is not supported.
 *
 * Unit config in LTDeviceConfig.json (all numbers are decimal integers):
 *
 *  "config": {
 *      "width": 410, "height": 502, "format": "RGB565",
 *      "spiBus": "lcd",                    -- LTDeviceSPI bus name
 *      "frequency": 40000000,              -- optional SPI clock in Hz (default 40 MHz)
 *      "colOffset": 22, "rowOffset": 0,    -- optional panel memory offset of pixel (0,0)
 *      "alignX": 2, "alignY": 2,           -- optional flush window alignment (default 1)
 *      "writeOpcode": 2, "pixelOpcode": 50,-- optional (defaults 0x02 and 0x32)
 *      "swapBytes": 1,                     -- optional, send each pixel high byte first (default 1)
 *      "bounceBytes": 8192, "bounceRegion": "internal",   -- optional bounce buffer size and memory region
 *      "clearOnPowerOn": 1,                -- optional, blank the panel memory after init (default 1)
 *      "reset": { "gpio": 8, "activeLow": 1, "holdMs": 10, "releaseMs": 120 },    -- optional
 *      "brightnessCommand": 81,            -- optional DCS command that takes 0..255 brightness
 *      "init": [ { "cmd": 17, "delayMs": 120 }, { "cmd": 83, "params": "20" }, { "cmd": 41 } ],
 *      "exit": [ { "cmd": 40 }, { "cmd": 16, "delayMs": 120 } ]       -- optional, sent at power off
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
#include <lt/core/LTCountingSemaphore.h>
#include <lt/core/LTStdlib.h>
#include <lt/device/config/LTDeviceKonfig.h>
#include <lt/device/gpio/LTDeviceGpio.h>
#include <lt/device/spi/LTDeviceSPI.h>
#include <lt/driver/display/LTDriverDisplay.h>

/*_____________________________
  LTDriverDisplayQspi #defines */
DEFINE_LTLOG_SECTION("lt.drv.dispqspi");

enum {
    kDefaultFrequencyHz  = 40000000,
    kDefaultBounceBytes  = 8192,
    kDefaultWriteOpcode  = 0x02,
    kDefaultPixelOpcode  = 0x32,
    kTransferTimeoutMs   = 1000,
    kDcsCASET            = 0x2A,
    kDcsPASET            = 0x2B,
    kDcsRAMWR            = 0x2C,
    kDcsRAMWRC           = 0x3C,    /* continues a pixel write started with RAMWR */
};

/*_________________________________________________
  typedef_LTObjectImpl with private data members */
typedef_LTObjectImpl(LTDriverDisplay, LTDriverDisplayQspi) {
    LTDeviceDisplay_Info             info;
    LTDeviceSPI                     *spi;
    LTDeviceUnit                     hSpiUnit;
    LTDeviceGpio                    *gpio;              /* only when a reset pin is configured */
    LTCountingSemaphore             *pTransferDone;     /* given by the SPI completion callback */
    LTAtomic                         transferStatus;    /* LTSPI_TransferStatus of the last callback */
    bool                             bTransferInFlight;
    u8                              *pBounce[2];
    u32                              nBounceBytes;
    u32                              nConfigSection;
    u32                              nFrequencyHz;
    u32                              nColOffset;
    u32                              nRowOffset;
    u8                               nWriteOpcode;
    u8                               nPixelOpcode;
    s32                              nBrightnessCommand;/* -1 when the panel has no brightness command */
    bool                             bSwapBytes;
    bool                             bClearOnPowerOn;
    LTDriverDisplay_FlushDoneProc   *pFlushDoneProc;
    void                            *pFlushDoneClientData;
    bool                             bPoweredOn;
} LTOBJECT_API;

/*_______________
  library state */
static LTDeviceKonfig *s_pDeviceKonfig = NULL;

/*______________________________
  LTDriverDisplayQspi helpers  */

static void LTDriverDisplayQspi_SleepMs(u32 nMilliseconds) {
    if (nMilliseconds) LT_GetCore()->GetCurrentThreadObject()->API->Sleep(LTTime_Milliseconds(nMilliseconds));
}

/* reads an optional integer; nDefault when the key is absent or not an integer */
static s64 LTDriverDisplayQspi_ReadInt(u32 nSection, const char *pKey, s64 nDefault) {
    if (kLTResourceValueType_Integer != s_pDeviceKonfig->API->ReadValueType(s_pDeviceKonfig, nSection, pKey)) return nDefault;
    return s_pDeviceKonfig->API->ReadInteger(s_pDeviceKonfig, nSection, pKey);
}

static bool LTDriverDisplayQspi_HexNibble(char c, u8 *pOut) {
    if ((c >= '0') && (c <= '9')) { *pOut = (u8)(c - '0');      return true; }
    if ((c >= 'a') && (c <= 'f')) { *pOut = (u8)(c - 'a' + 10); return true; }
    if ((c >= 'A') && (c <= 'F')) { *pOut = (u8)(c - 'A' + 10); return true; }
    return false;
}

/* parses "2f 00 1F" (spaces, commas and 0x prefixes are ignored) into pOut; returns the byte count or -1 if malformed */
static s32 LTDriverDisplayQspi_ParseHex(const char *pText, u8 *pOut, u32 nMax) {
    u32 nBytes = 0;
    u8 hi, lo;
    while (*pText) {
        if ((' ' == *pText) || (',' == *pText)) { pText++; continue; }
        if (('0' == pText[0]) && (('x' == pText[1]) || ('X' == pText[1]))) { pText += 2; continue; }
        if (! LTDriverDisplayQspi_HexNibble(pText[0], &hi) || ! LTDriverDisplayQspi_HexNibble(pText[1], &lo)) return -1;
        if (nBytes >= nMax) return -1;
        pOut[nBytes++] = (u8)((hi << 4) | lo);
        pText += 2;
    }
    return (s32)nBytes;
}

/* SPI completion callback; may run in interrupt context */
static void LTDriverDisplayQspi_TransferDoneProc(LTDeviceUnit unit, LTSPI_TransferStatus status, void *pClientData) {
    LT_UNUSED(unit);
    LTDriverDisplayQspi *drv = (LTDriverDisplayQspi *)pClientData;
    if ((kLTSPI_TransferStatus_Completed != status) && (kLTSPI_TransferStatus_Error != status)) return;
    LTAtomic_Store(&drv->transferStatus, (u32)status);
    drv->pTransferDone->API->Signal(drv->pTransferDone);
}

/* waits for the transfer started by StartTransaction; true if it completed without error */
static bool LTDriverDisplayQspi_WaitTransfer(LTDriverDisplayQspi *drv) {
    if (! drv->bTransferInFlight) return true;
    drv->bTransferInFlight = false;
    if (! drv->pTransferDone->API->Wait(drv->pTransferDone, LTTime_Milliseconds(kTransferTimeoutMs))) {
        LTLOG_REDALERT("transfer.timeout", NULL);
        return false;
    }
    return kLTSPI_TransferStatus_Completed == (LTSPI_TransferStatus)LTAtomic_Load(&drv->transferStatus);
}

/* starts a transaction without waiting; the previous one must have been waited for */
static bool LTDriverDisplayQspi_StartTransaction(LTDriverDisplayQspi *drv, u8 nOpcode, u8 nDcsCommand, u8 nDataLines, const u8 *pData, u32 nBytes) {
    LTDeviceSPI_Transaction t = {
        .nCmdBits = 8,  .nCmd  = nOpcode,
        .nAddrBits = 24, .nAddr = (u32)nDcsCommand << 8,
        .nDataLines = nDataLines, .pTx = pData, .nDataBytes = nBytes,
    };
    if (! drv->spi->SPIMasterTransaction(drv->hSpiUnit, &t, &LTDriverDisplayQspi_TransferDoneProc, drv)) return false;
    drv->bTransferInFlight = true;
    return true;
}

/* writes a DCS register and returns when it has gone */
static bool LTDriverDisplayQspi_WriteRegister(LTDriverDisplayQspi *drv, u8 nDcsCommand, const u8 *pParams, u32 nParams) {
    return LTDriverDisplayQspi_StartTransaction(drv, drv->nWriteOpcode, nDcsCommand, 1, pParams, nParams) && LTDriverDisplayQspi_WaitTransfer(drv);
}

/* sends one command list from the unit config; an absent list is an empty list */
static bool LTDriverDisplayQspi_RunCommands(LTDriverDisplayQspi *drv, const char *pArrayKey) {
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
                || (pParams && (0 > (nParams = LTDriverDisplayQspi_ParseHex(pParams, pBytes, nMaxParams))))) {
                LTLOG_REDALERT("cmds.badcmd", "%s[%lu] has a bad cmd or params", pArrayKey, LT_Pu32(i));
                lt_free(pBytes);
                return false;
            }
            bool bOK = LTDriverDisplayQspi_WriteRegister(drv, (u8)nCommand, pBytes, (u32)nParams);
            lt_free(pBytes);
            if (! bOK) {
                LTLOG_REDALERT("cmds.write.fail", "%s[%lu] command 0x%02lx failed", pArrayKey, LT_Pu32(i), LT_Pu32((u32)nCommand));
                return false;
            }
        }
        LTDriverDisplayQspi_SleepMs((u32)LTDriverDisplayQspi_ReadInt(nEntry, "delayMs", 0));
    }
    return true;
}

/* pulses the reset line if the unit config names one */
static bool LTDriverDisplayQspi_ResetPanel(LTDriverDisplayQspi *drv) {
    u32 nReset = s_pDeviceKonfig->API->GetObjectSection(s_pDeviceKonfig, drv->nConfigSection, "reset");
    if (! nReset) return true;
    s64 nGpio = LTDriverDisplayQspi_ReadInt(nReset, "gpio", -1);
    if (nGpio < 0) {
        LTLOG_REDALERT("reset.nogpio", "reset has no gpio");
        return false;
    }
    bool bActiveLow = LTDriverDisplayQspi_ReadInt(nReset, "activeLow", 1) ? true : false;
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
    LTDriverDisplayQspi_SleepMs(1);
    gpio->API->SetOutputValue(gpio, (u16)nGpio, ! bActiveLow);                    /* assert reset */
    LTDriverDisplayQspi_SleepMs((u32)LTDriverDisplayQspi_ReadInt(nReset, "holdMs", 10));
    gpio->API->SetOutputValue(gpio, (u16)nGpio, bActiveLow);                      /* release reset */
    LTDriverDisplayQspi_SleepMs((u32)LTDriverDisplayQspi_ReadInt(nReset, "releaseMs", 120));
    return true;
}

/* points the panel's memory window at pArea and starts nothing; the pixel stream follows */
static bool LTDriverDisplayQspi_SetWindow(LTDriverDisplayQspi *drv, const LTDeviceDisplay_Area *pArea) {
    u32 nX0 = pArea->nX + drv->nColOffset, nX1 = nX0 + pArea->nWidth  - 1;
    u32 nY0 = pArea->nY + drv->nRowOffset, nY1 = nY0 + pArea->nHeight - 1;
    u8 column[4] = { (u8)(nX0 >> 8), (u8)nX0, (u8)(nX1 >> 8), (u8)nX1 };
    u8 row[4]    = { (u8)(nY0 >> 8), (u8)nY0, (u8)(nY1 >> 8), (u8)nY1 };
    return LTDriverDisplayQspi_WriteRegister(drv, kDcsCASET, column, sizeof(column))
        && LTDriverDisplayQspi_WriteRegister(drv, kDcsPASET, row, sizeof(row));
}

/* Streams nHeight rows of the window just set.  pSource is NULL to send black.  Rows are cut into bounce
   buffer sized chunks; one chunk is on the wire while the next is prepared. */
static bool LTDriverDisplayQspi_StreamRows(LTDriverDisplayQspi *drv, const u8 *pSource, u32 nSourceStride, u32 nRowBytes, u32 nHeight) {
    u32 nRowsPerChunk = drv->nBounceBytes / nRowBytes;
    bool bFirst = true, bOK = true;
    for (u32 nRow = 0, nBuffer = 0; bOK && (nRow < nHeight); nBuffer ^= 1) {
        u32 nRows  = LT_MIN(nRowsPerChunk, nHeight - nRow);
        u8 *pChunk = drv->pBounce[nBuffer];
        for (u32 r = 0; r < nRows; r++) {
            if (pSource) lt_memcpy(pChunk + r * nRowBytes, pSource + (nRow + r) * nSourceStride, nRowBytes);
            else         lt_memset(pChunk + r * nRowBytes, 0, nRowBytes);
        }
        if (pSource && drv->bSwapBytes) {
            u16 *pWords = (u16 *)pChunk;
            for (u32 w = 0, nWords = nRows * nRowBytes / 2; w < nWords; w++) pWords[w] = (u16)((pWords[w] << 8) | (pWords[w] >> 8));
        }
        bOK = LTDriverDisplayQspi_WaitTransfer(drv)        /* the previous chunk, which was using the other buffer */
           && LTDriverDisplayQspi_StartTransaction(drv, drv->nPixelOpcode, bFirst ? kDcsRAMWR : kDcsRAMWRC, 4, pChunk, nRows * nRowBytes);
        bFirst = false;
        nRow += nRows;
    }
    return LTDriverDisplayQspi_WaitTransfer(drv) && bOK;
}

/* reads the panel description from the unit config */
static bool LTDriverDisplayQspi_ReadConfig(LTDriverDisplayQspi *drv) {
    u32 nSection = drv->nConfigSection;
    s64 nWidth  = LTDriverDisplayQspi_ReadInt(nSection, "width", 0);
    s64 nHeight = LTDriverDisplayQspi_ReadInt(nSection, "height", 0);
    const char *pFormat = s_pDeviceKonfig->API->ReadString(s_pDeviceKonfig, nSection, "format");
    if ((nWidth <= 0) || (nWidth > 4096) || (nHeight <= 0) || (nHeight > 4096)) {
        LTLOG_REDALERT("config.size", "width=%ld height=%ld", (long)nWidth, (long)nHeight);
        return false;
    }
    if (! pFormat || (0 != lt_strcmp(pFormat, "RGB565"))) {
        LTLOG_REDALERT("config.format", "Only RGB565 is supported");
        return false;
    }
    drv->info.nWidth       = (u32)nWidth;
    drv->info.nHeight      = (u32)nHeight;
    drv->info.pixelFormat  = kLTDeviceDisplay_PixelFormat_RGB565;
    drv->info.nFlushAlignX = (u32)LTDriverDisplayQspi_ReadInt(nSection, "alignX", 1);
    drv->info.nFlushAlignY = (u32)LTDriverDisplayQspi_ReadInt(nSection, "alignY", 1);
    if (! drv->info.nFlushAlignX || ! drv->info.nFlushAlignY) {
        LTLOG_REDALERT("config.align", "alignX and alignY must be at least 1");
        return false;
    }
    drv->nFrequencyHz       = (u32)LTDriverDisplayQspi_ReadInt(nSection, "frequency", kDefaultFrequencyHz);
    drv->nColOffset         = (u32)LTDriverDisplayQspi_ReadInt(nSection, "colOffset", 0);
    drv->nRowOffset         = (u32)LTDriverDisplayQspi_ReadInt(nSection, "rowOffset", 0);
    drv->nWriteOpcode       = (u8)LTDriverDisplayQspi_ReadInt(nSection, "writeOpcode", kDefaultWriteOpcode);
    drv->nPixelOpcode       = (u8)LTDriverDisplayQspi_ReadInt(nSection, "pixelOpcode", kDefaultPixelOpcode);
    drv->bSwapBytes         = LTDriverDisplayQspi_ReadInt(nSection, "swapBytes", 1) ? true : false;
    drv->bClearOnPowerOn    = LTDriverDisplayQspi_ReadInt(nSection, "clearOnPowerOn", 1) ? true : false;
    drv->nBrightnessCommand = (s32)LTDriverDisplayQspi_ReadInt(nSection, "brightnessCommand", -1);
    if ((drv->nBrightnessCommand < -1) || (drv->nBrightnessCommand > 255)) {
        LTLOG_REDALERT("config.brightness", "brightnessCommand out of range");
        return false;
    }
    s64 nBounce = LTDriverDisplayQspi_ReadInt(nSection, "bounceBytes", kDefaultBounceBytes);
    u32 nRowBytes = drv->info.nWidth * LTDeviceDisplay_BytesPerPixel(drv->info.pixelFormat);
    if ((nBounce < (s64)nRowBytes) || (nBounce > 65536)) {
        LTLOG_REDALERT("config.bounce", "bounceBytes must be %lu to 65536", LT_Pu32(nRowBytes));
        return false;
    }
    drv->nBounceBytes = (u32)nBounce & ~(u32)3;
    return true;
}

/*______________________________
  LTDriverDisplayQspi constructors */

static void LTDriverDisplayQspi_DestructObject(LTDriverDisplayQspi *drv) {
    if (drv->bPoweredOn) {
        LTDriverDisplayQspi_RunCommands(drv, "exit");
        drv->bPoweredOn = false;
    }
    LTDriverDisplayQspi_WaitTransfer(drv);
    if (drv->hSpiUnit) LT_GetCore()->DestroyHandle(drv->hSpiUnit);
    if (drv->spi) lt_closelibrary(drv->spi);
    lt_destroyobject(drv->pTransferDone);
    lt_destroyobject(drv->gpio);
    for (u32 i = 0; i < 2; i++) lt_free(drv->pBounce[i]);
}

static bool LTDriverDisplayQspi_ConstructObject(LTDriverDisplayQspi *drv) {
    if (! s_pDeviceKonfig) return false;
    drv->nConfigSection = s_pDeviceKonfig->API->GetDeviceUnitConfigSectionForDeviceOrDriverObject(s_pDeviceKonfig, (LTObject *)drv);
    if (! drv->nConfigSection) {
        LTLOG_REDALERT("construct.fail.config", "No unit config section");
        return false;
    }
    do {
        if (! LTDriverDisplayQspi_ReadConfig(drv)) break;
        const char *pBus = s_pDeviceKonfig->API->ReadString(s_pDeviceKonfig, drv->nConfigSection, "spiBus");
        if (! pBus) { LTLOG_REDALERT("construct.fail.bus", "config has no spiBus"); break; }

        const char *pRegionName = s_pDeviceKonfig->API->ReadString(s_pDeviceKonfig, drv->nConfigSection, "bounceRegion");
        for (u32 i = 0; i < 2; i++) {
            drv->pBounce[i] = pRegionName ? (u8 *)lt_malloc_from_region(LT_GetCore()->GetNamedMemoryRegion(pRegionName), drv->nBounceBytes)
                                          : (u8 *)lt_malloc(drv->nBounceBytes);
            if (! drv->pBounce[i]) { LTLOG_REDALERT("construct.fail.alloc", "bounce buffer of %lu bytes", LT_Pu32(drv->nBounceBytes)); break; }
        }
        if (! drv->pBounce[0] || ! drv->pBounce[1]) break;

        if (NULL == (drv->pTransferDone = lt_createobject(LTCountingSemaphore))) break;
        drv->pTransferDone->API->Init(drv->pTransferDone, 1, 0);

        if (NULL == (drv->spi = lt_openlibrary(LTDeviceSPI))) { LTLOG_REDALERT("construct.fail.spi", "Failed to open LTDeviceSPI"); break; }
        u32 nBus = drv->spi->GetBusIndexFromName(pBus);
        if ((LT_U32_MAX == nBus) || (0 == (drv->hSpiUnit = drv->spi->CreateDeviceUnitHandle(nBus)))) {
            LTLOG_REDALERT("construct.fail.bus", "SPI bus '%s' not available", pBus);
            break;
        }
        LTDeviceSPI_Capabilities caps;
        if (! drv->spi->GetDeviceCapabilities(drv->hSpiUnit, &caps)
            || ! (caps.Caps_mask & kLTDeviceSPI_Capability_Transaction) || ! (caps.Caps_mask & kLTDeviceSPI_Capability_Quad)) {
            LTLOG_REDALERT("construct.fail.caps", "SPI bus '%s' cannot do quad transactions", pBus);
            break;
        }
        LTDeviceSPI_Configuration spiConfig = { .Frequency = drv->nFrequencyHz, .Bits = 8, .Mode = kLTDeviceSPI_Mode_0, .Master = true, .Dma = true, .Async = true };
        if (! drv->spi->SetDeviceConfiguration(drv->hSpiUnit, &spiConfig)) { LTLOG_REDALERT("construct.fail.spiconfig", NULL); break; }
        return true;
    } while (false);
    LTDriverDisplayQspi_DestructObject(drv);
    return false;
}

/*______________________________
  LTDriverDisplayQspi API functions */

static bool LTDriverDisplayQspi_GetInfo(LTDriverDisplayQspi *drv, LTDeviceDisplay_Info *pInfoOut) {
    *pInfoOut = drv->info;
    return true;
}

static void LTDriverDisplayQspi_PowerOff(LTDriverDisplayQspi *drv) {
    if (! drv->bPoweredOn) return;
    LTDriverDisplayQspi_RunCommands(drv, "exit");
    drv->bPoweredOn = false;
}

static bool LTDriverDisplayQspi_PowerOn(LTDriverDisplayQspi *drv) {
    if (drv->bPoweredOn) return true;
    LTDeviceDisplay_Area whole = { 0, 0, drv->info.nWidth, drv->info.nHeight };
    if (! LTDriverDisplayQspi_ResetPanel(drv)
        || ! LTDriverDisplayQspi_RunCommands(drv, "init")
        || (drv->bClearOnPowerOn && (! LTDriverDisplayQspi_SetWindow(drv, &whole)
            || ! LTDriverDisplayQspi_StreamRows(drv, NULL, 0, drv->info.nWidth * LTDeviceDisplay_BytesPerPixel(drv->info.pixelFormat), drv->info.nHeight)))) {
        LTLOG_REDALERT("poweron.fail", "Panel bring-up failed");
        return false;
    }
    drv->bPoweredOn = true;
    return true;
}

static bool LTDriverDisplayQspi_Flush(LTDriverDisplayQspi *drv, const LTDeviceDisplay_Area *pArea, const void *pPixels, u32 nStrideBytes) {
    if ((pArea->nX % drv->info.nFlushAlignX) || (pArea->nY % drv->info.nFlushAlignY)
        || (pArea->nWidth % drv->info.nFlushAlignX) || (pArea->nHeight % drv->info.nFlushAlignY)) {
        LTLOG_YELLOWALERT("flush.align", "area %lu,%lu %lux%lu is not aligned to %lux%lu", LT_Pu32(pArea->nX), LT_Pu32(pArea->nY),
                          LT_Pu32(pArea->nWidth), LT_Pu32(pArea->nHeight), LT_Pu32(drv->info.nFlushAlignX), LT_Pu32(drv->info.nFlushAlignY));
        return false;
    }
    u32 nRowBytes = pArea->nWidth * LTDeviceDisplay_BytesPerPixel(drv->info.pixelFormat);
    bool bOK = LTDriverDisplayQspi_SetWindow(drv, pArea)
            && LTDriverDisplayQspi_StreamRows(drv, (const u8 *)pPixels, nStrideBytes ? nStrideBytes : nRowBytes, nRowBytes, pArea->nHeight);
    if (! bOK) LTLOG_YELLOWALERT("flush.fail", "transfer to the panel failed");
    if (drv->pFlushDoneProc) drv->pFlushDoneProc(bOK, drv->pFlushDoneClientData);   /* the caller's pixels are no longer needed */
    return true;
}

static void LTDriverDisplayQspi_SetFlushDoneProc(LTDriverDisplayQspi *drv, LTDriverDisplay_FlushDoneProc *pFlushDoneProc, void *pClientData) {
    drv->pFlushDoneClientData = pClientData;
    drv->pFlushDoneProc       = pFlushDoneProc;
}

static bool LTDriverDisplayQspi_SetBacklight(LTDriverDisplayQspi *drv, u32 nPercent) {
    if ((drv->nBrightnessCommand < 0) || ! drv->bPoweredOn) return false;
    u8 nBrightness = (u8)((nPercent * 255 + 50) / 100);
    return LTDriverDisplayQspi_WriteRegister(drv, (u8)drv->nBrightnessCommand, &nBrightness, 1);
}

static bool LTDriverDisplayQspi_ReadBack(LTDriverDisplayQspi *drv, const LTDeviceDisplay_Area *pArea, void *pPixelsOut, u32 nStrideBytes) {
    LT_UNUSED(drv); LT_UNUSED(pArea); LT_UNUSED(pPixelsOut); LT_UNUSED(nStrideBytes);
    return false;       /* the panel link is write only */
}

/*________________________________
  LTDriverDisplay api binding   */
define_LTObjectImplPublic(LTDriverDisplay, LTDriverDisplayQspi,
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
static bool LTDriverDisplayQspi_LibInit(void) {
    s_pDeviceKonfig = lt_createobject(LTDeviceKonfig);
    return s_pDeviceKonfig ? true : false;
}

static void LTDriverDisplayQspi_LibFini(void) {
    lt_destroyobject(s_pDeviceKonfig);
    s_pDeviceKonfig = NULL;
}

/*____________________
  LTLibrary binding */
define_LTObjectLibrary(1, LTDriverDisplayQspi_LibInit, LTDriverDisplayQspi_LibFini);

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  02-Dec-26   dwoodward   created
 */
