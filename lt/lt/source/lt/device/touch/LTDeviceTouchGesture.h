/*******************************************************************************
 * lt/source/lt/device/touch/LTDeviceTouchGesture.h
 *
 * Gesture recognizer for LTDeviceTouch: a small state machine fed with touch samples and the time.
 * It does no allocation and no I/O, so the caller decides which thread runs it.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#ifndef LT_SOURCE_LT_DEVICE_TOUCH_LTDEVICETOUCHGESTURE_H
#define LT_SOURCE_LT_DEVICE_TOUCH_LTDEVICETOUCHGESTURE_H

#include <lt/device/touch/LTDeviceTouch.h>

LT_EXTERN_C_BEGIN

typedef struct LTDeviceTouchGesture_Config {
    u32 nTapMaxMs;
    u32 nTapSlopPx;
    u32 nDoubleTapMs;
    u32 nDoubleTapSlopPx;
    u32 nLongPressMs;
    u32 nSwipeMinPx;
    u32 nSwipeMaxMs;
    u32 nPinchMinPx;
} LTDeviceTouchGesture_Config;

typedef struct LTDeviceTouchGesture_Result {
    LTDeviceTouch_Gesture gesture;
    u32                   nPointId;
    s32                   nX;
    s32                   nY;
} LTDeviceTouchGesture_Result;

typedef struct LTDeviceTouchGesture {
    LTDeviceTouchGesture_Config cfg;
    bool    bActive;            /* from the first finger down until the last is lifted */
    bool    bMoved;             /* the first finger left the tap slop */
    bool    bLongFired;
    bool    bMulti;             /* more than one finger was down at some point */
    bool    bPinchInit;
    u32     nCurrentPoints;
    u32     nFirstId;
    s32     nStartX, nStartY, nCurX, nCurY;
    u32     nStartMs;
    s32     nPinchStart, nPinchNow, nMidX, nMidY;
    bool    bLastTapValid;
    s32     nLastTapX, nLastTapY;
    u32     nLastTapMs;
} LTDeviceTouchGesture;

enum { kLTDeviceTouchGesture_MaxResults = 2 };      /* the most gestures one call returns: a Tap and its DoubleTap */

void LTDeviceTouchGesture_Init(LTDeviceTouchGesture *rec, const LTDeviceTouchGesture_Config *pConfig);

/* takes the latest sample; fills pResults with up to kLTDeviceTouchGesture_MaxResults gestures and returns how many */
u32  LTDeviceTouchGesture_Feed(LTDeviceTouchGesture *rec, const LTDeviceTouch_Sample *pSample, u32 nNowMs, LTDeviceTouchGesture_Result *pResults);

/* lets time-based gestures (long press) happen; call it periodically while LTDeviceTouchGesture_NeedsTick */
u32  LTDeviceTouchGesture_Tick(LTDeviceTouchGesture *rec, u32 nNowMs, LTDeviceTouchGesture_Result *pResults);

/* true while a finger is down and a long press could still be recognized */
bool LTDeviceTouchGesture_NeedsTick(const LTDeviceTouchGesture *rec);

LT_EXTERN_C_END

#endif /* #ifndef LT_SOURCE_LT_DEVICE_TOUCH_LTDEVICETOUCHGESTURE_H */
