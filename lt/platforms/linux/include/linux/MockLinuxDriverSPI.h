/*******************************************************************************
 * <linux/MockLinuxDriverSPI.h>   test probe for MockLinuxDriverSPI
 *
 * MockLinuxDriverSPI stands in for a QSPI display panel: it decodes the command /
 * address / data transactions sent to it, records them, and keeps the pixels the
 * panel was sent in a small panel memory.  Tests open the driver library and use
 * this interface to see what arrived.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 ******************************************************************************/

#ifndef LT_PLATFORMS_LINUX_INCLUDE_LINUX_MOCKLINUXDRIVERSPI_H
#define LT_PLATFORMS_LINUX_INCLUDE_LINUX_MOCKLINUXDRIVERSPI_H

#include <lt/LTTypes.h>

LT_EXTERN_C_BEGIN

enum {
    kMockLinuxSPI_MemoryWidth  = 32,    /* panel memory, in pixels */
    kMockLinuxSPI_MemoryHeight = 16,
};

typedef struct MockLinuxSPI_Event {
    u8  nOpcode;        /**< the command phase */
    u8  nDcsCommand;    /**< the middle byte of the address phase */
    u8  nDataLines;
    u8  nFirstByte;     /**< first data byte, 0 if none */
    u32 nDataBytes;
} MockLinuxSPI_Event;

typedef_LTLIBRARY_INTERFACE(IMockLinuxSPIProbe, 1) {

    void (* Reset)(void);
        /**< forgets recorded events and clears the panel memory */

    u32  (* GetEventCount)(void);
        /**< transactions recorded since Reset (stops recording at 256) */

    bool (* GetEvent)(u32 nIndex, MockLinuxSPI_Event *pEventOut);

    bool (* GetPixel)(u32 nX, u32 nY, u16 *pPixelOut);
        /**< reads a pixel of panel memory, as the bytes arrived (first byte in the high half) */

    bool (* IsConfigured)(u32 *pFrequencyOut);
        /**< true if a client has configured the bus; reports the frequency it asked for */

} LTLIBRARY_INTERFACE;

LT_EXTERN_C_END

#endif /* #ifndef LT_PLATFORMS_LINUX_INCLUDE_LINUX_MOCKLINUXDRIVERSPI_H */
