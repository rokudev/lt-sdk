/*******************************************************************************
 * <lt/media/graphics/LTMediaGraphics.h>   LTMediaGraphics interface
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 *******************************************************************************/

#ifndef LT_INCLUDE_LT_MEDIA_GRAPHICS_LTMEDIAGRAPHICS_H
#define LT_INCLUDE_LT_MEDIA_GRAPHICS_LTMEDIAGRAPHICS_H

#include <lt/LTObject.h>
#include <lt/core/LTTime.h>
#include <lt/device/display/LTDeviceDisplay.h>
#include <lt/device/touch/LTDeviceTouch.h>

LT_EXTERN_C_BEGIN

/**
 * @defgroup LTMediaGraphics LTMediaGraphics
 * @brief A graphics (LVGL) user interface bound to the system LTDeviceDisplay.
 *
 * Create with lt_createobject(LTMediaGraphics) and release with lt_destroyobject().  Only one
 * instance may exist at a time; creating a second one fails and returns NULL.  Creation powers on
 * the display and starts the threads that run LVGL; destruction stops them and powers it off.
 *
 * LVGL is not thread safe.  Wrap every direct LVGL call made through GetLvglDisplay() in
 * Lock()/Unlock().
 * @{
 */

typedef enum LTMediaGraphics_UiEventId {
    kLTMediaGraphics_UiEvent_Pressed = 1,   /**< a finger went down on the object */
    kLTMediaGraphics_UiEvent_Released,      /**< the finger came up */
    kLTMediaGraphics_UiEvent_Clicked,       /**< a press and release on the object: a button was pushed, a switch toggled */
    kLTMediaGraphics_UiEvent_LongPressed,   /**< the finger stayed down on the object */
    kLTMediaGraphics_UiEvent_ValueChanged,  /**< a slider moved or a switch changed; the new value comes with the event */
} LTMediaGraphics_UiEventId;

typedef void (LTMediaGraphics_UiEventProc)(const char *pObjectName, LTMediaGraphics_UiEventId id, s32 nValue, void *pClientData);
    /**< called on the registering thread for every user interface event on any named object.  pObjectName
     *   is only valid during the call.  nValue is the slider position or the switch state (0 or 1) for
     *   kLTMediaGraphics_UiEvent_ValueChanged, otherwise 0. */

typedef_LTObject(LTMediaGraphics, 1) {

    bool (* GetInfo)(LTMediaGraphics *graphics, LTDeviceDisplay_Info *pInfoOut);
        /**< gets the geometry and pixel format of the display being drawn on */

    void (* Lock)(LTMediaGraphics *graphics);
        /**< takes exclusive access to LVGL; blocks the render thread until Unlock() */

    void (* Unlock)(LTMediaGraphics *graphics);
        /**< releases the access taken with Lock() */

    void * (* GetLvglDisplay)(LTMediaGraphics *graphics);
        /**< @return the lv_display_t of the display; use only while holding Lock().  The pointer can
         *   be used only by code linked into the same image as LVGL (firmware); on hosted platforms
         *   LVGL is private to this library, so use the calls below instead. */

    bool (* SetBackgroundColor)(LTMediaGraphics *graphics, u32 nRgb888);
        /**< sets the background color (0xRRGGBB) of the active screen */

    bool (* SetText)(LTMediaGraphics *graphics, const char *pText);
        /**< shows pText centered on the screen; NULL removes it */

    bool (* ShowSpinner)(LTMediaGraphics *graphics, bool bShow);
        /**< shows or hides an animated spinner below the text */

    bool (* Refresh)(LTMediaGraphics *graphics, LTTime timeout);
        /**< renders pending changes now and waits until the display has accepted them
         *   @return false if the display did not finish within timeout */

    bool (* SetBacklight)(LTMediaGraphics *graphics, u32 nPercent);
        /**< sets the backlight brightness, 0 to 100; false if the display has no backlight control */

    bool (* ReadBack)(LTMediaGraphics *graphics, const LTDeviceDisplay_Area *pArea, void *pPixelsOut, u32 nStrideBytes);
        /**< copies a rectangle of what the display is showing, for screenshots and tests; false if unsupported */

    bool (* GetTouchInfo)(LTMediaGraphics *graphics, LTDeviceTouch_Info *pInfoOut);
        /**< gets the touch panel's size; false if this system has no touch panel */

    bool (* AddButton)(LTMediaGraphics *graphics, const char *pName, const char *pText, s32 nX, s32 nY, s32 nWidth, s32 nHeight);
        /**< adds a push button with a text label.  Names identify objects in UI events and must be unique.
         *   @return false if the name is already used or the object could not be made */

    bool (* AddSlider)(LTMediaGraphics *graphics, const char *pName, s32 nX, s32 nY, s32 nWidth, s32 nHeight, s32 nMin, s32 nMax, s32 nValue);
        /**< adds a slider */

    bool (* AddSwitch)(LTMediaGraphics *graphics, const char *pName, s32 nX, s32 nY, s32 nWidth, s32 nHeight, bool bOn);
        /**< adds an on/off switch */

    bool (* RemoveObject)(LTMediaGraphics *graphics, const char *pName);
        /**< removes an object added with one of the Add calls */

    bool (* SetObjectText)(LTMediaGraphics *graphics, const char *pName, const char *pText);
        /**< changes a button's label */

    bool (* SetObjectValue)(LTMediaGraphics *graphics, const char *pName, s32 nValue);
        /**< sets a slider's position, or a switch to on (non-zero) or off; this does not send a UI event */

    void (* OnUiEvent)(LTMediaGraphics *graphics, LTMediaGraphics_UiEventProc *pUiEventProc, LTThread_ClientDataReleaseProc *pClientDataReleaseProc, void *pClientData);
        /**< registers a procedure to be called, on the calling thread, for every UI event on any named object */

    void (* NoUiEvent)(LTMediaGraphics *graphics, LTMediaGraphics_UiEventProc *pUiEventProc);
        /**< unregisters a procedure registered with OnUiEvent */

} LTOBJECT_API;

/** @} */

LT_EXTERN_C_END

#endif /* #ifndef LT_INCLUDE_LT_MEDIA_GRAPHICS_LTMEDIAGRAPHICS_H */

/*******************************************************************************
 *  LOG
 *******************************************************************************
 *  23-Nov-26   dwoodward   created
 */
