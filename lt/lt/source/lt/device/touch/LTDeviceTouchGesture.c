/*******************************************************************************
 * lt/source/lt/device/touch/LTDeviceTouchGesture.c
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTStdlib.h>
#include "LTDeviceTouchGesture.h"

static s32 LTDeviceTouchGesture_Abs(s32 n) { return (n < 0) ? -n : n; }

/* integer square root, so no libm */
static u32 LTDeviceTouchGesture_Isqrt(u32 n) {
    u32 nRoot = 0, nBit = 1u << 30;
    while (nBit > n) nBit >>= 2;
    while (nBit) {
        if (n >= nRoot + nBit) { n -= nRoot + nBit; nRoot = (nRoot >> 1) + nBit; }
        else                   { nRoot >>= 1; }
        nBit >>= 2;
    }
    return nRoot;
}

static u32 LTDeviceTouchGesture_Distance(s32 nX1, s32 nY1, s32 nX2, s32 nY2) {
    s32 nDx = LTDeviceTouchGesture_Abs(nX2 - nX1), nDy = LTDeviceTouchGesture_Abs(nY2 - nY1);
    if ((nDx > 20000) || (nDy > 20000)) return 40000;       /* far beyond any panel; keeps the square from overflowing */
    return LTDeviceTouchGesture_Isqrt((u32)(nDx * nDx + nDy * nDy));
}

static u32 LTDeviceTouchGesture_Add(LTDeviceTouchGesture_Result *pResults, u32 nCount, LTDeviceTouch_Gesture gesture, u32 nId, s32 nX, s32 nY) {
    pResults[nCount] = (LTDeviceTouchGesture_Result){ gesture, nId, nX, nY };
    return nCount + 1;
}

void LTDeviceTouchGesture_Init(LTDeviceTouchGesture *rec, const LTDeviceTouchGesture_Config *pConfig) {
    lt_memset(rec, 0, sizeof(*rec));
    rec->cfg = *pConfig;
}

/* the gesture, if any, that ends a touch whose last finger has just lifted */
static u32 LTDeviceTouchGesture_Finish(LTDeviceTouchGesture *rec, u32 nNowMs, LTDeviceTouchGesture_Result *pResults) {
    u32 nCount = 0;
    u32 nDuration = nNowMs - rec->nStartMs;
    if (rec->bMulti) {
        if (rec->bPinchInit) {
            s32 nChange = rec->nPinchNow - rec->nPinchStart;
            if (LTDeviceTouchGesture_Abs(nChange) >= (s32)rec->cfg.nPinchMinPx) {
                nCount = LTDeviceTouchGesture_Add(pResults, nCount, (nChange > 0) ? kLTDeviceTouch_Gesture_PinchOut : kLTDeviceTouch_Gesture_PinchIn,
                                                  rec->nFirstId, rec->nMidX, rec->nMidY);
            }
        }
        return nCount;
    }
    if (rec->bLongFired) return 0;
    s32 nDx = rec->nCurX - rec->nStartX, nDy = rec->nCurY - rec->nStartY;
    s32 nAbsX = LTDeviceTouchGesture_Abs(nDx), nAbsY = LTDeviceTouchGesture_Abs(nDy);
    if (((nAbsX >= (s32)rec->cfg.nSwipeMinPx) || (nAbsY >= (s32)rec->cfg.nSwipeMinPx)) && (nDuration <= rec->cfg.nSwipeMaxMs)) {
        LTDeviceTouch_Gesture gesture = (nAbsX >= nAbsY) ? ((nDx > 0) ? kLTDeviceTouch_Gesture_SwipeRight : kLTDeviceTouch_Gesture_SwipeLeft)
                                                         : ((nDy > 0) ? kLTDeviceTouch_Gesture_SwipeDown  : kLTDeviceTouch_Gesture_SwipeUp);
        return LTDeviceTouchGesture_Add(pResults, 0, gesture, rec->nFirstId, rec->nCurX, rec->nCurY);
    }
    if (! rec->bMoved && (nDuration <= rec->cfg.nTapMaxMs)) {
        nCount = LTDeviceTouchGesture_Add(pResults, nCount, kLTDeviceTouch_Gesture_Tap, rec->nFirstId, rec->nStartX, rec->nStartY);
        if (rec->bLastTapValid && ((nNowMs - rec->nLastTapMs) <= rec->cfg.nDoubleTapMs)
            && (LTDeviceTouchGesture_Distance(rec->nLastTapX, rec->nLastTapY, rec->nStartX, rec->nStartY) <= rec->cfg.nDoubleTapSlopPx)) {
            nCount = LTDeviceTouchGesture_Add(pResults, nCount, kLTDeviceTouch_Gesture_DoubleTap, rec->nFirstId, rec->nStartX, rec->nStartY);
            rec->bLastTapValid = false;
        } else {
            rec->bLastTapValid = true;
            rec->nLastTapX = rec->nStartX; rec->nLastTapY = rec->nStartY; rec->nLastTapMs = nNowMs;
        }
    }
    return nCount;
}

u32 LTDeviceTouchGesture_Feed(LTDeviceTouchGesture *rec, const LTDeviceTouch_Sample *pSample, u32 nNowMs, LTDeviceTouchGesture_Result *pResults) {
    u32 nPoints = LT_MIN(pSample->nPoints, (u32)kLTDeviceTouch_MaxPoints);
    rec->nCurrentPoints = nPoints;
    if (! rec->bActive) {
        if (0 == nPoints) return 0;
        rec->bActive = true; rec->bMoved = false; rec->bLongFired = false; rec->bMulti = false; rec->bPinchInit = false;
        rec->nFirstId = pSample->points[0].nId;
        rec->nStartX = rec->nCurX = pSample->points[0].nX;
        rec->nStartY = rec->nCurY = pSample->points[0].nY;
        rec->nStartMs = nNowMs;
    }
    if (0 == nPoints) {
        rec->bActive = false;
        return LTDeviceTouchGesture_Finish(rec, nNowMs, pResults);
    }
    if (nPoints >= 2) {
        rec->bMulti = true;
        s32 nX1 = pSample->points[0].nX, nY1 = pSample->points[0].nY, nX2 = pSample->points[1].nX, nY2 = pSample->points[1].nY;
        rec->nPinchNow = (s32)LTDeviceTouchGesture_Distance(nX1, nY1, nX2, nY2);
        rec->nMidX = (nX1 + nX2) / 2; rec->nMidY = (nY1 + nY2) / 2;
        if (! rec->bPinchInit) { rec->bPinchInit = true; rec->nPinchStart = rec->nPinchNow; }
    }
    u32 nTracked = 0;                                   /* follow the finger that touched first, else the first one reported */
    for (u32 i = 0; i < nPoints; i++) if (pSample->points[i].nId == rec->nFirstId) { nTracked = i; break; }
    if (pSample->points[nTracked].nId != rec->nFirstId) rec->bMulti = true;     /* the finger the touch began with is gone: no tap or swipe */
    rec->nCurX = pSample->points[nTracked].nX; rec->nCurY = pSample->points[nTracked].nY;
    if (LTDeviceTouchGesture_Distance(rec->nStartX, rec->nStartY, rec->nCurX, rec->nCurY) > rec->cfg.nTapSlopPx) rec->bMoved = true;
    return 0;
}

u32 LTDeviceTouchGesture_Tick(LTDeviceTouchGesture *rec, u32 nNowMs, LTDeviceTouchGesture_Result *pResults) {
    if (! LTDeviceTouchGesture_NeedsTick(rec) || ((nNowMs - rec->nStartMs) < rec->cfg.nLongPressMs)) return 0;
    rec->bLongFired = true;
    return LTDeviceTouchGesture_Add(pResults, 0, kLTDeviceTouch_Gesture_LongPress, rec->nFirstId, rec->nStartX, rec->nStartY);
}

bool LTDeviceTouchGesture_NeedsTick(const LTDeviceTouchGesture *rec) {
    return rec->bActive && ! rec->bMoved && ! rec->bLongFired && ! rec->bMulti && (1 == rec->nCurrentPoints);
}

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  08-Dec-26   dwoodward   created
 */
