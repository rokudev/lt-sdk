/*******************************************************************************
 * platforms/linux/source/linux/driver/touch/MockLinuxDriverTouchImpl.c
 *
 * Mock LTDriverTouch that replays a script from its unit config, for tests.  After PowerOn each step
 * sets the panel state at its time (milliseconds since PowerOn) and reports data ready.
 *
 *  "config": {
 *      "width": 400, "height": 300, "maxPoints": 2,
 *      "script": [ { "atMs": 50,  "points": [ { "id": 0, "x": 100, "y": 100 } ] },
 *                  { "atMs": 100, "points": [ ] } ]                -- an empty list lifts every finger
 *  }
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
#include <lt/driver/touch/LTDriverTouch.h>

DEFINE_LTLOG_SECTION("mock.drv.touch");

typedef struct {
    u32                   nAtMs;
    LTDeviceTouch_Sample  sample;
} MockTouchStep;

typedef_LTObjectImpl(LTDriverTouch, MockLinuxDriverTouch) {
    LTDeviceTouch_Info            info;
    MockTouchStep                *pSteps;
    u32                           nSteps;
    u32                           nNext;            /* thread only */
    u32                           nStartMs;
    LTOThread                    *pThread;
    LTMutex                      *pMutex;
    LTDeviceTouch_Sample          current;          /* guarded by pMutex */
    LTDriverTouch_DataReadyProc  *pDataReadyProc;
    void                         *pDataReadyClientData;
    bool                          bPoweredOn;
} LTOBJECT_API;

static LTDeviceKonfig *s_pDeviceKonfig = NULL;

static u32 MockLinuxDriverTouch_NowMs(void) { return (u32)LTTime_GetMilliseconds(LT_GetCore()->GetKernelTime()); }

static s64 MockLinuxDriverTouch_ReadInt(u32 nSection, const char *pKey, s64 nDefault) {
    if (kLTResourceValueType_Integer != s_pDeviceKonfig->API->ReadValueType(s_pDeviceKonfig, nSection, pKey)) return nDefault;
    return s_pDeviceKonfig->API->ReadInteger(s_pDeviceKonfig, nSection, pKey);
}

/*_______________________
  script playback      */

static void MockLinuxDriverTouch_StepProc(void *pClientData);

static void MockLinuxDriverTouch_ScheduleNext(MockLinuxDriverTouch *mock) {
    if (! mock->bPoweredOn || (mock->nNext >= mock->nSteps)) return;
    u32 nElapsed = MockLinuxDriverTouch_NowMs() - mock->nStartMs;
    u32 nAt = mock->pSteps[mock->nNext].nAtMs;
    u32 nDelay = (nAt > nElapsed) ? (nAt - nElapsed) : 1;
    mock->pThread->API->SetTimer(mock->pThread, LTTime_Milliseconds(nDelay), &MockLinuxDriverTouch_StepProc, NULL, mock);
}

static void MockLinuxDriverTouch_StepProc(void *pClientData) {
    MockLinuxDriverTouch *mock = (MockLinuxDriverTouch *)pClientData;
    mock->pThread->API->KillTimer(mock->pThread, &MockLinuxDriverTouch_StepProc, mock);
    if (! mock->bPoweredOn) return;
    u32 nElapsed = MockLinuxDriverTouch_NowMs() - mock->nStartMs;
    bool bChanged = false;
    while ((mock->nNext < mock->nSteps) && (mock->pSteps[mock->nNext].nAtMs <= nElapsed)) {
        mock->pMutex->API->Lock(mock->pMutex);
        mock->current = mock->pSteps[mock->nNext].sample;
        mock->pMutex->API->Unlock(mock->pMutex);
        mock->nNext++;
        bChanged = true;
        if (mock->pDataReadyProc) mock->pDataReadyProc(mock->pDataReadyClientData);     /* once per step, as a panel would */
        if ((mock->nNext < mock->nSteps) && (mock->pSteps[mock->nNext].nAtMs > nElapsed)) break;
    }
    LT_UNUSED(bChanged);
    MockLinuxDriverTouch_ScheduleNext(mock);
}

static void MockLinuxDriverTouch_StartTask(void *pClientData) {
    MockLinuxDriverTouch *mock = (MockLinuxDriverTouch *)pClientData;
    mock->nNext = 0;
    mock->nStartMs = MockLinuxDriverTouch_NowMs();
    MockLinuxDriverTouch_ScheduleNext(mock);
}

/*_______________________
  constructors         */

static void MockLinuxDriverTouch_DestructObject(MockLinuxDriverTouch *mock) {
    mock->bPoweredOn = false;
    if (mock->pThread) {
        mock->pThread->API->Terminate(mock->pThread);
        mock->pThread->API->WaitUntilFinished(mock->pThread, LTTime_Infinite());
        lt_destroyobject(mock->pThread);
    }
    lt_destroyobject(mock->pMutex);
    lt_free(mock->pSteps);
}

static bool MockLinuxDriverTouch_ThreadInitProc(void) { return true; }

static bool MockLinuxDriverTouch_ConstructObject(MockLinuxDriverTouch *mock) {
    if (! s_pDeviceKonfig) return false;
    u32 nSection = s_pDeviceKonfig->API->GetDeviceUnitConfigSectionForDeviceOrDriverObject(s_pDeviceKonfig, (LTObject *)mock);
    if (! nSection) return false;
    mock->info.nWidth     = (u32)MockLinuxDriverTouch_ReadInt(nSection, "width", 0);
    mock->info.nHeight    = (u32)MockLinuxDriverTouch_ReadInt(nSection, "height", 0);
    mock->info.nMaxPoints = (u32)MockLinuxDriverTouch_ReadInt(nSection, "maxPoints", 1);
    do {
        mock->nSteps = s_pDeviceKonfig->API->GetNumArrayElements(s_pDeviceKonfig, nSection, "script");
        if (mock->nSteps && (NULL == (mock->pSteps = (MockTouchStep *)lt_malloc(mock->nSteps * sizeof(MockTouchStep))))) break;
        bool bBad = false;
        for (u32 i = 0; i < mock->nSteps; i++) {
            MockTouchStep *pStep = &mock->pSteps[i];
            lt_memset(pStep, 0, sizeof(*pStep));
            u32 nEntry = s_pDeviceKonfig->API->GetArraySubObjectSectionByIndex(s_pDeviceKonfig, nSection, "script", i);
            if (! nEntry) { bBad = true; break; }
            pStep->nAtMs = (u32)MockLinuxDriverTouch_ReadInt(nEntry, "atMs", 0);
            u32 nPoints = s_pDeviceKonfig->API->GetNumArrayElements(s_pDeviceKonfig, nEntry, "points");
            pStep->sample.nPoints = LT_MIN(nPoints, (u32)kLTDeviceTouch_MaxPoints);
            for (u32 p = 0; p < pStep->sample.nPoints; p++) {
                u32 nPoint = s_pDeviceKonfig->API->GetArraySubObjectSectionByIndex(s_pDeviceKonfig, nEntry, "points", p);
                if (! nPoint) { bBad = true; break; }
                pStep->sample.points[p] = (LTDeviceTouch_Point){ (u32)MockLinuxDriverTouch_ReadInt(nPoint, "id", p),
                                                                (s32)MockLinuxDriverTouch_ReadInt(nPoint, "x", 0), (s32)MockLinuxDriverTouch_ReadInt(nPoint, "y", 0) };
            }
            if (bBad) break;
        }
        if (bBad) { LTLOG_REDALERT("script.bad", "bad script entry"); break; }
        if (NULL == (mock->pMutex = lt_createobject(LTMutex))) break;
        if (NULL == (mock->pThread = lt_createobject(LTOThread))) break;
        mock->pThread->API->SetStackSize(mock->pThread, 2048);
        if (! mock->pThread->API->StartSynchronous(mock->pThread, "MockTouch", &MockLinuxDriverTouch_ThreadInitProc, NULL)) break;
        return true;
    } while (false);
    MockLinuxDriverTouch_DestructObject(mock);
    return false;
}

/*_______________________
  LTDriverTouch API    */

static bool MockLinuxDriverTouch_GetInfo(MockLinuxDriverTouch *mock, LTDeviceTouch_Info *pInfoOut) { *pInfoOut = mock->info; return true; }

static bool MockLinuxDriverTouch_PowerOn(MockLinuxDriverTouch *mock) {
    if (mock->bPoweredOn) return true;
    mock->bPoweredOn = true;
    mock->pThread->API->QueueTaskProc(mock->pThread, &MockLinuxDriverTouch_StartTask, NULL, mock);
    return true;
}

static void MockLinuxDriverTouch_PowerOff(MockLinuxDriverTouch *mock) { mock->bPoweredOn = false; }

static bool MockLinuxDriverTouch_Read(MockLinuxDriverTouch *mock, LTDeviceTouch_Sample *pSampleOut) {
    mock->pMutex->API->Lock(mock->pMutex);
    *pSampleOut = mock->current;
    mock->pMutex->API->Unlock(mock->pMutex);
    return true;
}

static void MockLinuxDriverTouch_SetDataReadyProc(MockLinuxDriverTouch *mock, LTDriverTouch_DataReadyProc *pDataReadyProc, void *pClientData) {
    mock->pDataReadyClientData = pClientData;
    mock->pDataReadyProc = pDataReadyProc;
}

define_LTObjectImplPublic(LTDriverTouch, MockLinuxDriverTouch,
    GetInfo,
    PowerOn,
    PowerOff,
    Read,
    SetDataReadyProc
);

static bool MockLinuxDriverTouch_LibInit(void) {
    s_pDeviceKonfig = lt_createobject(LTDeviceKonfig);
    return s_pDeviceKonfig ? true : false;
}

static void MockLinuxDriverTouch_LibFini(void) {
    lt_destroyobject(s_pDeviceKonfig);
    s_pDeviceKonfig = NULL;
}

define_LTObjectLibrary(1, MockLinuxDriverTouch_LibInit, MockLinuxDriverTouch_LibFini);

/******************************************************************************
 *  LOG
 ******************************************************************************
 *  08-Dec-26   dwoodward   created
 */
