/*******************************************************************************
 * <lt/device/display/LTDeviceDisplay.h>
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 *******************************************************************************
 *  @file LTDeviceDisplay.h header for public interface object LTDeviceDisplay
 */

/**
 * @defgroup ltdevice_display LTDeviceDisplay
 * @ingroup ltdevice
 * @{
 *
 * @brief LT Device Library for a pixel display.
 *
 * LTDeviceDisplay is the smallest interface a graphics library needs to put pixels
 * on a screen: report the panel geometry, power it, push rectangles of pixels to
 * it, and learn when each push has completed.  It says nothing about how the panel
 * is connected (MIPI-DSI, SPI, a RAM buffer, ...); that is the driver's business.
 *
 * Typical use:
 * <pre>
 *     LTDeviceDisplay *display = lt_createdeviceobject(LTDeviceDisplay);
 *     LTDeviceDisplay_Info info;
 *     display->API->GetInfo(display, &info);
 *     display->API->PowerOn(display);
 *     display->API->OnFlushDone(display, MyFlushDoneProc, NULL, myClientData);
 *     LTDeviceDisplay_Area area = { 0, 0, 64, 32 };
 *     display->API->Flush(display, &area, myPixels, 0);      // returns at once; MyFlushDoneProc follows
 *     ...
 *     display->API->PowerOff(display);
 *     lt_destroyobject(display);
 * </pre>
 *
 * The display is described by the unit's config object in LTDeviceConfig.json; the
 * keys are defined by the driver named for the unit.
 *
 * @internal
 *
 * The Device level is a thin platform-independent wrapper over LTDriverDisplay.  It
 * validates arguments, allows one flush in flight at a time, and delivers flush
 * completion to clients as an LTEvent so the completion callback runs on the thread
 * that registered it, whatever context the driver completed the flush in.
 *
 * @endinternal
 */

#ifndef LT_INCLUDE_LT_DEVICE_DISPLAY_LTDEVICEDISPLAY_H
#define LT_INCLUDE_LT_DEVICE_DISPLAY_LTDEVICEDISPLAY_H

#include <lt/LTObject.h>
#include <lt/core/LTThread.h>

LT_EXTERN_C_BEGIN

/* _________________________
   LTDeviceDisplay types   */

typedef_LTENUM_SIZED(LTDeviceDisplay_PixelFormat, u32) {
    kLTDeviceDisplay_PixelFormat_Unset = 0,     /**< no pixel format */
    kLTDeviceDisplay_PixelFormat_RGB565,        /**< 16 bits per pixel, packed, native byte order */
};

/** Returns the number of bytes one pixel of the format occupies, or 0 for an unknown format. */
LT_INLINE u32 LTDeviceDisplay_BytesPerPixel(LTDeviceDisplay_PixelFormat format) {
    return (kLTDeviceDisplay_PixelFormat_RGB565 == format) ? 2 : 0;
}

typedef struct LTDeviceDisplay_Info {
    u32                          nWidth;        /**< width of the display in pixels */
    u32                          nHeight;       /**< height of the display in pixels */
    LTDeviceDisplay_PixelFormat  pixelFormat;   /**< the pixel format Flush expects */
    u32                          nFlushAlignX;  /**< Flush areas must start at and span a multiple of this many pixels horizontally; 0 or 1 means any */
    u32                          nFlushAlignY;  /**< the same, vertically */
} LTDeviceDisplay_Info;

typedef struct LTDeviceDisplay_Area {
    u32 nX;         /**< left edge, in pixels from the left of the display */
    u32 nY;         /**< top edge, in pixels from the top of the display */
    u32 nWidth;     /**< width in pixels */
    u32 nHeight;    /**< height in pixels */
} LTDeviceDisplay_Area;

typedef void (LTDeviceDisplay_FlushDoneProc)(bool bSuccess, void *pClientData);
    /**< called when a Flush has completed and its pixel memory may be reused */

/* ______________________
   LTDeviceDisplay API  */

typedef_LTObject(LTDeviceDisplay, 1) {

    bool (* GetInfo)(LTDeviceDisplay *display, LTDeviceDisplay_Info *pInfoOut);
        /**< gets the geometry and pixel format of the display
         *   @return true on success */

    bool (* PowerOn)(LTDeviceDisplay *display);
        /**< powers up and initializes the panel so that it shows what has been flushed to it
         *   @return true if the display is on; calling it on a display that is already on succeeds */

    void (* PowerOff)(LTDeviceDisplay *display);
        /**< turns the panel off; it is safe to call when already off */

    bool (* IsPoweredOn)(LTDeviceDisplay *display);
        /**< @return true if PowerOn has succeeded and PowerOff has not since been called */

    bool (* Flush)(LTDeviceDisplay *display, const LTDeviceDisplay_Area *pArea, const void *pPixels, u32 nStrideBytes);
        /**< sends a rectangle of pixels to the display without waiting for the transfer to finish
         *
         *   @param pArea         the rectangle to update; it must lie entirely within the display
         *   @param pPixels       the pixels of the rectangle in the display's pixel format; pPixels is the top-left
         *                        pixel of the rectangle, and each following row begins nStrideBytes later
         *   @param nStrideBytes  the distance in bytes between the starts of consecutive rows, or 0 if the rows are
         *                        tightly packed (width * bytes per pixel)
         *   @return true if the flush was accepted, in which case the callback registered with OnFlushDone is
         *           called exactly once when it completes; false if it was rejected (display off, bad area, a flush
         *           already in flight), in which case no callback follows
         *   @note pPixels must stay valid and unmodified until the flush-done callback runs */

    void (* OnFlushDone)(LTDeviceDisplay *display, LTDeviceDisplay_FlushDoneProc *pFlushDoneProc, LTThread_ClientDataReleaseProc *pClientDataReleaseProc, void *pClientData);
        /**< registers a procedure to be called, on the calling thread, each time a flush completes */

    void (* NoFlushDone)(LTDeviceDisplay *display, LTDeviceDisplay_FlushDoneProc *pFlushDoneProc);
        /**< unregisters a procedure registered with OnFlushDone */

    bool (* SetBacklight)(LTDeviceDisplay *display, u32 nPercent);
        /**< sets the backlight brightness, 0 (off) to 100 (full)
         *   @return true if set; false if nPercent is out of range or the display has no adjustable backlight */

    bool (* ReadBack)(LTDeviceDisplay *display, const LTDeviceDisplay_Area *pArea, void *pPixelsOut, u32 nStrideBytes);
        /**< copies a rectangle of what the display is currently showing back to the caller, for screenshots and tests
         *   @return true if read; false if the area is invalid or the display cannot be read back
         *   @note most panels cannot be read back; only drivers that keep a frame buffer support this */

} LTOBJECT_API;

LT_EXTERN_C_END

/** @} */

#endif /* #ifndef LT_INCLUDE_LT_DEVICE_DISPLAY_LTDEVICEDISPLAY_H */

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  23-Nov-26   dwoodward   created
 */
