/*******************************************************************************
 * LT Shell touch command: touch
 *
 * Drives LTDeviceTouch from the shell: start and stop it, read the current state and print touch events.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 *******************************************************************************/

#include <lt/LT.h>
#include <lt/device/touch/LTDeviceTouch.h>
#include <lt/system/shell/LTSystemShell.h>

DEFINE_LTLOG_SECTION("ltshell.touch");

static struct Statics {
    LTSystemShell *shell;
    ILTShell      *iShell;
    LTDeviceTouch *touch;
    LTOThread     *pThread;         /* receives the touch events */
    bool           bPrintEvents;
} S;

static const char *LTShellTouch_TypeName(LTDeviceTouch_EventType type) {
    switch (type) {
    case kLTDeviceTouch_Event_Down: return "down";
    case kLTDeviceTouch_Event_Move: return "move";
    case kLTDeviceTouch_Event_Up:   return "up";
    default:                        return "gesture";
    }
}

static const char *LTShellTouch_GestureName(LTDeviceTouch_Gesture gesture) {
    switch (gesture) {
    case kLTDeviceTouch_Gesture_Tap:        return "tap";
    case kLTDeviceTouch_Gesture_DoubleTap:  return "doubletap";
    case kLTDeviceTouch_Gesture_LongPress:  return "longpress";
    case kLTDeviceTouch_Gesture_SwipeLeft:  return "swipeleft";
    case kLTDeviceTouch_Gesture_SwipeRight: return "swiperight";
    case kLTDeviceTouch_Gesture_SwipeUp:    return "swipeup";
    case kLTDeviceTouch_Gesture_SwipeDown:  return "swipedown";
    case kLTDeviceTouch_Gesture_PinchIn:    return "pinchin";
    case kLTDeviceTouch_Gesture_PinchOut:   return "pinchout";
    default:                                return "";
    }
}

static void LTShellTouch_EventProc(const LTDeviceTouch_Event *pEvent, void *pClientData) {
    LT_UNUSED(pClientData);
    if (! S.bPrintEvents) return;
    LTLOG("event", "%s %s id=%lu x=%ld y=%ld fingers=%lu", LTShellTouch_TypeName(pEvent->type), LTShellTouch_GestureName(pEvent->gesture),
          LT_Pu32(pEvent->nPointId), (long)pEvent->nX, (long)pEvent->nY, LT_Pu32(pEvent->nPoints));
}

/* touch events are delivered on the thread that registers for them */
static bool LTShellTouch_ThreadInitProc(void) {
    if (S.touch) S.touch->API->OnTouchEvent(S.touch, &LTShellTouch_EventProc, NULL, NULL);
    return true;
}

static void LTShellTouch_ThreadExitProc(void) {
    if (S.touch) S.touch->API->NoTouchEvent(S.touch, &LTShellTouch_EventProc);
}

static bool RequireTouch(LTShell hShell) {
    if (S.touch) return true;
    S.iShell->Print(hShell, "touch not started; use: touch start\n");
    return false;
}

static void LTShellTouch_Release(void) {
    if (S.pThread) {
        S.pThread->API->Terminate(S.pThread);
        S.pThread->API->WaitUntilFinished(S.pThread, LTTime_Infinite());
        lt_destroyobject(S.pThread);
        S.pThread = NULL;
    }
    if (S.touch) {
        S.touch->API->PowerOff(S.touch);
        lt_destroyobject(S.touch);
        S.touch = NULL;
    }
}

static int LTShellTouch_Start(LTShell hShell, int argc, const char *argv[]) {
    LT_UNUSED(argc);
    LT_UNUSED(argv);
    if (S.touch) { S.iShell->Print(hShell, "already started\n"); return 0; }
    do {
        if (NULL == (S.touch = lt_createdeviceobject(LTDeviceTouch))) break;
        if (NULL == (S.pThread = lt_createobject(LTOThread))) break;
        S.pThread->API->SetStackSize(S.pThread, 2048);
        if (! S.pThread->API->StartSynchronous(S.pThread, "ShellTouch", &LTShellTouch_ThreadInitProc, &LTShellTouch_ThreadExitProc)) break;
        if (! S.touch->API->PowerOn(S.touch)) break;
        S.iShell->Print(hShell, "touch started\n");
        return 0;
    } while (false);
    LTShellTouch_Release();
    S.iShell->Print(hShell, "start failed\n");
    return -1;
}

static int LTShellTouch_Stop(LTShell hShell, int argc, const char *argv[]) {
    LT_UNUSED(argc);
    LT_UNUSED(argv);
    if (! RequireTouch(hShell)) return -1;
    LTShellTouch_Release();
    S.iShell->Print(hShell, "touch stopped\n");
    return 0;
}

static int LTShellTouch_Info(LTShell hShell, int argc, const char *argv[]) {
    LT_UNUSED(argc);
    LT_UNUSED(argv);
    if (! RequireTouch(hShell)) return -1;
    LTDeviceTouch_Info info;
    if (! S.touch->API->GetInfo(S.touch, &info)) return -1;
    S.iShell->Print(hShell, "%lux%lu, up to %lu fingers\n", LT_Pu32(info.nWidth), LT_Pu32(info.nHeight), LT_Pu32(info.nMaxPoints));
    return 0;
}

static int LTShellTouch_Read(LTShell hShell, int argc, const char *argv[]) {
    LT_UNUSED(argc);
    LT_UNUSED(argv);
    if (! RequireTouch(hShell)) return -1;
    LTDeviceTouch_Sample sample;
    if (! S.touch->API->Read(S.touch, &sample)) { S.iShell->Print(hShell, "read failed\n"); return -1; }
    S.iShell->Print(hShell, "%lu finger(s) down\n", LT_Pu32(sample.nPoints));
    for (u32 i = 0; i < sample.nPoints; i++) S.iShell->Print(hShell, "  id %lu at %ld,%ld\n", LT_Pu32(sample.points[i].nId), (long)sample.points[i].nX, (long)sample.points[i].nY);
    return 0;
}

static int LTShellTouch_Events(LTShell hShell, int argc, const char *argv[]) {
    if (argc != 2) { S.iShell->Print(hShell, "Usage: events <on|off>\n"); return -1; }
    S.bPrintEvents = (0 == lt_strcmp(argv[1], "on"));
    return 0;
}

static int LTShellTouch_Help(LTShell hShell, int argc, const char *argv[]);
static const LTSystemShell_CommandDesc TouchCommands[] = {
    /* Help must be first in this list */
    { "help",   LTShellTouch_Help,   "- list supported commands", NULL },
    { "start",  LTShellTouch_Start,  "- power on the touch panel and start reporting", NULL },
    { "stop",   LTShellTouch_Stop,   "- stop reporting and power off the panel", NULL },
    { "info",   LTShellTouch_Info,   "- show the touch area size and finger count", NULL },
    { "read",   LTShellTouch_Read,   "- show where the fingers are right now", NULL },
    { "events", LTShellTouch_Events, "<on|off> - print touch events and gestures as they happen", NULL },
    { }
};

static int LTShellTouch_Help(LTShell hShell, int argc, const char *argv[]) {
    LT_UNUSED(argv);
    for (int n = 0; TouchCommands[n].pCommand; n++) S.iShell->Print(hShell, "  %9s %s\n", TouchCommands[n].pCommand, TouchCommands[n].pDescription);
    return (argc < 2) ? 0 : -1;
}

static int LTShellTouch_Handler(LTShell hShell, int argc, const char *argv[]) {
    int cmd = 0;
    if (argc >= 2) {
        for (int n = 0; TouchCommands[n].pCommand; n++) if (0 == lt_strcmp(TouchCommands[n].pCommand, argv[1])) { cmd = n; break; }
    }
    return TouchCommands[cmd].pCommandProc(hShell, argc - 1, argv + 1);
}

static void LTShell_Help(LTShell hShell, int argc, const char **argv) {
    S.iShell->Print(hShell, "usage: touch <command> [args]\nCommands:\n");
    (void)LTShellTouch_Help(hShell, argc, argv);
}

static const LTSystemShell_CommandDesc LTShellTouch_Commands[] = {
    { "touch", LTShellTouch_Handler, "start and stop the touch panel and print what it reports", LTShell_Help },
};

/*******************************************************************************
 * Library Standard Functions
 ******************************************************************************/
static void LTShellTouchImpl_LibFini(void) {
    LTShellTouch_Release();
    if (S.shell) {
        S.shell->UnregisterCommands(LTShellTouch_Commands);
        lt_closelibrary(S.shell);
    }
    S = (struct Statics) {};
}

static bool LTShellTouchImpl_LibInit(void) {
    S = (struct Statics) {};
    if (NULL == (S.shell = lt_openlibrary(LTSystemShell))) {
        LTLOG("init.fail", "failed to open shell library");
        return false;
    }
    S.shell->RegisterCommands(LTShellTouch_Commands, sizeof(LTShellTouch_Commands) / sizeof(LTShellTouch_Commands[0]));
    S.iShell = lt_getlibraryinterface(ILTShell, S.shell);
    return true;
}

typedef_LTLIBRARY_ROOT_INTERFACE(LTShellTouch, 1) LTLIBRARY_EMPTY_INTERFACE;
define_LTLIBRARY_ROOT_INTERFACE(LTShellTouch) LTLIBRARY_DEFINITION;

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  08-Dec-26   dwoodward   created
 */
