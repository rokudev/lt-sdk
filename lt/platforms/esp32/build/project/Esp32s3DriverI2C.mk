################################################################################
# Esp32s3DriverI2C.mk
#
# ESP32 hardware I²C master driver implementing the ILTDriverI2C interface.
# Uses the ESP32's dedicated I²C controller (port 0 or port 1) rather than
# bit-banging GPIO, giving accurate timing for SCCB/I²C sensor buses.
#
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
# If a copy of the MPL was not distributed with this file, you can obtain one at
# https://mozilla.org/MPL/2.0/.
#
# Copyright 2026, Roku, Inc.  All rights reserved.
################################################################################

LT_PROJECT_SOURCE_DIR   := $(LT_PROJECT_SOURCE_DIR_BASE)/esp32/driver/i2c/esp32s3
LT_PROJECT_SOURCE_FILES := Esp32s3DriverI2C.c

# the controller's register structure comes from the IDF headers vendored for the bootloader
LT_PUBLIC_INCLUDE_FLAGS += -I$(LT_PLATFORM_PUBLIC_INCLUDE_DIR)/esp32s3 \
                           -I$(LT_PROJECT_SOURCE_DIR_BASE)/esp32/ltbootloader/include/esp32s3

# The register fields are bitfields of volatile 32 bit structs.  Peripheral registers ignore sub-word
# writes, so every access must be a whole word.
LT_CFLAGS_GENERIC       += -fstrict-volatile-bitfields

include $(LT_PROJECT_RULES_MAKEFILE)

################################################################################
#   LOG
################################################################################
#   08-Dec-26   created
