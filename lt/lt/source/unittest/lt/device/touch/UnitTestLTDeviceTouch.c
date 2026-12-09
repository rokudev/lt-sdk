/*******************************************************************************
 * LT Unit Test for LTDeviceTouch
 *
 * Runs LTDeviceTouch over MockLinuxDriverTouch, which replays the scripts in the TOUCH0 and TOUCH1
 * units of LTDeviceConfig.json, and checks the touch events, the recognized gestures and the axis settings.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTStdlib.h>
#include <lt/device/touch/LTDeviceTouch.h>
#include <tilt/JiltEngine.h>

enum { kMaxEvents = 64 };

static JiltEngine           *s_engine;
static LTDeviceTouch        *s_pTouch;
static LTDeviceTouch_Event   s_events[kMaxEvents];
static u32                   s_nEvents;
static LTDeviceTouch_Sample  s_readAtDown;      /* what Read() returned inside the first Down event */
static bool                  s_bReadAtDown;
static const char           *s_pCompletionTest;
static LTDeviceTouch_Gesture s_completeOnGesture;
static LTDeviceTouch_EventType s_completeOnType;

static void TouchEventProc(const LTDeviceTouch_Event *pEvent, void *pClientData) {
    LT_UNUSED(pClientData);
    if (s_nEvents < kMaxEvents) s_events[s_nEvents++] = *pEvent;
    if ((kLTDeviceTouch_Event_Down == pEvent->type) && ! s_bReadAtDown) s_bReadAtDown = s_pTouch->API->Read(s_pTouch, &s_readAtDown);
    bool bDone = (kLTDeviceTouch_Event_Gesture == s_completeOnType) ? ((kLTDeviceTouch_Event_Gesture == pEvent->type) && (s_completeOnGesture == pEvent->gesture))
                                                                    : (s_completeOnType == pEvent->type);
    if (bDone) s_engine->API->SignalTestCompletion(s_engine, s_pCompletionTest);
}

/* starts the named unit and waits for the event that ends the script */
static bool StartUnit(Tilt *tilt, const char *pTestName, LTDeviceTouch_EventType completeOnType, LTDeviceTouch_Gesture completeOnGesture) {
    s_nEvents = 0; s_bReadAtDown = false;
    s_pCompletionTest = pTestName; s_completeOnType = completeOnType; s_completeOnGesture = completeOnGesture;
    s_pTouch->API->OnTouchEvent(s_pTouch, &TouchEventProc, NULL, tilt);
    s_engine->API->DeferTestCompletion(s_engine, LTTime_Seconds(10), NULL, NULL);
    if (! s_pTouch->API->PowerOn(s_pTouch)) {
        TILT_REPORT_FAILURE(tilt, "PowerOn failed");
        s_engine->API->SignalTestCompletion(s_engine, pTestName);
        return false;
    }
    return true;
}

static void StopUnit(void) {
    s_pTouch->API->NoTouchEvent(s_pTouch, &TouchEventProc);
    s_pTouch->API->PowerOff(s_pTouch);
    lt_destroyobject(s_pTouch);
    s_pTouch = NULL;
}

static u32 CountType(LTDeviceTouch_EventType type) {
    u32 n = 0;
    for (u32 i = 0; i < s_nEvents; i++) if (s_events[i].type == type) n++;
    return n;
}

/* Test Procs */

static void InfoTestProc(Tilt *tilt) {
    LTDeviceTouch *touch0 = lt_createdeviceobject(LTDeviceTouch, TOUCH0);
    TILT_ASSERT_TRUE(tilt, touch0 != NULL, "Couldn't create LTDeviceTouch TOUCH0");
    LTDeviceTouch_Info info;
    TILT_ASSERT_TRUE(tilt, touch0->API->GetInfo(touch0, &info), "GetInfo failed");
    TILT_ASSERT_TRUE(tilt, 400 == info.nWidth && 300 == info.nHeight && 2 == info.nMaxPoints, "unexpected info %lux%lu, %lu points", LT_Pu32(info.nWidth), LT_Pu32(info.nHeight), LT_Pu32(info.nMaxPoints));
    TILT_ASSERT_TRUE(tilt, ! touch0->API->GetInfo(touch0, NULL), "GetInfo accepted NULL");
    LTDeviceTouch_Sample sample;
    TILT_ASSERT_TRUE(tilt, ! touch0->API->Read(touch0, &sample), "Read worked while powered off");
    TILT_ASSERT_TRUE(tilt, ! touch0->API->IsPoweredOn(touch0), "powered on before PowerOn");
    lt_destroyobject(touch0);

    LTDeviceTouch *touch1 = lt_createdeviceobject(LTDeviceTouch, TOUCH1);
    TILT_ASSERT_TRUE(tilt, touch1 != NULL, "Couldn't create LTDeviceTouch TOUCH1");
    TILT_ASSERT_TRUE(tilt, touch1->API->GetInfo(touch1, &info) && 300 == info.nWidth && 400 == info.nHeight, "swapXY did not swap the size");
    lt_destroyobject(touch1);
}

static void AxisTestProc(Tilt *tilt) {
    s_pTouch = lt_createdeviceobject(LTDeviceTouch, TOUCH1);
    TILT_ASSERT_TRUE(tilt, s_pTouch != NULL, "Couldn't create LTDeviceTouch TOUCH1");
    StartUnit(tilt, "Axis Settings", kLTDeviceTouch_Event_Up, kLTDeviceTouch_Gesture_None);
}

static void AxisCheckTestProc(Tilt *tilt) {
    StopUnit();
    TILT_ASSERT_TRUE(tilt, s_nEvents >= 2, "expected a Down and an Up, got %lu events", LT_Pu32(s_nEvents));
    /* the script touches raw (10,20) on a 400x300 panel: swapXY gives (20,10), then mirrorX on a 300 wide area gives (279,10) */
    TILT_ASSERT_TRUE(tilt, kLTDeviceTouch_Event_Down == s_events[0].type && 279 == s_events[0].nX && 10 == s_events[0].nY,
                     "first event is type %lu at %ld,%ld, expected Down at 279,10", LT_Pu32(s_events[0].type), (long)s_events[0].nX, (long)s_events[0].nY);
    TILT_ASSERT_TRUE(tilt, kLTDeviceTouch_Event_Up == s_events[1].type && 0 == s_events[1].nPoints, "second event is not an Up with no fingers left");
    TILT_ASSERT_TRUE(tilt, s_bReadAtDown && 1 == s_readAtDown.nPoints && 279 == s_readAtDown.points[0].nX && 10 == s_readAtDown.points[0].nY,
                     "Read() inside the Down event did not return the touch");
}

static void GesturesTestProc(Tilt *tilt) {
    s_pTouch = lt_createdeviceobject(LTDeviceTouch, TOUCH0);
    TILT_ASSERT_TRUE(tilt, s_pTouch != NULL, "Couldn't create LTDeviceTouch TOUCH0");
    StartUnit(tilt, "Gestures", kLTDeviceTouch_Event_Gesture, kLTDeviceTouch_Gesture_PinchOut);
}

static void GesturesCheckTestProc(Tilt *tilt) {
    StopUnit();
    static const LTDeviceTouch_Gesture expected[] = {
        kLTDeviceTouch_Gesture_Tap, kLTDeviceTouch_Gesture_Tap, kLTDeviceTouch_Gesture_DoubleTap,
        kLTDeviceTouch_Gesture_SwipeRight, kLTDeviceTouch_Gesture_LongPress, kLTDeviceTouch_Gesture_PinchOut,
    };
    u32 nGesture = 0;
    for (u32 i = 0; i < s_nEvents; i++) {
        if (kLTDeviceTouch_Event_Gesture != s_events[i].type) continue;
        TILT_ASSERT_TRUE(tilt, nGesture < sizeof(expected) / sizeof(expected[0]) && expected[nGesture] == s_events[i].gesture,
                         "gesture %lu is %lu, expected %lu", LT_Pu32(nGesture), LT_Pu32(s_events[i].gesture), LT_Pu32(nGesture < sizeof(expected) / sizeof(expected[0]) ? expected[nGesture] : 0));
        if (kLTDeviceTouch_Gesture_SwipeRight == s_events[i].gesture) TILT_ASSERT_TRUE(tilt, 250 == s_events[i].nX && 50 == s_events[i].nY, "swipe ended at %ld,%ld", (long)s_events[i].nX, (long)s_events[i].nY);
        nGesture++;
    }
    TILT_ASSERT_TRUE(tilt, 6 == nGesture, "expected 6 gestures, got %lu", LT_Pu32(nGesture));
    TILT_ASSERT_TRUE(tilt, 6 == CountType(kLTDeviceTouch_Event_Down), "expected 6 downs, got %lu", LT_Pu32(CountType(kLTDeviceTouch_Event_Down)));
    TILT_ASSERT_TRUE(tilt, 6 == CountType(kLTDeviceTouch_Event_Up), "expected 6 ups, got %lu", LT_Pu32(CountType(kLTDeviceTouch_Event_Up)));
    TILT_ASSERT_TRUE(tilt, 4 == CountType(kLTDeviceTouch_Event_Move), "expected 4 moves, got %lu", LT_Pu32(CountType(kLTDeviceTouch_Event_Move)));
}

static const TiltEngineTest s_tests[] = {
    { InfoTestProc,          "Info",          "Size and point count come from the driver, swapXY swaps them",    0 },
    { AxisTestProc,          "Axis Settings", "Start the TOUCH1 script",                                         0 },
    { AxisCheckTestProc,     "Axis Check",    "swapXY and mirrorX are applied to events and Read",               0 },
    { GesturesTestProc,      "Gestures",      "Start the TOUCH0 script: taps, a swipe, a long press, a pinch",   0 },
    { GesturesCheckTestProc, "Gestures Check","The events and gestures arrive in order",                          0 },
};

static int UnitTestLTDeviceTouchImpl_Run(int argc, const char **argv) {
    s_engine->API->ConfigureTestSuite(s_engine, s_tests, sizeof(s_tests) / sizeof(s_tests[0]), NULL);
    return s_engine->API->RunTestSuite(s_engine, argc, argv);
}

static bool UnitTestLTDeviceTouchImpl_LibInit(void) {
    s_engine = lt_createobject(JiltEngine);
    return s_engine != NULL;
}

static void UnitTestLTDeviceTouchImpl_LibFini(void) {
    lt_destroyobject(s_engine);
}

typedef_LTLIBRARY_ROOT_INTERFACE(UnitTestLTDeviceTouch, 1) LTLIBRARY_EMPTY_INTERFACE;

define_LTLIBRARY_ROOT_INTERFACE(UnitTestLTDeviceTouch, UnitTestLTDeviceTouchImpl_Run, 4096) LTLIBRARY_DEFINITION;

/******************************************************************************
 *  LOG
 ******************************************************************************
 *  08-Dec-26   dwoodward   created
 */
