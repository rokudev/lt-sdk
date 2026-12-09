/*******************************************************************************
 * <lt/device/touch/LTDeviceTouch.h>
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 *******************************************************************************
 *  @file LTDeviceTouch.h header for public interface object LTDeviceTouch
 */

/**
 * @defgroup ltdevice_touch LTDeviceTouch
 * @ingroup ltdevice
 * @{
 *
 * @brief LT Device Library for a multi-touch panel.
 *
 * LTDeviceTouch reports where fingers are on a touch panel, up to kLTDeviceTouch_MaxPoints at once.
 * It offers two views of the same input:
 *   - the current state, Read(), a snapshot a graphics library can poll; and
 *   - events, delivered through one LTEvent: a Down, Move or Up for each finger, and recognized
 *     gestures (tap, double tap, long press, swipe, pinch).
 *
 * Typical use:
 * <pre>
 *     LTDeviceTouch *touch = lt_createdeviceobject(LTDeviceTouch);
 *     touch->API->OnTouchEvent(touch, MyTouchEventProc, NULL, myClientData);
 *     touch->API->PowerOn(touch);
 *     ...
 *     touch->API->PowerOff(touch);
 *     lt_destroyobject(touch);
 * </pre>
 *
 * Coordinates are in panel pixels, origin at the top left, after the unit's axis settings are applied.
 * The unit's config object in LTDeviceConfig.json holds the driver's keys and these optional device keys:
 * <pre>
 *     "swapXY": 0, "mirrorX": 0, "mirrorY": 0,        -- axis fix-ups, applied in that order
 *     "tapMaxMs": 300, "tapSlopPx": 24,                -- a tap is a short press that stays within the slop
 *     "doubleTapMs": 350, "doubleTapSlopPx": 48,       -- a second tap this soon and this near makes a double tap
 *     "longPressMs": 600,                              -- one finger held still this long is a long press
 *     "swipeMinPx": 80, "swipeMaxMs": 800,             -- a quick one finger move at least this far is a swipe
 *     "pinchMinPx": 40                                 -- change in distance between two fingers that makes a pinch
 * </pre>
 *
 * @internal
 *
 * The Device level is a thin platform-independent wrapper over LTDriverTouch.  It owns a small thread that
 * reads the driver when the driver says data is ready, applies the axis settings, runs the gesture
 * recognizer (LTDeviceTouchGesture.c) and notifies the clients' LTEvent on that thread's behalf.
 *
 * @endinternal
 */

#ifndef LT_INCLUDE_LT_DEVICE_TOUCH_LTDEVICETOUCH_H
#define LT_INCLUDE_LT_DEVICE_TOUCH_LTDEVICETOUCH_H

#include <lt/LTObject.h>
#include <lt/core/LTThread.h>

LT_EXTERN_C_BEGIN

/* _______________________
   LTDeviceTouch types   */

enum { kLTDeviceTouch_MaxPoints = 5 };      /**< the most fingers one panel reports at once */

typedef struct LTDeviceTouch_Info {
    u32 nWidth;         /**< width of the touch area in pixels, after the axis settings */
    u32 nHeight;        /**< height of the touch area in pixels, after the axis settings */
    u32 nMaxPoints;     /**< how many fingers the panel can report at once, 1 to kLTDeviceTouch_MaxPoints */
} LTDeviceTouch_Info;

typedef struct LTDeviceTouch_Point {
    u32 nId;            /**< identifies a finger from touch down to lift; the panel's tracking id */
    s32 nX;             /**< pixels from the left */
    s32 nY;             /**< pixels from the top */
} LTDeviceTouch_Point;

typedef struct LTDeviceTouch_Sample {
    u32                 nPoints;                                /**< fingers touching right now, 0 when the panel is untouched */
    LTDeviceTouch_Point points[kLTDeviceTouch_MaxPoints];       /**< the first nPoints entries are valid */
} LTDeviceTouch_Sample;

typedef enum LTDeviceTouch_EventType {
    kLTDeviceTouch_Event_Down = 1,      /**< a finger touched the panel */
    kLTDeviceTouch_Event_Move,          /**< a finger that is down moved */
    kLTDeviceTouch_Event_Up,            /**< a finger was lifted */
    kLTDeviceTouch_Event_Gesture,       /**< a gesture was recognized; see LTDeviceTouch_Event::gesture */
} LTDeviceTouch_EventType;

typedef enum LTDeviceTouch_Gesture {
    kLTDeviceTouch_Gesture_None = 0,
    kLTDeviceTouch_Gesture_Tap,         /**< one finger down and up quickly, without moving; reported when the finger lifts */
    kLTDeviceTouch_Gesture_DoubleTap,   /**< a second Tap close in time and place to the first; follows that Tap */
    kLTDeviceTouch_Gesture_LongPress,   /**< one finger held still; reported once, while the finger is still down */
    kLTDeviceTouch_Gesture_SwipeLeft,   /**< a quick one finger move; reported when the finger lifts */
    kLTDeviceTouch_Gesture_SwipeRight,
    kLTDeviceTouch_Gesture_SwipeUp,
    kLTDeviceTouch_Gesture_SwipeDown,
    kLTDeviceTouch_Gesture_PinchIn,     /**< two fingers moved closer; reported when they lift */
    kLTDeviceTouch_Gesture_PinchOut,    /**< two fingers moved apart; reported when they lift */
} LTDeviceTouch_Gesture;

typedef struct LTDeviceTouch_Event {
    LTDeviceTouch_EventType type;
    u32                     nPointId;   /**< the finger, for Down, Move and Up; the first finger's id for a Gesture */
    s32                     nX;         /**< where: the finger, or for a gesture its position (the end of a swipe, the midpoint of a pinch) */
    s32                     nY;
    LTDeviceTouch_Gesture   gesture;    /**< for kLTDeviceTouch_Event_Gesture, else kLTDeviceTouch_Gesture_None */
    u32                     nPoints;    /**< fingers touching right after this event */
    u32                     nTimeMs;    /**< kernel time of the event in milliseconds */
} LTDeviceTouch_Event;

typedef void (LTDeviceTouch_EventProc)(const LTDeviceTouch_Event *pEvent, void *pClientData);
    /**< called on the registering thread for each touch event; pEvent is only valid during the call */

/* _____________________
   LTDeviceTouch API  */

typedef_LTObject(LTDeviceTouch, 1) {

    bool (* GetInfo)(LTDeviceTouch *touch, LTDeviceTouch_Info *pInfoOut);
        /**< gets the size of the touch area and how many fingers it reports
         *   @return false if pInfoOut is NULL */

    bool (* PowerOn)(LTDeviceTouch *touch);
        /**< powers up the panel and starts reporting touches; safe to call when already on
         *   @return true if the panel is on */

    void (* PowerOff)(LTDeviceTouch *touch);
        /**< stops reporting touches and powers the panel down; safe to call when already off */

    bool (* IsPoweredOn)(LTDeviceTouch *touch);
        /**< @return true if PowerOn has succeeded and PowerOff has not since been called */

    bool (* Read)(LTDeviceTouch *touch, LTDeviceTouch_Sample *pSampleOut);
        /**< copies the latest state of the panel without waiting; a sample with no points means untouched
         *   @return false if pSampleOut is NULL or the panel is off */

    void (* OnTouchEvent)(LTDeviceTouch *touch, LTDeviceTouch_EventProc *pEventProc, LTThread_ClientDataReleaseProc *pClientDataReleaseProc, void *pClientData);
        /**< registers a procedure to be called, on the calling thread, for each touch event
         *   @param pClientDataReleaseProc optional, called when the registration ends to release pClientData */

    void (* NoTouchEvent)(LTDeviceTouch *touch, LTDeviceTouch_EventProc *pEventProc);
        /**< unregisters a procedure registered with OnTouchEvent */

} LTOBJECT_API;

LT_EXTERN_C_END

/** @} */

#endif /* #ifndef LT_INCLUDE_LT_DEVICE_TOUCH_LTDEVICETOUCH_H */

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  08-Dec-26   dwoodward   created
 */
