/*******************************************************************************
 * platforms/linux/source/linux/driver/spi/MockLinuxDriverSPIImpl.c
 *
 * Mock LTDeviceSPI driver that behaves like a QSPI display panel (CO5300 style):
 * it decodes register writes, tracks the CASET/PASET window, and stores RAMWR /
 * RAMWRC pixel data into a small panel memory.  Transactions complete inside the
 * call; the completion callback is made before it returns.
 *
 * Units come from LTDeviceConfig.json:
 *   "config":{ "device":[ { "lib":"LTDeviceSPI", "driver":[ { "lib":"MockLinuxDriverSPI",
 *                           "units":{ "0":{ "name":"lcd" } } } ] } ] }
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTStdlib.h>
#include <lt/device/spi/LTDeviceSPI.h>
#include <lt/device/config/LTDeviceConfig.h>
#include <linux/MockLinuxDriverSPI.h>


enum {
    kMaxUnits       = 4,
    kMaxEvents      = 256,
    kDcsCASET       = 0x2A,
    kDcsPASET       = 0x2B,
    kDcsRAMWR       = 0x2C,
    kDcsRAMWRC      = 0x3C,
};

typedef struct {
    const char                *name;
    LTDeviceSPI_Capabilities   caps;
    LTDeviceSPI_Configuration  cfg;
    bool                       bConfigured;
} MockSPI_Unit;

static struct {
    MockSPI_Unit        units[kMaxUnits];
    u32                 nUnits;
    MockLinuxSPI_Event  events[kMaxEvents];
    u32                 nEvents;
    u16                 memory[kMockLinuxSPI_MemoryHeight][kMockLinuxSPI_MemoryWidth];
    u32                 x0, x1, y0, y1;     /* window */
    u32                 cursorX, cursorY;
    bool                bHighByteHeld;
    u8                  nHighByte;
} S;

define_LTDEVICE_DRIVER_IMPLEMENTATION(ILTDriverSPI, MockLinuxDriverSPI);

static ILTDriverSPI s_ILTDriverSPI;

/*______________________
  panel model         */

static void MockPanel_Reset(void) {
    lt_memset(S.events, 0, sizeof(S.events));
    lt_memset(S.memory, 0, sizeof(S.memory));
    S.nEvents = 0;
    S.x0 = 0; S.x1 = kMockLinuxSPI_MemoryWidth - 1;
    S.y0 = 0; S.y1 = kMockLinuxSPI_MemoryHeight - 1;
    S.cursorX = S.cursorY = 0;
    S.bHighByteHeld = false;
}

static void MockPanel_PushByte(u8 nByte) {
    if (! S.bHighByteHeld) { S.nHighByte = nByte; S.bHighByteHeld = true; return; }
    S.bHighByteHeld = false;
    if ((S.cursorY < kMockLinuxSPI_MemoryHeight) && (S.cursorX < kMockLinuxSPI_MemoryWidth))
        S.memory[S.cursorY][S.cursorX] = (u16)((S.nHighByte << 8) | nByte);
    if (++S.cursorX > S.x1) { S.cursorX = S.x0; S.cursorY++; }
}

static void MockPanel_Handle(const LTDeviceSPI_Transaction *t) {
    u8 nDcs = (u8)(t->nAddr >> 8);
    if (S.nEvents < kMaxEvents) {
        MockLinuxSPI_Event *e = &S.events[S.nEvents++];
        e->nOpcode = (u8)t->nCmd; e->nDcsCommand = nDcs; e->nDataLines = t->nDataLines;
        e->nFirstByte = (t->pTx && t->nDataBytes) ? t->pTx[0] : 0; e->nDataBytes = t->nDataBytes;
    }
    if ((1 == t->nDataLines) && (4 == t->nDataBytes) && t->pTx) {
        u32 a = (u32)((t->pTx[0] << 8) | t->pTx[1]), b = (u32)((t->pTx[2] << 8) | t->pTx[3]);
        if (kDcsCASET == nDcs) { S.x0 = a; S.x1 = b; }
        if (kDcsPASET == nDcs) { S.y0 = a; S.y1 = b; }
    }
    if ((4 == t->nDataLines) && ((kDcsRAMWR == nDcs) || (kDcsRAMWRC == nDcs))) {
        if (kDcsRAMWR == nDcs) { S.cursorX = S.x0; S.cursorY = S.y0; S.bHighByteHeld = false; }
        for (u32 i = 0; i < t->nDataBytes; i++) MockPanel_PushByte(t->pTx[i]);
    }
}

/*______________________
  probe interface     */

static void Probe_Reset(void) { MockPanel_Reset(); }
static u32  Probe_GetEventCount(void) { return S.nEvents; }
static bool Probe_GetEvent(u32 nIndex, MockLinuxSPI_Event *pOut) {
    if (! pOut || (nIndex >= S.nEvents)) return false;
    *pOut = S.events[nIndex];
    return true;
}
static bool Probe_GetPixel(u32 nX, u32 nY, u16 *pOut) {
    if (! pOut || (nX >= kMockLinuxSPI_MemoryWidth) || (nY >= kMockLinuxSPI_MemoryHeight)) return false;
    *pOut = S.memory[nY][nX];
    return true;
}
static bool Probe_IsConfigured(u32 *pFrequencyOut) {
    if (! S.nUnits || ! S.units[0].bConfigured) return false;
    if (pFrequencyOut) *pFrequencyOut = S.units[0].cfg.Frequency;
    return true;
}

define_LTLIBRARY_INTERFACE(IMockLinuxSPIProbe) {
    .Reset = Probe_Reset, .GetEventCount = Probe_GetEventCount, .GetEvent = Probe_GetEvent,
    .GetPixel = Probe_GetPixel, .IsConfigured = Probe_IsConfigured,
} LTLIBRARY_DEFINITION;

/*______________________
  library and units   */

static bool MockLinuxDriverSPIImpl_LibInit(void) {
    lt_memset(&S, 0, sizeof(S));
    MockPanel_Reset();
    LTDeviceConfig *cfg = lt_openlibrary(LTDeviceConfig);
    if (! cfg) return false;
    u32 driverSection = cfg->GetDriverSection("LTDeviceSPI", "MockLinuxDriverSPI");
    u32 nUnits = driverSection ? cfg->GetNumDeviceUnits(driverSection) : 0;
    for (u32 i = 0; (i < nUnits) && (S.nUnits < kMaxUnits); i++) {
        MockSPI_Unit *u = &S.units[S.nUnits];
        u->name = cfg->ReadString(cfg->GetDeviceUnitSectionAt(driverSection, i), "name");
        if (! u->name) continue;
        u->caps.Freq_min = 1; u->caps.Freq_max = 80000000; u->caps.Bits_min = 1; u->caps.Bits_max = 32;
        u->caps.Caps_mask = (u8)(kLTDeviceSPI_Capability_Dma | kLTDeviceSPI_Capability_Async | kLTDeviceSPI_Capability_Master
                               | kLTDeviceSPI_Capability_Transaction | kLTDeviceSPI_Capability_Quad);
        S.nUnits++;
    }
    lt_closelibrary(cfg);
    return true;
}

static void MockLinuxDriverSPIImpl_LibFini(void) { S.nUnits = 0; }

static u32 MockLinuxDriverSPIImpl_GetNumDeviceUnits(void) { return S.nUnits; }

static u32 MockLinuxDriverSPIImpl_GetBusIndexFromName(const char *busName) {
    for (u32 i = 0; i < S.nUnits; i++) if (0 == lt_strcmp(busName, S.units[i].name)) return i;
    return LT_U32_MAX;
}

static LTDeviceUnit MockLinuxDriverSPIImpl_CreateDeviceUnitHandle(u32 n) {
    if (n >= S.nUnits) return 0;
    LTDeviceUnit hDevice = LT_GetCore()->CreateHandle((LTInterface *)&s_ILTDriverSPI, sizeof(MockSPI_Unit *));
    if (! hDevice) return 0;
    MockSPI_Unit **pp = (MockSPI_Unit **)LT_GetCore()->ReserveHandlePrivateData(hDevice);
    if (! pp) { lt_destroyhandle(hDevice); return 0; }
    *pp = &S.units[n];
    LT_GetCore()->ReleaseHandlePrivateData(hDevice, pp);
    return hDevice;
}

static MockSPI_Unit *UnitFromHandle(LTDeviceUnit hDevice) {
    MockSPI_Unit **pp = (MockSPI_Unit **)LT_GetCore()->ReserveHandlePrivateData(hDevice);
    MockSPI_Unit *u = NULL;
    if (pp) { u = *pp; LT_GetCore()->ReleaseHandlePrivateData(hDevice, pp); }
    return u;
}

static bool MockLinuxDriverSPIImpl_GetDeviceCapabilities(LTDeviceUnit unit, LTDeviceSPI_Capabilities *pCaps) {
    MockSPI_Unit *u = UnitFromHandle(unit);
    if (! u || ! pCaps) return false;
    *pCaps = u->caps;
    return true;
}

static bool MockLinuxDriverSPIImpl_GetDeviceConfiguration(LTDeviceUnit unit, LTDeviceSPI_Configuration *pCfg) {
    MockSPI_Unit *u = UnitFromHandle(unit);
    if (! u || ! pCfg) return false;
    *pCfg = u->cfg;
    return true;
}

static bool MockLinuxDriverSPIImpl_SetDeviceConfiguration(LTDeviceUnit unit, const LTDeviceSPI_Configuration *pCfg) {
    MockSPI_Unit *u = UnitFromHandle(unit);
    if (! u || ! pCfg || (pCfg->Frequency < u->caps.Freq_min) || (pCfg->Frequency > u->caps.Freq_max)) return false;
    u->cfg = *pCfg;
    u->bConfigured = true;
    return true;
}

static bool MockLinuxDriverSPIImpl_SPIMasterTransfer(LTDeviceUnit unit, u8 *pRx, u8 *pTx, u32 nLen, LTSPI_SPIMasterTransferStatusCallback *pCallback, void *pClientData) {
    LT_UNUSED(unit); LT_UNUSED(pRx); LT_UNUSED(pTx); LT_UNUSED(nLen); LT_UNUSED(pCallback); LT_UNUSED(pClientData);
    return false;
}

static bool MockLinuxDriverSPIImpl_SPIMasterTransaction(LTDeviceUnit unit, const LTDeviceSPI_Transaction *t, LTSPI_SPIMasterTransferStatusCallback *pCallback, void *pClientData) {
    MockSPI_Unit *u = UnitFromHandle(unit);
    if (! u || ! u->bConfigured || ! t) return false;
    if ((8 != t->nCmdBits) || (24 != t->nAddrBits) || ((1 != t->nDataLines) && (4 != t->nDataLines)) || (t->nDataBytes && ! t->pTx) || t->nRxBytes) return false;
    MockPanel_Handle(t);
    if (pCallback) pCallback(unit, kLTSPI_TransferStatus_Completed, pClientData);
    return true;
}

define_LTLIBRARY_INTERFACE(ILTDriverSPI) {
    .GetBusIndexFromName    = MockLinuxDriverSPIImpl_GetBusIndexFromName,
    .GetDeviceCapabilities  = MockLinuxDriverSPIImpl_GetDeviceCapabilities,
    .GetDeviceConfiguration = MockLinuxDriverSPIImpl_GetDeviceConfiguration,
    .SetDeviceConfiguration = MockLinuxDriverSPIImpl_SetDeviceConfiguration,
    .SPIMasterTransfer      = MockLinuxDriverSPIImpl_SPIMasterTransfer,
    .SPIMasterTransaction   = MockLinuxDriverSPIImpl_SPIMasterTransaction,
} LTLIBRARY_DEFINITION;

LTLIBRARY_EXPORT_INTERFACES(MockLinuxDriverSPI, (ILTDriverSPI) (IMockLinuxSPIProbe))

/******************************************************************************
 *  LOG
 ******************************************************************************
 *  02-Dec-26   dwoodward   created
 */
