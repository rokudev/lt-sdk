/*******************************************************************************
 * lt/source/lt/device/touch/LTDeviceTouchImpl.c
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTMutex.h>
#include <lt/core/LTStdlib.h>
#include <lt/device/config/LTDeviceKonfig.h>
#include <lt/device/touch/LTDeviceTouch.h>
#include <lt/driver/touch/LTDriverTouch.h>
#include "LTDeviceTouchGesture.h"

/*__________________________
  LTDeviceTouch #defines  */
DEFINE_LTLOG_SECTION("lt.dev.touch");

enum {
    kThreadStackBytes = 2560,
    kTickMs           = 20,     /* how often to look for a long press while one finger is down */
};

/* type, point id, x, y, gesture, points down, kernel time in ms */
static const LTArgsDescriptor s_eventArgs = { 7, { kLTArgType_u32, kLTArgType_u32, kLTArgType_s32, kLTArgType_s32, kLTArgType_u32, kLTArgType_u32, kLTArgType_u32 } };

/*_______________
  library state */
static LTDeviceKonfig *s_pDeviceKonfig = NULL;

/*_________________________________________________
  typedef_LTObjectImpl with private data members */
typedef_LTObjectImpl(LTDeviceTouch, LTDeviceTouchImpl) {
    LTDriverTouch          *driver;
    ILTEvent               *iEvent;
    LTEvent                 hEvent;
    LTOThread              *pThread;            /* reads the driver, recognizes gestures and notifies */
    LTMutex                *pMutex;             /* guards latest */
    LTDeviceTouch_Info      rawInfo;            /* what the driver reports */
    LTDeviceTouch_Info      info;               /* after the axis settings */
    bool                    bSwapXY, bMirrorX, bMirrorY;
    LTDeviceTouchGesture    gesture;
    LTDeviceTouch_Sample    latest;             /* the state clients see through Read; guarded by pMutex */
    LTDeviceTouch_Sample    previous;           /* the thread's copy of the last sample, to find downs, moves and ups */
    bool                    bTicking;           /* the long press timer is running; thread only */
    bool                    bPoweredOn;
} LTOBJECT_API;

/*______________________________
  LTDeviceTouchImpl helpers  */

static u32 LTDeviceTouchImpl_NowMs(void) { return (u32)LTTime_GetMilliseconds(LT_GetCore()->GetKernelTime()); }

static void LTDeviceTouchImpl_DispatchProc(LTEvent hEvent, void *proc, LTArgs *args, void *pClientData) {
    LT_UNUSED(hEvent);
    LTDeviceTouch_Event event = {
        .type = (LTDeviceTouch_EventType)LTArgs_u32At(0, args), .nPointId = LTArgs_u32At(1, args),
        .nX = LTArgs_s32At(2, args), .nY = LTArgs_s32At(3, args),
        .gesture = (LTDeviceTouch_Gesture)LTArgs_u32At(4, args), .nPoints = LTArgs_u32At(5, args), .nTimeMs = LTArgs_u32At(6, args),
    };
    ((LTDeviceTouch_EventProc *)proc)(&event, pClientData);
}

static void LTDeviceTouchImpl_Notify(LTDeviceTouchImpl *touch, LTDeviceTouch_EventType type, u32 nId, s32 nX, s32 nY, LTDeviceTouch_Gesture gesture, u32 nPoints) {
    touch->iEvent->NotifyEvent(touch->hEvent, (u32)type, nId, nX, nY, (u32)gesture, nPoints, LTDeviceTouchImpl_NowMs());
}

static void LTDeviceTouchImpl_NotifyGestures(LTDeviceTouchImpl *touch, const LTDeviceTouchGesture_Result *pResults, u32 nResults, u32 nPoints) {
    for (u32 i = 0; i < nResults; i++) {
        LTDeviceTouchImpl_Notify(touch, kLTDeviceTouch_Event_Gesture, pResults[i].nPointId, pResults[i].nX, pResults[i].nY, pResults[i].gesture, nPoints);
    }
}

/* applies the axis settings to a raw sample */
static void LTDeviceTouchImpl_Transform(const LTDeviceTouchImpl *touch, const LTDeviceTouch_Sample *pRaw, LTDeviceTouch_Sample *pOut) {
    pOut->nPoints = LT_MIN(pRaw->nPoints, (u32)kLTDeviceTouch_MaxPoints);
    for (u32 i = 0; i < pOut->nPoints; i++) {
        s32 nX = pRaw->points[i].nX, nY = pRaw->points[i].nY;
        if (touch->bSwapXY) { s32 nTemp = nX; nX = nY; nY = nTemp; }
        if (touch->bMirrorX) nX = (s32)touch->info.nWidth  - 1 - nX;
        if (touch->bMirrorY) nY = (s32)touch->info.nHeight - 1 - nY;
        if (nX < 0) nX = 0;
        if (nY < 0) nY = 0;
        if (nX > (s32)touch->info.nWidth  - 1) nX = (s32)touch->info.nWidth  - 1;
        if (nY > (s32)touch->info.nHeight - 1) nY = (s32)touch->info.nHeight - 1;
        pOut->points[i] = (LTDeviceTouch_Point){ pRaw->points[i].nId, nX, nY };
    }
}

static const LTDeviceTouch_Point *LTDeviceTouchImpl_FindPoint(const LTDeviceTouch_Sample *pSample, u32 nId) {
    for (u32 i = 0; i < pSample->nPoints; i++) if (pSample->points[i].nId == nId) return &pSample->points[i];
    return NULL;
}

/* reads an optional integer from the unit config; nDefault when the key is absent */
static s64 LTDeviceTouchImpl_ReadInt(u32 nSection, const char *pKey, s64 nDefault) {
    if (kLTResourceValueType_Integer != s_pDeviceKonfig->API->ReadValueType(s_pDeviceKonfig, nSection, pKey)) return nDefault;
    return s_pDeviceKonfig->API->ReadInteger(s_pDeviceKonfig, nSection, pKey);
}

/*___________________________________
  work done on the touch thread     */

static void LTDeviceTouchImpl_TickProc(void *pClientData) {
    LTDeviceTouchImpl *touch = (LTDeviceTouchImpl *)pClientData;
    LTDeviceTouchGesture_Result results[kLTDeviceTouchGesture_MaxResults];
    u32 nResults = LTDeviceTouchGesture_Tick(&touch->gesture, LTDeviceTouchImpl_NowMs(), results);
    LTDeviceTouchImpl_NotifyGestures(touch, results, nResults, touch->previous.nPoints);
    if (! LTDeviceTouchGesture_NeedsTick(&touch->gesture)) {
        touch->pThread->API->KillTimer(touch->pThread, &LTDeviceTouchImpl_TickProc, touch);
        touch->bTicking = false;
    }
}

static void LTDeviceTouchImpl_ProcessSample(LTDeviceTouchImpl *touch, const LTDeviceTouch_Sample *pSample) {
    const LTDeviceTouch_Sample *pPrevious = &touch->previous;
    u32 nNow = pSample->nPoints;

    touch->pMutex->API->Lock(touch->pMutex);        /* publish the state first, so Read() from an event handler is current */
    touch->latest = *pSample;
    touch->pMutex->API->Unlock(touch->pMutex);

    for (u32 i = 0; i < pPrevious->nPoints; i++) {                  /* fingers that lifted */
        if (! LTDeviceTouchImpl_FindPoint(pSample, pPrevious->points[i].nId)) {
            LTDeviceTouchImpl_Notify(touch, kLTDeviceTouch_Event_Up, pPrevious->points[i].nId, pPrevious->points[i].nX, pPrevious->points[i].nY, kLTDeviceTouch_Gesture_None, nNow);
        }
    }
    for (u32 i = 0; i < nNow; i++) {                                /* fingers that arrived or moved */
        const LTDeviceTouch_Point *pThis = &pSample->points[i];
        const LTDeviceTouch_Point *pWas = LTDeviceTouchImpl_FindPoint(pPrevious, pThis->nId);
        if (! pWas) LTDeviceTouchImpl_Notify(touch, kLTDeviceTouch_Event_Down, pThis->nId, pThis->nX, pThis->nY, kLTDeviceTouch_Gesture_None, nNow);
        else if ((pWas->nX != pThis->nX) || (pWas->nY != pThis->nY)) LTDeviceTouchImpl_Notify(touch, kLTDeviceTouch_Event_Move, pThis->nId, pThis->nX, pThis->nY, kLTDeviceTouch_Gesture_None, nNow);
    }

    LTDeviceTouchGesture_Result results[kLTDeviceTouchGesture_MaxResults];
    u32 nResults = LTDeviceTouchGesture_Feed(&touch->gesture, pSample, LTDeviceTouchImpl_NowMs(), results);
    LTDeviceTouchImpl_NotifyGestures(touch, results, nResults, nNow);

    touch->previous = *pSample;

    bool bNeedTick = LTDeviceTouchGesture_NeedsTick(&touch->gesture);
    if (bNeedTick && ! touch->bTicking) {
        touch->pThread->API->SetTimer(touch->pThread, LTTime_Milliseconds(kTickMs), &LTDeviceTouchImpl_TickProc, NULL, touch);
        touch->bTicking = true;
    } else if (! bNeedTick && touch->bTicking) {
        touch->pThread->API->KillTimer(touch->pThread, &LTDeviceTouchImpl_TickProc, touch);
        touch->bTicking = false;
    }
}

static void LTDeviceTouchImpl_DataReadyTask(void *pClientData) {
    LTDeviceTouchImpl *touch = (LTDeviceTouchImpl *)pClientData;
    if (! touch->bPoweredOn) return;
    LTDeviceTouch_Sample raw, sample;
    lt_memset(&raw, 0, sizeof(raw));
    if (! touch->driver->API->Read(touch->driver, &raw)) {
        LTLOG_YELLOWALERT("read.fail", NULL);
        return;
    }
    LTDeviceTouchImpl_Transform(touch, &raw, &sample);
    LTDeviceTouchImpl_ProcessSample(touch, &sample);
}

/* may run in interrupt context, or on any thread the driver likes */
static void LTDeviceTouchImpl_StaticDataReadyProc(void *pClientData) LT_ISR_SAFE {
    LTDeviceTouchImpl *touch = (LTDeviceTouchImpl *)pClientData;
    touch->pThread->API->QueueTaskProcIfRequired(touch->pThread, &LTDeviceTouchImpl_DataReadyTask, NULL, touch);
}

/*____________________________________
  LTDeviceTouchImpl constructors    */

static void LTDeviceTouchImpl_DestructObject(LTDeviceTouchImpl *touch) {
    if (touch->driver) {
        touch->driver->API->SetDataReadyProc(touch->driver, NULL, NULL);
        if (touch->bPoweredOn) touch->driver->API->PowerOff(touch->driver);
        touch->bPoweredOn = false;
    }
    if (touch->pThread) {
        touch->pThread->API->Terminate(touch->pThread);
        touch->pThread->API->WaitUntilFinished(touch->pThread, LTTime_Infinite());
        lt_destroyobject(touch->pThread);
    }
    lt_destroyobject(touch->driver);
    lt_destroyobject(touch->pMutex);
    lt_destroyhandle(touch->hEvent);
}

static bool LTDeviceTouchImpl_ThreadInitProc(void) { return true; }

static bool LTDeviceTouchImpl_ConstructObject(LTDeviceTouchImpl *touch) {
    if (! s_pDeviceKonfig) return false;
    u32 nSection = s_pDeviceKonfig->API->GetDeviceUnitConfigSectionForDeviceOrDriverObject(s_pDeviceKonfig, (LTObject *)touch);
    do {
        if (! nSection) { LTLOG_REDALERT("construct.fail.config", "No unit config section"); break; }
        if (NULL == (touch->driver = lt_createdriverobject_fordevice(LTDriverTouch, touch))) {
            LTLOG_REDALERT("construct.fail.driver", "Failed to create driver object");
            break;
        }
        if (! touch->driver->API->GetInfo(touch->driver, &touch->rawInfo) || (0 == touch->rawInfo.nWidth) || (0 == touch->rawInfo.nHeight)
            || (0 == touch->rawInfo.nMaxPoints) || (touch->rawInfo.nMaxPoints > kLTDeviceTouch_MaxPoints)) {
            LTLOG_REDALERT("construct.fail.info", "Driver reported no usable touch geometry");
            break;
        }
        touch->bSwapXY  = LTDeviceTouchImpl_ReadInt(nSection, "swapXY", 0)  ? true : false;
        touch->bMirrorX = LTDeviceTouchImpl_ReadInt(nSection, "mirrorX", 0) ? true : false;
        touch->bMirrorY = LTDeviceTouchImpl_ReadInt(nSection, "mirrorY", 0) ? true : false;
        touch->info = touch->rawInfo;
        if (touch->bSwapXY) { touch->info.nWidth = touch->rawInfo.nHeight; touch->info.nHeight = touch->rawInfo.nWidth; }

        LTDeviceTouchGesture_Config cfg = {
            .nTapMaxMs        = (u32)LTDeviceTouchImpl_ReadInt(nSection, "tapMaxMs", 300),
            .nTapSlopPx       = (u32)LTDeviceTouchImpl_ReadInt(nSection, "tapSlopPx", 24),
            .nDoubleTapMs     = (u32)LTDeviceTouchImpl_ReadInt(nSection, "doubleTapMs", 350),
            .nDoubleTapSlopPx = (u32)LTDeviceTouchImpl_ReadInt(nSection, "doubleTapSlopPx", 48),
            .nLongPressMs     = (u32)LTDeviceTouchImpl_ReadInt(nSection, "longPressMs", 600),
            .nSwipeMinPx      = (u32)LTDeviceTouchImpl_ReadInt(nSection, "swipeMinPx", 80),
            .nSwipeMaxMs      = (u32)LTDeviceTouchImpl_ReadInt(nSection, "swipeMaxMs", 800),
            .nPinchMinPx      = (u32)LTDeviceTouchImpl_ReadInt(nSection, "pinchMinPx", 40),
        };
        LTDeviceTouchGesture_Init(&touch->gesture, &cfg);

        if (NULL == (touch->pMutex = lt_createobject(LTMutex))) break;
        if (LTHANDLE_INVALID == (touch->hEvent = LT_GetCore()->CreateEvent(&s_eventArgs, &LTDeviceTouchImpl_DispatchProc, NULL, NULL, NULL))) {
            LTLOG_REDALERT("construct.fail.event", "Failed to create touch event");
            break;
        }
        touch->iEvent = lt_gethandleinterface(ILTEvent, touch->hEvent);
        if (NULL == (touch->pThread = lt_createobject(LTOThread))) break;
        touch->pThread->API->SetStackSize(touch->pThread, kThreadStackBytes);
        if (! touch->pThread->API->StartSynchronous(touch->pThread, "LTTouch", &LTDeviceTouchImpl_ThreadInitProc, NULL)) break;
        touch->driver->API->SetDataReadyProc(touch->driver, &LTDeviceTouchImpl_StaticDataReadyProc, touch);
        return true;
    } while (false);
    LTDeviceTouchImpl_DestructObject(touch);
    return false;
}

/*________________________________
  LTDeviceTouchImpl API functions */

static bool LTDeviceTouchImpl_GetInfo(LTDeviceTouchImpl *touch, LTDeviceTouch_Info *pInfoOut) {
    if (! pInfoOut) return false;
    *pInfoOut = touch->info;
    return true;
}

static bool LTDeviceTouchImpl_PowerOn(LTDeviceTouchImpl *touch) {
    if (touch->bPoweredOn) return true;
    if (! touch->driver->API->PowerOn(touch->driver)) {
        LTLOG_YELLOWALERT("poweron.fail", NULL);
        return false;
    }
    touch->bPoweredOn = true;
    LTDeviceTouchImpl_StaticDataReadyProc(touch);       /* pick up a finger that is already on the panel */
    return true;
}

static void LTDeviceTouchImpl_PowerOff(LTDeviceTouchImpl *touch) {
    if (! touch->bPoweredOn) return;
    touch->bPoweredOn = false;
    touch->driver->API->PowerOff(touch->driver);
    touch->pMutex->API->Lock(touch->pMutex);
    touch->latest.nPoints = 0;
    touch->pMutex->API->Unlock(touch->pMutex);
}

static bool LTDeviceTouchImpl_IsPoweredOn(LTDeviceTouchImpl *touch) { return touch->bPoweredOn; }

static bool LTDeviceTouchImpl_Read(LTDeviceTouchImpl *touch, LTDeviceTouch_Sample *pSampleOut) {
    if (! pSampleOut || ! touch->bPoweredOn) return false;
    touch->pMutex->API->Lock(touch->pMutex);
    *pSampleOut = touch->latest;
    touch->pMutex->API->Unlock(touch->pMutex);
    return true;
}

static void LTDeviceTouchImpl_OnTouchEvent(LTDeviceTouchImpl *touch, LTDeviceTouch_EventProc *pEventProc, LTThread_ClientDataReleaseProc *pClientDataReleaseProc, void *pClientData) {
    touch->iEvent->RegisterForEvent(touch->hEvent, pEventProc, pClientDataReleaseProc, pClientData, false);
}

static void LTDeviceTouchImpl_NoTouchEvent(LTDeviceTouchImpl *touch, LTDeviceTouch_EventProc *pEventProc) {
    touch->iEvent->UnregisterFromEvent(touch->hEvent, pEventProc);
}

/*______________________________
  LTDeviceTouch api binding    */
define_LTObjectImplPublic(LTDeviceTouch, LTDeviceTouchImpl,
    GetInfo,
    PowerOn,
    PowerOff,
    IsPoweredOn,
    Read,
    OnTouchEvent,
    NoTouchEvent
);

/*_____________________
  library lifecycle  */
static bool LTDeviceTouchImpl_LibInit(void) {
    s_pDeviceKonfig = lt_createobject(LTDeviceKonfig);
    return s_pDeviceKonfig ? true : false;
}

static void LTDeviceTouchImpl_LibFini(void) {
    lt_destroyobject(s_pDeviceKonfig);
    s_pDeviceKonfig = NULL;
}

/*____________________
  LTLibrary binding */
define_LTObjectLibrary(1, LTDeviceTouchImpl_LibInit, LTDeviceTouchImpl_LibFini);

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  08-Dec-26   dwoodward   created
 */
