/*******************************************************************************
 * LT Shell graphics command: gfx
 *
 * Drives LTMediaGraphics from the shell: start/stop it, fill the screen, set the backlight, add named buttons,
 * sliders and switches and print the UI events they produce when touched.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 *******************************************************************************/

#include <lt/LT.h>
#include <lt/media/graphics/LTMediaGraphics.h>
#include <lt/system/shell/LTSystemShell.h>

DEFINE_LTLOG_SECTION("ltshell.gfx");

static struct Statics {
    LTSystemShell   *shell;
    ILTShell        *iShell;
    LTMediaGraphics *graphics;
    LTOThread       *pEventThread;      /* receives the UI events */
    bool             bPrintEvents;
} S;

static const char *LTShellGraphics_EventName(LTMediaGraphics_UiEventId id) {
    switch (id) {
    case kLTMediaGraphics_UiEvent_Pressed:      return "pressed";
    case kLTMediaGraphics_UiEvent_Released:     return "released";
    case kLTMediaGraphics_UiEvent_Clicked:      return "clicked";
    case kLTMediaGraphics_UiEvent_LongPressed:  return "longpressed";
    case kLTMediaGraphics_UiEvent_ValueChanged: return "valuechanged";
    default:                                    return "?";
    }
}

static void LTShellGraphics_UiEventProc(const char *pObjectName, LTMediaGraphics_UiEventId id, s32 nValue, void *pClientData) {
    LT_UNUSED(pClientData);
    if (S.bPrintEvents) LTLOG("event", "%s %s value=%ld", pObjectName, LTShellGraphics_EventName(id), (long)nValue);
}

/* UI events are delivered on the thread that registers for them */
static bool LTShellGraphics_EventThreadInitProc(void) {
    if (S.graphics) S.graphics->API->OnUiEvent(S.graphics, &LTShellGraphics_UiEventProc, NULL, NULL);
    return true;
}

static void LTShellGraphics_EventThreadExitProc(void) {
    if (S.graphics) S.graphics->API->NoUiEvent(S.graphics, &LTShellGraphics_UiEventProc);
}

static void LTShellGraphics_Release(void) {
    if (S.pEventThread) {
        S.pEventThread->API->Terminate(S.pEventThread);
        S.pEventThread->API->WaitUntilFinished(S.pEventThread, LTTime_Infinite());
        lt_destroyobject(S.pEventThread);
        S.pEventThread = NULL;
    }
    if (S.graphics) {
        lt_destroyobject(S.graphics);
        S.graphics = NULL;
    }
}

static bool RequireGraphics(LTShell hShell) {
    if (S.graphics) return true;
    S.iShell->Print(hShell, "graphics not started; use: gfx start\n");
    return false;
}

static int LTShellGraphics_Start(LTShell hShell, int argc, const char *argv[]) {
    LT_UNUSED(argc);
    LT_UNUSED(argv);
    if (S.graphics) { S.iShell->Print(hShell, "already started\n"); return 0; }
    do {
        if (NULL == (S.graphics = lt_createobject(LTMediaGraphics))) break;
        if (NULL == (S.pEventThread = lt_createobject(LTOThread))) break;
        S.pEventThread->API->SetStackSize(S.pEventThread, 2048);
        if (! S.pEventThread->API->StartSynchronous(S.pEventThread, "ShellGfxEvt", &LTShellGraphics_EventThreadInitProc, &LTShellGraphics_EventThreadExitProc)) break;
        S.iShell->Print(hShell, "graphics started\n");
        return 0;
    } while (false);
    LTShellGraphics_Release();
    S.iShell->Print(hShell, "start failed\n");
    return -1;
}

static int LTShellGraphics_Stop(LTShell hShell, int argc, const char *argv[]) {
    LT_UNUSED(argc);
    LT_UNUSED(argv);
    if (! RequireGraphics(hShell)) return -1;
    LTShellGraphics_Release();
    S.iShell->Print(hShell, "graphics stopped\n");
    return 0;
}

static int LTShellGraphics_Info(LTShell hShell, int argc, const char *argv[]) {
    LT_UNUSED(argc);
    LT_UNUSED(argv);
    if (! RequireGraphics(hShell)) return -1;
    LTDeviceDisplay_Info info;
    if (! S.graphics->API->GetInfo(S.graphics, &info)) return -1;
    S.iShell->Print(hShell, "%lux%lu, %lu bytes per pixel\n", LT_Pu32(info.nWidth), LT_Pu32(info.nHeight), LT_Pu32(LTDeviceDisplay_BytesPerPixel(info.pixelFormat)));
    return 0;
}

static int LTShellGraphics_Fill(LTShell hShell, int argc, const char *argv[]) {
    if (argc != 2) { S.iShell->Print(hShell, "Usage: fill <rrggbb hex>\n"); return -1; }
    if (! RequireGraphics(hShell)) return -1;
    u32 nRgb = lt_strtou32(argv[1], NULL, 16);
    if (! S.graphics->API->SetBackgroundColor(S.graphics, nRgb)) return -1;
    if (! S.graphics->API->Refresh(S.graphics, LTTime_Seconds(2))) { S.iShell->Print(hShell, "display did not finish\n"); return -1; }
    return 0;
}

static int LTShellGraphics_Text(LTShell hShell, int argc, const char *argv[]) {
    if (argc < 2) { S.iShell->Print(hShell, "Usage: text <message>   (one word, or quote it)\n"); return -1; }
    if (! RequireGraphics(hShell)) return -1;
    return S.graphics->API->SetText(S.graphics, argv[1]) ? 0 : -1;
}

static int LTShellGraphics_Spinner(LTShell hShell, int argc, const char *argv[]) {
    if (argc != 2) { S.iShell->Print(hShell, "Usage: spinner <on|off>\n"); return -1; }
    if (! RequireGraphics(hShell)) return -1;
    return S.graphics->API->ShowSpinner(S.graphics, 0 == lt_strcmp(argv[1], "on")) ? 0 : -1;
}

static s32 LTShellGraphics_Int(const char *pText) { return lt_strtos32(pText, NULL, 0); }

static int LTShellGraphics_Button(LTShell hShell, int argc, const char *argv[]) {
    if (argc != 7) { S.iShell->Print(hShell, "Usage: button <name> <text> <x> <y> <width> <height>\n"); return -1; }
    if (! RequireGraphics(hShell)) return -1;
    return S.graphics->API->AddButton(S.graphics, argv[1], argv[2], LTShellGraphics_Int(argv[3]), LTShellGraphics_Int(argv[4]), LTShellGraphics_Int(argv[5]), LTShellGraphics_Int(argv[6])) ? 0 : -1;
}

static int LTShellGraphics_Slider(LTShell hShell, int argc, const char *argv[]) {
    if (argc != 9) { S.iShell->Print(hShell, "Usage: slider <name> <x> <y> <width> <height> <min> <max> <value>\n"); return -1; }
    if (! RequireGraphics(hShell)) return -1;
    return S.graphics->API->AddSlider(S.graphics, argv[1], LTShellGraphics_Int(argv[2]), LTShellGraphics_Int(argv[3]), LTShellGraphics_Int(argv[4]), LTShellGraphics_Int(argv[5]),
                                      LTShellGraphics_Int(argv[6]), LTShellGraphics_Int(argv[7]), LTShellGraphics_Int(argv[8])) ? 0 : -1;
}

static int LTShellGraphics_Switch(LTShell hShell, int argc, const char *argv[]) {
    if (argc != 6 && argc != 7) { S.iShell->Print(hShell, "Usage: switch <name> <x> <y> <width> <height> [on]\n"); return -1; }
    if (! RequireGraphics(hShell)) return -1;
    return S.graphics->API->AddSwitch(S.graphics, argv[1], LTShellGraphics_Int(argv[2]), LTShellGraphics_Int(argv[3]), LTShellGraphics_Int(argv[4]), LTShellGraphics_Int(argv[5]),
                                      (7 == argc) && (0 == lt_strcmp(argv[6], "on"))) ? 0 : -1;
}

static int LTShellGraphics_Remove(LTShell hShell, int argc, const char *argv[]) {
    if (argc != 2) { S.iShell->Print(hShell, "Usage: remove <name>\n"); return -1; }
    if (! RequireGraphics(hShell)) return -1;
    return S.graphics->API->RemoveObject(S.graphics, argv[1]) ? 0 : -1;
}

static int LTShellGraphics_Label(LTShell hShell, int argc, const char *argv[]) {
    if (argc != 3) { S.iShell->Print(hShell, "Usage: label <name> <text>\n"); return -1; }
    if (! RequireGraphics(hShell)) return -1;
    return S.graphics->API->SetObjectText(S.graphics, argv[1], argv[2]) ? 0 : -1;
}

static int LTShellGraphics_Set(LTShell hShell, int argc, const char *argv[]) {
    if (argc != 3) { S.iShell->Print(hShell, "Usage: set <name> <value>\n"); return -1; }
    if (! RequireGraphics(hShell)) return -1;
    return S.graphics->API->SetObjectValue(S.graphics, argv[1], LTShellGraphics_Int(argv[2])) ? 0 : -1;
}

static int LTShellGraphics_Events(LTShell hShell, int argc, const char *argv[]) {
    if (argc != 2) { S.iShell->Print(hShell, "Usage: events <on|off>\n"); return -1; }
    S.bPrintEvents = (0 == lt_strcmp(argv[1], "on"));
    return 0;
}

static int LTShellGraphics_Backlight(LTShell hShell, int argc, const char *argv[]) {
    if (argc != 2) { S.iShell->Print(hShell, "Usage: backlight <0-100>\n"); return -1; }
    if (! RequireGraphics(hShell)) return -1;
    u32 nPercent = lt_strtou32(argv[1], NULL, 10);
    if (nPercent > 100 || ! S.graphics->API->SetBacklight(S.graphics, nPercent)) { S.iShell->Print(hShell, "backlight not set\n"); return -1; }
    return 0;
}

static int LTShellGraphics_Help(LTShell hShell, int argc, const char *argv[]);
static const LTSystemShell_CommandDesc GraphicsCommands[] = {
    /* Help must be first in this list */
    { "help",      LTShellGraphics_Help,      "- list supported commands", NULL },
    { "start",     LTShellGraphics_Start,     "- power on the display and start the graphics engine", NULL },
    { "stop",      LTShellGraphics_Stop,      "- stop the graphics engine and power off the display", NULL },
    { "info",      LTShellGraphics_Info,      "- show display size and pixel format", NULL },
    { "fill",      LTShellGraphics_Fill,      "<rrggbb> - fill the screen with a color", NULL },
    { "text",      LTShellGraphics_Text,      "<message> - show text on the screen", NULL },
    { "spinner",   LTShellGraphics_Spinner,   "<on|off> - show or hide a spinner", NULL },
    { "button",    LTShellGraphics_Button,    "<name> <text> <x> <y> <w> <h> - add a named button", NULL },
    { "slider",    LTShellGraphics_Slider,    "<name> <x> <y> <w> <h> <min> <max> <value> - add a named slider", NULL },
    { "switch",    LTShellGraphics_Switch,    "<name> <x> <y> <w> <h> [on] - add a named switch", NULL },
    { "remove",    LTShellGraphics_Remove,    "<name> - remove a named object", NULL },
    { "label",     LTShellGraphics_Label,     "<name> <text> - change a button's text", NULL },
    { "set",       LTShellGraphics_Set,       "<name> <value> - set a slider or switch", NULL },
    { "events",    LTShellGraphics_Events,    "<on|off> - print UI events (touches on named objects) as they happen", NULL },
    { "backlight", LTShellGraphics_Backlight, "<0-100> - set the backlight brightness", NULL },
    { }
};

static int LTShellGraphics_Help(LTShell hShell, int argc, const char *argv[]) {
    LT_UNUSED(argv);
    for (int n = 0; GraphicsCommands[n].pCommand; n++) {
        S.iShell->Print(hShell, "  %9s %s\n", GraphicsCommands[n].pCommand, GraphicsCommands[n].pDescription);
    }
    return (argc < 2) ? 0 : -1;
}

static int LTShellGraphics_Handler(LTShell hShell, int argc, const char *argv[]) {
    int cmd = 0;
    if (argc >= 2) {
        for (int n = 0; GraphicsCommands[n].pCommand; n++) {
            if (0 == lt_strcmp(GraphicsCommands[n].pCommand, argv[1])) { cmd = n; break; }
        }
    }
    return GraphicsCommands[cmd].pCommandProc(hShell, argc - 1, argv + 1);
}

static void LTShell_Help(LTShell hShell, int argc, const char **argv) {
    S.iShell->Print(hShell, "usage: gfx <command> [args]\nCommands:\n");
    (void)LTShellGraphics_Help(hShell, argc, argv);
}

static const LTSystemShell_CommandDesc LTShellGraphics_Commands[] = {
    { "gfx", LTShellGraphics_Handler, "start/stop the graphics engine, fill the screen, set the backlight", LTShell_Help },
};

/*******************************************************************************
 * Library Standard Functions
 ******************************************************************************/
static void LTShellGraphicsImpl_LibFini(void) {
    LTShellGraphics_Release();
    if (S.shell) {
        S.shell->UnregisterCommands(LTShellGraphics_Commands);
        lt_closelibrary(S.shell);
    }
    S = (struct Statics) {};
}

static bool LTShellGraphicsImpl_LibInit(void) {
    S = (struct Statics) {};
    if (NULL == (S.shell = lt_openlibrary(LTSystemShell))) {
        LTLOG("init.fail", "failed to open shell library");
        return false;
    }
    S.shell->RegisterCommands(LTShellGraphics_Commands, sizeof(LTShellGraphics_Commands) / sizeof(LTShellGraphics_Commands[0]));
    S.iShell = lt_getlibraryinterface(ILTShell, S.shell);
    return true;
}

typedef_LTLIBRARY_ROOT_INTERFACE(LTShellGraphics, 1) LTLIBRARY_EMPTY_INTERFACE;
define_LTLIBRARY_ROOT_INTERFACE(LTShellGraphics) LTLIBRARY_DEFINITION;

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  23-Nov-26   dwoodward   created
 */
