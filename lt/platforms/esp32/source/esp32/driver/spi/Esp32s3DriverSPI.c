/*******************************************************************************
 * platforms/esp32/source/esp32/driver/spi/Esp32s3DriverSPI.c
 *
 * LTDeviceSPI driver for the ESP32-S3 general purpose SPI2 master, with the transmit
 * side of a quad (QSPI) bus.  Each SPIMasterTransaction is one chip select cycle: an
 * optional command and address on one line, then data on one, two or four lines.
 * Up to 64 data bytes go through the CPU buffer; more are fed by GDMA from internal RAM.
 * A transaction may instead receive up to 64 bytes on one line (data in on d1) after the address phase,
 * blocking only.  SPIMasterTransfer is not implemented.
 *
 * Register sequences follow ESP-IDF v4.4 hal/spi_ll.h and hal/gdma_ll.h for this chip.
 * Pins are routed through the GPIO matrix, so the clock is limited to 40 MHz.
 *
 * Units come from LTDeviceConfig.json (all numbers are GPIO numbers except host and dmaChannel):
 *   "config":{ "device":[ { "lib":"LTDeviceSPI", "driver":[ { "lib":"Esp32s3DriverSPI",
 *       "units":{ "0":{ "name":"lcd", "host":2, "clk":11, "cs":12, "d0":4, "d1":5, "d2":6, "d3":7, "dmaChannel":0 } } } ] } ] }
 * "host" must be 2 and "dmaChannel" is optional (default 0).  d1 to d3 are optional; a unit
 * without them has no quad capability.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTTime.h>
#include <lt/core/LTStdlib.h>
#include <lt/device/spi/LTDeviceSPI.h>
#include <lt/device/config/LTDeviceConfig.h>

#include "Esp32_Registers.h"
#include "Esp32_Clock.h"
#include "Esp32_GPIO.h"
#include "Esp32_Irq.h"
#include "soc/spi_struct.h"
#include "soc/gdma_struct.h"

DEFINE_LTLOG_SECTION("esp32s3.drv.spi");

/* IDF soc/gpio_sig_map.h, signals of the SPI2 ("FSPI") host */
enum {
    kSignal_FSPICLK     = 101,
    kSignal_FSPIQ       = 102,      /* data line 1 */
    kSignal_FSPID       = 103,      /* data line 0 */
    kSignal_FSPIHD      = 104,      /* data line 3 */
    kSignal_FSPIWP      = 105,      /* data line 2 */
    kSignal_FSPICS0     = 110,
};

enum {
    kMaxUnits           = 2,
    kPeripheralClockHz  = 80000000,
    kMaxClockHz         = 40000000,     /* GPIO matrix limit */
    kFifoBytes          = 64,           /* the CPU data buffer, W0 to W15 */
    kMaxTransactionBytes = ((1 << 18) - 1) / 8,   /* MS_DLEN is 18 bits of bit length */
    kDescriptorBytes    = 4092,         /* 4095 rounded down to a word */
    kMaxDescriptors     = (kMaxTransactionBytes + kDescriptorBytes - 1) / kDescriptorBytes,
    kPollTimeoutMs      = 1000,
    kGdmaPeripheralSpi2 = 0,
    kIntTransDone       = (1u << 12),   /* TRANS_DONE bit of the dma_int registers */
    kDmaSramLow         = 0x3FC88000,   /* internal RAM the GDMA can read */
    kDmaSramHigh        = 0x3FD00000,
};

/* IDF hal/dma_types.h dma_descriptor_t */
typedef struct DmaDescriptor {
    u32                   dw0;          /* size [11:0], length [23:12], suc_eof [30], owner [31] */
    const void           *pBuffer;
    struct DmaDescriptor *pNext;
} DmaDescriptor;

#define DMA_DW0(size, length, eof)   ((u32)(size) | ((u32)(length) << 12) | ((eof) ? (1u << 30) : 0) | (1u << 31))

typedef struct {
    const char                *name;
    u8                         clk, cs, d[4];
    u8                         nDmaChannel;
    LTDeviceSPI_Capabilities   caps;
    LTDeviceSPI_Configuration  cfg;
    DmaDescriptor             *pDescriptors;
    LTAtomic                   busy;
    LTDeviceUnit               hCallbackUnit;
    LTSPI_SPIMasterTransferStatusCallback *pCallback;
    void                      *pCallbackClientData;
    bool                       bDmaActive;
} SPI_Unit;

static struct {
    SPI_Unit units[kMaxUnits];
    u32      nUnits;
    SPI_Unit *pActive;      /* the unit with an asynchronous transaction in flight */
} S;

#define SPI_HW   ((spi_dev_t *)ESP32_REG_BASE(SPI2))
#define GDMA_HW  ((gdma_dev_t *)ESP32_REG_BASE(GDMA))

define_LTDEVICE_DRIVER_IMPLEMENTATION(ILTDriverSPI, Esp32s3DriverSPI);

static ILTDriverSPI s_ILTDriverSPI;

/*____________________
  hardware helpers  */

/* IDF spi_ll_master_cal_clock: finds the divider that gets closest to hz */
static u32 Esp32s3DriverSPI_CalcClock(u32 hz, u32 *pRegisterValue) {
    spi_dev_t *hw = SPI_HW;
    u32 fapb = kPeripheralClockHz;
    typeof(hw->clock) reg;
    u32 nEffective;
    reg.val = 0;
    if (hz > ((fapb / 4) * 3)) {
        reg.clk_equ_sysclk = 1;
        nEffective = fapb;
    } else {
        s32 nBestN = -1, nBestPre = -1;
        u32 nBestError = 0;
        for (s32 n = 2; n <= 64; n++) {
            s32 pre = (s32)(((fapb / (u32)n) + (hz / 2)) / hz);
            if (pre <= 0) pre = 1;
            if (pre > 16) pre = 16;
            u32 nFreq  = fapb / ((u32)pre * (u32)n);
            u32 nError = (nFreq > hz) ? (nFreq - hz) : (hz - nFreq);
            if ((nBestN == -1) || (nError <= nBestError)) { nBestError = nError; nBestN = n; nBestPre = pre; }
        }
        s32 h = (128 * nBestN + 127) / 256;     /* 50% duty */
        if (h <= 0) h = 1;
        reg.clk_equ_sysclk = 0;
        reg.clkcnt_n   = (u32)(nBestN - 1);
        reg.clkdiv_pre = (u32)(nBestPre - 1);
        reg.clkcnt_h   = (u32)(h - 1);
        reg.clkcnt_l   = (u32)(nBestN - 1);
        nEffective = fapb / ((u32)nBestPre * (u32)nBestN);
    }
    *pRegisterValue = reg.val;
    return nEffective;
}

static void Esp32s3DriverSPI_SetMode(u8 nMode) {
    spi_dev_t *hw = SPI_HW;
    hw->misc.ck_idle_edge = (nMode >= 2) ? 1 : 0;
    hw->user.ck_out_edge  = ((nMode == 1) || (nMode == 2)) ? 1 : 0;
}

static void Esp32s3DriverSPI_ApplyConfig(SPI_Unit *u) {
    u32 nRegister;
    Esp32s3DriverSPI_CalcClock(u->cfg.Frequency, &nRegister);
    SPI_HW->clock.val = nRegister;
    Esp32s3DriverSPI_SetMode((u8)u->cfg.Mode);
}

static void Esp32s3DriverSPI_ConnectPin(u8 nPin, u8 nSignal) {
    Esp32GPIO_ConfigPin(nPin, kEsp32GPIO_Direction_Output, kEsp32GPIO_PullNone, kEsp32GPIO_Function_GPIO);
    Esp32GPIO_ConfigMatrixPin(nPin, nSignal, kEsp32GPIO_Direction_Output, false);
}

/* brings up the SPI2 block and the GDMA, and routes the unit's pins */
static bool Esp32s3DriverSPI_InitHardware(SPI_Unit *u) {
    Esp32_ClockEnablePeripheralClock(kEsp32_Clock_SPI2 | kEsp32_Clock_SPI2_DMA);
    Esp32_ClockEnableModuleClock(kEsp32_ClockModule_DMA);

    spi_dev_t *hw = SPI_HW;
    gdma_dev_t *dma = GDMA_HW;

    /* IDF spi_ll_master_init */
    hw->user1.cs_setup_time = 0;
    hw->user1.cs_hold_time  = 0;
    hw->slave.val = 0;
    hw->user.val  = 0;
    hw->clk_gate.clk_en         = 1;
    hw->clk_gate.mst_clk_active = 1;
    hw->clk_gate.mst_clk_sel    = 1;
    hw->dma_conf.val = 0;
    hw->dma_conf.tx_seg_trans_clr_en = 1;
    hw->dma_conf.rx_seg_trans_clr_en = 1;
    hw->dma_conf.dma_seg_trans_en    = 0;
    hw->ctrl.val = 0;
    hw->ctrl.q_pol = 1; hw->ctrl.d_pol = 1; hw->ctrl.hold_pol = 1; hw->ctrl.wp_pol = 1;
    hw->misc.cs0_dis = 0; hw->misc.cs1_dis = 1; hw->misc.cs2_dis = 1; hw->misc.cs3_dis = 1; hw->misc.cs4_dis = 1; hw->misc.cs5_dis = 1;
    hw->misc.ck_dis = 0;
    hw->misc.master_cs_pol = 0;
    hw->misc.cs_keep_active = 0;
    hw->dma_int_ena.val = 0;
    hw->dma_int_clr.val = 0xFFFFFFFFu;
    Esp32s3DriverSPI_ApplyConfig(u);

    /* IDF gdma_ll: clock, reset, route the channel to SPI2, check owners and write descriptors back */
    dma->misc_conf.clk_en = 1;
    dma->channel[u->nDmaChannel].out.conf0.out_rst = 1;
    dma->channel[u->nDmaChannel].out.conf0.out_rst = 0;
    dma->channel[u->nDmaChannel].out.peri_sel.sel = kGdmaPeripheralSpi2;
    dma->channel[u->nDmaChannel].out.conf1.out_check_owner = 1;
    dma->channel[u->nDmaChannel].out.conf0.out_auto_wrback = 1;

    Esp32s3DriverSPI_ConnectPin(u->clk, kSignal_FSPICLK);
    Esp32s3DriverSPI_ConnectPin(u->cs,  kSignal_FSPICS0);
    static const u8 s_dataSignals[4] = { kSignal_FSPID, kSignal_FSPIQ, kSignal_FSPIWP, kSignal_FSPIHD };
    for (u32 i = 0; i < 4; i++) if (u->d[i] != 0xFF) Esp32s3DriverSPI_ConnectPin(u->d[i], s_dataSignals[i]);
    Esp32GPIO_ConfigPinInputEnable(u->d[0], true);      /* data line 0 can receive on a 3-wire bus */
    Esp32GPIO_ConfigMatrixPin(u->d[0], kSignal_FSPID, kEsp32GPIO_Direction_Input, false);
    if (u->d[1] != 0xFF) {      /* data line 1 is also MISO for received bytes */
        Esp32GPIO_ConfigPinInputEnable(u->d[1], true);
        Esp32GPIO_ConfigMatrixPin(u->d[1], kSignal_FSPIQ, kEsp32GPIO_Direction_Input, false);
    }
    return true;
}

static bool Esp32s3DriverSPI_IsDmaReadable(const void *p, u32 nBytes) {
    u32 nAddress = (u32)(uintptr_t)p;
    return (nAddress >= kDmaSramLow) && (nAddress + nBytes <= kDmaSramHigh);
}

/*____________________
  interrupt          */

static void Esp32s3DriverSPI_Finish(SPI_Unit *u, LTSPI_TransferStatus status) {
    spi_dev_t *hw = SPI_HW;
    hw->dma_int_ena.val &= ~kIntTransDone;
    hw->dma_int_clr.val  = kIntTransDone;
    if (u->bDmaActive) {
        hw->dma_conf.dma_tx_ena = 0;
        GDMA_HW->channel[u->nDmaChannel].out.link.stop = 1;
        u->bDmaActive = false;
    }
    LTSPI_SPIMasterTransferStatusCallback *pCallback = u->pCallback;
    void *pClientData = u->pCallbackClientData;
    LTDeviceUnit hUnit = u->hCallbackUnit;
    u->pCallback = NULL;
    S.pActive = NULL;
    LTAtomic_Store(&u->busy, 0);        /* free first so the callback may start the next transaction */
    if (pCallback) pCallback(hUnit, status, pClientData);
}

static void Esp32s3DriverSPI_Isr(void) {
    SPI_Unit *u = S.pActive;
    if (! (SPI_HW->dma_int_st.val & kIntTransDone)) return;
    if (u) Esp32s3DriverSPI_Finish(u, kLTSPI_TransferStatus_Completed);
    else   SPI_HW->dma_int_clr.val = kIntTransDone;
}

/*____________________
  transaction        */

static bool Esp32s3DriverSPI_Start(SPI_Unit *u, const LTDeviceSPI_Transaction *t, bool bUseInterrupt) {
    spi_dev_t *hw = SPI_HW;
    gdma_dev_t *dma = GDMA_HW;
    bool bDma = t->nDataBytes > kFifoBytes;
    bool bRx = t->nRxBytes > 0;

    /* line modes: command and address always on one line; data on the requested number */
    hw->ctrl.fcmd_dual = hw->ctrl.fcmd_quad = hw->ctrl.faddr_dual = hw->ctrl.faddr_quad = 0;
    hw->ctrl.fread_dual = hw->ctrl.fread_quad = 0;
    hw->user.fwrite_dual = (2 == t->nDataLines) ? 1 : 0;
    hw->user.fwrite_quad = (4 == t->nDataLines) ? 1 : 0;

    hw->user.doutdin = 0;                   /* half duplex: transmit only */
    hw->user.sio     = (bRx && t->bRxOnData0) ? 1 : 0;       /* 3-wire: data line 0 is both out and in */
    hw->user.usr_miso = bRx ? 1 : 0;
    hw->user.usr_dummy = t->nDummyBits ? 1 : 0;
    if (t->nDummyBits) hw->user1.usr_dummy_cyclelen = (u32)(t->nDummyBits - 1);
    hw->user.cs_setup = 1;
    hw->user.cs_hold  = 1;
    hw->user.usr_command = t->nCmdBits ? 1 : 0;
    hw->user.usr_addr    = t->nAddrBits ? 1 : 0;
    hw->user.usr_mosi    = t->nDataBytes ? 1 : 0;

    if (t->nCmdBits) {
        u32 nValue = (u32)t->nCmd << (32 - t->nCmdBits);            /* IDF HAL_SPI_SWAP_DATA_TX */
        u32 nSwapped = (nValue >> 24) | ((nValue >> 8) & 0xFF00) | ((nValue << 8) & 0xFF0000) | (nValue << 24);
        hw->user2.val = (nSwapped & 0xFFFF) | ((u32)(t->nCmdBits - 1) << 28);
    }
    if (t->nAddrBits) {
        hw->user1.usr_addr_bitlen = (u32)(t->nAddrBits - 1);
        hw->addr = t->nAddr << (32 - t->nAddrBits);                  /* sent MSB first from the top of the register */
    }
    if (t->nDataBytes) hw->ms_dlen.ms_data_bitlen = t->nDataBytes * 8 - 1;
    if (bRx) hw->ms_dlen.ms_data_bitlen = t->nRxBytes * 8 - 1;

    hw->dma_int_clr.val = kIntTransDone;
    hw->dma_conf.buf_afifo_rst = 1; hw->dma_conf.buf_afifo_rst = 0;
    hw->dma_conf.dma_afifo_rst = 1; hw->dma_conf.dma_afifo_rst = 0;
    hw->dma_int_clr.val = 0x3;      /* infifo_full_err and outfifo_empty_err */

    if (bDma) {
        u32 nLeft = t->nDataBytes, nIndex = 0;
        const u8 *pData = t->pTx;
        while (nLeft) {
            u32 nChunk = LT_MIN(nLeft, (u32)kDescriptorBytes);
            nLeft -= nChunk;
            DmaDescriptor *d = &u->pDescriptors[nIndex++];
            d->dw0 = DMA_DW0(nChunk, nChunk, 0 == nLeft);
            d->pBuffer = pData;
            d->pNext = nLeft ? &u->pDescriptors[nIndex] : NULL;
            pData += nChunk;
        }
        dma->channel[u->nDmaChannel].out.conf0.out_rst = 1;
        dma->channel[u->nDmaChannel].out.conf0.out_rst = 0;
        hw->dma_conf.dma_tx_ena = 1;
        dma->channel[u->nDmaChannel].out.link.addr = (u32)(uintptr_t)u->pDescriptors & 0xFFFFF;
        dma->channel[u->nDmaChannel].out.link.start = 1;
        u->bDmaActive = true;
    } else {
        hw->dma_conf.dma_tx_ena = 0;
        for (u32 w = 0; w < (t->nDataBytes + 3) / 4; w++) {
            u32 nWord = 0;
            for (u32 b = 0; b < 4; b++) if ((w * 4 + b) < t->nDataBytes) nWord |= (u32)t->pTx[w * 4 + b] << (8 * b);
            hw->data_buf[w] = nWord;
        }
    }

    if (bUseInterrupt) hw->dma_int_ena.val |= kIntTransDone;

    /* IDF spi_ll_master_user_start */
    hw->cmd.update = 1;
    while (hw->cmd.update) { }
    hw->cmd.usr = 1;
    return true;
}

/*____________________
  library and units   */

static bool Esp32s3DriverSPI_ReadUnit(LTDeviceConfig *cfg, u32 nSection, SPI_Unit *u) {
    u->name = cfg->ReadString(nSection, "name");
    if (! u->name) { LTLOG_REDALERT("unit.name", NULL); return false; }
    if (2 != cfg->ReadInteger(nSection, "host")) { LTLOG_REDALERT("unit.host", "host must be 2"); return false; }
    u->clk = (u8)cfg->ReadInteger(nSection, "clk");
    u->cs  = (u8)cfg->ReadInteger(nSection, "cs");
    static const char *s_dataKeys[4] = { "d0", "d1", "d2", "d3" };
    bool bQuad = true;
    for (u32 i = 0; i < 4; i++) {
        s64 nPin = cfg->ReadInteger(nSection, s_dataKeys[i]);
        u->d[i] = (nPin > 0 || (0 == i)) ? (u8)nPin : 0xFF;       /* GPIO 0 is not usable as a quad line here */
        if (0xFF == u->d[i]) bQuad = false;
    }
    u->nDmaChannel = (u8)cfg->ReadInteger(nSection, "dmaChannel");
    if (u->nDmaChannel > 4) { LTLOG_REDALERT("unit.dma", "dmaChannel must be 0 to 4"); return false; }
    if (! Esp32GPIO_IsValidPin(u->clk) || ! Esp32GPIO_IsValidPin(u->cs) || ! Esp32GPIO_IsValidPin(u->d[0])) {
        LTLOG_REDALERT("unit.pins", "invalid clk, cs or d0 for '%s'", u->name);
        return false;
    }
    u->caps.Freq_min = 1000; u->caps.Freq_max = kMaxClockHz; u->caps.Bits_min = 1; u->caps.Bits_max = 32;
    u->caps.Caps_mask = (u8)(kLTDeviceSPI_Capability_Master | kLTDeviceSPI_Capability_Hardware | kLTDeviceSPI_Capability_Dma
                           | kLTDeviceSPI_Capability_Async | kLTDeviceSPI_Capability_Transaction | (bQuad ? kLTDeviceSPI_Capability_Quad : 0));
    u->cfg.Frequency = 10000000; u->cfg.Bits = 8; u->cfg.Mode = kLTDeviceSPI_Mode_0; u->cfg.Master = true; u->cfg.Dma = true; u->cfg.Async = true;
    u->pDescriptors = (DmaDescriptor *)lt_malloc(sizeof(DmaDescriptor) * kMaxDescriptors);
    return u->pDescriptors != NULL;
}

static bool Esp32s3DriverSPIImpl_LibInit(void) {
    lt_memset(&S, 0, sizeof(S));
    LTDeviceConfig *cfg = lt_openlibrary(LTDeviceConfig);
    if (! cfg) return false;
    bool bOK = true;
    u32 nDriverSection = cfg->GetDriverSection("LTDeviceSPI", "Esp32s3DriverSPI");
    u32 nUnits = nDriverSection ? cfg->GetNumDeviceUnits(nDriverSection) : 0;
    if (nUnits > 1) { LTLOG_REDALERT("lib.units", "only SPI2 is supported, so one unit"); bOK = false; }
    for (u32 i = 0; bOK && (i < nUnits); i++) {
        bOK = Esp32s3DriverSPI_ReadUnit(cfg, cfg->GetDeviceUnitSectionAt(nDriverSection, i), &S.units[S.nUnits]);
        if (bOK) S.nUnits++;
    }
    lt_closelibrary(cfg);
    if (bOK && S.nUnits) {
        bOK = Esp32s3DriverSPI_InitHardware(&S.units[0]);
        Esp32MapExternalToCPUIrq(kEsp32_CPU0, kEsp32_ExternalIrq_SPI2, kEsp32_IrqNumber_SPI2);
        LT_GetCore()->SetInterruptVector(kEsp32_IrqNumber_SPI2, Esp32s3DriverSPI_Isr, kEsp32_IrqPriority_SPI2);
    }
    if (! bOK) {
        for (u32 i = 0; i < S.nUnits; i++) lt_free(S.units[i].pDescriptors);
        S.nUnits = 0;
    }
    return bOK;
}

static void Esp32s3DriverSPIImpl_LibFini(void) {
    if (S.nUnits) {
        SPI_HW->dma_int_ena.val = 0;
        Esp32_ClockDisablePeripheralClock(kEsp32_Clock_SPI2 | kEsp32_Clock_SPI2_DMA);
        for (u32 i = 0; i < S.nUnits; i++) {
            Esp32GPIO_ClearPinConfig(S.units[i].clk);
            Esp32GPIO_ClearPinConfig(S.units[i].cs);
            for (u32 d = 0; d < 4; d++) if (S.units[i].d[d] != 0xFF) Esp32GPIO_ClearPinConfig(S.units[i].d[d]);
            lt_free(S.units[i].pDescriptors);
        }
    }
    S.nUnits = 0;
}

static u32 Esp32s3DriverSPIImpl_GetNumDeviceUnits(void) { return S.nUnits; }

static u32 Esp32s3DriverSPIImpl_GetBusIndexFromName(const char *busName) {
    for (u32 i = 0; i < S.nUnits; i++) if (0 == lt_strcmp(busName, S.units[i].name)) return i;
    return LT_U32_MAX;
}

static LTDeviceUnit Esp32s3DriverSPIImpl_CreateDeviceUnitHandle(u32 n) {
    if (n >= S.nUnits) return 0;
    LTDeviceUnit hDevice = LT_GetCore()->CreateHandle((LTInterface *)&s_ILTDriverSPI, sizeof(SPI_Unit *));
    if (! hDevice) return 0;
    SPI_Unit **pp = (SPI_Unit **)LT_GetCore()->ReserveHandlePrivateData(hDevice);
    if (! pp) { lt_destroyhandle(hDevice); return 0; }
    *pp = &S.units[n];
    LT_GetCore()->ReleaseHandlePrivateData(hDevice, pp);
    return hDevice;
}

static SPI_Unit *Esp32s3DriverSPI_UnitFromHandle(LTDeviceUnit hDevice) {
    SPI_Unit **pp = (SPI_Unit **)LT_GetCore()->ReserveHandlePrivateData(hDevice);
    SPI_Unit *u = NULL;
    if (pp) { u = *pp; LT_GetCore()->ReleaseHandlePrivateData(hDevice, pp); }
    return u;
}

static bool Esp32s3DriverSPIImpl_GetDeviceCapabilities(LTDeviceUnit unit, LTDeviceSPI_Capabilities *pCaps) {
    SPI_Unit *u = Esp32s3DriverSPI_UnitFromHandle(unit);
    if (! u || ! pCaps) return false;
    *pCaps = u->caps;
    return true;
}

static bool Esp32s3DriverSPIImpl_GetDeviceConfiguration(LTDeviceUnit unit, LTDeviceSPI_Configuration *pCfg) {
    SPI_Unit *u = Esp32s3DriverSPI_UnitFromHandle(unit);
    if (! u || ! pCfg) return false;
    *pCfg = u->cfg;
    return true;
}

static bool Esp32s3DriverSPIImpl_SetDeviceConfiguration(LTDeviceUnit unit, const LTDeviceSPI_Configuration *pCfg) {
    SPI_Unit *u = Esp32s3DriverSPI_UnitFromHandle(unit);
    if (! u || ! pCfg || (pCfg->Frequency < u->caps.Freq_min) || (pCfg->Frequency > u->caps.Freq_max) || ! pCfg->Master || (pCfg->Mode > kLTDeviceSPI_Mode_3)) {
        LTLOG_YELLOWALERT("cfg.caps", NULL);
        return false;
    }
    if (LTAtomic_Load(&u->busy)) return false;      /* not while a transaction is running */
    u->cfg = *pCfg;
    Esp32s3DriverSPI_ApplyConfig(u);
    return true;
}

static bool Esp32s3DriverSPIImpl_SPIMasterTransfer(LTDeviceUnit unit, u8 *pRx, u8 *pTx, u32 nLen, LTSPI_SPIMasterTransferStatusCallback *pCallback, void *pClientData) {
    LT_UNUSED(unit); LT_UNUSED(pRx); LT_UNUSED(pTx); LT_UNUSED(nLen); LT_UNUSED(pCallback); LT_UNUSED(pClientData);
    return false;       /* use SPIMasterTransaction */
}

static bool Esp32s3DriverSPIImpl_SPIMasterTransaction(LTDeviceUnit unit, const LTDeviceSPI_Transaction *t, LTSPI_SPIMasterTransferStatusCallback *pCallback, void *pClientData) {
    SPI_Unit *u = Esp32s3DriverSPI_UnitFromHandle(unit);
    if (! u || ! t) return false;
    bool bQuadOK = (u->caps.Caps_mask & kLTDeviceSPI_Capability_Quad) ? true : false;
    if ((t->nCmdBits > 16) || (t->nAddrBits > 32) || ((1 != t->nDataLines) && (2 != t->nDataLines) && (4 != t->nDataLines))
        || ((t->nDataLines > 1) && ! bQuadOK) || (t->nDataBytes > kMaxTransactionBytes) || (t->nDataBytes && ! t->pTx)
        || t->nRxBytes > kFifoBytes || (t->nRxBytes && (! t->pRx || t->nDataBytes || pCallback))) {
        LTLOG_YELLOWALERT("xfer.args", NULL);
        return false;
    }
    if ((t->nDataBytes > kFifoBytes) && ! Esp32s3DriverSPI_IsDmaReadable(t->pTx, t->nDataBytes)) {
        LTLOG_YELLOWALERT("xfer.dma.addr", "data of %lu bytes is not in DMA capable memory", LT_Pu32(t->nDataBytes));
        return false;
    }
    if (LTAtomic_Exchange(&u->busy, 1)) return false;

    if (pCallback) {
        u32 nMask = LT_GetCore()->Disable();
        u->hCallbackUnit = unit; u->pCallback = pCallback; u->pCallbackClientData = pClientData;
        S.pActive = u;
        LT_GetCore()->Enable(nMask);
        if (! Esp32s3DriverSPI_Start(u, t, true)) { Esp32s3DriverSPI_Finish(u, kLTSPI_TransferStatus_Error); return false; }
        return true;
    }

    /* blocking: poll for completion without the interrupt */
    u->pCallback = NULL;
    S.pActive = NULL;
    Esp32s3DriverSPI_Start(u, t, false);
    LTTime nStart = LT_GetCore()->GetKernelTime();
    bool bDone = false;
    while (! (bDone = (0 != (SPI_HW->dma_int_raw.val & kIntTransDone)))) {
        if (LTTime_GetMilliseconds(LT_GetCore()->GetKernelTime()) - LTTime_GetMilliseconds(nStart) > kPollTimeoutMs) break;
    }
    if (! bDone) LTLOG_REDALERT("xfer.timeout", NULL);
    if (bDone && t->nRxBytes) {
        for (u32 i = 0; i < t->nRxBytes; i++) t->pRx[i] = (u8)(SPI_HW->data_buf[i / 4] >> (8 * (i % 4)));
    }
    Esp32s3DriverSPI_Finish(u, bDone ? kLTSPI_TransferStatus_Completed : kLTSPI_TransferStatus_Error);
    return bDone;
}

define_LTLIBRARY_INTERFACE(ILTDriverSPI) {
    .GetBusIndexFromName    = Esp32s3DriverSPIImpl_GetBusIndexFromName,
    .GetDeviceCapabilities  = Esp32s3DriverSPIImpl_GetDeviceCapabilities,
    .GetDeviceConfiguration = Esp32s3DriverSPIImpl_GetDeviceConfiguration,
    .SetDeviceConfiguration = Esp32s3DriverSPIImpl_SetDeviceConfiguration,
    .SPIMasterTransfer      = Esp32s3DriverSPIImpl_SPIMasterTransfer,
    .SPIMasterTransaction   = Esp32s3DriverSPIImpl_SPIMasterTransaction,
} LTLIBRARY_DEFINITION;

LTLIBRARY_EXPORT_INTERFACES(Esp32s3DriverSPI, (ILTDriverSPI))

/******************************************************************************
 *  LOG
 ******************************************************************************
 *  02-Dec-26   dwoodward   created
 */
