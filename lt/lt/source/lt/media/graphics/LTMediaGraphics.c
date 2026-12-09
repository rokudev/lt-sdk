/******************************************************************************
 * lt/source/lt/media/graphics/LTMediaGraphics.c
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTMutex.h>
#include <lt/core/LTCountingSemaphore.h>
#include <lt/core/LTThread.h>
#include <lt/core/LTStdlib.h>
#include <lt/device/display/LTDeviceDisplay.h>
#include <lt/media/graphics/LTMediaGraphics.h>
#include <lt/device/touch/LTDeviceTouch.h>
#include "lvgl.h"

/*___________________________
  LTMediaGraphics #defines */
DEFINE_LTLOG_SECTION("lt.media.gfx");

#define LTMEDIAGRAPHICS_RENDER_STACKSIZE    (8192)
#define LTMEDIAGRAPHICS_EVENT_STACKSIZE     (2048)
#define LTMEDIAGRAPHICS_TICK_MS             (5)     /* how often the render thread runs lv_timer_handler */
#define LTMEDIAGRAPHICS_BUFFER_DIVISOR      (10)    /* each render buffer holds 1/10 of the screen */
#define LTMEDIAGRAPHICS_INDEV_PERIOD_MS     (10)    /* how often LVGL reads the touch panel */

/* object name, event id, value */
static const LTArgsDescriptor s_uiEventArgs = { 3, { kLTArgType_charstar, kLTArgType_u32, kLTArgType_s32 } };

/*______________________________
  typedef_LTObjectImpl members */
typedef_LTObjectImpl(LTMediaGraphics, LTMediaGraphicsImpl) {
    LTMutex               * pMutex;           /* guards all LVGL calls */
    LTMutex               * pCallMutex;       /* one job for the render thread at a time */
    LTCountingSemaphore   * pJobDone;         /* given by the render thread when its job is finished */
    LTDeviceDisplay       * pDisplay;
    LTDeviceDisplay_Info    info;
    LTOThread             * pRenderThread;    /* runs lv_timer_handler */
    LTOThread             * pEventThread;     /* receives flush-done and releases LVGL's flush wait */
    lv_display_t          * pLvDisplay;
    LTDeviceTouch         * pTouch;           /* NULL on a system without a touch panel */
    lv_indev_t            * pIndev;
    s32                     nLastTouchX, nLastTouchY;
    ILTEvent              * iUiEvent;
    LTEvent                 hUiEvent;
    lv_obj_t              * pLabel;           /* created by SetText */
    lv_obj_t              * pSpinner;         /* created by ShowSpinner */
    void                  * pRenderBuffer[2];
    LTAtomic                nFlushesPending;
    u32                     nBufferBytes;
    bool                    bLvglInitialized;
    bool                    bPoweredOn;
} LTOBJECT_API;

/* LVGL has global state and its callbacks carry no instance pointer, so a single instance is allowed
   and these refer to it. */
static LTAtomic                 s_inUse;
static LTMediaGraphicsImpl    * s_pGraphics = NULL;

/*_____________________
  LVGL callbacks      */

/* Rounds areas LVGL is about to redraw outward to the display's flush alignment. */
static void LTMediaGraphicsImpl_InvalidateAreaProc(lv_event_t *pEvent) {
    LTMediaGraphicsImpl *gfx = (LTMediaGraphicsImpl *)lv_event_get_user_data(pEvent);
    lv_area_t *pArea = (lv_area_t *)lv_event_get_param(pEvent);
    int32_t nAlignX = gfx->info.nFlushAlignX ? (int32_t)gfx->info.nFlushAlignX : 1;
    int32_t nAlignY = gfx->info.nFlushAlignY ? (int32_t)gfx->info.nFlushAlignY : 1;
    int32_t nLastX = (int32_t)gfx->info.nWidth - 1, nLastY = (int32_t)gfx->info.nHeight - 1;
    int32_t nX2 = ((pArea->x2 / nAlignX) + 1) * nAlignX - 1, nY2 = ((pArea->y2 / nAlignY) + 1) * nAlignY - 1;
    pArea->x1 = (pArea->x1 / nAlignX) * nAlignX;
    pArea->y1 = (pArea->y1 / nAlignY) * nAlignY;
    pArea->x2 = (nX2 > nLastX) ? nLastX : nX2;
    pArea->y2 = (nY2 > nLastY) ? nLastY : nY2;
}

static uint32_t LTMediaGraphicsImpl_TickProc(void) {
    return (uint32_t)LTTime_GetMilliseconds(LT_GetCore()->GetKernelTime());
}

static void LTMediaGraphicsImpl_FlushWaitProc(lv_display_t *pLvDisplay) {
    LT_UNUSED(pLvDisplay);
    LT_GetCore()->GetCurrentThreadObject()->API->Sleep(LTTime_Milliseconds(1));
}

static void LTMediaGraphicsImpl_FlushProc(lv_display_t *pLvDisplay, const lv_area_t *pLvArea, uint8_t *pPixels) {
    LTMediaGraphicsImpl *gfx = (LTMediaGraphicsImpl *)lv_display_get_user_data(pLvDisplay);
    LTDeviceDisplay_Area area = { (u32)pLvArea->x1, (u32)pLvArea->y1, (u32)lv_area_get_width(pLvArea), (u32)lv_area_get_height(pLvArea) };
    LTAtomic_FetchAdd(&gfx->nFlushesPending, 1);
    if (! gfx->pDisplay->API->Flush(gfx->pDisplay, &area, pPixels, area.nWidth * LTDeviceDisplay_BytesPerPixel(gfx->info.pixelFormat))) {
        LTLOG_YELLOWALERT("flush.fail", NULL);
        LTAtomic_FetchSubtract(&gfx->nFlushesPending, 1);
        lv_display_flush_ready(pLvDisplay);
    }
}

static void LTMediaGraphicsImpl_FlushDoneProc(bool bSuccess, void *pClientData) {
    LTMediaGraphicsImpl *gfx = (LTMediaGraphicsImpl *)pClientData;
    if (! bSuccess) LTLOG_YELLOWALERT("flush.done.fail", NULL);
    LTAtomic_FetchSubtract(&gfx->nFlushesPending, 1);
    lv_display_flush_ready(gfx->pLvDisplay);
}

/* LVGL asks for the touch state; the position of the last touch is kept so a release still has one */
static void LTMediaGraphicsImpl_TouchReadProc(lv_indev_t *pIndev, lv_indev_data_t *pData) {
    LTMediaGraphicsImpl *gfx = (LTMediaGraphicsImpl *)lv_indev_get_user_data(pIndev);
    LTDeviceTouch_Sample sample;
    if (gfx->pTouch->API->Read(gfx->pTouch, &sample) && (sample.nPoints > 0)) {
        gfx->nLastTouchX = sample.points[0].nX;
        gfx->nLastTouchY = sample.points[0].nY;
        pData->state = LV_INDEV_STATE_PRESSED;
    } else {
        pData->state = LV_INDEV_STATE_RELEASED;
    }
    pData->point.x = gfx->nLastTouchX;
    pData->point.y = gfx->nLastTouchY;
}

/* turns an LVGL event on a named object into the one LTEvent clients receive */
static void LTMediaGraphicsImpl_UiEventProc(lv_event_t *pEvent) {
    LTMediaGraphicsImpl *gfx = (LTMediaGraphicsImpl *)lv_event_get_user_data(pEvent);
    lv_obj_t *pObject = (lv_obj_t *)lv_event_get_target(pEvent);
    const char *pName = lv_obj_get_name(pObject);
    LTMediaGraphics_UiEventId id;
    s32 nValue = 0;
    if (! pName) return;
    switch (lv_event_get_code(pEvent)) {
    case LV_EVENT_PRESSED:       id = kLTMediaGraphics_UiEvent_Pressed;      break;
    case LV_EVENT_RELEASED:      id = kLTMediaGraphics_UiEvent_Released;     break;
    case LV_EVENT_CLICKED:       id = kLTMediaGraphics_UiEvent_Clicked;      break;
    case LV_EVENT_LONG_PRESSED:  id = kLTMediaGraphics_UiEvent_LongPressed;  break;
    case LV_EVENT_VALUE_CHANGED:
        id = kLTMediaGraphics_UiEvent_ValueChanged;
        nValue = lv_obj_check_type(pObject, &lv_slider_class) ? lv_slider_get_value(pObject) : (lv_obj_has_state(pObject, LV_STATE_CHECKED) ? 1 : 0);
        break;
    default: return;
    }
    gfx->iUiEvent->NotifyEvent(gfx->hUiEvent, pName, (u32)id, nValue);
}

static void LTMediaGraphicsImpl_UiDispatchProc(LTEvent hEvent, void *proc, LTArgs *args, void *pClientData) {
    LT_UNUSED(hEvent);
    ((LTMediaGraphics_UiEventProc *)proc)(LTArgs_charstarAt(0, args), (LTMediaGraphics_UiEventId)LTArgs_u32At(1, args), LTArgs_s32At(2, args), pClientData);
}

/*_____________________
  Thread procedures   */

static bool LTMediaGraphicsImpl_EventThreadInitProc(void) {
    /* flush-done notifications are delivered on the thread that registers for them */
    if (s_pGraphics) s_pGraphics->pDisplay->API->OnFlushDone(s_pGraphics->pDisplay, &LTMediaGraphicsImpl_FlushDoneProc, NULL, s_pGraphics);
    return true;
}

static void LTMediaGraphicsImpl_EventThreadExitProc(void) {
    if (s_pGraphics) s_pGraphics->pDisplay->API->NoFlushDone(s_pGraphics->pDisplay, &LTMediaGraphicsImpl_FlushDoneProc);
}

static void LTMediaGraphicsImpl_RenderTimerProc(void *pClientData) {
    LTMediaGraphicsImpl *gfx = (LTMediaGraphicsImpl *)pClientData;
    gfx->pMutex->API->Lock(gfx->pMutex);
    lv_timer_handler();
    gfx->pMutex->API->Unlock(gfx->pMutex);
}

/* LVGL is set up and torn down on the render thread, whose stack is sized for it; the thread that creates
   or destroys this object may have a very small one. */
static bool LTMediaGraphicsImpl_RenderThreadInitProc(void) {
    LTMediaGraphicsImpl *gfx = s_pGraphics;
    if (! gfx) return false;
    lv_init();
    gfx->bLvglInitialized = true;
    lv_tick_set_cb(&LTMediaGraphicsImpl_TickProc);
    if (NULL == (gfx->pLvDisplay = lv_display_create((int32_t)gfx->info.nWidth, (int32_t)gfx->info.nHeight))) return false;
    lv_display_set_user_data(gfx->pLvDisplay, gfx);
    lv_display_set_color_format(gfx->pLvDisplay, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(gfx->pLvDisplay, &LTMediaGraphicsImpl_FlushProc);
    lv_display_set_flush_wait_cb(gfx->pLvDisplay, &LTMediaGraphicsImpl_FlushWaitProc);
    lv_display_add_event_cb(gfx->pLvDisplay, &LTMediaGraphicsImpl_InvalidateAreaProc, LV_EVENT_INVALIDATE_AREA, gfx);
    lv_display_set_buffers(gfx->pLvDisplay, gfx->pRenderBuffer[0], gfx->pRenderBuffer[1], gfx->nBufferBytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    if (gfx->pTouch) {
        if (NULL == (gfx->pIndev = lv_indev_create())) return false;
        lv_indev_set_type(gfx->pIndev, LV_INDEV_TYPE_POINTER);
        lv_indev_set_user_data(gfx->pIndev, gfx);
        lv_indev_set_read_cb(gfx->pIndev, &LTMediaGraphicsImpl_TouchReadProc);
        lv_indev_set_display(gfx->pIndev, gfx->pLvDisplay);
        lv_timer_set_period(lv_indev_get_read_timer(gfx->pIndev), LTMEDIAGRAPHICS_INDEV_PERIOD_MS);
    }
    gfx->pRenderThread->API->SetTimer(gfx->pRenderThread, LTTime_Milliseconds(LTMEDIAGRAPHICS_TICK_MS), &LTMediaGraphicsImpl_RenderTimerProc, NULL, gfx);
    return true;
}

static void LTMediaGraphicsImpl_RenderThreadExitProc(void) {
    LTMediaGraphicsImpl *gfx = s_pGraphics;
    if (gfx && gfx->bLvglInitialized) {
        lv_deinit();     /* also deletes the lv_display_t and the input device */
        gfx->pLvDisplay = NULL;
        gfx->pIndev = NULL;
        gfx->bLvglInitialized = false;
    }
}

static void LTMediaGraphicsImpl_StopThread(LTOThread **ppThread) {
    LTOThread *pThread = *ppThread;
    if (! pThread) return;
    *ppThread = NULL;
    pThread->API->Terminate(pThread);
    pThread->API->WaitUntilFinished(pThread, LTTime_Infinite());
    lt_destroyobject(pThread);
}

/*_____________________
  Jobs for the render thread

  LVGL runs deep call chains and the callers of this library (the shell, for one) have small stacks, so
  everything that calls into LVGL on a client's behalf runs on the render thread. */

typedef enum { kJob_Background, kJob_Text, kJob_Spinner, kJob_Refresh, kJob_AddButton, kJob_AddSlider, kJob_AddSwitch, kJob_Remove, kJob_SetObjectText, kJob_SetObjectValue } LTMediaGraphicsImpl_JobType;

typedef struct {
    LTMediaGraphicsImpl           *gfx;
    LTMediaGraphicsImpl_JobType    type;
    u32                            nValue;      /* the color, or the spinner on/off */
    const char                    *pText;
    const char                    *pName;       /* the object a job is about */
    s32                            n[7];        /* x, y, width, height, then a slider's min, max and value */
    bool                           bResult;
} LTMediaGraphicsImpl_Job;

static void LTMediaGraphicsImpl_JobProc(void *pClientData) {
    LTMediaGraphicsImpl_Job *job = (LTMediaGraphicsImpl_Job *)pClientData;
    LTMediaGraphicsImpl *gfx = job->gfx;
    gfx->pMutex->API->Lock(gfx->pMutex);
    lv_obj_t *pScreen = lv_display_get_screen_active(gfx->pLvDisplay);
    job->bResult = true;
    switch (job->type) {
    case kJob_Background:
        lv_obj_set_style_bg_color(pScreen, lv_color_make((uint8_t)(job->nValue >> 16), (uint8_t)(job->nValue >> 8), (uint8_t)job->nValue), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(pScreen, LV_OPA_COVER, LV_PART_MAIN);
        break;
    case kJob_Text:
        if (! job->pText) {
            if (gfx->pLabel) { lv_obj_delete(gfx->pLabel); gfx->pLabel = NULL; }
            break;
        }
        if (! gfx->pLabel) {
            gfx->pLabel = lv_label_create(pScreen);
            if (gfx->pLabel) lv_obj_align(gfx->pLabel, LV_ALIGN_CENTER, 0, -30);
        }
        if (gfx->pLabel) lv_label_set_text(gfx->pLabel, job->pText);
        job->bResult = (gfx->pLabel != NULL);
        break;
    case kJob_Spinner:
        if (! job->nValue) {
            if (gfx->pSpinner) { lv_obj_delete(gfx->pSpinner); gfx->pSpinner = NULL; }
        } else if (! gfx->pSpinner) {
            gfx->pSpinner = lv_spinner_create(pScreen);
            if (gfx->pSpinner) {
                lv_obj_set_size(gfx->pSpinner, 60, 60);
                lv_obj_align(gfx->pSpinner, LV_ALIGN_CENTER, 0, 30);
            }
        }
        job->bResult = ! job->nValue || (gfx->pSpinner != NULL);
        break;
    case kJob_Refresh:
        lv_refr_now(gfx->pLvDisplay);
        break;
    case kJob_AddButton:
    case kJob_AddSlider:
    case kJob_AddSwitch: {
        if (! job->pName || lv_obj_find_by_name(pScreen, job->pName)) { job->bResult = false; break; }    /* names are unique */
        lv_obj_t *pObject = (kJob_AddButton == job->type) ? lv_button_create(pScreen) : (kJob_AddSlider == job->type) ? lv_slider_create(pScreen) : lv_switch_create(pScreen);
        if (! pObject) { job->bResult = false; break; }
        lv_obj_set_pos(pObject, job->n[0], job->n[1]);
        lv_obj_set_size(pObject, job->n[2], job->n[3]);
        if (kJob_AddButton == job->type) {
            lv_obj_t *pLabel = lv_label_create(pObject);
            if (pLabel) { lv_label_set_text(pLabel, job->pText ? job->pText : ""); lv_obj_center(pLabel); }
        } else if (kJob_AddSlider == job->type) {
            lv_slider_set_range(pObject, job->n[4], job->n[5]);
            lv_slider_set_value(pObject, job->n[6], LV_ANIM_OFF);
        } else if (job->nValue) {
            lv_obj_add_state(pObject, LV_STATE_CHECKED);
        }
        lv_obj_set_name(pObject, job->pName);
        lv_obj_add_event_cb(pObject, &LTMediaGraphicsImpl_UiEventProc, LV_EVENT_ALL, gfx);
        break;
    }
    case kJob_Remove:
    case kJob_SetObjectText:
    case kJob_SetObjectValue: {
        lv_obj_t *pObject = job->pName ? lv_obj_find_by_name(pScreen, job->pName) : NULL;
        if (! pObject) { job->bResult = false; break; }
        if (kJob_Remove == job->type) {
            lv_obj_delete(pObject);
        } else if (kJob_SetObjectText == job->type) {
            lv_obj_t *pLabel = lv_obj_check_type(pObject, &lv_label_class) ? pObject : lv_obj_get_child(pObject, 0);
            if (pLabel && lv_obj_check_type(pLabel, &lv_label_class)) lv_label_set_text(pLabel, job->pText ? job->pText : "");
            else job->bResult = false;
        } else if (lv_obj_check_type(pObject, &lv_slider_class)) {
            lv_slider_set_value(pObject, (int32_t)job->nValue, LV_ANIM_OFF);
        } else if (lv_obj_check_type(pObject, &lv_switch_class)) {
            if (job->nValue) lv_obj_add_state(pObject, LV_STATE_CHECKED); else lv_obj_remove_state(pObject, LV_STATE_CHECKED);
        } else {
            job->bResult = false;
        }
        break;
    }
    }
    gfx->pMutex->API->Unlock(gfx->pMutex);
    gfx->pJobDone->API->Signal(gfx->pJobDone);
}

/* runs a job on the render thread and waits for it */
static bool LTMediaGraphicsImpl_RunJobStruct(LTMediaGraphicsImpl *gfx, LTMediaGraphicsImpl_Job *pJob) {
    LTMediaGraphicsImpl_Job job = *pJob;
    gfx->pCallMutex->API->Lock(gfx->pCallMutex);
    bool bOK = gfx->pRenderThread->API->QueueTaskProc(gfx->pRenderThread, &LTMediaGraphicsImpl_JobProc, NULL, &job)
            && gfx->pJobDone->API->Wait(gfx->pJobDone, LTTime_Infinite());
    gfx->pCallMutex->API->Unlock(gfx->pCallMutex);
    return bOK && job.bResult;
}

static bool LTMediaGraphicsImpl_RunJob(LTMediaGraphicsImpl *gfx, LTMediaGraphicsImpl_JobType type, u32 nValue, const char *pText) {
    LTMediaGraphicsImpl_Job job = { .gfx = gfx, .type = type, .nValue = nValue, .pText = pText };
    return LTMediaGraphicsImpl_RunJobStruct(gfx, &job);
}

/*_____________________
  Construct/Destruct  */

static void LTMediaGraphicsImpl_DestructObject(LTMediaGraphicsImpl *gfx) {
    LTMediaGraphicsImpl_StopThread(&gfx->pRenderThread);
    LTMediaGraphicsImpl_StopThread(&gfx->pEventThread);
    if (gfx->pTouch) {
        gfx->pTouch->API->PowerOff(gfx->pTouch);
        lt_destroyobject(gfx->pTouch);
    }
    lt_destroyhandle(gfx->hUiEvent);
    for (u32 i = 0; i < 2; i++) if (gfx->pRenderBuffer[i]) lt_free(gfx->pRenderBuffer[i]);
    if (gfx->pDisplay) {
        if (gfx->bPoweredOn) gfx->pDisplay->API->PowerOff(gfx->pDisplay);
        lt_destroyobject(gfx->pDisplay);
    }
    if (gfx->pMutex) lt_destroyobject(gfx->pMutex);
    if (gfx->pCallMutex) lt_destroyobject(gfx->pCallMutex);
    if (gfx->pJobDone) lt_destroyobject(gfx->pJobDone);
    if (s_pGraphics == gfx) {
        s_pGraphics = NULL;
        LTAtomic_Store(&s_inUse, 0);
    }
}

static bool LTMediaGraphicsImpl_ConstructObject(LTMediaGraphicsImpl *gfx) {
    if (LTAtomic_Exchange(&s_inUse, 1)) {
        LTLOG_YELLOWALERT("construct.busy", "only one LTMediaGraphics may exist");
        return false;
    }
    s_pGraphics = gfx;
    do {
        if (NULL == (gfx->pMutex = lt_createobject(LTMutex))) break;
        if (NULL == (gfx->pCallMutex = lt_createobject(LTMutex))) break;
        if (NULL == (gfx->pJobDone = lt_createobject(LTCountingSemaphore))) break;
        gfx->pJobDone->API->Init(gfx->pJobDone, 1, 0);
        if (NULL == (gfx->pDisplay = lt_createdeviceobject(LTDeviceDisplay))) { LTLOG_YELLOWALERT("construct.nodisplay", NULL); break; }
        if (! gfx->pDisplay->API->GetInfo(gfx->pDisplay, &gfx->info)) break;
        if (kLTDeviceDisplay_PixelFormat_RGB565 != gfx->info.pixelFormat) { LTLOG_YELLOWALERT("construct.format", NULL); break; }
        if (! gfx->pDisplay->API->PowerOn(gfx->pDisplay)) break;
        gfx->bPoweredOn = true;

        if (LTHANDLE_INVALID == (gfx->hUiEvent = LT_GetCore()->CreateEvent(&s_uiEventArgs, &LTMediaGraphicsImpl_UiDispatchProc, NULL, NULL, NULL))) break;
        gfx->iUiEvent = lt_gethandleinterface(ILTEvent, gfx->hUiEvent);

        /* touch is optional: a system without a touch panel still gets a display */
        if (NULL != (gfx->pTouch = lt_createdeviceobject(LTDeviceTouch)) && ! gfx->pTouch->API->PowerOn(gfx->pTouch)) {
            LTLOG_YELLOWALERT("construct.touch", "touch panel would not power on; continuing without it");
            lt_destroyobject(gfx->pTouch);
            gfx->pTouch = NULL;
        }

        u32 nRows = gfx->info.nHeight / LTMEDIAGRAPHICS_BUFFER_DIVISOR;
        if (nRows < 1) nRows = 1;
        u32 nBufferBytes = gfx->nBufferBytes = gfx->info.nWidth * nRows * LTDeviceDisplay_BytesPerPixel(gfx->info.pixelFormat);
        if (NULL == (gfx->pRenderBuffer[0] = lt_malloc(nBufferBytes))) break;
        if (NULL == (gfx->pRenderBuffer[1] = lt_malloc(nBufferBytes))) break;

        if (NULL == (gfx->pEventThread = lt_createobject(LTOThread))) break;
        gfx->pEventThread->API->SetStackSize(gfx->pEventThread, LTMEDIAGRAPHICS_EVENT_STACKSIZE);
        if (! gfx->pEventThread->API->StartSynchronous(gfx->pEventThread, "LTGfxEvent", &LTMediaGraphicsImpl_EventThreadInitProc, &LTMediaGraphicsImpl_EventThreadExitProc)) break;

        if (NULL == (gfx->pRenderThread = lt_createobject(LTOThread))) break;
        gfx->pRenderThread->API->SetStackSize(gfx->pRenderThread, LTMEDIAGRAPHICS_RENDER_STACKSIZE);
        if (! gfx->pRenderThread->API->StartSynchronous(gfx->pRenderThread, "LTGfxRender", &LTMediaGraphicsImpl_RenderThreadInitProc, &LTMediaGraphicsImpl_RenderThreadExitProc)) break;

        gfx->pDisplay->API->SetBacklight(gfx->pDisplay, 100);   /* optional on the display; ignore if unsupported */
        return true;
    } while (false);
    LTMediaGraphicsImpl_DestructObject(gfx);
    return false;
}

/*_____________________
  API functions       */

static bool LTMediaGraphicsImpl_GetInfo(LTMediaGraphicsImpl *gfx, LTDeviceDisplay_Info *pInfoOut) {
    if (! pInfoOut) return false;
    *pInfoOut = gfx->info;
    return true;
}

static void LTMediaGraphicsImpl_Lock(LTMediaGraphicsImpl *gfx) { gfx->pMutex->API->Lock(gfx->pMutex); }

static void LTMediaGraphicsImpl_Unlock(LTMediaGraphicsImpl *gfx) { gfx->pMutex->API->Unlock(gfx->pMutex); }

static void * LTMediaGraphicsImpl_GetLvglDisplay(LTMediaGraphicsImpl *gfx) { return gfx->pLvDisplay; }

static bool LTMediaGraphicsImpl_SetBackgroundColor(LTMediaGraphicsImpl *gfx, u32 nRgb888) {
    return LTMediaGraphicsImpl_RunJob(gfx, kJob_Background, nRgb888, NULL);
}

static bool LTMediaGraphicsImpl_SetText(LTMediaGraphicsImpl *gfx, const char *pText) {
    return LTMediaGraphicsImpl_RunJob(gfx, kJob_Text, 0, pText);
}

static bool LTMediaGraphicsImpl_ShowSpinner(LTMediaGraphicsImpl *gfx, bool bShow) {
    return LTMediaGraphicsImpl_RunJob(gfx, kJob_Spinner, bShow ? 1 : 0, NULL);
}

static bool LTMediaGraphicsImpl_Refresh(LTMediaGraphicsImpl *gfx, LTTime timeout) {
    if (! LTMediaGraphicsImpl_RunJob(gfx, kJob_Refresh, 0, NULL)) return false;
    LTTime start = LT_GetCore()->GetKernelTime();
    while (LTAtomic_Load(&gfx->nFlushesPending)) {
        if (LTTime_GetNanoseconds(LT_GetCore()->GetKernelTime()) - LTTime_GetNanoseconds(start) > LTTime_GetNanoseconds(timeout)) return false;
        LT_GetCore()->GetCurrentThreadObject()->API->Sleep(LTTime_Milliseconds(1));
    }
    return true;
}

static bool LTMediaGraphicsImpl_GetTouchInfo(LTMediaGraphicsImpl *gfx, LTDeviceTouch_Info *pInfoOut) {
    return gfx->pTouch && pInfoOut && gfx->pTouch->API->GetInfo(gfx->pTouch, pInfoOut);
}

static bool LTMediaGraphicsImpl_AddButton(LTMediaGraphicsImpl *gfx, const char *pName, const char *pText, s32 nX, s32 nY, s32 nWidth, s32 nHeight) {
    LTMediaGraphicsImpl_Job job = { .gfx = gfx, .type = kJob_AddButton, .pText = pText, .pName = pName, .n = { nX, nY, nWidth, nHeight } };
    return LTMediaGraphicsImpl_RunJobStruct(gfx, &job);
}

static bool LTMediaGraphicsImpl_AddSlider(LTMediaGraphicsImpl *gfx, const char *pName, s32 nX, s32 nY, s32 nWidth, s32 nHeight, s32 nMin, s32 nMax, s32 nValue) {
    LTMediaGraphicsImpl_Job job = { .gfx = gfx, .type = kJob_AddSlider, .pName = pName, .n = { nX, nY, nWidth, nHeight, nMin, nMax, nValue } };
    return LTMediaGraphicsImpl_RunJobStruct(gfx, &job);
}

static bool LTMediaGraphicsImpl_AddSwitch(LTMediaGraphicsImpl *gfx, const char *pName, s32 nX, s32 nY, s32 nWidth, s32 nHeight, bool bOn) {
    LTMediaGraphicsImpl_Job job = { .gfx = gfx, .type = kJob_AddSwitch, .nValue = bOn ? 1 : 0, .pName = pName, .n = { nX, nY, nWidth, nHeight } };
    return LTMediaGraphicsImpl_RunJobStruct(gfx, &job);
}

static bool LTMediaGraphicsImpl_RemoveObject(LTMediaGraphicsImpl *gfx, const char *pName) {
    LTMediaGraphicsImpl_Job job = { .gfx = gfx, .type = kJob_Remove, .pName = pName };
    return LTMediaGraphicsImpl_RunJobStruct(gfx, &job);
}

static bool LTMediaGraphicsImpl_SetObjectText(LTMediaGraphicsImpl *gfx, const char *pName, const char *pText) {
    LTMediaGraphicsImpl_Job job = { .gfx = gfx, .type = kJob_SetObjectText, .pText = pText, .pName = pName };
    return LTMediaGraphicsImpl_RunJobStruct(gfx, &job);
}

static bool LTMediaGraphicsImpl_SetObjectValue(LTMediaGraphicsImpl *gfx, const char *pName, s32 nValue) {
    LTMediaGraphicsImpl_Job job = { .gfx = gfx, .type = kJob_SetObjectValue, .nValue = (u32)nValue, .pName = pName };
    return LTMediaGraphicsImpl_RunJobStruct(gfx, &job);
}

static void LTMediaGraphicsImpl_OnUiEvent(LTMediaGraphicsImpl *gfx, LTMediaGraphics_UiEventProc *pUiEventProc, LTThread_ClientDataReleaseProc *pClientDataReleaseProc, void *pClientData) {
    gfx->iUiEvent->RegisterForEvent(gfx->hUiEvent, pUiEventProc, pClientDataReleaseProc, pClientData, false);
}

static void LTMediaGraphicsImpl_NoUiEvent(LTMediaGraphicsImpl *gfx, LTMediaGraphics_UiEventProc *pUiEventProc) {
    gfx->iUiEvent->UnregisterFromEvent(gfx->hUiEvent, pUiEventProc);
}

static bool LTMediaGraphicsImpl_SetBacklight(LTMediaGraphicsImpl *gfx, u32 nPercent) {
    return gfx->pDisplay->API->SetBacklight(gfx->pDisplay, nPercent);
}

static bool LTMediaGraphicsImpl_ReadBack(LTMediaGraphicsImpl *gfx, const LTDeviceDisplay_Area *pArea, void *pPixelsOut, u32 nStrideBytes) {
    return gfx->pDisplay->API->ReadBack(gfx->pDisplay, pArea, pPixelsOut, nStrideBytes);
}

/*______________________________
  LTMediaGraphics api binding  */
define_LTObjectImplPublic(LTMediaGraphics, LTMediaGraphicsImpl,
    GetInfo,
    Lock,
    Unlock,
    GetLvglDisplay,
    SetBackgroundColor,
    SetText,
    ShowSpinner,
    Refresh,
    SetBacklight,
    ReadBack,
    GetTouchInfo,
    AddButton,
    AddSlider,
    AddSwitch,
    RemoveObject,
    SetObjectText,
    SetObjectValue,
    OnUiEvent,
    NoUiEvent
);

define_LTObjectLibrary(1, NULL, NULL);

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  23-Nov-26   dwoodward   created
 */
