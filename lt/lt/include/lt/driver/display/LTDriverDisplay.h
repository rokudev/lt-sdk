/*******************************************************************************
 * <lt/driver/display/LTDriverDisplay.h>
 *
 * Driver interface for pixel displays.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 *******************************************************************************
 *  @file LTDriverDisplay.h header for private driver interface object LTDriverDisplay
 */

/**
 * @defgroup ltdriver_display LTDriverDisplay
 * @ingroup ltdriver
 * @{
 *
 * @brief LT Driver Library for pixel displays.
 *
 * LTObjects of type LTDriverDisplay are intended for use by LTDeviceDisplay ONLY.
 *
 * IMPLEMENTING DRIVER-LEVEL SUPPORT FOR LTDeviceDisplay
 * =====================================================
 *
 * A display driver library implements a specialization of the LTDriverDisplay LTObject.
 * LTDeviceDisplay is the only library that creates LTDriverDisplay objects; it does so with
 * lt_createdriverobject_fordevice() using the driver named for the device unit in
 * LTDeviceConfig.json.  The driver describes its panel from the unit's config object.
 *
 * The Device level validates arguments (bounds, power state, stride), allows only one flush
 * in flight, and turns completion into a client event.  A driver must not duplicate that.
 *
 * A driver must:
 * - report its geometry from GetInfo as soon as it is constructed;
 * - transfer exactly the rectangle it is handed, and call the flush-done procedure exactly
 *   once for each Flush that returned true, from any context, including from inside Flush
 *   itself and from an ISR;
 * - be done reading the caller's pixel memory when it reports flush-done.
 *
 * @internal
 * LTDriverDisplayMipiDsi (a MIPI-DSI panel, any platform with an LTDeviceMipiDsi) and
 * LTDriverDisplayRamFB (a frame buffer in RAM, for hosts and tests) implement it.
 * @endinternal
 */

#ifndef LT_INCLUDE_LT_DRIVER_DISPLAY_LTDRIVERDISPLAY_H
#define LT_INCLUDE_LT_DRIVER_DISPLAY_LTDRIVERDISPLAY_H

#include <lt/device/display/LTDeviceDisplay.h>

LT_EXTERN_C_BEGIN

/* ________________________
   LTDriverDisplay types  */

typedef void (LTDriverDisplay_FlushDoneProc)(bool bSuccess, void *pClientData) LT_ISR_SAFE;

#ifndef DOXY_SKIP // [

/* _____________________
   LTDriverDisplay API */

typedef_LTObject(LTDriverDisplay, 1) {
    bool (* GetInfo)(LTDriverDisplay *displayDriver, LTDeviceDisplay_Info *pInfoOut);
    bool (* PowerOn)(LTDriverDisplay *displayDriver);
    void (* PowerOff)(LTDriverDisplay *displayDriver);
    bool (* Flush)(LTDriverDisplay *displayDriver, const LTDeviceDisplay_Area *pArea, const void *pPixels, u32 nStrideBytes);
    void (* SetFlushDoneProc)(LTDriverDisplay *displayDriver, LTDriverDisplay_FlushDoneProc *pFlushDoneProc, void *pClientData);
    bool (* SetBacklight)(LTDriverDisplay *displayDriver, u32 nPercent);
    bool (* ReadBack)(LTDriverDisplay *displayDriver, const LTDeviceDisplay_Area *pArea, void *pPixelsOut, u32 nStrideBytes);
} LTOBJECT_API;

#endif  // DOXY_SKIP ]

LT_EXTERN_C_END

/** @} */

#endif /* #ifndef LT_INCLUDE_LT_DRIVER_DISPLAY_LTDRIVERDISPLAY_H */

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  23-Nov-26   dwoodward   created
 */
