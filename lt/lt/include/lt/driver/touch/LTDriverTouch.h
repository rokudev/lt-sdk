/*******************************************************************************
 * <lt/driver/touch/LTDriverTouch.h>
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 *******************************************************************************
 *  @file LTDriverTouch.h header for the driver object interface of LTDeviceTouch
 */

/**
 * @defgroup ltdriver_touch LTDriverTouch
 * @ingroup ltdriver
 * @{
 *
 * @brief LT Driver interface for a touch panel, used by LTDeviceTouch.
 *
 * A driver reports raw finger positions in the panel's own axes; the device applies axis settings,
 * detects gestures and delivers events.  The driver says when there is something new to read by calling
 * the data-ready procedure the device gave it, which may be from interrupt context.
 */

#ifndef LT_INCLUDE_LT_DRIVER_TOUCH_LTDRIVERTOUCH_H
#define LT_INCLUDE_LT_DRIVER_TOUCH_LTDRIVERTOUCH_H

#include <lt/device/touch/LTDeviceTouch.h>

LT_EXTERN_C_BEGIN

/* ______________________
   LTDriverTouch types  */

typedef void (LTDriverTouch_DataReadyProc)(void *pClientData) LT_ISR_SAFE;
    /**< called when the panel has a new sample to Read(), including when the last finger lifts */

#ifndef DOXY_SKIP // [

/* ____________________
   LTDriverTouch API */

typedef_LTObject(LTDriverTouch, 1) {

    bool (* GetInfo)(LTDriverTouch *touchDriver, LTDeviceTouch_Info *pInfoOut);
        /**< gets the raw size of the panel and its point count; no axis settings have been applied */

    bool (* PowerOn)(LTDriverTouch *touchDriver);
        /**< powers up and initializes the panel so that it reports touches; safe to call when already on */

    void (* PowerOff)(LTDriverTouch *touchDriver);
        /**< powers the panel down; safe to call when already off */

    bool (* Read)(LTDriverTouch *touchDriver, LTDeviceTouch_Sample *pSampleOut);
        /**< reads the panel's current state, in its own axes; may block briefly on a bus transfer, so not from interrupt context */

    void (* SetDataReadyProc)(LTDriverTouch *touchDriver, LTDriverTouch_DataReadyProc *pDataReadyProc, void *pClientData);
        /**< sets, or with NULL clears, the procedure to call when a new sample is ready */

} LTOBJECT_API;

#endif  // DOXY_SKIP ]

LT_EXTERN_C_END

/** @} */

#endif /* #ifndef LT_INCLUDE_LT_DRIVER_TOUCH_LTDRIVERTOUCH_H */

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  08-Dec-26   dwoodward   created
 */
