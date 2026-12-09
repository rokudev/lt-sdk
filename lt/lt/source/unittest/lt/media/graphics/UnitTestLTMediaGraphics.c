/*******************************************************************************
 * LT Unit Test for LTMediaGraphics
 *
 * Runs LVGL on the default LTDeviceDisplay (LTDriverDisplayRamFB on x86) and checks
 * the rendered pixels by reading them back.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTStdlib.h>
#include <lt/media/graphics/LTMediaGraphics.h>
#include <tilt/JiltEngine.h>

static JiltEngine *s_engine;

enum { kMaxUiEvents = 32 };
typedef struct { char name[16]; LTMediaGraphics_UiEventId id; s32 nValue; } UiEventRecord;
static UiEventRecord s_uiEvents[kMaxUiEvents];
static u32           s_nUiEvents;
static LTMediaGraphics *s_pGfx;

static void UiEventProc(const char *pName, LTMediaGraphics_UiEventId id, s32 nValue, void *pClientData) {
    LT_UNUSED(pClientData);
    if (s_nUiEvents < kMaxUiEvents) {
        UiEventRecord *r = &s_uiEvents[s_nUiEvents++];
        lt_strncpyTerm(r->name, pName, sizeof(r->name));
        r->id = id; r->nValue = nValue;
    }
    if ((kLTMediaGraphics_UiEvent_ValueChanged == id) && (0 == lt_strcmp(pName, "sw"))) s_engine->API->SignalTestCompletion(s_engine, "Touch Events");
}

/* index of the first event for the named object with the id, or -1 */
static s32 FindUiEvent(const char *pName, LTMediaGraphics_UiEventId id) {
    for (u32 i = 0; i < s_nUiEvents; i++) if ((s_uiEvents[i].id == id) && (0 == lt_strcmp(s_uiEvents[i].name, pName))) return (s32)i;
    return -1;
}

/* counts the pixels of the whole display that are not 'expected' */
static bool CountWrongPixels(LTMediaGraphics *gfx, u16 expected, u32 *pnWrong) {
    LTDeviceDisplay_Info info;
    if (! gfx->API->GetInfo(gfx, &info)) return false;
    u16 *pShown = (u16 *)lt_malloc(info.nWidth * info.nHeight * sizeof(u16));
    if (! pShown) return false;
    LTDeviceDisplay_Area whole = { 0, 0, info.nWidth, info.nHeight };
    bool bRead = gfx->API->ReadBack(gfx, &whole, pShown, 0);
    u32 nWrong = 0;
    for (u32 i = 0; bRead && i < info.nWidth * info.nHeight; i++) if (pShown[i] != expected) nWrong++;
    lt_free(pShown);
    *pnWrong = nWrong;
    return bRead;
}

static void SingleInstanceTestProc(Tilt *tilt) {
    LTMediaGraphics *first = lt_createobject(LTMediaGraphics);
    TILT_ASSERT_TRUE(tilt, first != NULL, "first create failed");
    LTMediaGraphics *second = lt_createobject(LTMediaGraphics);
    if (second) lt_destroyobject(second);
    TILT_ASSERT_TRUE(tilt, second == NULL, "second concurrent create succeeded");
    lt_destroyobject(first);

    LTMediaGraphics *again = lt_createobject(LTMediaGraphics);
    TILT_ASSERT_TRUE(tilt, again != NULL, "create after destroy failed");
    lt_destroyobject(again);
}

static void RenderTestProc(Tilt *tilt) {
    LTMediaGraphics *gfx = lt_createobject(LTMediaGraphics);
    TILT_ASSERT_TRUE(tilt, gfx != NULL, "create failed");

    LTDeviceDisplay_Info info;
    TILT_ASSERT_TRUE(tilt, gfx->API->GetInfo(gfx, &info), "GetInfo failed");
    TILT_ASSERT_TRUE(tilt, kLTDeviceDisplay_PixelFormat_RGB565 == info.pixelFormat, "unexpected pixel format");
    TILT_ASSERT_TRUE(tilt, gfx->API->GetLvglDisplay(gfx) != NULL, "no lvgl display");

    static const struct { u32 rgb888; u16 rgb565; } s_colors[] = { { 0xFF0000, 0xF800 }, { 0x00FF00, 0x07E0 }, { 0x0000FF, 0x001F }, { 0xFFFFFF, 0xFFFF } };
    for (u32 i = 0; i < sizeof(s_colors) / sizeof(s_colors[0]); i++) {
        u32 nWrong = 0;
        bool bOk = gfx->API->SetBackgroundColor(gfx, s_colors[i].rgb888) && gfx->API->Refresh(gfx, LTTime_Seconds(2));
        bool bRead = bOk && CountWrongPixels(gfx, s_colors[i].rgb565, &nWrong);
        if (! bOk)   TILT_REPORT_FAILURE(tilt, "color %lx: refresh failed", LT_Pu32(s_colors[i].rgb888));
        else if (! bRead) TILT_REPORT_FAILURE(tilt, "color %lx: read back failed", LT_Pu32(s_colors[i].rgb888));
        else if (nWrong)  TILT_REPORT_FAILURE(tilt, "color %lx: %lu pixels wrong", LT_Pu32(s_colors[i].rgb888), LT_Pu32(nWrong));
    }
    lt_destroyobject(gfx);
}

static void TextAndSpinnerTestProc(Tilt *tilt) {
    LTMediaGraphics *gfx = lt_createobject(LTMediaGraphics);
    TILT_ASSERT_TRUE(tilt, gfx != NULL, "create failed");
    TILT_ASSERT_TRUE(tilt, gfx->API->SetBackgroundColor(gfx, 0x000000) && gfx->API->Refresh(gfx, LTTime_Seconds(2)), "refresh failed");

    /* text and a spinner put some non-background pixels on the display */
    TILT_ASSERT_TRUE(tilt, gfx->API->SetText(gfx, "Hi") && gfx->API->ShowSpinner(gfx, true), "show failed");
    TILT_ASSERT_TRUE(tilt, gfx->API->Refresh(gfx, LTTime_Seconds(2)), "refresh failed");
    u32 nWrong = 0;
    TILT_ASSERT_TRUE(tilt, CountWrongPixels(gfx, 0x0000, &nWrong), "read back failed");
    TILT_ASSERT_TRUE(tilt, nWrong > 0, "nothing drawn");

    /* removing them restores the background */
    TILT_ASSERT_TRUE(tilt, gfx->API->SetText(gfx, NULL) && gfx->API->ShowSpinner(gfx, false), "hide failed");
    TILT_ASSERT_TRUE(tilt, gfx->API->Refresh(gfx, LTTime_Seconds(2)), "refresh failed");
    TILT_ASSERT_TRUE(tilt, CountWrongPixels(gfx, 0x0000, &nWrong), "read back failed");
    TILT_ASSERT_TRUE(tilt, 0 == nWrong, "%lu pixels remain after hiding", LT_Pu32(nWrong));
    lt_destroyobject(gfx);
}

static void TouchEventsTestProc(Tilt *tilt) {
    s_nUiEvents = 0;
    s_pGfx = lt_createobject(LTMediaGraphics);
    TILT_ASSERT_TRUE(tilt, s_pGfx != NULL, "create failed");
    LTDeviceTouch_Info touchInfo;
    TILT_ASSERT_TRUE(tilt, s_pGfx->API->GetTouchInfo(s_pGfx, &touchInfo) && 64 == touchInfo.nWidth && 32 == touchInfo.nHeight, "no touch panel of the display's size");
    s_pGfx->API->OnUiEvent(s_pGfx, &UiEventProc, NULL, tilt);
    /* the touch script presses (10,8) at 300 ms and (48,8) at 700 ms */
    TILT_ASSERT_TRUE(tilt, s_pGfx->API->AddButton(s_pGfx, "go", "Go", 0, 0, 30, 16), "AddButton failed");
    TILT_ASSERT_TRUE(tilt, s_pGfx->API->AddSwitch(s_pGfx, "sw", 34, 0, 28, 16, false), "AddSwitch failed");
    TILT_ASSERT_TRUE(tilt, ! s_pGfx->API->AddButton(s_pGfx, "go", "Again", 0, 16, 30, 16), "a duplicate name was accepted");
    TILT_ASSERT_TRUE(tilt, s_pGfx->API->AddSlider(s_pGfx, "level", 0, 20, 60, 8, 0, 100, 25), "AddSlider failed");
    TILT_ASSERT_TRUE(tilt, s_pGfx->API->SetObjectText(s_pGfx, "go", "Stop") && s_pGfx->API->SetObjectValue(s_pGfx, "level", 75), "SetObjectText or SetObjectValue failed");
    TILT_ASSERT_TRUE(tilt, ! s_pGfx->API->SetObjectValue(s_pGfx, "missing", 1), "a missing object was accepted");
    s_engine->API->DeferTestCompletion(s_engine, LTTime_Seconds(10), NULL, NULL);
}

static void TouchEventsCheckTestProc(Tilt *tilt) {
    s_pGfx->API->NoUiEvent(s_pGfx, &UiEventProc);
    TILT_ASSERT_TRUE(tilt, s_pGfx->API->RemoveObject(s_pGfx, "level") && ! s_pGfx->API->RemoveObject(s_pGfx, "level"), "RemoveObject did not remove once");
    lt_destroyobject(s_pGfx);
    s_pGfx = NULL;
    s32 nPressed = FindUiEvent("go", kLTMediaGraphics_UiEvent_Pressed), nReleased = FindUiEvent("go", kLTMediaGraphics_UiEvent_Released), nClicked = FindUiEvent("go", kLTMediaGraphics_UiEvent_Clicked);
    TILT_ASSERT_TRUE(tilt, nPressed >= 0 && nReleased > nPressed && nClicked > nReleased, "button events out of order or missing: %ld %ld %ld", (long)nPressed, (long)nReleased, (long)nClicked);
    s32 nChanged = FindUiEvent("sw", kLTMediaGraphics_UiEvent_ValueChanged);
    TILT_ASSERT_TRUE(tilt, nChanged >= 0 && 1 == s_uiEvents[nChanged].nValue, "the switch did not report being turned on");
    TILT_ASSERT_TRUE(tilt, FindUiEvent("sw", kLTMediaGraphics_UiEvent_Pressed) >= 0, "no press on the switch");
}

static const TiltEngineTest s_tests[] = {
    { SingleInstanceTestProc, "Single Instance", "a second concurrent create fails; create works again after destroy", 0 },
    { RenderTestProc,         "Render",          "solid background colors reach the display",                          0 },
    { TextAndSpinnerTestProc, "Text And Spinner", "text and spinner draw, and hiding them restores the background",  0 },
    { TouchEventsTestProc,    "Touch Events",     "touches reach named objects and come back as UI events",         0 },
    { TouchEventsCheckTestProc, "Touch Events Check", "button and switch events are right, objects can be removed", 0 },
};

static int UnitTestLTMediaGraphicsImpl_Run(int argc, const char **argv) {
    s_engine->API->ConfigureTestSuite(s_engine, s_tests, sizeof(s_tests) / sizeof(s_tests[0]), NULL);
    return s_engine->API->RunTestSuite(s_engine, argc, argv);
}

static bool UnitTestLTMediaGraphicsImpl_LibInit(void) {
    s_engine = lt_createobject(JiltEngine);
    return s_engine != NULL;
}

static void UnitTestLTMediaGraphicsImpl_LibFini(void) {
    lt_destroyobject(s_engine);
}

typedef_LTLIBRARY_ROOT_INTERFACE(UnitTestLTMediaGraphics, 1) LTLIBRARY_EMPTY_INTERFACE;

define_LTLIBRARY_ROOT_INTERFACE(UnitTestLTMediaGraphics, UnitTestLTMediaGraphicsImpl_Run, 4096) LTLIBRARY_DEFINITION;

/******************************************************************************
 *  LOG
 ******************************************************************************
 *  23-Nov-26   dwoodward   created
 */
