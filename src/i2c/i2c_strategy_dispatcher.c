/** \file i2c_strategy_dispatcher.c
 *
 *  Allows for alternative mechanisms to read and write to the I2C bus.
 */
 
// Copyright (C) 2014-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

/** \cond */
#include "config.h"

#include <assert.h>
#include <errno.h>
#include <glib.h>
#include <stdio.h>
#include <stdatomic.h>
#include <syslog.h>
/** \endcond */

#include "util/drm_card_connector_util.h"
#include "util/file_util.h"
#include "util/i2c_util.h"
#include "util/string_util.h"
#include "util/sysfs_i2c_util.h"

#include "base/core.h"
#include "base/i2c_bus_base.h"
#include "base/parms.h"
#include "base/rtti.h"
#include "base/status_code_mgt.h"

#include "sysfs/sysfs_base.h"

#include "i2c_strategy_dispatcher.h"


// Trace class for this file
static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_I2C;

static const I2C_IO_Strategy i2c_file_io_strategy = {
      I2C_IO_STRATEGY_FILEIO,
      "I2C_IO_STRATEGY_FILEIO",
      i2c_fileio_writer,
      i2c_fileio_reader,
      "fileio_writer",
      "fileio_reader"
};


static const I2C_IO_Strategy i2c_ioctl_io_strategy = {
      I2C_IO_STRATEGY_IOCTL,
      "I2C_IO_STRATEGY_IOCTL",
      i2c_ioctl_writer,
      i2c_ioctl_reader,
      "ioctl_writer",
      "ioctl_reader"
};

static const char * const strategy_names[] = {
      "I2C_IO_STRATEGY_NOT_SET",
      "I2C_IO_STRATEGY_FILEIO",
      "I2C_IO_STRATEGY_IOCTL"};


const char * i2c_io_strategy_id_name(I2C_IO_Strategy_Id id) {
   if (id >= ARRAY_SIZE(strategy_names))
      return "INVALID_I2C_IO_STRATEGY";

   return strategy_names[id];
}


static const I2C_IO_Strategy * _Atomic active_i2c_io_strategy = NULL;
static _Atomic I2C_IO_Strategy_Id per_bus_strategy_id[I2C_BUS_MAX];

/** Sets the active I2C IO strategy
 *
 * @param strategy_id  I2C IO strategy id
 */
void
i2c_set_io_strategy_by_id(I2C_IO_Strategy_Id strategy_id) {
   bool debug = false;
   DBGMSF(debug, "Starting. id=%d", strategy_id);

   switch (strategy_id) {
   case I2C_IO_STRATEGY_FILEIO:
         active_i2c_io_strategy = &i2c_file_io_strategy;
         break;
   case I2C_IO_STRATEGY_IOCTL:
         active_i2c_io_strategy = &i2c_ioctl_io_strategy;
         break;
   case I2C_IO_STRATEGY_NOT_SET:
   default:
         PROGRAM_LOGIC_ERROR("Invalid or unset strategy_id %d passed to %s", strategy_id, __func__);
         active_i2c_io_strategy = NULL;
         break;
   }

   if (active_i2c_io_strategy)
      DBGMSF(debug, "Done. Set strategy: %s", active_i2c_io_strategy->strategy_name);
}


/** Gets the strategy to be used on the next read or write
 *
 *  @return              pointer to strategy record
 */
static const I2C_IO_Strategy *
i2c_get_io_strategy(void) {
   bool debug = false;
   const I2C_IO_Strategy * strategy = active_i2c_io_strategy;
   DBGMSF(debug, "Executing. Returning strategy %s", strategy ? strategy->strategy_name : "(null)");
   return strategy;
}

/** Gets the strategy ID for a specific bus, falling back to global if not set.
 */
I2C_IO_Strategy_Id
i2c_get_bus_strategy_id(int busno) {
   I2C_IO_Strategy_Id result = I2C_IO_STRATEGY_NOT_SET;
   if (busno >= 0 && busno < I2C_BUS_MAX) {
      result = per_bus_strategy_id[busno];
   }
   
   // If no per-bus override, use the global strategy
   if (result == I2C_IO_STRATEGY_NOT_SET) {
      const I2C_IO_Strategy * strategy = active_i2c_io_strategy;
      result = (strategy) ? strategy->strategy_id : I2C_IO_STRATEGY_NOT_SET;
   }
   return result;
}


I2C_IO_Strategy_Id
i2c_get_io_strategy_id(void) {
   bool debug = false;
   const I2C_IO_Strategy * strategy = active_i2c_io_strategy;
   I2C_IO_Strategy_Id result =
         (strategy) ? strategy->strategy_id : I2C_IO_STRATEGY_NOT_SET;
   DBGMSF(debug, "Returning %s", i2c_io_strategy_id_name(result));
   return result;
}

static const I2C_IO_Strategy *
i2c_resolve_strategy(int busno) {
   I2C_IO_Strategy_Id sid = i2c_get_bus_strategy_id(busno);
   switch (sid) {
      case I2C_IO_STRATEGY_FILEIO: return &i2c_file_io_strategy;
      case I2C_IO_STRATEGY_IOCTL:  return &i2c_ioctl_io_strategy;
      case I2C_IO_STRATEGY_NOT_SET: return i2c_get_io_strategy();
      default: return NULL;
   }
   return NULL;
}


/** Checks a status code to see if it indicates the nvidia/i2c-dev driver bug.
 *
 *  It is if the following 3 tests are met:
 *  - the status code is -EINVAL
 *  - the driver name is "nvidia"
 *  - the current io strategy is I2C_IO_STRATEGY_IOCTL
 *
 *  @param strategy_id  current io strategy
 *  @param busno        /dev/i2c-N bus number
 *  @param rc           status code to check
 *  @return             true if all tests are met, false otherwise
 *
 *  If the function returns true:
 *  - the current IO strategy is set to I2C_IO_STRATEGY_FILEIO
 */
bool
is_nvidia_einval_bug(
      I2C_IO_Strategy_Id  strategy_id,
      int                 busno,
      int                 rc)
{
   bool debug = false;
   bool result = false;
   if ( rc == -EINVAL && strategy_id == I2C_IO_STRATEGY_IOCTL) {
      char * driver_name = get_i2c_sysfs_driver_by_busno(busno);
      if (streq(driver_name, "nvidia")) {
         // Update the per-bus override. Note: We avoid i2c_find_bus_info_by_busno 
         // here to prevent deadlocks during the detection phase.
         if (busno >= 0 && busno < I2C_BUS_MAX)
            per_bus_strategy_id[busno] = I2C_IO_STRATEGY_FILEIO;
         char * msg = "nvidia/i2c-dev bug encountered. Forcing future io to I2C_IO_STRATEGY_FILEIO. Retrying";
         DBGTRC(debug, TRACE_GROUP,"%s", msg);
         SYSLOG2(DDCA_SYSLOG_WARNING, "%s", msg);
         result = true;
      }
      free(driver_name);
   }
   return result;
}


/** Helper to check if an I2C operation failure might be due to the nvidia bug
 * and needs strategy switching and retry.
 */
static bool
check_and_handle_nvidia_bug(int fd, int rc, I2C_IO_Strategy_Id strategy_id) {
   if (rc == -EINVAL && strategy_id == I2C_IO_STRATEGY_IOCTL) {
      int busno = extract_number_after_hyphen(filename_for_fd_t(fd));
      if (busno >= 0) {
         return is_nvidia_einval_bug(strategy_id, busno, rc);
      }
   }
   return false;
}


/** Writes to the I2C bus, using the function specified in the
 * currently active strategy.
 *
 * @param   fd              Linux file descriptor for open /dev/i2c bus
 * @param   slave_address   slave address to write to
 * @param   bytect          number of bytes to write
 * @param   bytes_to_write  pointer to bytes to be written
 * @return  status code
 */
Status_Errno_DDC invoke_i2c_writer(
      int    fd,
      Byte   slave_address,
      int    bytect,
      Byte * bytes_to_write)
{
   bool debug = false;
   const I2C_IO_Strategy * strategy = NULL;
   int busno;
   
   DBGTRC_STARTING(debug, TRACE_GROUP,
                 "fd=%d, filename=%s, slave_address=0x%02x, bytect=%d, bytes_to_write=%p -> %s",
                 fd,
                 filename_for_fd_t(fd),
                 slave_address,
                 bytect,
                 bytes_to_write,
                 hexstring_t(bytes_to_write, bytect));

   // n. prior to gcc 11, declaration cannot immediately follow label
retry:
   busno = extract_number_after_hyphen(filename_for_fd_t(fd));
   strategy = i2c_resolve_strategy(busno);

   if (!strategy) {
      PROGRAM_LOGIC_ERROR("No I2C IO strategy set in %s", __func__);
      return DDCRC_INVALID_OPERATION;
   }
   DBGTRC_NOPREFIX(debug, TRACE_GROUP, "strategy = %s", strategy->strategy_name);
   Status_Errno_DDC rc = strategy->i2c_writer(fd, slave_address, bytect, bytes_to_write);
   if (check_and_handle_nvidia_bug(fd, rc, strategy->strategy_id)) {
      goto retry;
   }
   
   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, rc, "%s","");
   return rc;
}


/** Reads from the I2C bus, using the function specified in the
 *  currently active strategy.
 *
 *  @param   fd              Linux file descriptor for open /dev/i2c bus
 *  @param   slave_address   I2C slave address to read from
 *  @param   read_bytewise   if true, read one byte at a time
 *  @param   bytect          number of bytes to read
 *  @param   readbuf         location where bytes will be read to
 *  @return  status code
 */
Status_Errno_DDC invoke_i2c_reader(
       int        fd,
       Byte       slave_address,
       bool       read_bytewise,
       int        bytect,
       Byte *     readbuf)
{
     bool debug = false;
     DBGTRC_STARTING(debug, TRACE_GROUP,
                   "fd=%d, filename=%s, slave_address=0x%02x, bytect=%d, read_bytewise=%s, readbuf=%p",
                   fd,
                   filename_for_fd_t(fd),
                   slave_address,
                   bytect,
                   sbool(read_bytewise),
                   readbuf);

     // n. prior to gcc 11, declaration cannot immediately follow label
     const I2C_IO_Strategy * strategy = NULL;
     int busno;
retry:
     busno = extract_number_after_hyphen(filename_for_fd_t(fd));
     strategy = i2c_resolve_strategy(busno);

     if (!strategy) {
        PROGRAM_LOGIC_ERROR("No I2C IO strategy set in %s", __func__);
        return DDCRC_INVALID_OPERATION;
     }
     DBGTRC_NOPREFIX(debug, TRACE_GROUP,
           "Using I2C strategy %s for read_bytewise=%s, bytect=%d, readbuf=%p",
           strategy->strategy_name,
           sbool(read_bytewise),
           bytect,
           readbuf);
     DBGTRC_NOPREFIX(debug, TRACE_GROUP, "strategy = %s", strategy->strategy_name);
     Status_Errno_DDC rc = strategy->i2c_reader(fd, slave_address, read_bytewise, bytect, readbuf);
     if (check_and_handle_nvidia_bug(fd, rc, strategy->strategy_id)) {
        goto retry;
     }

     if (rc == 0) {
        DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Bytes read: %s", hexstring_t(readbuf, bytect) );
     }
     DBGTRC_RET_DDCRC(debug, TRACE_GROUP, rc, "%s","");
     return rc;
}


void init_i2c_strategy_dispatcher(void) {
   i2c_set_io_strategy_by_id(DEFAULT_I2C_IO_STRATEGY);
   
   for (int i=0; i < I2C_BUS_MAX; i++) {
      per_bus_strategy_id[i] = I2C_IO_STRATEGY_NOT_SET;
   }

   RTTI_ADD_FUNC(invoke_i2c_reader);
   RTTI_ADD_FUNC(invoke_i2c_writer);
}
