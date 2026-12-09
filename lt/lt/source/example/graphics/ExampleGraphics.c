/*******************************************************************************
 * ExampleGraphics - touch demo for LTMediaGraphics.
 *
 * Shows three color buttons, a brightness slider and a Quit button.  Touching a color button changes the
 * background and the message, the slider sets the backlight, and Quit ends the program.  UI events arrive
 * through one LTEvent, which carries the name each object was given when it was added.
 *
 * usage: ExampleGraphics [seconds to run, default 60]
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 *******************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTCountingSemaphore.h>
#include <lt/core/LTStdlib.h>
#include <lt/media/graphics/LTMediaGraphics.h>

DEFINE_LTLOG_SECTION("example.gfx");

static LTMediaGraphics     *s_pGfx;
static LTCountingSemaphore *s_pQuit;

/* called for every UI event on any named object; it runs on the event thread below */
static void ExampleGraphics_UiEventProc(const char *pObjectName, LTMediaGraphics_UiEventId id, s32 nValue, void *pClientData) {
    LT_UNUSED(pClientData);
    LTLOG("event", "%s event %lu value %ld", pObjectName, LT_Pu32((u32)id), (long)nValue);
    if (kLTMediaGraphics_UiEvent_Clicked == id) {
        u32 nColor = 0;
        if      (0 == lt_strcmp(pObjectName, "red"))   nColor = 0x802020;
        else if (0 == lt_strcmp(pObjectName, "green")) nColor = 0x208020;
        else if (0 == lt_strcmp(pObjectName, "blue"))  nColor = 0x202080;
        else if (0 == lt_strcmp(pObjectName, "quit"))  { s_pQuit->API->Signal(s_pQuit); return; }
        if (nColor) {
            s_pGfx->API->SetBackgroundColor(s_pGfx, nColor);
            char text[32];
            lt_snprintf(text, sizeof(text), "You touched %s", pObjectName);
            s_pGfx->API->SetText(s_pGfx, text);
        }
    } else if ((kLTMediaGraphics_UiEvent_ValueChanged == id) && (0 == lt_strcmp(pObjectName, "level"))) {
        s_pGfx->API->SetBacklight(s_pGfx, (u32)nValue);
    }
}

/* events are delivered on the thread that registers for them, so the example gives them a thread of their own */
static bool ExampleGraphics_EventThreadInitProc(void) {
    s_pGfx->API->OnUiEvent(s_pGfx, &ExampleGraphics_UiEventProc, NULL, NULL);
    return true;
}

static void ExampleGraphics_EventThreadExitProc(void) {
    s_pGfx->API->NoUiEvent(s_pGfx, &ExampleGraphics_UiEventProc);
}

static int ExampleGraphics_Main(int argc, const char **argv) {
    u32 nSeconds = (argc > 2) ? lt_strtou32(argv[2], NULL, 10) : 60;       /* argv[0] is the platform and argv[1] the program */

    s_pGfx = lt_createobject(LTMediaGraphics);
    if (! s_pGfx) {
        lt_consoleprint("ExampleGraphics: could not start graphics (is a display configured?)\n");
        return -1;
    }
    LTDeviceTouch_Info touch;
    if (! s_pGfx->API->GetTouchInfo(s_pGfx, &touch)) lt_consoleprint("ExampleGraphics: no touch panel, so the buttons will not respond\n");

    LTDeviceDisplay_Info display;
    s_pGfx->API->GetInfo(s_pGfx, &display);
    s32 nWidth = (s32)display.nWidth, nHeight = (s32)display.nHeight;
    s32 nButtonWidth = (nWidth - 4 * 10) / 3, nButtonHeight = nHeight / 8;

    s_pGfx->API->SetBackgroundColor(s_pGfx, 0x101030);
    s_pGfx->API->SetText(s_pGfx, "Touch a button");
    s_pGfx->API->AddButton(s_pGfx, "red",   "Red",   10,                              10, nButtonWidth, nButtonHeight);
    s_pGfx->API->AddButton(s_pGfx, "green", "Green", 20 + nButtonWidth,               10, nButtonWidth, nButtonHeight);
    s_pGfx->API->AddButton(s_pGfx, "blue",  "Blue",  30 + 2 * nButtonWidth,           10, nButtonWidth, nButtonHeight);
    s_pGfx->API->AddSlider(s_pGfx, "level", 30, nHeight - 2 * nButtonHeight - 20, nWidth - 60, nButtonHeight / 2, 10, 100, 100);
    s_pGfx->API->AddButton(s_pGfx, "quit",  "Quit",  (nWidth - nButtonWidth) / 2, nHeight - nButtonHeight - 10, nButtonWidth, nButtonHeight);

    LTOThread *pEventThread = lt_createobject(LTOThread);
    s_pQuit = lt_createobject(LTCountingSemaphore);
    if (pEventThread && s_pQuit) {
        s_pQuit->API->Init(s_pQuit, 1, 0);
        pEventThread->API->SetStackSize(pEventThread, 3072);
        if (pEventThread->API->StartSynchronous(pEventThread, "GfxExample", &ExampleGraphics_EventThreadInitProc, &ExampleGraphics_EventThreadExitProc)) {
            LTLOG("start", "running for up to %lu seconds; touch Quit to end it", LT_Pu32(nSeconds));
            bool bQuit = s_pQuit->API->Wait(s_pQuit, LTTime_Seconds(nSeconds));      /* until Quit is touched or the time is up */
            LTLOG("end", "%s", bQuit ? "Quit was touched" : "time ran out");
            pEventThread->API->Terminate(pEventThread);
            pEventThread->API->WaitUntilFinished(pEventThread, LTTime_Infinite());
        }
    }
    lt_destroyobject(pEventThread);
    lt_destroyobject(s_pQuit);
    lt_destroyobject(s_pGfx);
    return 0;
}

define_LTLIBRARY_APPLICATION(ExampleGraphics, 1, 4096); /* (appName, version, stackSize): creating LTMediaGraphics powers up the panel on this stack */

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  23-Nov-26   dwoodward   created
 *  08-Dec-26   dwoodward   touch demo
 */
