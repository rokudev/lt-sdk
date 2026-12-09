/*******************************************************************************
 * lt/source/lt/driver/touch/ft5x06/LTDriverTouchFt5x06.c
 *
 * LT Touch Driver for FocalTech FT5x06 compatible controllers (FT5206, FT5336, FT3168 and the like) on
 * an I2C bus.  It is built on LTDeviceI2C and LTDeviceGpio alone, so it runs on any platform that has them.
 *
 * Touch data is read as one burst from register 0x02: a point count, then 6 bytes per point (event flag
 * and X high, X low, finger id and Y high, Y low, weight, area).  The controller raises its interrupt pin
 * while it has something to report; the driver passes that on as "data ready".
 *
 * Unit config in LTDeviceConfig.json (all numbers are decimal integers):
 *
 *  "config": {
 *      "width": 410, "height": 502, "maxPoints": 2,      -- the panel's raw size and how many fingers it reports
 *      "i2cBus": "sensors", "address": 56,               -- LTDeviceI2C bus name and 7 bit address (0x38)
 *      "reset": { "gpio": 9, "activeLow": 1, "holdMs": 10, "releaseMs": 200 },   -- optional
 *      "int":   { "gpio": 38 },                          -- optional pin that falls when there is data
 *      "pollMs": 0                                       -- optional: report data ready this often instead of (or as well as) on the pin
 *  }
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
#include <lt/device/i2c/LTDeviceI2C.h>
#include <lt/driver/touch/LTDriverTouch.h>

/*______________________________
  LTDriverTouchFt5x06 #defines */
DEFINE_LTLOG_SECTION("lt.drv.touch.ft5x06");

enum {
    kRegMode            = 0x00,     /* 0 = normal operation */
    kRegTouchStatus     = 0x02,     /* low nibble: number of points; points follow, 6 bytes each */
    kRegVendorId        = 0xA8,
    kBytesPerPoint      = 6,
    kMaxI2CBytes        = 30,       /* the most a bus driver is asked to move at once */
    kEventPutUp         = 1,        /* point event flag: 0 down, 1 up, 2 contact, 3 none */
    kTransferAttempts   = 3,        /* a controller that has been idle can NACK its first access */
    kRetryDelayMs       = 5,
    kPollStackBytes     = 1536,
};

/*_________________________________________________
  typedef_LTObjectImpl with private data members */
typedef_LTObjectImpl(LTDriverTouch, LTDriverTouchFt5x06) {
    LTDeviceTouch_Info               info;
    LTDeviceI2C                     *i2c;
    LTDeviceUnit                     hI2cUnit;
    LTDeviceGpio                    *gpio;              /* only when a reset or interrupt pin is configured */
    u32                              nConfigSection;
    u32                              nPollMs;
    u8                               nAddress;
    s32                              nIntGpio;          /* -1 when there is no interrupt pin */
    LTOThread                       *pPollThread;
    LTDriverTouch_DataReadyProc     *pDataReadyProc;
    void                            *pDataReadyClientData;
    bool                             bPoweredOn;
} LTOBJECT_API;

/*_______________
  library state */
static LTDeviceKonfig *s_pDeviceKonfig = NULL;

/*________________________________
  LTDriverTouchFt5x06 helpers   */

static void LTDriverTouchFt5x06_SleepMs(u32 nMilliseconds) {
    if (nMilliseconds) LT_GetCore()->GetCurrentThreadObject()->API->Sleep(LTTime_Milliseconds(nMilliseconds));
}

static s64 LTDriverTouchFt5x06_ReadInt(u32 nSection, const char *pKey, s64 nDefault) {
    if (kLTResourceValueType_Integer != s_pDeviceKonfig->API->ReadValueType(s_pDeviceKonfig, nSection, pKey)) return nDefault;
    return s_pDeviceKonfig->API->ReadInteger(s_pDeviceKonfig, nSection, pKey);
}

/* reads n registers starting at nRegister, in chunks the bus driver accepts, retrying a controller that is waking up */
static bool LTDriverTouchFt5x06_ReadRegisters(LTDriverTouchFt5x06 *drv, u8 nRegister, u8 *pData, u32 nBytes) {
    while (nBytes) {
        u32 nChunk = LT_MIN(nBytes, (u32)kMaxI2CBytes);
        bool bOK = false;
        for (u32 nTry = 0; ! bOK && (nTry < kTransferAttempts); nTry++) {
            if (nTry) LTDriverTouchFt5x06_SleepMs(kRetryDelayMs);
            bOK = drv->i2c->I2CMasterTransfer(drv->hI2cUnit, drv->nAddress, pData, nChunk, &nRegister, 1, true, true, NULL, NULL);
        }
        if (! bOK) return false;
        nRegister = (u8)(nRegister + nChunk);
        pData += nChunk;
        nBytes -= nChunk;
    }
    return true;
}

static bool LTDriverTouchFt5x06_WriteRegister(LTDriverTouchFt5x06 *drv, u8 nRegister, u8 nValue) {
    u8 data[2] = { nRegister, nValue };
    for (u32 nTry = 0; nTry < kTransferAttempts; nTry++) {
        if (nTry) LTDriverTouchFt5x06_SleepMs(kRetryDelayMs);
        if (drv->i2c->I2CMasterTransfer(drv->hI2cUnit, drv->nAddress, NULL, 0, data, sizeof(data), true, true, NULL, NULL)) return true;
    }
    return false;
}

static bool LTDriverTouchFt5x06_EnsureGpio(LTDriverTouchFt5x06 *drv) {
    if (drv->gpio) return true;
    if (NULL == (drv->gpio = lt_createdeviceobject(LTDeviceGpio))) LTLOG_REDALERT("gpio.create", "Failed to create LTDeviceGpio");
    return drv->gpio != NULL;
}

/* pulses the reset line if the unit config names one */
static bool LTDriverTouchFt5x06_ResetController(LTDriverTouchFt5x06 *drv) {
    u32 nReset = s_pDeviceKonfig->API->GetObjectSection(s_pDeviceKonfig, drv->nConfigSection, "reset");
    if (! nReset) return true;
    s64 nGpio = LTDriverTouchFt5x06_ReadInt(nReset, "gpio", -1);
    if ((nGpio < 0) || ! LTDriverTouchFt5x06_EnsureGpio(drv)) { LTLOG_REDALERT("reset.config", "reset has no usable gpio"); return false; }
    bool bActiveLow = LTDriverTouchFt5x06_ReadInt(nReset, "activeLow", 1) ? true : false;
    LTDeviceGpio *gpio = drv->gpio;
    if (! gpio->API->SetGpioModeFromIndex(gpio, (u16)nGpio, kLTDeviceGpio_ModeType_Output) || ! gpio->API->SetOutputValue(gpio, (u16)nGpio, bActiveLow)) {
        LTLOG_REDALERT("reset.gpio.fail", "gpio %ld", (long)nGpio);
        return false;
    }
    LTDriverTouchFt5x06_SleepMs(1);
    gpio->API->SetOutputValue(gpio, (u16)nGpio, ! bActiveLow);                    /* assert reset */
    LTDriverTouchFt5x06_SleepMs((u32)LTDriverTouchFt5x06_ReadInt(nReset, "holdMs", 10));
    gpio->API->SetOutputValue(gpio, (u16)nGpio, bActiveLow);                      /* release reset */
    LTDriverTouchFt5x06_SleepMs((u32)LTDriverTouchFt5x06_ReadInt(nReset, "releaseMs", 200));
    return true;
}

/* the interrupt pin fell: the controller has data (may run in interrupt context) */
static void LTDriverTouchFt5x06_IntIsr(void *pClientData) LT_ISR_SAFE {
    LTDriverTouchFt5x06 *drv = (LTDriverTouchFt5x06 *)pClientData;
    if (drv->pDataReadyProc) drv->pDataReadyProc(drv->pDataReadyClientData);
}

static void LTDriverTouchFt5x06_PollProc(void *pClientData) {
    LTDriverTouchFt5x06_IntIsr(pClientData);
}

static bool LTDriverTouchFt5x06_PollThreadInitProc(void) { return true; }

/*____________________________________
  LTDriverTouchFt5x06 constructors   */

static void LTDriverTouchFt5x06_DestructObject(LTDriverTouchFt5x06 *drv) {
    if (drv->bPoweredOn && (drv->nIntGpio >= 0) && drv->gpio) drv->gpio->API->SetISR(drv->gpio, (u16)drv->nIntGpio, NULL, kLTDeviceGPIO_TriggerType_FallingEdge, NULL);
    if (drv->pPollThread) {
        drv->pPollThread->API->Terminate(drv->pPollThread);
        drv->pPollThread->API->WaitUntilFinished(drv->pPollThread, LTTime_Infinite());
        lt_destroyobject(drv->pPollThread);
    }
    if (drv->hI2cUnit) LT_GetCore()->DestroyHandle(drv->hI2cUnit);
    if (drv->i2c) lt_closelibrary(drv->i2c);
    lt_destroyobject(drv->gpio);
}

static bool LTDriverTouchFt5x06_ConstructObject(LTDriverTouchFt5x06 *drv) {
    if (! s_pDeviceKonfig) return false;
    drv->nIntGpio = -1;
    drv->nConfigSection = s_pDeviceKonfig->API->GetDeviceUnitConfigSectionForDeviceOrDriverObject(s_pDeviceKonfig, (LTObject *)drv);
    do {
        if (! drv->nConfigSection) { LTLOG_REDALERT("construct.fail.config", "No unit config section"); break; }
        u32 nSection = drv->nConfigSection;
        s64 nWidth = LTDriverTouchFt5x06_ReadInt(nSection, "width", 0), nHeight = LTDriverTouchFt5x06_ReadInt(nSection, "height", 0);
        s64 nPoints = LTDriverTouchFt5x06_ReadInt(nSection, "maxPoints", 1);
        if ((nWidth <= 0) || (nWidth > 4095) || (nHeight <= 0) || (nHeight > 4095) || (nPoints < 1) || (nPoints > kLTDeviceTouch_MaxPoints)) {
            LTLOG_REDALERT("config.size", "width=%ld height=%ld maxPoints=%ld", (long)nWidth, (long)nHeight, (long)nPoints);
            break;
        }
        drv->info = (LTDeviceTouch_Info){ (u32)nWidth, (u32)nHeight, (u32)nPoints };
        drv->nAddress = (u8)LTDriverTouchFt5x06_ReadInt(nSection, "address", 0x38);
        drv->nPollMs  = (u32)LTDriverTouchFt5x06_ReadInt(nSection, "pollMs", 0);
        u32 nInt = s_pDeviceKonfig->API->GetObjectSection(s_pDeviceKonfig, nSection, "int");
        if (nInt) drv->nIntGpio = (s32)LTDriverTouchFt5x06_ReadInt(nInt, "gpio", -1);

        const char *pBus = s_pDeviceKonfig->API->ReadString(s_pDeviceKonfig, nSection, "i2cBus");
        if (! pBus) { LTLOG_REDALERT("construct.fail.bus", "config has no i2cBus"); break; }
        if (NULL == (drv->i2c = lt_openlibrary(LTDeviceI2C))) { LTLOG_REDALERT("construct.fail.i2c", "Failed to open LTDeviceI2C"); break; }
        u32 nBus = drv->i2c->GetBusIndexFromName(pBus);
        if ((LT_U32_MAX == nBus) || (0 == (drv->hI2cUnit = drv->i2c->CreateDeviceUnitHandle(nBus)))) {
            LTLOG_REDALERT("construct.fail.bus", "I2C bus '%s' not available", pBus);
            break;
        }
        if (drv->nPollMs) {
            if (NULL == (drv->pPollThread = lt_createobject(LTOThread))) break;
            drv->pPollThread->API->SetStackSize(drv->pPollThread, kPollStackBytes);
            if (! drv->pPollThread->API->StartSynchronous(drv->pPollThread, "TouchPoll", &LTDriverTouchFt5x06_PollThreadInitProc, NULL)) break;
        }
        return true;
    } while (false);
    LTDriverTouchFt5x06_DestructObject(drv);
    return false;
}

/*____________________________________
  LTDriverTouchFt5x06 API functions  */

static bool LTDriverTouchFt5x06_GetInfo(LTDriverTouchFt5x06 *drv, LTDeviceTouch_Info *pInfoOut) {
    *pInfoOut = drv->info;
    return true;
}

static void LTDriverTouchFt5x06_PowerOff(LTDriverTouchFt5x06 *drv) {
    if (! drv->bPoweredOn) return;
    drv->bPoweredOn = false;
    if ((drv->nIntGpio >= 0) && drv->gpio) drv->gpio->API->SetISR(drv->gpio, (u16)drv->nIntGpio, NULL, kLTDeviceGPIO_TriggerType_FallingEdge, NULL);
    if (drv->pPollThread) drv->pPollThread->API->KillTimer(drv->pPollThread, &LTDriverTouchFt5x06_PollProc, drv);
}

static bool LTDriverTouchFt5x06_PowerOn(LTDriverTouchFt5x06 *drv) {
    if (drv->bPoweredOn) return true;
    u8 vendor = 0;
    if (! LTDriverTouchFt5x06_ResetController(drv)
        || ! LTDriverTouchFt5x06_ReadRegisters(drv, kRegVendorId, &vendor, 1)
        || ! LTDriverTouchFt5x06_WriteRegister(drv, kRegMode, 0)) {
        LTLOG_REDALERT("poweron.fail", "Touch controller at 0x%02lx did not answer", LT_Pu32(drv->nAddress));
        return false;
    }
    LTLOG("poweron", "controller at 0x%02lx, vendor id 0x%02lx", LT_Pu32(drv->nAddress), LT_Pu32(vendor));
    if (drv->nIntGpio >= 0) {
        if (! LTDriverTouchFt5x06_EnsureGpio(drv)
            || ! drv->gpio->API->SetGpioModeFromIndex(drv->gpio, (u16)drv->nIntGpio, kLTDeviceGpio_ModeType_Input)
            || ! drv->gpio->API->SetISR(drv->gpio, (u16)drv->nIntGpio, &LTDriverTouchFt5x06_IntIsr, kLTDeviceGPIO_TriggerType_FallingEdge, drv)) {
            LTLOG_REDALERT("poweron.int", "Failed to arm the interrupt on gpio %ld", (long)drv->nIntGpio);
            return false;
        }
    }
    if (drv->pPollThread) drv->pPollThread->API->SetTimer(drv->pPollThread, LTTime_Milliseconds(drv->nPollMs), &LTDriverTouchFt5x06_PollProc, NULL, drv);
    drv->bPoweredOn = true;
    return true;
}

static bool LTDriverTouchFt5x06_Read(LTDriverTouchFt5x06 *drv, LTDeviceTouch_Sample *pSampleOut) {
    u8 raw[1 + kBytesPerPoint * kLTDeviceTouch_MaxPoints];
    u32 nBytes = 1 + kBytesPerPoint * drv->info.nMaxPoints;
    pSampleOut->nPoints = 0;
    if (! LTDriverTouchFt5x06_ReadRegisters(drv, kRegTouchStatus, raw, nBytes)) return false;
    u32 nTouches = LT_MIN((u32)(raw[0] & 0x0F), drv->info.nMaxPoints);
    for (u32 i = 0; i < nTouches; i++) {
        const u8 *p = &raw[1 + kBytesPerPoint * i];
        if (kEventPutUp == (p[0] >> 6)) continue;                       /* this finger has just lifted */
        pSampleOut->points[pSampleOut->nPoints++] = (LTDeviceTouch_Point){
            .nId = (u32)(p[2] >> 4), .nX = (s32)(((p[0] & 0x0F) << 8) | p[1]), .nY = (s32)(((p[2] & 0x0F) << 8) | p[3]) };
    }
    return true;
}

static void LTDriverTouchFt5x06_SetDataReadyProc(LTDriverTouchFt5x06 *drv, LTDriverTouch_DataReadyProc *pDataReadyProc, void *pClientData) {
    drv->pDataReadyClientData = pClientData;
    drv->pDataReadyProc = pDataReadyProc;
}

/*____________________________________
  LTDriverTouch api binding          */
define_LTObjectImplPublic(LTDriverTouch, LTDriverTouchFt5x06,
    GetInfo,
    PowerOn,
    PowerOff,
    Read,
    SetDataReadyProc
);

/*_____________________
  library lifecycle  */
static bool LTDriverTouchFt5x06_LibInit(void) {
    s_pDeviceKonfig = lt_createobject(LTDeviceKonfig);
    return s_pDeviceKonfig ? true : false;
}

static void LTDriverTouchFt5x06_LibFini(void) {
    lt_destroyobject(s_pDeviceKonfig);
    s_pDeviceKonfig = NULL;
}

/*____________________
  LTLibrary binding */
define_LTObjectLibrary(1, LTDriverTouchFt5x06_LibInit, LTDriverTouchFt5x06_LibFini);

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  08-Dec-26   dwoodward   created
 */
