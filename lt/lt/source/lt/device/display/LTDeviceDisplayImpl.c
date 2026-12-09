/*******************************************************************************
 * lt/source/lt/device/display/LTDeviceDisplayImpl.c
 *
 * LT Device Library for pixel displays.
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
#include <lt/driver/display/LTDriverDisplay.h>

/*__________________________
  LTDeviceDisplay #defines */
DEFINE_LTLOG_SECTION("lt.dev.display");

/*____________________
  LTLibrary binding */
define_LTObjectLibrary(1, NULL, NULL);

/*_____________________________
  LTDeviceDisplayImpl constants */
static const LTArgsDescriptor s_flushDoneArgs = { 1, { kLTArgType_u32 } };

/*_________________________________________________
  typedef_LTObjectImpl with private data members */
typedef_LTObjectImpl(LTDeviceDisplay, LTDeviceDisplayImpl) {
    LTDriverDisplay        *driver;
    ILTEvent               *iEvent;
    LTEvent                 hEvent;
    LTDeviceDisplay_Info    info;
    LTAtomic                flushPending;     /* 1 from the moment a flush is accepted until the driver reports it done */
    LTAtomic                flushSuccess;     /* result of the flush just completed, for the notification */
    bool                    bPoweredOn;
} LTOBJECT_API;

/*_____________________________________
  LTDeviceDisplayImpl private functions */

static void LTDeviceDisplayImpl_FlushDoneDispatchProc(LTEvent hEvent, void *proc, LTArgs *args, void *pClientData) {
    LT_UNUSED(hEvent);
    ((LTDeviceDisplay_FlushDoneProc *)proc)(LTArgs_u32At(0, args) ? true : false, pClientData);
}

static void LTDeviceDisplayImpl_StaticNotifyFlushDoneProc(void *pClientData) LT_ISR_SAFE {
    LTDeviceDisplayImpl *display = (LTDeviceDisplayImpl *)pClientData;
    display->iEvent->NotifyEvent(display->hEvent, LTAtomic_Load(&display->flushSuccess));
}

static void LTDeviceDisplayImpl_StaticFlushDoneProc(bool bSuccess, void *pClientData) LT_ISR_SAFE {
    /* this procedure may run in ISR context, or inside the driver's Flush */
    LTDeviceDisplayImpl *display = (LTDeviceDisplayImpl *)pClientData;
    LTAtomic_Store(&display->flushSuccess, bSuccess ? 1 : 0);
    LTAtomic_Store(&display->flushPending, 0);      /* clear first so a client may flush again from its callback */
    if (! display->iEvent->NotifyEventFromISR(&LTDeviceDisplayImpl_StaticNotifyFlushDoneProc, pClientData)) {
        LTLOG_REDALERT("flushdone.notify.fail", "Failed to queue flush-done notification");
    }
}

static bool LTDeviceDisplayImpl_IsAreaValid(const LTDeviceDisplayImpl *display, const LTDeviceDisplay_Area *pArea) {
    if (! pArea || (0 == pArea->nWidth) || (0 == pArea->nHeight)) return false;
    if ((pArea->nX >= display->info.nWidth) || (pArea->nWidth > display->info.nWidth - pArea->nX)) return false;
    if ((pArea->nY >= display->info.nHeight) || (pArea->nHeight > display->info.nHeight - pArea->nY)) return false;
    return true;
}

static bool LTDeviceDisplayImpl_IsStrideValid(const LTDeviceDisplayImpl *display, const LTDeviceDisplay_Area *pArea, u32 nStrideBytes) {
    return (0 == nStrideBytes) || (nStrideBytes >= pArea->nWidth * LTDeviceDisplay_BytesPerPixel(display->info.pixelFormat));
}

/*____________________________________
  LTDeviceDisplayImpl constructors  */

static void LTDeviceDisplayImpl_DestructObject(LTDeviceDisplayImpl *display) {
    if (display->driver) {
        display->driver->API->SetFlushDoneProc(display->driver, NULL, NULL);
        if (display->bPoweredOn) display->driver->API->PowerOff(display->driver);
    }
    lt_destroyobject(display->driver);
    lt_destroyhandle(display->hEvent);
}

static bool LTDeviceDisplayImpl_ConstructObject(LTDeviceDisplayImpl *display) {
    do {
        if (NULL == (display->driver = lt_createdriverobject_fordevice(LTDriverDisplay, display))) {
            LTLOG_REDALERT("construct.fail.driver", "Failed to create driver object");
            break;
        }
        if (! display->driver->API->GetInfo(display->driver, &display->info)
            || (0 == display->info.nWidth) || (0 == display->info.nHeight)
            || (0 == LTDeviceDisplay_BytesPerPixel(display->info.pixelFormat))) {
            LTLOG_REDALERT("construct.fail.info", "Driver reported no usable display geometry");
            break;
        }
        if (LTHANDLE_INVALID == (display->hEvent = LT_GetCore()->CreateEvent(&s_flushDoneArgs, &LTDeviceDisplayImpl_FlushDoneDispatchProc, NULL, NULL, NULL))) {
            LTLOG_REDALERT("construct.fail.event", "Failed to create flush-done event");
            break;
        }
        display->iEvent = lt_gethandleinterface(ILTEvent, display->hEvent);
        display->driver->API->SetFlushDoneProc(display->driver, &LTDeviceDisplayImpl_StaticFlushDoneProc, display);
        return true;
    } while (false);
    lt_destroyobject(display->driver);
    lt_destroyhandle(display->hEvent);
    return false;
}

/*__________________________________
  LTDeviceDisplayImpl API functions */

static bool LTDeviceDisplayImpl_GetInfo(LTDeviceDisplayImpl *display, LTDeviceDisplay_Info *pInfoOut) {
    if (! pInfoOut) return false;
    *pInfoOut = display->info;
    return true;
}

static bool LTDeviceDisplayImpl_PowerOn(LTDeviceDisplayImpl *display) {
    if (display->bPoweredOn) return true;
    if (! display->driver->API->PowerOn(display->driver)) {
        LTLOG_YELLOWALERT("poweron.fail", NULL);
        return false;
    }
    display->bPoweredOn = true;
    return true;
}

static void LTDeviceDisplayImpl_PowerOff(LTDeviceDisplayImpl *display) {
    if (! display->bPoweredOn) return;
    display->driver->API->PowerOff(display->driver);
    display->bPoweredOn = false;
}

static bool LTDeviceDisplayImpl_IsPoweredOn(LTDeviceDisplayImpl *display) { return display->bPoweredOn; }

static bool LTDeviceDisplayImpl_Flush(LTDeviceDisplayImpl *display, const LTDeviceDisplay_Area *pArea, const void *pPixels, u32 nStrideBytes) {
    if (! display->bPoweredOn) return false;
    if (! pPixels) return false;
    if (! LTDeviceDisplayImpl_IsAreaValid(display, pArea)) {
        LTLOG_YELLOWALERT("flush.badarea", NULL);
        return false;
    }
    if (! LTDeviceDisplayImpl_IsStrideValid(display, pArea, nStrideBytes)) {
        LTLOG_YELLOWALERT("flush.badstride", "stride=%lu", LT_Pu32(nStrideBytes));
        return false;
    }
    if (0 != LTAtomic_Exchange(&display->flushPending, 1)) return false;    /* one flush in flight at a time */
    if (! display->driver->API->Flush(display->driver, pArea, pPixels, nStrideBytes)) {
        LTAtomic_Store(&display->flushPending, 0);
        return false;
    }
    return true;
}

static void LTDeviceDisplayImpl_OnFlushDone(LTDeviceDisplayImpl *display, LTDeviceDisplay_FlushDoneProc *pFlushDoneProc, LTThread_ClientDataReleaseProc *pClientDataReleaseProc, void *pClientData) {
    display->iEvent->RegisterForEvent(display->hEvent, pFlushDoneProc, pClientDataReleaseProc, pClientData, false);
}

static void LTDeviceDisplayImpl_NoFlushDone(LTDeviceDisplayImpl *display, LTDeviceDisplay_FlushDoneProc *pFlushDoneProc) {
    display->iEvent->UnregisterFromEvent(display->hEvent, pFlushDoneProc);
}

static bool LTDeviceDisplayImpl_SetBacklight(LTDeviceDisplayImpl *display, u32 nPercent) {
    if (nPercent > 100) return false;
    return display->driver->API->SetBacklight(display->driver, nPercent);
}

static bool LTDeviceDisplayImpl_ReadBack(LTDeviceDisplayImpl *display, const LTDeviceDisplay_Area *pArea, void *pPixelsOut, u32 nStrideBytes) {
    if (! pPixelsOut) return false;
    if (! LTDeviceDisplayImpl_IsAreaValid(display, pArea)) return false;
    if (! LTDeviceDisplayImpl_IsStrideValid(display, pArea, nStrideBytes)) return false;
    return display->driver->API->ReadBack(display->driver, pArea, pPixelsOut, nStrideBytes);
}

/*______________________________
  LTDeviceDisplay api binding  */
define_LTObjectImplPublic(LTDeviceDisplay, LTDeviceDisplayImpl,
    GetInfo,
    PowerOn,
    PowerOff,
    IsPoweredOn,
    Flush,
    OnFlushDone,
    NoFlushDone,
    SetBacklight,
    ReadBack
);

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  23-Nov-26   dwoodward   created
 */
