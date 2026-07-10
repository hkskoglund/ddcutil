/** \file coredefs_base.h
 *  Portion of coredefs.h shared with ddcui
 */

// Copyright (C) 2021-2025 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef COREDEFS_BASE_H_
#define COREDEFS_BASE_H_

#include "config.h"          // for TARGET_BSD, TARGET_LINUX

#include <errno.h>           // to check if EBUSY defined

#ifndef EBUSY
#define EBUSY 16             // not defined in at least EPEL 8, RHEL 8 (9/11/2023)
#endif

/** Raw byte
 */
typedef unsigned char Byte;

#ifndef ARRAY_SIZE
/** Number of entries in array
 */
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

#ifndef ASSERT_IFF
#define ASSERT_IFF(_cond1, _cond2) \
   assert( ( (_cond1) && (_cond2) ) || ( !(_cond1) && !(_cond2) ) )
#endif




// Alternative that wrappers g_strlcpy() and casts the return value as void
// so that there is no compiler/coverity warning re ignored return value.
#define G_STRLCPY(_dst, _src, _size) \
   (void) g_strlcpy(_dst, _src, _size)


#define SETCLR_BIT(_flag_var, _bit, _onoff) \
   do { \
      if ( (_onoff) ) \
        _flag_var |= _bit; \
      else \
        _flag_var &= ~_bit; \
   } while(0)


#define FREE(_ptr) \
   do { \
      if (_ptr) { \
         free(_ptr); \
         _ptr = NULL; \
      } \
   } while (0)


#ifdef TARGET_BSD
#define I2C "iic"
#define SYS "/compat/linux/sys"
#else
#define I2C "i2c"
#define SYS "/sys"
#endif

#endif /* COREDEFS_BASE_H_ */
