/******************************************************************************
 * platforms/esp32/source/esp32/driver/i2c/esp32s3/Esp32s3DriverI2C.c
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 *
 * ESP32-S3 hardware I2C master driver implementing the ILTDriverI2C interface.
 *
 * The S3 has two I2C controllers.  Each runs a list of up to 8 commands (restart, write, read,
 * stop, end) over a 32 byte FIFO, so one call moves at most 30 bytes each way.  A call that gives
 * both bytes to write and bytes to read is one bus transaction with a repeated start between them.
 * Transfers are polled; the callback, if any, is made before the call returns.
 *
 * The register sequences follow ESP-IDF v4.4 hal/i2c_ll.h for this chip, with the register
 * structure from the IDF headers vendored for the bootloader.
 *
 * Units come from LTDeviceConfig.json:
 *   "config":{ "device":[ { "lib":"LTDeviceI2C", "driver":[ { "lib":"Esp32s3DriverI2C",
 *       "units":{ "0":{ "name":"sensors", "port":0, "sda":15, "scl":14, "frequency":400000 } } } ] } ] }
 * "frequency" is optional (default 100 kHz); the bus needs external pull-ups.
 *****************************************************************************/

#include <lt/core/LTCore.h>
#include <lt/core/LTTime.h>
#include <lt/core/LTStdlib.h>
#include <lt/device/i2c/LTDeviceI2C.h>
#include <lt/device/config/LTDeviceConfig.h>

#include "Esp32_Registers.h"
#include "Esp32_Clock.h"
#include "Esp32_GPIO.h"
#include "soc/i2c_struct.h"

DEFINE_LTLOG_SECTION("esp32s3.drv.i2c");

/* Instance state */
typedef struct {
    const char                *name;
    u8                         port;
    u8                         sdaGpio;
    u8                         sclGpio;
    u32                        nRefCount;
    LTMutex                   *mutex;
    LTDeviceI2C_Configuration  cfg;
    LTDeviceI2C_Capabilities   caps;
} I2C_Instance;

static struct {
    I2C_Instance *pInstances;
    u32           nCount;
} S;

/* =========================================================================
 * Hardware
 * ========================================================================= */

#define I2C_HW(port)        ((i2c_dev_t *)((port) == 0u ? 0x60013000UL : 0x60027000UL))

/* command opcodes of the S3 controller, IDF i2c_ll.h */
enum { kOpRestart = 6, kOpWrite = 1, kOpRead = 3, kOpStop = 2, kOpEnd = 4 };

#define CMD_ACK_EN          (1u << 8)       /* check the slave's ACK during a WRITE */
#define CMD_ACK_VAL         (1u << 10)      /* the ACK level sent after a READ: 1 = NACK, to end the read */
#define CMD(op, n, flags)   (((u32)(op) << 11) | (u32)(n) | (flags))

/* interrupt raw bits */
#define INT_ARB_LOST        (1u << 5)
#define INT_TRANS_COMPLETE  (1u << 7)
#define INT_TIME_OUT        (1u << 8)
#define INT_NACK            (1u << 10)
#define INT_ALL             0x3FFFu

#define SOURCE_CLK_HZ       40000000u       /* the XTAL, selected with sclk_sel = 0 */

/* GPIO matrix signals, IDF soc/gpio_sig_map.h */
#define I2C0_SCL_SIG        89u
#define I2C0_SDA_SIG        90u
#define I2C1_SCL_SIG        91u
#define I2C1_SDA_SIG        92u

enum { kPollTimeoutMs = 50, kMaxBytes = 30 };

static void HwResetFifos(u8 port) {
    i2c_dev_t *hw = I2C_HW(port);
    hw->fifo_conf.tx_fifo_rst = 1;  hw->fifo_conf.tx_fifo_rst = 0;
    hw->fifo_conf.rx_fifo_rst = 1;  hw->fifo_conf.rx_fifo_rst = 0;
}

static void HwClearInterrupts(u8 port) {
    i2c_dev_t *hw = I2C_HW(port);
    hw->int_ena.val = 0;
    hw->int_clr.val = INT_ALL;
}

/* IDF i2c_ll_cal_bus_clk and i2c_ll_set_bus_timing */
static void HwConfigure(u8 port, u32 freq) {
    i2c_dev_t *hw = I2C_HW(port);
    if (! freq) freq = 100000u;
    u32 nDiv       = SOURCE_CLK_HZ / (freq * 1024u) + 1u;
    u32 nHalf      = (SOURCE_CLK_HZ / nDiv) / freq / 2u;
    u32 nWaitHigh  = (freq >= 80000u) ? (nHalf / 2u - 2u) : (nHalf / 4u);
    u32 nHigh      = nHalf - nWaitHigh;
    u32 nHold      = nHalf / 4u;
    u32 nSample    = nHalf / 2u;
    u32 nTimeout   = (u32)(32 - __builtin_clz(5u * nHalf)) + 2u;

    hw->ctr.val = (1u << 0) | (1u << 1) | (1u << 4) | (1u << 8);       /* sda/scl force out, master, clock enable */
    hw->clk_conf.sclk_sel = 0;
    hw->clk_conf.sclk_div_num = nDiv - 1u;
    hw->filter_cfg.val = 7u | (7u << 4) | (1u << 8) | (1u << 9);       /* glitch filters on, 7 clocks */
    hw->scl_low_period.scl_low_period = nHalf - 1u;
    hw->scl_high_period.scl_high_period = nHigh;
    hw->scl_high_period.scl_wait_high_period = nWaitHigh;
    hw->sda_hold.sda_hold_time = nHold - 1u;
    hw->sda_sample.sda_sample_time = nSample - 1u;
    hw->scl_rstart_setup.scl_rstart_setup_time = nHalf - 1u;
    hw->scl_stop_setup.scl_stop_setup_time = nHalf - 1u;
    hw->scl_start_hold.scl_start_hold_time = nHalf - 1u;
    hw->scl_stop_hold.scl_stop_hold_time = nHalf - 1u;
    hw->to.time_out_value = nTimeout;
    hw->to.time_out_en = 1;
    hw->fifo_conf.nonfifo_en = 0;
    hw->ctr.conf_upgate = 1;
}

static void HwConnectGpio(u8 port, u8 sdaPin, u8 sclPin) {
    u8 sdaSig = (port == 0u) ? (u8)I2C0_SDA_SIG : (u8)I2C1_SDA_SIG;
    u8 sclSig = (port == 0u) ? (u8)I2C0_SCL_SIG : (u8)I2C1_SCL_SIG;

    /* open drain with the internal pull-up; bidirectional through the GPIO matrix */
    Esp32GPIO_ConfigPin(sdaPin, kEsp32GPIO_Direction_Input, kEsp32GPIO_PullUp, kEsp32GPIO_Function_GPIO);
    Esp32GPIO_ConfigOutputType(sdaPin, kEsp32GPIO_OutputType_OpenDrain);
    Esp32GPIO_ConfigMatrixPin(sdaPin, sdaSig, kEsp32GPIO_Direction_Output, false);
    Esp32GPIO_ConfigMatrixPin(sdaPin, sdaSig, kEsp32GPIO_Direction_Input,  false);

    Esp32GPIO_ConfigPin(sclPin, kEsp32GPIO_Direction_Input, kEsp32GPIO_PullUp, kEsp32GPIO_Function_GPIO);
    Esp32GPIO_ConfigOutputType(sclPin, kEsp32GPIO_OutputType_OpenDrain);
    Esp32GPIO_ConfigMatrixPin(sclPin, sclSig, kEsp32GPIO_Direction_Output, false);
    Esp32GPIO_ConfigMatrixPin(sclPin, sclSig, kEsp32GPIO_Direction_Input,  false);
}

/* Disables and re-enables the controller, which resets it, then sets it up again; recovers from a stalled bus. */
static void HwFullReset(u8 port, u32 freq) {
    u32 clkBit = (port == 0u) ? kEsp32_Clock_I2C_EXT0 : kEsp32_Clock_I2C_EXT1;
    Esp32_ClockDisablePeripheralClock(clkBit);
    for (volatile u32 i = 0u; i < 200u; ++i) {}
    Esp32_ClockEnablePeripheralClock(clkBit);
    HwResetFifos(port);
    HwClearInterrupts(port);
    HwConfigure(port, freq);
}

/* Polls until the transaction completes or fails; false on NACK, lost arbitration or timeout. */
static bool HwWaitDone(u8 port, u32 freq) {
    i2c_dev_t *hw = I2C_HW(port);
    LTTime nStart = LT_GetCore()->GetKernelTime();
    for (;;) {
        u32 raw = hw->int_raw.val;
        if (raw & (INT_NACK | INT_ARB_LOST)) {
            LTLOG("wait.err", "int_raw=0x%lx port=%lu", LT_Pu32(raw), LT_Pu32((u32)port));
            hw->int_clr.val = INT_ALL;
            hw->ctr.fsm_rst = 1;
            HwResetFifos(port);
            return false;
        }
        if (raw & INT_TRANS_COMPLETE) {
            hw->int_clr.val = INT_ALL;
            return true;
        }
        if ((raw & INT_TIME_OUT) || (LTTime_GetMilliseconds(LT_GetCore()->GetKernelTime()) - LTTime_GetMilliseconds(nStart) > kPollTimeoutMs)) {
            LTLOG_YELLOWALERT("wait.timeout", "port=%lu int_raw=0x%lx", LT_Pu32((u32)port), LT_Pu32(raw));
            HwFullReset(port, freq);
            return false;
        }
    }
}

LT_INLINE void WriteCmd(u8 port, u8 slot, u32 cmd) {
    ((volatile u32 *)&I2C_HW(port)->comd0)[slot] = cmd;
}

LT_INLINE void StartTransaction(u8 port) {
    i2c_dev_t *hw = I2C_HW(port);
    hw->ctr.conf_upgate = 1;
    hw->ctr.trans_start = 1;
}

/* One bus transaction: [start] write tx [restart] read rx [stop].  The address byte goes out after each start. */
static bool RunTransfer(I2C_Instance *inst, u8 addr, void *rxBuf, u32 rxLen, const void *txBuf, u32 txLen, bool start, bool stop) {
    u8 port = inst->port;
    i2c_dev_t *hw = I2C_HW(port);
    HwResetFifos(port);
    HwClearInterrupts(port);

    u8 slot = 0u;
    if (txLen) {
        if (start) { WriteCmd(port, slot++, CMD(kOpRestart, 0, 0)); hw->data.val = (u32)((addr << 1u) | 0u); }
        for (u32 i = 0u; i < txLen; ++i) hw->data.val = ((const u8 *)txBuf)[i];
        WriteCmd(port, slot++, CMD(kOpWrite, txLen + (start ? 1u : 0u), CMD_ACK_EN));
    }
    if (rxLen) {
        if (txLen || start) {
            WriteCmd(port, slot++, CMD(kOpRestart, 0, 0));
            hw->data.val = (u32)((addr << 1u) | 1u);
            WriteCmd(port, slot++, CMD(kOpWrite, 1, CMD_ACK_EN));
        }
        if (rxLen > 1u) WriteCmd(port, slot++, CMD(kOpRead, rxLen - 1u, 0));
        WriteCmd(port, slot++, CMD(kOpRead, 1, CMD_ACK_VAL));       /* NACK the last byte so the slave lets go of SDA */
    }
    WriteCmd(port, slot++, CMD(stop ? kOpStop : kOpEnd, 0, 0));

    StartTransaction(port);
    if (! HwWaitDone(port, inst->cfg.Frequency)) return false;
    for (u32 i = 0u; i < rxLen; ++i) ((u8 *)rxBuf)[i] = (u8)(hw->data.val & 0xFFu);
    return true;
}

static bool DoTransfer(I2C_Instance *inst, u8 addr, void *rxBuf, u32 rxLen, const void *txBuf, u32 txLen, bool issueStart, bool issueStop) {
    return RunTransfer(inst, addr, rxBuf, rxLen, txBuf, txLen, issueStart, issueStop);
}

/* =========================================================================
 * Instance init / shutdown
 * ========================================================================= */

static bool InitInstance(I2C_Instance *inst) {
    u32 clkBit = (inst->port == 0u) ? kEsp32_Clock_I2C_EXT0 : kEsp32_Clock_I2C_EXT1;
    Esp32_ClockEnablePeripheralClock(clkBit);
    HwResetFifos(inst->port);
    HwClearInterrupts(inst->port);
    HwConnectGpio(inst->port, inst->sdaGpio, inst->sclGpio);
    HwConfigure(inst->port, inst->cfg.Frequency);
    return true;
}

static void ShutdownInstance(I2C_Instance *inst) {
    u32 clkBit = (inst->port == 0u) ? kEsp32_Clock_I2C_EXT0 : kEsp32_Clock_I2C_EXT1;
    HwClearInterrupts(inst->port);
    Esp32_ClockDisablePeripheralClock(clkBit);
    Esp32GPIO_ClearPinConfig(inst->sdaGpio);
    Esp32GPIO_ClearPinConfig(inst->sclGpio);
    if (inst->mutex) {
        lt_destroyobject(inst->mutex);
        inst->mutex = NULL;
    }
}

/* =========================================================================
 * LTDeviceConfig parsing
 * ========================================================================= */

static bool ConfigureDeviceUnit(LTDeviceConfig *cfg, I2C_Instance *inst, u32 section) {
    if (!(inst->name = cfg->ReadString(section, "name"))) {
        LTLOG_REDALERT("cdu.name", NULL); return false;
    }
    u32 port = cfg->ReadInteger(section, "port");
    if (port > 1u) {
        LTLOG_REDALERT("cdu.port", "port must be 0 or 1"); return false;
    }
    inst->port    = (u8)port;
    inst->sdaGpio = (u8)cfg->ReadInteger(section, "sda");
    inst->sclGpio = (u8)cfg->ReadInteger(section, "scl");

    inst->caps.Freq_min  = 10000u;
    inst->caps.Freq_max  = 1000000u;
    inst->caps.Caps_mask = (u8)(kLTDeviceI2C_Capability_Master
                              | kLTDeviceI2C_Capability_Hardware);

    s64 nFrequency = cfg->ReadInteger(section, "frequency");
    inst->cfg.Frequency = nFrequency ? (u32)nFrequency : 100000u;
    inst->cfg.Master    = true;
    inst->cfg.Dma       = false;
    inst->cfg.Async     = false;

    if (!(inst->mutex = lt_createobject(LTMutex))) {
        LTLOG_REDALERT("cdu.mutex", NULL); return false;
    }
    return true;
}

static bool ConfigureDeviceUnits(void) {
    if (S.nCount || S.pInstances) return false;
    LTDeviceConfig *cfg = lt_openlibrary(LTDeviceConfig);
    if (!cfg) { LTLOG_REDALERT("cdus.cfg", NULL); return false; }

    u32 driverSection = cfg->GetDriverSection("LTDeviceI2C", "Esp32s3DriverI2C");
    S.nCount = cfg->GetNumDeviceUnits(driverSection);
    if (!S.nCount) { lt_closelibrary(cfg); return true; }

    S.pInstances = lt_malloc(S.nCount * sizeof(I2C_Instance));
    if (!S.pInstances) {
        LTLOG_REDALERT("cdus.oom", NULL); lt_closelibrary(cfg); return false;
    }
    lt_memset(S.pInstances, 0, S.nCount * sizeof(I2C_Instance));

    for (u32 i = 0u; i < S.nCount; ++i) {
        u32 unitSection = cfg->GetDeviceUnitSectionAt(driverSection, i);
        if (!unitSection ||
            !ConfigureDeviceUnit(cfg, &S.pInstances[i], unitSection)) {
            LTLOG_REDALERT("cdus.unit", "failed unit %lu", LT_Pu32(i));
            lt_closelibrary(cfg);
            return false;
        }
    }
    lt_closelibrary(cfg);
    return true;
}

/* =========================================================================
 * Library init / fini
 * ========================================================================= */

define_LTDEVICE_DRIVER_IMPLEMENTATION(ILTDriverI2C, Esp32s3DriverI2C);

static bool Esp32s3DriverI2CImpl_LibInit(void) {
    S.pInstances = NULL;
    S.nCount     = 0u;
    if (!ConfigureDeviceUnits()) return false;
    for (u32 i = 0u; i < S.nCount; ++i) {
        if (!InitInstance(&S.pInstances[i])) {
            LTLOG_REDALERT("lib.init", "failed init unit %lu", LT_Pu32(i));
            return false;
        }
    }
    return true;
}

static void Esp32s3DriverI2CImpl_LibFini(void) {
    if (S.pInstances) {
        for (u32 i = S.nCount; i; --i)
            ShutdownInstance(&S.pInstances[i - 1u]);
        lt_free(S.pInstances);
        S.pInstances = NULL;
    }
    S.nCount = 0u;
}

/* =========================================================================
 * ILTDriverI2C implementation
 * ========================================================================= */

static ILTDriverI2C s_ILTDriverI2C;

static I2C_Instance *InstanceFromHandle(LTDeviceUnit hDevice) {
    I2C_Instance **pp = (I2C_Instance **)LT_GetCore()->ReserveHandlePrivateData(hDevice);
    I2C_Instance  *inst = NULL;
    if (pp) {
        inst = *pp;
        LT_GetCore()->ReleaseHandlePrivateData(hDevice, pp);
    }
    return inst;
}

static u32 Esp32s3DriverI2CImpl_GetNumDeviceUnits(void) { return S.nCount; }

static u32 Esp32s3DriverI2CImpl_GetBusIndexFromName(const char *busName) {
    for (u32 i = 0u; i < S.nCount; ++i) {
        if (lt_strcmp(busName, S.pInstances[i].name) == 0)
            return i;
    }
    return LT_U32_MAX;
}

static void OnDestroyHandle(LTHandle hDevice) {
    I2C_Instance *inst = InstanceFromHandle(hDevice);
    if (!inst) return;
    inst->mutex->API->Lock(inst->mutex);
    if (inst->nRefCount > 0u) --inst->nRefCount;
    inst->mutex->API->Unlock(inst->mutex);
}

static LTDeviceUnit Esp32s3DriverI2CImpl_CreateDeviceUnitHandle(u32 n) {
    if (n >= S.nCount) return 0;
    LTDeviceUnit hDevice = LT_GetCore()->CreateHandle(
        (LTInterface *)&s_ILTDriverI2C, sizeof(I2C_Instance *));
    if (!hDevice) return 0;
    bool ok = false;
    I2C_Instance **pp = (I2C_Instance **)LT_GetCore()->ReserveHandlePrivateData(hDevice);
    if (pp) {
        I2C_Instance *inst = *pp = &S.pInstances[n];
        inst->mutex->API->Lock(inst->mutex);
        ++inst->nRefCount;
        inst->mutex->API->Unlock(inst->mutex);
        ok = true;
        LT_GetCore()->ReleaseHandlePrivateData(hDevice, pp);
    }
    if (!ok) { lt_destroyhandle(hDevice); return 0; }
    return hDevice;
}

static bool Esp32s3DriverI2CImpl_GetDeviceCapabilities(
        LTDeviceUnit unit, LTDeviceI2C_Capabilities *pCaps) {
    I2C_Instance *inst = InstanceFromHandle(unit);
    if (!inst || !pCaps) return false;
    lt_memcpy(pCaps, &inst->caps, sizeof(LTDeviceI2C_Capabilities));
    return true;
}

static bool Esp32s3DriverI2CImpl_GetDeviceConfiguration(
        LTDeviceUnit unit, LTDeviceI2C_Configuration *pCfg) {
    I2C_Instance *inst = InstanceFromHandle(unit);
    if (!inst || !pCfg) return false;
    lt_memcpy(pCfg, &inst->cfg, sizeof(LTDeviceI2C_Configuration));
    return true;
}

static bool Esp32s3DriverI2CImpl_SetDeviceConfiguration(
        LTDeviceUnit unit, const LTDeviceI2C_Configuration *pCfg) {
    I2C_Instance *inst = InstanceFromHandle(unit);
    if (!inst || !pCfg) return false;
    if (!I2C_CONFIG_CAPS_OK(pCfg, &inst->caps)) {
        LTLOG_YELLOWALERT("cfg.caps", "freq=%lu out of range", LT_Pu32(pCfg->Frequency));
        return false;
    }
    lt_memcpy(&inst->cfg, pCfg, sizeof(LTDeviceI2C_Configuration));
    HwConfigure(inst->port, inst->cfg.Frequency);
    return true;
}

static void Esp32s3DriverI2CImpl_SetTransferTimeout(LTDeviceUnit unit, LTTime timeout) {
    LT_UNUSED(unit);
    LT_UNUSED(timeout);
}

static bool Esp32s3DriverI2CImpl_I2CMasterTransfer(
        LTDeviceUnit unit, u8 addr,
        void *rxBuf, u32 rxLen,
        const void *txBuf, u32 txLen,
        bool issueStart, bool issueStop,
        LTI2C_I2CMasterTransferStatusCallback *pCallback, void *pClientData) {
    I2C_Instance *inst = InstanceFromHandle(unit);
    if (!inst) return false;
    if (!rxLen && !txLen) return false;

    /* Payload guard: TX FIFO is 32 bytes; we need up to 2 bytes for address */
    if (txLen > 30u || rxLen > 30u) {
        LTLOG_REDALERT("xfer.oversize", "tx=%lu rx=%lu", LT_Pu32(txLen), LT_Pu32(rxLen));
        return false;
    }

    inst->mutex->API->Lock(inst->mutex);
    bool ok = DoTransfer(inst, addr, rxBuf, rxLen, txBuf, txLen, issueStart, issueStop);
    inst->mutex->API->Unlock(inst->mutex);
    if (pCallback) pCallback(unit, ok ? kLTI2C_TransferStatus_Completed : kLTI2C_TransferStatus_Error, pClientData);
    return ok;
}

static bool Esp32s3DriverI2CImpl_Reset(LTDeviceUnit unit) {
    I2C_Instance *inst = InstanceFromHandle(unit);
    if (!inst) return false;
    inst->mutex->API->Lock(inst->mutex);
    HwResetFifos(inst->port);
    HwClearInterrupts(inst->port);
    HwConfigure(inst->port, inst->cfg.Frequency);
    inst->mutex->API->Unlock(inst->mutex);
    return true;
}

static bool Esp32s3DriverI2CImpl_ProbeAddress(LTDeviceUnit unit, u8 addr) {
    I2C_Instance *inst = InstanceFromHandle(unit);
    if (!inst) return false;
    inst->mutex->API->Lock(inst->mutex);
    u8 port = inst->port;
    i2c_dev_t *hw = I2C_HW(port);
    HwResetFifos(port);
    HwClearInterrupts(port);
    /* start, write the address, stop: an ACK means a device is there */
    hw->data.val = (u32)((addr << 1u) | 0u);
    WriteCmd(port, 0, CMD(kOpRestart, 0, 0));
    WriteCmd(port, 1, CMD(kOpWrite, 1, CMD_ACK_EN));
    WriteCmd(port, 2, CMD(kOpStop, 0, 0));
    StartTransaction(port);
    bool present = HwWaitDone(port, inst->cfg.Frequency);
    inst->mutex->API->Unlock(inst->mutex);
    LTLOG("probe", "addr=0x%lx %s", LT_Pu32((u32)addr), present ? "ACK" : "NACK");
    return present;
}

/* =========================================================================
 * Interface and library root binding
 * ========================================================================= */

define_LTLIBRARY_INTERFACE(ILTDriverI2C, OnDestroyHandle) {
    .GetBusIndexFromName    = Esp32s3DriverI2CImpl_GetBusIndexFromName,
    .GetDeviceCapabilities  = Esp32s3DriverI2CImpl_GetDeviceCapabilities,
    .GetDeviceConfiguration = Esp32s3DriverI2CImpl_GetDeviceConfiguration,
    .SetDeviceConfiguration = Esp32s3DriverI2CImpl_SetDeviceConfiguration,
    .SetTransferTimeout     = Esp32s3DriverI2CImpl_SetTransferTimeout,
    .I2CMasterTransfer      = Esp32s3DriverI2CImpl_I2CMasterTransfer,
    .Reset                  = Esp32s3DriverI2CImpl_Reset,
    .ProbeAddress           = Esp32s3DriverI2CImpl_ProbeAddress,
} LTLIBRARY_DEFINITION;

LTLIBRARY_EXPORT_INTERFACES(Esp32s3DriverI2C, (ILTDriverI2C))

/******************************************************************************
 *  LOG
 ******************************************************************************
 *  02-Jun-26   created — hardware I²C master for ESP32-CAM SCCB bus
 */
