/** @file i2c_bus_core.c
 *
 * I2C bus detection and inspection
 */
// Copyright (C) 2014-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"

/** \cond */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <glib-2.0/glib.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
/** \endcond */

#include "util/coredefs_base.h"
#include "util/dbus_util.h"
#include "util/debug_util.h"
#include "util/data_structures.h"
#include "util/edid.h"
#include "util/error_info.h"
#include "util/failsim.h"
#include "util/file_util.h"
#include "util/glib_string_util.h"
#include "util/i2c_util.h"
#include "util/linux_util.h"
#include "util/report_util.h"
#include "util/string_util.h"
#include "util/subprocess_util.h"
#include "util/sysfs_filter_functions.h"
#include "util/sysfs_i2c_util.h"
#include "util/sysfs_util.h"
#include "util/traced_function_stack.h"
#ifdef ENABLE_UDEV
#include "util/udev_i2c_util.h"
#endif
#include "util/utilrpt.h"
#ifdef USE_X11
#include "util/x11_util.h"
#endif

#include "base/core.h"
#include "base/ddc_errno.h"
#include "base/display_lock.h"
#include "base/flock.h"
#include "base/i2c_bus_base.h"
#include "base/linux_errno.h"
#include "base/monitor_model_key.h"
#include "base/parms.h"
#include "base/per_display_data.h"
#include "base/rtti.h"
#include "base/drm_connector_state.h" // Include for drm_connector_has_dp_aux
#include "base/sleep.h"
#include "base/status_code_mgt.h"
#include "base/tuned_sleep.h"

#include "sysfs/sysfs_i2c_info.h"
#include "sysfs/sysfs_dpms.h"
#include "sysfs/sysfs_base.h"
#include "sysfs/sysfs_sys_drm_connector.h"
#include "sysfs/sysfs_conflicting_drivers.h"

#ifdef TARGET_BSD
#include "bsd/i2c-dev.h"
#else
#include "i2c/wrap_i2c-dev.h"
#endif

#include "i2c/i2c_strategy_dispatcher.h"
#include "i2c/i2c_execute.h"
#include "i2c/i2c_edid.h"
#include "dw/dw_udev2.h" // For report_udev_events

#include "i2c/i2c_bus_core.h"

// Trace class for this file
static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_I2C;

bool i2c_force_bus = false;  // Another ugly global variable for testing purposes
bool all_video_adapters_implement_drm = false;
bool use_drm_connector_states = false;
bool try_get_edid_from_sysfs_first = true;
int  i2c_businfo_async_threshold = DEFAULT_BUS_CHECK_ASYNC_THRESHOLD;
bool force_failure_i2c_all_relevant_i2c_buses_rw = false;
bool force_failure_i2c_all_edids_readable_using_i2c = false;
bool force_failure_i2c_open = false;


// quick and dirty for debugging
static char *
edid_summary_from_bytes(Byte * edidbytes) {
   static GPrivate  key = G_PRIVATE_INIT(g_free);

   char * buf = get_thread_fixed_buffer(&key, 200);
   if (!edidbytes)
      strcpy(buf, "null edid ptr");
   else {
      Parsed_Edid * parsed = create_parsed_edid(edidbytes);
      if (!parsed)
         strcpy(buf, "Invalid EDID");
      else {
         strcpy(buf, parsed->model_name);
         free_parsed_edid(parsed);
      }
   }

   return buf;
}


/** Gets a list of all /dev/i2c devices by checking the file system
 *  if devices named /dev/i2c-N exist.
 *
 *  @return Byte_Value_Array containing the valid bus numbers
 */
Byte_Value_Array
i2c_get_devices_by_existence_test(bool include_ignorable_devices) {
   Byte_Value_Array bva = bva_create();
   // Use sysfs for efficient discovery instead of probing /dev nodes
   GDir *dir = g_dir_open("/sys/class/i2c-dev", 0, NULL);
   if (dir) {
       const gchar *name;
       while ((name = g_dir_read_name(dir)) != NULL) {
           int busno = atoi(name + 4);
           if (busno >= 0 && busno < I2C_BUS_MAX) {
              if (include_ignorable_devices || !sysfs_is_ignorable_i2c_device(busno))
                 bva_append(bva, busno);
           }
       }
       g_dir_close(dir);
   }
   return bva;
}

/** Tests that a /dev/i2c bus can be opened for reading and writing.
 *
 *  @param  busno   i2c bus number
 *  @return NULL if success, Error_Info struct if failure
 */
static Error_Info *
simple_rw_test(int busno) {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "busno=%d", busno);

   int fd;
   Error_Info * err = i2c_open_bus_basic_by_busno(busno, CALLOPT_NONE, &fd);
   if (!err) {
      i2c_close_bus_basic(busno, fd, CALLOPT_NONE);
   }
   else {
      // MSG_W_SYSLOG(DDCA_SYSLOG_ERROR, "Error opening /dev/i2c-%d: %s", busno, errinfo_summary(err));
   }

   DBGTRC_RET_ERRINFO(debug, DDCA_TRC_NONE, err, "busno=%d", busno);
   return err;
}


/** Checks that all /dev/i2c buses that might possibly be used for DDC
 *  communication can be read and written.
 *
 *  @return Error_Info struct if one or more buses are inaccessible,
 *          NULL if no problem
 */
Error_Info *
i2c_all_relevant_i2c_buses_rw() {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "all_i2c_buses=%p", all_i2c_buses);
   GPtrArray * err_accumulator = NULL;
   Error_Info * final_result = NULL;

   if (force_failure_i2c_all_relevant_i2c_buses_rw) {
      DBGMSG("Forcing dummy failure");
      final_result = ERRINFO_NEW(-EACCES, "Dummy failure");
      goto bye;
   }

#ifdef WRONG  //buses_bitset_from_businfo_array() has already read the buses
   BS256 attached_buses = i2c_buses_bitset_from_businfo_array(all_i2c_buses, /*only_connected*/ false);
   Bit_Set_256_Iterator iter = bs256_iter_new(attached_buses);
   int busno = -1;
   while ( (busno = bs256_iter_next(iter)) >= 0) {
      Error_Info * err = simple_rw_test(busno);
      if (err) {
         if (!err_accumulator)
            err_accumulator = g_ptr_array_new_with_free_func((void*)errinfo_free);
         g_ptr_array_add(err_accumulator,err);
      }
   }
   bs256_iter_free(iter);
#endif

   Byte_Value_Array bva =
   i2c_get_device_numbers_using_udev(/*include_ignorable_devices*/ false);
   for (int ndx=0; ndx<bva_length(bva); ndx++) {
      int busno = bva_get(bva, ndx);
      Error_Info * err = simple_rw_test(busno);
      if (err) {
         if (!err_accumulator)
            err_accumulator = g_ptr_array_new_with_free_func((void*)errinfo_free);
         g_ptr_array_add(err_accumulator,err);
      }
   }
   bva_free(bva);


   if (err_accumulator) {
      final_result = errinfo_new_with_causes_gptr(DDCRC_INVALID_OPERATION, err_accumulator, __func__,
            "libddcutil requires RW access to all /dev/i2c devices that might be used for DDC.");
      g_ptr_array_free(err_accumulator, true);
   }

   // DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Before check all EACCES, final_result=%s", errinfo_summary(final_result));
   if (final_result) {
      bool all_eaccess = true;
      for (int ndx = 0; ndx < final_result->cause_ct; ndx++) {
         if (final_result->causes[ndx]->status_code != -EACCES) {
            all_eaccess = false;
            break;
         }
      }
      if (all_eaccess)
         final_result->status_code = -EACCES;
   }

bye:
   DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, final_result, "");
   return final_result;
}




//
// Bus open and close
//

static GMutex  open_failures_mutex;
static Bit_Set_256 open_failures_reported;


/** Adds a set of bus numbers to the set of bus numbers
 *  whose open failure has already been reported.
 *
 *  @param failures   set of bus numbers
 */
void
i2c_add_open_failures_reported(Bit_Set_256 failures) {
   g_mutex_lock(&open_failures_mutex);
   open_failures_reported = bs256_or(open_failures_reported, failures);
   g_mutex_unlock(&open_failures_mutex);
}


/** Adds a single bus number to the set of open failures already reported.
 *
 *  @param  busno     /dev/i2c-N bus number
 */
void
i2c_include_open_failures_reported(int busno) {
   g_mutex_lock(&open_failures_mutex);
   open_failures_reported = bs256_insert(open_failures_reported, busno);
   g_mutex_unlock(&open_failures_mutex);
}


#ifdef ALT_LOCK_RECORD
Error_Info *
lock_display_by_businfo(
      I2C_Bus_Info *     businfo,
      Display_Lock_Flags flags)
{
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "bus = BusInfo[/dev/i2c-%d]", businfo->busno);
   Display_Lock_Record * lockid = businfo->lock_record;
   Error_Info * result = lock_display2(lockid, flags);
   DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, result, "device=/dev/i2c-%d", businfo->busno);
   return result;
}


Error_Info *
unlock_display_by_businfo(I2C_Bus_Info * businfo) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "bus = BusInfo[/dev/i2c-%d]", businfo->busno);
   Display_Lock_Record * lockid = businfo->lock_record;
   Error_Info * result = unlock_display2(lockid);
   DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, result, "device=/dev/i2c-%d", businfo->busno);
   return result;
}
#endif

/**
 * @brief Opens a system I2C bus device file with thread and process isolation.
 *
 * This function orchestrates a multi-step, defensive sequence to safely open a 
 * Linux I2C device file (e.g., `/dev/i2c-X`). It enforces intra-instance exclusion 
 * (via display path tracking) and inter-instance cross-process exclusion (via flock) 
 * to eliminate race conditions on shared hardware paths.
 *
 * If the device or its locks are occupied, the function implements a robust retry 
 * loop governed by system configuration constants and the caller's options.
 *
 * @param[in]  busno     The system I2C bus index number (must be >= 0 and < I2C_BUS_MAX).
 * @param[in]  callopts  Bitmask operational flags. Supported flags:
 * - CALLOPT_WAIT: If set, the call will retry/block during 
 * transient resource contention. If cleared, the call 
 * aborts immediately on lock contention.
 * - CALLOPT_RDONLY: Passed downstream to open the bus in 
 * read-only mode; otherwise defaults to read-write.
 * @param[out] fd_loc    Pointer to an integer where the successfully opened Linux 
 * file descriptor will be stored. On failure, it is 
 * guaranteed to be set to -1.
 *
 * @return Error_Info* Pointer to a structured error chain on failure, or NULL 
 * on absolute success.
 *
 * @note Error Ownership: The caller assumes full ownership of the returned 
 * Error_Info pointer and is responsible for its life cycle tracking 
 * (must execute ERRINFO_FREE() when done).
 *
 * @retval NULL          Success. A valid file descriptor is written to *fd_loc.
 * @retval Non-NULL      Failure. An Error_Info node detailing the specific 
 * OS errno or synchronization failure root-cause.
 */
Error_Info *
i2c_open_bus(int busno, Byte callopts, int *fd_loc)
{
   bool debug = false;

   DBGTRC_STARTING(
         debug,
         TRACE_GROUP,
         "/dev/i2c-%d, callopts=0x%02x",
         busno,
         callopts);

   // -------------------------------------------------------------------------
   // 1. API Defensive Guardrails
   // -------------------------------------------------------------------------
   if (!fd_loc) {
      return ERRINFO_NEW(-EINVAL, "fd_loc destination pointer is NULL");
   }

   if (busno < 0 || busno >= I2C_BUS_MAX) {
      return ERRINFO_NEW(
            -EINVAL,
            "Invalid I2C bus number: %d (Valid range: 0 to %d)",
            busno,
            I2C_BUS_MAX - 1);
   }

   // Safe initial state fallback
   *fd_loc = -1;

   // Extract runtime configurations
   const bool wait_requested = (callopts & CALLOPT_WAIT) != 0;
   int total_wait_millisec = 0;

   // 32-byte array strictly isolates the formatting buffer from truncation warnings
   char filename[32];
   g_snprintf(
         filename,
         sizeof(filename),
         "/dev/" I2C "-%d",
         busno);

   DDCA_IO_Path dpath = {
      .io_mode = DDCA_IO_I2C,
      .path.i2c_busno = busno
   };

   Error_Info *master_error = NULL;

   // -------------------------------------------------------------------------
   // 2. Resource Acquisition & Retry Loop Execution
   // -------------------------------------------------------------------------
   do {
      Error_Info *cur_error = NULL;

      // Phase A: Acquire internal intra-process display tracking lock
      cur_error = lock_display_by_dpath(dpath, DDISP_NONE);

      if (!cur_error) {
         
         // Phase B: Execute low-level OS file descriptor activation
         cur_error = i2c_open_bus_basic(filename, callopts, fd_loc);

         // Phase C: Acquire cross-process OS filesystem lock (flock)
         if (!cur_error && cross_instance_locks_enabled) {
            Status_Errno flockrc = flock_lock_by_fd(*fd_loc, filename, wait_requested);
            
            if (flockrc != 0) {
               cur_error = ERRINFO_NEW(
                     flockrc,
                     "flock_lock_by_fd(%s) failed. System returned: %s",
                     filename,
                     psc_desc(flockrc));
            }
         }

         // --- Rollback Evaluation Framework ---
         if (cur_error) {
            // Unwind partial assignments cleanly
            if (*fd_loc >= 0) {
               close(*fd_loc);
               *fd_loc = -1;
            }
            unlock_display_by_dpath(dpath);
         }
         else {
            // SUCCESS PATH: Clear telemetry error accumulations and return resource
            if (master_error) {
               ERRINFO_FREE(master_error);
            }

            DBGTRC_RET_ERRINFO(
                  debug,
                  TRACE_GROUP,
                  NULL,
                  "Success opening I2C bus resource. fd=%d",
                  *fd_loc);

            return NULL;
         }
      }

      // -------------------------------------------------------------------------
      // 3. Error Containment & Ownership Escalation
      // -------------------------------------------------------------------------
      if (!master_error) {
         master_error = cur_error;
      }
      else {
         errinfo_add_cause(master_error, cur_error);
         cur_error = NULL; // Explicitly isolate pointer tracking following ownership transfer
      }

      const int rc = master_error->status_code;

      // Category 1: Unrecoverable/Permanent Environmental Errors
      if (rc == -EACCES || rc == -ENOENT || rc == -EINVAL) {
         break;
      }

      // Category 2: Resource Busy - Non-blocking Execution Short Circuit
      if (!wait_requested && (rc == -EAGAIN || rc == -EWOULDBLOCK)) {
         break;
      }

      // Category 3: Non-Transient Driver/Framework Failures
      if (rc != -EAGAIN && rc != -EWOULDBLOCK && rc != -EBUSY && rc != -EINTR) {
         break;
      }

      // Safeguard against broken system configuration files
      if (DEFAULT_OPEN_WAIT_INTERVAL_MILLISEC <= 0) {
         break;
      }

      // -------------------------------------------------------------------------
      // 4. Backoff Throttle Timing
      // -------------------------------------------------------------------------
      SLEEP_MILLIS_WITH_SYSLOG(
            DEFAULT_OPEN_WAIT_INTERVAL_MILLISEC,
            "I2C bus resource contention detected. Retrying open...");

      total_wait_millisec += DEFAULT_OPEN_WAIT_INTERVAL_MILLISEC;

   } while (total_wait_millisec <= DEFAULT_OPEN_MAX_WAIT_MILLISEC);

   // -------------------------------------------------------------------------
   // 5. Failure Boundary Point
   // -------------------------------------------------------------------------
   DBGTRC_RET_ERRINFO(
         debug,
         TRACE_GROUP,
         master_error,
         "Failed to acquire I2C bus resource /dev/i2c-%d within timeout constraints.",
         busno);

   return master_error;
}

/** Opens an I2C device specified by its file name, without further checks.
 *
 * @param  filename   name of file to open
 * @param  callopts   if bit CALLOPT_RDONLY set, open RO, otherwise open RW
 * @param  fd_loc     address which to return file descriptor, -1 if failure
 *
 * @return Error_Info struct if error, NULL if success
 */
Error_Info *
i2c_open_bus_basic(const char *filename, Byte callopts, int *fd_loc)
{
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP,
         "filename=%s, callopts=0x%02x, fd_loc=%p, force_i2c_open_failure=%s",
         filename, callopts, fd_loc, sbool(force_failure_i2c_open));

   // Defensive sanity checks
   if (!fd_loc) {
      return ERRINFO_NEW(-EINVAL, "fd_loc pointer cannot be NULL");
   }
   if (!filename) {
      *fd_loc = -1;
      return ERRINFO_NEW(-EINVAL, "filename string cannot be NULL");
   }

   Error_Info *err = NULL;
   const int open_flags = (callopts & CALLOPT_RDONLY) ? O_RDONLY : O_RDWR;

   // Using a local loop instead of a naked 'goto' prevents accidental local resource leaks
   bool retry_requested;
   do {
      retry_requested = false;

      RECORD_IO_EVENT(-1, IE_OPEN, (*fd_loc = open(filename, open_flags)));

      // Test Harness Hook: Simulate failure safely if injected
      if (*fd_loc >= 0 && force_failure_i2c_open) {
         close(*fd_loc);
         *fd_loc = -1;
         errno = EACCES;
      }

      // Handle System Call Failures
      if (*fd_loc < 0) {
         const int errsv = -errno; // Capture immediately before any other calls mutate errno

         char *err_desc_msg = g_strdup_printf("open(%s) failed. errno=%s", filename, psc_desc(errsv));
         DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "%s", err_desc_msg);
         g_free(err_desc_msg); // PRODUCTION FIX: Must use g_free() for GLib allocations

         err = ERRINFO_NEW(errsv, "Open failed for %s, errno=%s in file %s near line %d",
                           filename, psc_desc(errsv), __FILE__, __LINE__);

         // Specialized Hardware/Driver Quirk: Handle EACCES right after system wake-up
         if (err->status_code == -EACCES) {
            rpt_vstring(0, "%s", err->detail);
            syslog(LOG_ERR, "%s", err->detail);
            
            current_traced_function_stack_to_syslog(LOG_ERR, /*reverse*/ true);
            diagnose_open_failure_to_syslog(filename, err->detail);

            const uint64_t elapsed_ns = ldbus_elapsed_since_resume_from_sleep_ns();
            const uint64_t elapsed_ms = NANOS2MILLIS(elapsed_ns);

            char *wake_telemetry_msg = g_strdup_printf(
                  "Time since last return from sleep = %" PRIu64 " ns = %" PRIu64 " ms",
                  elapsed_ns, elapsed_ms);
            
            DBGTRC(debug, TRACE_GROUP, "open() EACCES failure, %s", wake_telemetry_msg);
            syslog(LOG_WARNING, "open() EACCES failure, %s", wake_telemetry_msg);

            // If the system just woke up (< 500ms ago), the driver permissions might still be settling.
            // Clear the current error, sleep for 100ms, and flag a loop retry.
            if (elapsed_ms < 500) {
               syslog(LOG_WARNING, "Sleeping for 100 ms and retrying local open...");
               DBGTRC(debug, DDCA_TRC_NONE, "Sleeping for 100 ms and retrying local open...");
               
               LOGGABLE_SLEEP(100, SLEEP_OPT_TRACEABLE, LOG_WARNING, "%s", wake_telemetry_msg);
               
               // Clear loop tracking state before retrying
               ERRINFO_FREE(err); 
               err = NULL;
               retry_requested = true;
            }
            
            g_free(wake_telemetry_msg); // PRODUCTION FIX: Changed from free() to g_free()
         }
      }
   } while (retry_requested);

   DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, err, "*fd_loc=%p (fd=%d)", (void*)fd_loc, *fd_loc);
   return err;
}


/** Opens a /dev/i2c device specified by its bus number, without further checks
 *  @param  busno      I2C bus number
 *  @param  callopts   if bit CALLOPT_RDONLY set, open RO, otherwise open RW
 *  @param  fd_loc     address which to return file descriptor, -1 if failure
 *  @return Error_Info struct if error, NULL if success
 */
Error_Info *
i2c_open_bus_basic_by_busno(int busno,  Byte callopts, int* fd_loc) {
   char busname[20];
   g_snprintf(busname, 20, "/dev/i2c-%d", busno);
   Error_Info * err = i2c_open_bus_basic(busname, callopts, fd_loc);
   return err;
}

/** Open an I2C bus device.
 *
 *  @param busno     bus number
 *  @param callopts  call option flags, controlling failure action
 *  @param fd_loc    pointer to store the opened file descriptor
 *
 *  @retval >=0     Linux file descriptor (implicitly via fd_loc)
 *  @retval -errno  negative Linux errno if open fails (via Error_Info)
 *
 *  Call options recognized
 *  - CALLOPT_WAIT
 */


/**
 * @brief Performs the low-level OS system call to close an open I2C device file descriptor.
 *
 * This function handles the direct interaction with the Linux kernel's close lifecycle.
 * It immediately captures the thread-local errno state on failure to prevent telemetry pollution
 * and completely invalidates any localized address tracking caches mapped to the file descriptor.
 *
 * @param[in] busno     The system I2C bus index number (used predominantly for telemetry tracking).
 * @param[in] fd        The active Linux file descriptor to close.
 * @param[in] callopts  Bitmask operational flags. Supported flags:
 * - CALLOPT_ERR_MSG: If set, an explicit failure message is written 
 * directly to the diagnostic terminal interface (stderr).
 *
 * @retval 0            Absolute success. The file descriptor is released back to the OS.
 * @retval <0           Negative Linux errno value indicating the specific reason the system 
 * call failed (e.g., -EBADF, -EIO).
 */
Status_Errno
i2c_close_bus_basic(int busno, int fd, Call_Options callopts) 
{
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "busno=%d, fd=%d, callopts=0x%02x", busno, fd, callopts);

   // 1. Structural Sanity Validation
   if (fd < 0) {
      return -EBADF;
   }

   int rc;
   Status_Errno result = 0;

   // 2. Core Execution Step
   RECORD_IO_EVENT(fd, IE_CLOSE, (rc = close(fd)));
   
   // CRITICAL PRODUCTION FIX: Capture errno IMMEDIATELY following the system call.
   // Any intermediary function logic or sub-logging calls can easily mutate the global errno state.
   const int errsv = (rc < 0) ? errno : 0;

   assert(rc == 0 || rc == -1); // Documented Linux kernel return boundaries

   // 3. Post-Close Subsystem State Invalidation
   // We invalidate the address cache regardless of the close() outcome to prevent dangling
   // references if the file descriptor number is recycled by the kernel layer.
   i2c_invalidate_addr_cache_by_fd(fd);

   // 4. Failure Branch Processing
   if (rc < 0) {
      result = -errsv;

      // Conditional Diagnostic Trace Routing
      if (callopts & CALLOPT_ERR_MSG) {
         f0printf(ferr(), "Close failed for /dev/i2c-%d (fd=%d), errno=%s\n",
                  busno, fd, linux_errno_desc(errsv));
      }

      // Hard Daemon Alert Routing
      SYSLOG2(DDCA_SYSLOG_ERROR, "Close failed for /dev/i2c-%d (fd=%d), errno=%s\n",
              busno, fd, linux_errno_desc(errsv));
   }

   DBGTRC_RET_DDCRC(debug, DDCA_TRC_NONE, result, "Result status=%d", result);
   return result;
}

/**
 * @brief Closes an open I2C bus device file, releasing all multi-process and multi-thread locks.
 *
 * This function performs a reverse-order cleanup sequence (teardown symmetry) to free 
 * a shared I2C resource. It releases the cross-instance file lock (flock) before 
 * closing the file descriptor, and guarantees that the internal thread display path 
 * lock is unlocked even if intermediary filesystem close operations report failures.
 *
 * @param[in] busno     The system I2C bus index number (must be >= 0 and < I2C_BUS_MAX).
 * @param[in] fd        The active Linux file descriptor to close.
 * @param[in] callopts  Bitmask operational flags controlling structural execution properties.
 *
 * @retval 0            Absolute success. All locks unrolled, file descriptor safely closed.
 * @retval <0           Negative Linux errno value if the underlying close mechanism fails.
 */
Status_Errno
i2c_close_bus(int busno, int fd, Call_Options callopts) 
{
   bool debug = false;
   DBGTRC_STARTING(
         debug, 
         TRACE_GROUP,
         "busno=%d, fd=%d - %s, callopts=%s",
         busno, 
         fd, 
         filename_for_fd_t(fd), 
         interpret_call_options_t(callopts));

   // -------------------------------------------------------------------------
   // 1. Parameter Validation & Macro Setup
   // -------------------------------------------------------------------------
   if (busno < 0 || busno >= I2C_BUS_MAX) {
      return -EINVAL;
   }
   if (fd < 0) {
      return -EBADF;
   }

   // PRODUCTION FIX: Unify condition checking to eliminate implicit declaration 
   // dependencies if ALT_LOCK_REC is active without ALT_LOCK_BASIC.
#if defined(ALT_LOCK_BASIC) || defined(ALT_LOCK_REC)
   I2C_Bus_Info *businfo = i2c_find_bus_info_by_busno(busno);
   assert(businfo);
#endif

   Status_Errno final_result = 0;

   // -------------------------------------------------------------------------
   // 2. Step 3: Release Cross-Instance OS File Lock (flock)
   // -------------------------------------------------------------------------
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "calling flock() for /dev/i2c-%d...", busno);
   if (cross_instance_locks_enabled) {
      int flockrc = flock_unlock_by_fd(fd);
      if (flockrc < 0) {
         DBGTRC_NOPREFIX(
               true, 
               TRACE_GROUP,
               "/dev/i2c-%d. Unexpected error from flock(..,LOCK_UN): %s",
               busno, 
               psc_desc(flockrc));
      }
   }

   // -------------------------------------------------------------------------
   // 3. Step 2: Terminate Driver File Descriptor
   // -------------------------------------------------------------------------
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Calling i2c_close_bus for /dev/i2c-%d...", busno);
   
   final_result = i2c_close_bus_basic(busno, fd, callopts);
   
   DBGTRC_NOPREFIX(
         debug, 
         DDCA_TRC_NONE,
         "/dev/i2c-%d. i2c_close_bus_basic() returned %d", 
         busno, 
         final_result);

   // -------------------------------------------------------------------------
   // 4. Step 1: Release Thread Display Locks (Guaranteed Teardown)
   // -------------------------------------------------------------------------
   DDCA_IO_Path dpath = {
      .io_mode = DDCA_IO_I2C,
      .path.i2c_busno = busno
   };

   // PRODUCTION FIX: Renamed to prevent duplicate variable definitions and compiler aborts
#ifdef ALT_LOCK_REC
   Error_Info *erec_alt = unlock_display2(businfo->lock_record);
   if (erec_alt) {
      errinfo_free(erec_alt);
   }
#endif

   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Calling unlock_display_by_dpath(/dev/i2c-%d)...", busno);
   Error_Info *erec = unlock_display_by_dpath(dpath);
   
   if (erec) {
      char *err_msg = g_strdup_printf(
            "Unexpected error %s from unlock_display_by_dpath(%s)",
            psc_name(erec->status_code), 
            dpath_repr_t(&dpath));
      
      DBGTRC_NOPREFIX(true, TRACE_GROUP, "%s", err_msg);
      SYSLOG2(DDCA_SYSLOG_ERROR, "%s", err_msg);
      
      g_free(err_msg); // PRODUCTION FIX: Changed from free() to g_free() to match GLib heap allocation
      ERRINFO_FREE(erec);
   }

   // Operational defensive check ensuring logic sanity upstream
   assert(final_result <= 0);
   
   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, final_result, "busno=%d, fd=%d", busno, fd);
   return final_result;
}

//
// I2C Bus Inspection - Slave Addresses
//

STATIC bool
is_laptop_drm_connector_name(const char * connector_name) {
   bool debug = false || report_udev_events;
   // Simply checking for the core substrings is sufficient for DRM connector names
   bool result = connector_name && (strstr(connector_name, "eDP") || strstr(connector_name, "LVDS"));

   DBGF(debug, "connector_name=|%s|, returning %s", connector_name, sbool(result));
   return result;
}


//
// Check display status
//

/** Checks if the EDID of an existing display handle can be read
 *  using the handle's I2C bus.  Failure indicates that the display
 *  has been disconnected and the display handle is no longer valid.
 *
 *  @param  dh  display handle
 *  @return true if the EDID can be read, false if not
 */
bool
i2c_check_edid_exists_by_dh(Display_Handle * dh) {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "dh = %s", dh_repr(dh));

   Buffer * edidbuf = buffer_new(256, "");
   Status_Errno_DDC rc = i2c_get_raw_edid_by_fd(dh->fd, edidbuf);
   bool result = (rc == 0);
   buffer_free(edidbuf, "");

   DBGTRC_RET_BOOL(debug, DDCA_TRC_NONE, result, "");
   return result;
}





static Status_Errno_DDC
i2c_detect_x37(int fd, char * driver) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "fd=%d - %s, driver=%s", fd, filename_for_fd_t(fd), driver);

   // Quirks
   // - i2c_set_addr() Causes screen corruption on Dell XPS 13, which has a QHD+ eDP screen
   //   avoided by never calling this function for an eDP screen
   // - Dell P2715Q does not respond to single byte read, but does respond to
   //   a write (7/2018), so this function checks both
   Status_Errno_DDC rc = 0;
   int max_tries = DETECT_X37_MAX_TRIES;  //2;   // ***TEMP*** 3;
   int poll_wait_millisec = DETECT_X37_RETRY_MILLISEC;  // 400;

   uint64_t elapsed_since_resume_ms = NANOS2MILLIS(ldbus_elapsed_since_resume_from_sleep_ns());
   if (elapsed_since_resume_ms < post_resume_delay_millisec) {
      max_tries = 10;
      poll_wait_millisec = 250;
   }

   int loopctr;
   for (loopctr = 0; loopctr < max_tries; loopctr++) {  // retries seem to give no benefit
      // regard either a successful write() or a read() as indication slave address is valid
      Byte    writebuf = 0x00;
      rc = invoke_i2c_writer(fd, 0x37, 1, &writebuf);
      DBGTRC_NOPREFIX(debug, TRACE_GROUP,
                   "invoke_i2c_writer() for slave address x37 returned %s", psc_name_code(rc));
      if (rc != 0) {
         Byte    readbuf[4];  //  4 byte buffer
         rc = invoke_i2c_reader(fd, 0x37, false, 4, readbuf);
         DBGTRC_NOPREFIX(debug, TRACE_GROUP,
                   "invoke_i2c_reader() for slave address x37 returned %s", psc_name_code(rc));
      }
      if (rc == 0)
         break;

      int wait = poll_wait_millisec;
      if (streq(driver, "nvidia"))
         wait = 2000;
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "driver=%s, sleeping for %d millisec", driver, wait);
            // usleep(poll_wait_millisec*1000);
      SLEEP_MILLIS_WITH_SYSLOG(wait, "Extra x37 sleep");
      // sleep_millis(wait);
   }

   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, rc,"loopctr=%d", loopctr);
   return rc;
}


/** Tests if an open display handle is still valid
 *
 *  @param  dh     display handle
 *  @retval NULL   ok
 *  @retval Error_Info with status DDCRC_DISCONNECTED or DDCRC_DPMS_ASLEEP
 *                                 DDCRC_OTHER  slave addr x37 unresponsive
 *
 *  @remark
 *  Called from ddc_write_read_with_retry()
 */
Error_Info * i2c_check_open_bus_alive(Display_Handle * dh) {
   bool debug = false;
   
   // 1. Precondition Assertions
   assert(dh && dh->dref);
   assert(dh->dref->io_path.io_mode == DDCA_IO_I2C);
   
   I2C_Bus_Info * businfo = dh->dref->detail;
   DBGTRC_STARTING(debug, TRACE_GROUP, "dh=%s, busno=%d", dh_repr(dh), businfo->busno);
   
   assert(businfo && (memcmp(businfo->marker, I2C_BUS_INFO_MARKER, 4) == 0));
   assert((businfo->flags & I2C_BUS_EXISTS) && (businfo->flags & I2C_BUS_PROBED));

   Error_Info * err = NULL;
   bool edid_exists = false;

   // 2. Determine Retry Profile (Adjust patience post-resume)
   int max_tries = CHECK_OPEN_BUS_ALIVE_MAX_TRIES;
   int retry_delay_ms = CHECK_OPEN_BUS_ALIVE_RETRY_MILLISEC;

   uint64_t elapsed_ns = ldbus_elapsed_since_resume_from_sleep_ns();
   uint64_t elapsed_ms = (elapsed_ns == UINT64_MAX) ? UINT64_MAX : NANOS2MILLIS(elapsed_ns);
   
   if (elapsed_ms < post_resume_delay_millisec) {
      max_tries = 12;
      retry_delay_ms = 250;
      DBGTRC(debug, TRACE_GROUP, "Post-resume window (elapsed %" PRIu64 " ms). Increasing patience.", elapsed_ms);
   }

   // 3. Probe EDID Availability Loop
   int tryctr;
   for (tryctr = 0; tryctr < max_tries; tryctr++) {
      if (tryctr > 0) {
         SLEEP_MILLIS_WITH_SYSLOG2(DDCA_SYSLOG_WARNING, retry_delay_ms, 
                                   "Retrying EDID check for /dev/i2c-%d (%d/%d)", businfo->busno, tryctr + 1, max_tries);
      }
      edid_exists = i2c_check_edid_exists_by_dh(dh);
      if (edid_exists) {
         break;
      }
   }

   // 4. Evaluate EDID Results
   if (!edid_exists) {
      SYSLOG2(DDCA_SYSLOG_ERROR, "/dev/i2c-%d: Checking EDID failed after %d tries", businfo->busno, tryctr);
      businfo->flags &= ~(I2C_BUS_HAS_EDID | I2C_BUS_ADDR_X37);
      err = ERRINFO_NEW(DDCRC_DISCONNECTED, "Unable to read EDID for /dev/i2c-%d", businfo->busno);
      goto exit_trace;
   } 
   
   if (tryctr > 0) {
      SYSLOG2(DDCA_SYSLOG_NOTICE, "/dev/i2c-%d: EDID found after %d retries", businfo->busno, tryctr);
   }

   // 5. Check Power/Sleep State (DPMS) 
   // Checked FIRST because a sleeping monitor will cause x37 to appear unresponsive.
   for (tryctr = 0; tryctr < max_tries; tryctr++) {
      if (tryctr > 0) {
         SLEEP_MILLIS_WITH_SYSLOG2(DDCA_SYSLOG_WARNING, retry_delay_ms, 
                                   "Retrying DPMS check for /dev/i2c-%d (%d/%d)", 
                                   businfo->busno, tryctr + 1, max_tries);
      }
      if (!dpms_check_drm_asleep_by_businfo(businfo)) {
         if (tryctr > 0) {
            SYSLOG2(DDCA_SYSLOG_NOTICE, "/dev/i2c-%d: DPMS state 'On' confirmed after %d retries", 
                    businfo->busno, tryctr);
         }
         break;
      }
      if (tryctr == max_tries - 1) {
         err = ERRINFO_NEW(DDCRC_DPMS_ASLEEP, "/dev/i2c-%d is asleep", businfo->busno);
         goto exit_trace;
      }
   }

   // 6. Check Slave Address x37 Responsiveness
   int ddcrc = i2c_detect_x37(dh->fd, businfo->driver);
   if (ddcrc != 0) {
      businfo->flags &= ~I2C_BUS_ADDR_X37;
      // Note: Kept DDCRC_DISCONNECTED per your current implementation choice, 
      // but change to DDCRC_OTHER if you want to match the function's top docstring.
      err = ERRINFO_NEW(DDCRC_DISCONNECTED, "/dev/i2c-%d: Slave address x37 unresponsive (%s)", 
                        businfo->busno, psc_desc(ddcrc));
   }

exit_trace:
   DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, err, "");
   return err;
}





//
// I2C Bus Inspection - Fill in and report Bus_Info
//



bool is_displaylink_device(int busno) {
   bool result = false;
   char bus_path[64];
   g_snprintf(bus_path, sizeof(bus_path), "/sys/bus/i2c/devices/i2c-%d/name", busno);
   
   // Optimization: Use a low-overhead check to avoid noise from access/open errors 
   // on attributes of software/virtual i2c buses during background scans.
   if (!any_file_exists(bus_path)) return false;
   
   char * name = file_get_first_line(bus_path, false);
   if (name) {
      result =  streq(name, "DisplayLink I2C Adapter");
      free(name);
   }
   return result;
}


typedef struct {
   char *                 connector_name;
   int                    connector_id;
   Drm_Connector_Found_By found_by;
} Found_Sys_Drm_Connector;


void free_found_sys_drm_connector_result_contents(Found_Sys_Drm_Connector rec) {
   free(rec.connector_name);
}

void dbgrpt_found_sys_drm_connector(Found_Sys_Drm_Connector val, int depth) {
   rpt_vstring(depth, "Found_Sys_Drm_Connector:");
   rpt_vstring(depth+1, "connector_name:   %s", val.connector_name);
   rpt_vstring(depth+1, "connector_id:     %d", val.connector_id);
   rpt_vstring(depth+1, "found_by:         %s", drm_connector_found_by_name(val.found_by));
}


/** Locates a drm-card-connector directory using either an
 *  I2C bus number or EDID value.
 *
 *  @param  busno      (-1 for not set)
 *  @param  edid_bytes pointer to 128 byte edid
 *  @return #DRM
 *
 *  @remark
 *  Either one of busno edid_bytes should be set.  Having both parameters
 *  avoids having 2 separate functions, one for bus number and one for EDID,
 *  with essentially the same logic.
 *  @remark
 *  Given its small size, the result is returned on the stack, not
 *  the heap, avoiding the need for the caller to free.
 */
// n. result returned on stack
Found_Sys_Drm_Connector find_sys_drm_connector_by_busno_or_edid(
                                 int busno, Byte * edid_bytes)
{
   bool debug  = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, " busno = %d, edid = %p" , busno, edid_bytes);
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "edid=%p -> %s",
         edid_bytes, edid_summary_from_bytes(edid_bytes));
   int d = (IS_DBGTRC(debug, DDCA_TRC_NONE)) ? 1 : -1;
   if (busno == 255)  // happens somehow
      busno = -1;
   bool check_busno = (busno != -1);
   bool check_edid = edid_bytes;
   assert(check_busno || check_edid);

   Found_Sys_Drm_Connector result;
   result.connector_name = NULL;
   result.found_by = DRM_CONNECTOR_NOT_FOUND;
   result.connector_id = 0;

   bool found = false;

   // Optimization: Reverse lookup using /sys/class/i2c-dev symlink.
   // This avoids scanning every DRM connector for every I2C bus.
   if (check_busno && !check_edid) {
      char i2c_path[64];
      g_snprintf(i2c_path, sizeof(i2c_path), "/sys/class/i2c-dev/i2c-%d/device", busno);

      // Optimization: Use readlink directly instead of realpath() to avoid noise from
      // component-by-component symlink resolution errors on non-DRM/virtual I2C buses.
      struct stat st;
      if (lstat(i2c_path, &st) == 0 && S_ISLNK(st.st_mode)) {
         char target[PATH_MAX];
         ssize_t len = readlink(i2c_path, target, sizeof(target) - 1);
         if (len != -1) {
            target[len] = '\0';

            // Soft check: Target of /sys/class/i2c-dev/i2c-N/device must contain "drm"
         // to be a monitor-bearing bus. On some systems (AMD Cezanne), the DRM driver
         // uses the PCI device path directly.
         if (strstr(target, "drm") || strstr(target, "pci")) {
               char *real_path = realpath(i2c_path, NULL); 
               if (real_path) {
               char *last = strstr(real_path, "/i2c-");
                  if (last && strncmp(last + 1, "i2c-", 4) == 0) {
                     // If the path ends in the i2c node, the connector is the parent directory
                     *last = '\0';
                     last = strrchr(real_path, '/');
                  }
              
                  // The remaining part after the last slash is the connector name.
                  if (last && strlen(last + 1) > 0) {
                     result.connector_name = strdup(last + 1);
                     result.found_by = DRM_CONNECTOR_FOUND_BY_BUSNO;
                     
                     // Retrieve connector_id from sysfs to complete the record
                     char *id_path = g_strdup_printf("/sys/class/drm/%s/connector_id", result.connector_name);
                     char *id_str = file_get_first_line(id_path, false);
                     if (id_str) {
                        result.connector_id = atoi(id_str);
                        free(id_str);
                     }
                     free(id_path);
                     found = true;
                  }
                  free(real_path);
               }
            }
         }
      }

      // Fast-path lookup complete. If not found via direct symlinks, we fall through 
      // to the slower but more robust crawler to ensure no displays are missed.
   }

   if (!found) {
   Sysfs_Connector_Names cnames = get_sysfs_drm_connector_names();
   GPtrArray * drm_connector_names = cnames.all_connectors;
   for (int ndx = 0; ndx < drm_connector_names->len && !found; ndx++) {
      char * cname = g_ptr_array_index(drm_connector_names, ndx);
      if (check_busno) {
         Connector_Bus_Numbers * cbn = calloc(1, sizeof(Connector_Bus_Numbers));
         get_connector_bus_numbers("/sys/class/drm", cname, cbn);
         if (cbn->i2c_busno == busno){
            found = true;
            result.connector_name = strdup(cname);
            result.found_by = DRM_CONNECTOR_FOUND_BY_BUSNO;
            result.connector_id = cbn->connector_id;
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
                  "Found connector %s by i2c bus number match for bus i2c-%d", cname, busno);
         }
         free_connector_bus_numbers(cbn);
      }
      if (check_edid) {
         // don't bother if we already have the answer
         if (result.found_by != DRM_CONNECTOR_FOUND_BY_BUSNO) {
            GByteArray*  edid_bytes_array = NULL;
            possibly_write_detect_to_status_by_connector_name(cname);
            RPT_ATTR_EDID(d, &edid_bytes_array, "/sys/class/drm", cname, "edid");
            if (edid_bytes_array && edid_bytes_array->len >= 128) {
                DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Got edid from sysfs: %s",
                      edid_summary_from_bytes(edid_bytes_array->data));
                if (memcmp(edid_bytes_array->data, edid_bytes, 128) == 0) {
                   found = true;
                   result.connector_name = strdup(cname);
                   result.found_by = DRM_CONNECTOR_FOUND_BY_EDID;
                   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
                         "Found connector %s by EDID match for bus i2c-%d", cname, busno);
                }
                g_byte_array_free(edid_bytes_array, true);
            }
         }
      }
   }
   free_sysfs_connector_names_contents(cnames);
   }

   if (IS_DBGTRC(debug, DDCA_TRC_NONE)) {
      dbgrpt_found_sys_drm_connector(result, 1);
   }
   DBGTRC_DONE(debug, DDCA_TRC_NONE, "");
   return result;
}


/** Returns the value of the edid attribute for a DRM connector.
 *
 *  @param  connector_name
 *  @return pointer to EDID bytes, caller responsible for freeing
 *          NULL if not found
 */
Byte * get_connector_edid(const char * connector_name) {
   bool debug  = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "connector_name = %s", connector_name);
   int d = (debug) ? 1 : -1;

   // char * driver =  get_i2c_sysfs_driver_by_busno(busno);    // where to get busno;
   // maybe_write_detect_to_status("nvidia", connector_name);     // lie

   Byte * result = NULL;
   GByteArray*  edid_bytes = NULL;
   possibly_write_detect_to_status_by_connector_name(connector_name);
   RPT_ATTR_EDID(d, &edid_bytes, "/sys/class/drm", connector_name, "edid");
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "edid_bytes=%p", edid_bytes);
   if (edid_bytes && edid_bytes->len >= 128) {
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "edid_bytes->len=%d", edid_bytes->len);
      result = edid_bytes->data;
      g_byte_array_free(edid_bytes, false);
   }
   else {
      if (edid_bytes)   {
         // handle pathological case of < 128 bytes read
         g_byte_array_free(edid_bytes, true);
      }
   }

   DBGTRC_DONE(debug, DDCA_TRC_NONE, "result = %p", result);
   if (IS_DBGTRC(debug, DDCA_TRC_NONE) && result)
      rpt_hex_dump(result, 128, 2);
   return result;
}

#ifdef IRRELEVANT
    BS256 possible_buses = i2c_detect_attached_buses_as_bitset();  // excludes SMBUS devices etc.
    Bit_Set_256 iter = bs256_iter_new(possible_buses);
    while(true) {
       int busno_to_check = bs256_iter_next(iter);
       if (busno_to_check < 0)
          break;
       ///
    }
#endif


 /** Checks if an I2C bus has an EDID
  *
  *  @param  busno
  *  @return true/false
  */
 bool i2c_edid_exists(int busno) {
    bool debug = false;
    DBGTRC_STARTING(debug, TRACE_GROUP, "busno=%d", busno);
    // int d = ( IS_DBGTRC(debug, TRACE_GROUP) ) ? 1 : -1;
    assert(busno >= 0);
    assert(busno != 255);
    char sysfs_name[30];
    char dev_name[15];
    char i2cN[10];  // only need 8, but coverity complains
    g_snprintf(i2cN, 10, "i2c-%d", busno);
    g_snprintf(sysfs_name, 30, "/sys/bus/i2c/devices/%s", i2cN);
    g_snprintf(dev_name,   15, "/dev/%s", i2cN);
    DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "sysfs_name=|%s|, dev_name=|%s|", sysfs_name, dev_name);
    bool edid_exists = false;
    char * drm_connector_name = NULL;

    Error_Info *master_err = NULL;
    if (!i2c_device_exists(busno)) {
       goto bye;
    }

    // Optimization: Reorder checks to use cached info and fast DRM mapping first.
    // This prevents noisy sysfs probes on virtual/non-monitor buses during background scans.
    I2C_Bus_Info * cached_businfo = i2c_find_bus_info_by_busno(busno);
    bool is_displaylink = false;

    if (cached_businfo) {
        is_displaylink = (cached_businfo->flags & I2C_BUS_DISPLAYLINK);
        if (cached_businfo->drm_connector_name) {
            drm_connector_name = g_strdup(cached_businfo->drm_connector_name);
        }
    } else {
        // If not in cache, check if it's even a graphics-related bus first.
        // find_sys_drm_connector_by_busno_or_edid is now optimized to be fast.
        Found_Sys_Drm_Connector res = find_sys_drm_connector_by_busno_or_edid(busno, NULL);
        if (res.connector_name) {
            drm_connector_name = res.connector_name;
            res.connector_name = NULL; 
        }
        free_found_sys_drm_connector_result_contents(res);
        
        if (sysfs_is_ignorable_i2c_device(busno)) goto bye;
        is_displaylink = is_displaylink_device(busno);
    }

    // Optimization: Skip physical probe and sysfs EDID check during 
    // background scans for buses with no monitor mapping.
    if (execution_mode == MODE_LIBDDCUTIL && !drm_connector_name && !is_displaylink) {
        // Continue to physical probe to handle failed DRM mappings
    }

    // *** Possibly try to get the EDID from sysfs
    if (drm_connector_name) {
        if ((try_get_edid_from_sysfs_first && is_sysfs_reliable_for_busno(busno) && !primitive_sysfs) || is_displaylink) {
            Byte * edidbytes = get_connector_edid(drm_connector_name);
            if (edidbytes) {
                edid_exists = true;
                free(edidbytes);
            }
        }
    }

    if (edid_exists) {
        goto bye;
    }

    // *** Open bus

    DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Calling i2c_open_bus for /dev/i2c-%d..", busno);
    int fd = -1;
    master_err = i2c_open_bus(busno, CALLOPT_WAIT, &fd);
 #ifdef ALT_LOCK_REC
    master_err = i2c_open_bus(businfo->busno, businfo->CALLOPT_WAIT, &fd);
 #endif
    if (master_err) {
       goto bye;
    }

    //open succeeded
    DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Opened bus /dev/i2c-%d", busno);
    Buffer * rawedidbuf = buffer_new(EDID_BUFFER_SIZE, NULL);
    Status_Errno_DDC rc = i2c_get_raw_edid_by_fd(fd, rawedidbuf);
    if (rc == 0) {
       edid_exists = true;
    }
    buffer_free(rawedidbuf, NULL);

    DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Closing bus...");
     i2c_close_bus(busno, fd, CALLOPT_ERR_MSG);

 bye:
    free(drm_connector_name);
    ERRINFO_FREE_WITH_REPORT(master_err,
                             IS_DBGTRC(debug, TRACE_GROUP) || is_report_ddc_errors_enabled() );
    DBGTRC_RET_BOOL(debug, TRACE_GROUP, edid_exists, "");
    return edid_exists;
 }


 //
 // Functions used only by i2c_check_bus(), but factored out to clarify
 // the function logic
 //

 Parsed_Edid * get_parsed_edid_for_businfo_using_sysfs(I2C_Bus_Info * businfo) {
     assert(businfo);
     bool debug  = false;
     DBGTRC_STARTING(debug, DDCA_TRC_NONE,
           "businfo = %p, businfo->busno=%d", businfo, businfo->busno);

     Parsed_Edid * pedid = NULL;

     // maybe_write_detect_to_status(businfo->driver, businfo->drm_connector_name);

     Byte * edidbytes = get_connector_edid(businfo->drm_connector_name);
     if (edidbytes) {
        pedid = create_parsed_edid2(edidbytes, "SYSFS");
        if (!pedid) {
           DBGTRC_NOPREFIX(true, DDCA_TRC_NONE, "Invalid EDID read from /sys/class/drm/%s/edid",
                 businfo->drm_connector_name);
           SYSLOG2(DDCA_SYSLOG_ERROR, "Invalid EDID read from /sys/class/drm/%s/edid",
                 businfo->drm_connector_name);
        }
        else {
           DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
                 "Found edid for /dev/i2c-%d using connector name %s",
                  businfo->busno, businfo->drm_connector_name);
        }
        free(edidbytes);
     }
     else {
        DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
              "Failed to get edid using DRM connector %s", businfo->drm_connector_name);
     }

     DBGTRC_DONE(debug, DDCA_TRC_NONE, "Returning %p", pedid);
     return pedid;
  }


 /** Determines if a card-connector class attribute represents a
  *  display controller.
  *
  *  @param  adapter_class  class value as string
  *  @return true/false
  */
 bool is_adapter_class_display_controller(const char * adapter_class) {
    bool debug = false;
    DBGTRC_STARTING(debug, DDCA_TRC_NONE, "class = %s", adapter_class);

    bool result = true;
    uint32_t cl2 = 0;
    uint32_t i_class = 0;
    /* bool ok =*/  str_to_int(adapter_class, (int*) &i_class, 16);  // if fails, &result unchanged

    // Correctly mask the top byte of the 24-bit PCI class code (6 hex digits).
    // Class 0x03 corresponds to Display Controllers; 0x0a to Docking Stations.
    cl2 = i_class & 0xff0000;
    DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "cl2 = 0x%08x", cl2);
    if (cl2 != 0x030000 && cl2 != 0x0a0000 /* docking station*/ ) {
        DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Device class not a display driver: 0x%08x", cl2);
        result = false;
    }

    DBGTRC_RET_BOOL(debug, DDCA_TRC_NONE, result, "");
    return result;
 }





 /** Sets the card-connector related fields in a #I2C_Bus_Info instance,
  *  by searching for the EDID value in the DRM card-connector directories
  *
  *  @param businfo pointer to I2C_Bus_Info instance
  *
  *  @remark
  *  Note that this function presumes that the video driver for the I2C bus
  *  supports DRM. This is not the case for older drivers, particularly Nvidia.
  *  @remark
  *  Writes to the system and (possibly) to the terminal if the instance is
  *  not found.
  */
void set_connector_for_businfo_using_edid(I2C_Bus_Info * businfo) {
   bool debug  = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE,
          "Finding DRM connector name for bus i2c-%d using EDID, connector_directories_exist=%s",
          businfo->busno, SBOOL(sysfs_connector_directories_exist()));
   assert(businfo->edid);

   g_clear_pointer(&businfo->drm_connector_name, g_free);
   Found_Sys_Drm_Connector conres =    // n.b. struct returned on stack, not pointer
       find_sys_drm_connector_by_busno_or_edid(-1, businfo->edid->bytes);
   if (conres.connector_name) {
        businfo->drm_connector_name = conres.connector_name;
        businfo->drm_connector_found_by = DRM_CONNECTOR_FOUND_BY_EDID;
        businfo->drm_connector_id = conres.connector_id;
        conres.connector_name = NULL; // Transfer ownership
        DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
              "Finding connector name for /dev/i2c-%d using EDID found: %s",
               businfo->busno, businfo->drm_connector_name);
   }
   else {
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
             "Failed to find connector name for /dev/i2c-%d using EDID %p",
             businfo->busno, businfo->edid->bytes);
      char * msg = g_strdup_printf(
            "Failed to find connector name for /dev/i2c-%d, %s at line %d in file %s. ",
            businfo->busno,  __func__, __LINE__, __FILE__);
      if (sysfs_connector_directories_exist()) {
         if ((businfo->flags & I2C_BUS_LAPTOP) || is_laptop_parsed_edid(businfo->edid)) {
            SYSLOG2(DDCA_SYSLOG_INFO, "%s /dev/i2c-%d is a laptop display", msg, businfo->busno);
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "%s /dev/i2c-%d is a laptop display", msg, businfo->busno);
         } 
         else {
            // Metadata missing for an external monitor. Log to syslog/trace but avoid console noise.
            SYSLOG2(DDCA_SYSLOG_NOTICE, "%s", msg);
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "%s", msg);
         }
      }
      else {
         SYSLOG2(DDCA_SYSLOG_INFO, "%s", msg);
         SYSLOG2(DDCA_SYSLOG_INFO, "drm connector directories do not exist");
      }
      free(msg);
   }
   free_found_sys_drm_connector_result_contents(conres);
   DBGTRC_DONE(debug, DDCA_TRC_NONE,"");
}

bool edp_always_laptop = true;

bool is_laptop_for_businfo(I2C_Bus_Info * businfo) {
   bool debug  = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "businfo=%p, busno=%d, edp_always_laptop=%s",
         businfo, businfo->busno, SBOOL(edp_always_laptop));

   bool is_laptop = false;
   if (businfo->drm_connector_name) {
      if (is_laptop_drm_connector_name(businfo->drm_connector_name)) {
         bool b = true;
         if (!edp_always_laptop && businfo->edid) {
            // double check, eDP has been seen to be applied to external display, see:
            //   ddcutil issue #384
            //   freedesktop.org issue #10389, DRM connector for external monitor has name card1-eDP-1
            b = is_laptop_parsed_edid(businfo->edid);
            SYSLOG2(DDCA_SYSLOG_NOTICE, "/dev/i2c-%d: connector name = %s, is_laptop_parsed_edid() returned %s",
                   businfo->busno, businfo->drm_connector_name, SBOOL(b));
             DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "connector name = %s, is_laptop_parsed_edid() returned %s",
                            businfo->drm_connector_name, SBOOL(b));
             }
         if (b) {
            businfo->flags |= I2C_BUS_LVDS_OR_EDP;
            is_laptop = true;
         }
      }
   }

   // Fallback to EDID analysis if not identified by connector name
   if (!is_laptop && businfo->edid) {
      if (is_laptop_parsed_edid(businfo->edid)) {
         DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "/dev/i2c-%d identified as laptop display via EDID analysis.", businfo->busno);
         businfo->flags |= I2C_BUS_APPARENT_LAPTOP;
         is_laptop = true;
      }
   }

   if (is_laptop) {
      if (!(businfo->flags & I2C_BUS_LAPTOP)) {
         businfo->flags |= I2C_BUS_LAPTOP;
         businfo->flags |= I2C_BUS_DDC_DISABLED;
         SYSLOG2(DDCA_SYSLOG_NOTICE, "/dev/i2c-%d identified as laptop display. DDC checks will be disabled.", businfo->busno);
         DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "/dev/i2c-%d identified as laptop display. DDC checks will be disabled.", businfo->busno);
      }
   }

   ASSERT_IFF(is_laptop, businfo->flags & (I2C_BUS_LVDS_OR_EDP | I2C_BUS_APPARENT_LAPTOP | I2C_BUS_LAPTOP));
   DBGTRC_RET_BOOL(debug, DDCA_TRC_NONE, is_laptop, "");
   return is_laptop;
}


bool check_x37_for_businfo(int fd, I2C_Bus_Info * businfo) {
   bool debug  = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "fd=%d, businfo=%p, use_x37_detection_table=%s",
         fd, businfo, SBOOL(use_x37_detection_table));

   bool first_x37_check = true;
   X37_Detection_State x37_detection_state = X37_Not_Recorded;
   if (use_x37_detection_table) {
      x37_detection_state = i2c_query_x37_detected(businfo->busno, businfo->edid->bytes);
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
            "Restored(1) %s", x37_detection_state_name(x37_detection_state));
      if (x37_detection_state == X37_Detected) {
         businfo->flags |= I2C_BUS_ADDR_X37;
         first_x37_check=false;
      }
   }
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "first_x37_check = %s", SBOOL(first_x37_check));
   if (x37_detection_state != X37_Detected) {
       DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
             "Calling i2c_detect_x37() for /dev/i2c-%d...", businfo->busno);
       int rc = i2c_detect_x37(fd, businfo->driver);
       // if (rc == -EBUSY)
       //    businfo->flags |= I2C_BUS_BUSY;
   #ifdef TEST
          if (rc == 0) {
             if (businfo->busno == 6 || businfo->busno == 8) {
                  rc = -EBUSY;
                  DBGMSG("Forcing -EBUSY on i2c_detect_37()");
             }
          }
   #endif
       DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "/dev/i2c-%d. i2c_detect_x37() returned %s",
             businfo->busno, psc_desc(rc));

       if (rc == 0) {
          businfo->flags |= I2C_BUS_ADDR_X37;
          x37_detection_state = X37_Detected;
       }
       else
          x37_detection_state = X37_Not_Detected;

       if (use_x37_detection_table) {
          DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
                "Recording %s", x37_detection_state_name(x37_detection_state));
          i2c_record_x37_detected(businfo->busno, businfo->edid->bytes, x37_detection_state);
       }

       if (first_x37_check) {
          businfo->flags &= ~I2C_BUS_DDC_CHECKS_IGNORABLE;
       }
   }
   bool result = (x37_detection_state == X37_Detected);

   DBGTRC_RET_BOOL(debug, DDCA_TRC_NONE, result, "I2C_DDC_CHECKS_IGNORABLE is set: %s",
                            SBOOL(businfo->flags&I2C_BUS_DDC_CHECKS_IGNORABLE) );
   return result;
}


/** Inspects an I2C bus.
 *
 *  Takes the number of the bus to be inspected from the #I2C_Bus_Info struct passed
 *  as an argument.
 *
 *  @param  businfo  pointer to #I2C_Bus_Info struct in which information will be set
 *  @return status code
 */
Error_Info * i2c_check_bus(I2C_Bus_Info * businfo) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "busno=%d, businfo=%p, primitive_sysfs=%s",
         businfo->busno, businfo, SBOOL(primitive_sysfs) );
   assert(businfo && ( memcmp(businfo->marker, I2C_BUS_INFO_MARKER, 4) == 0) );
   DBGTRC_NOPREFIX(debug, TRACE_GROUP, "businfo->flags = 0x%04x = %s", businfo->flags,
         i2c_interpret_bus_flags_t(businfo->flags));
   if (debug) {
      show_backtrace(1);
   }
   // int d = ( IS_DBGTRC(debug, TRACE_GROUP) ) ? 1 : -1;
   assert(businfo->busno >= 0);
   assert(businfo->busno != 255);

   // int busno = businfo->busno;
   char sysfs_name[30];
   char dev_name[15];
   char i2cN[10];  // only need 8, but coverity complains
   g_snprintf(i2cN, 10, "i2c-%d", businfo->busno);
   g_snprintf(sysfs_name, 30, "/sys/bus/i2c/devices/%s", i2cN);
   g_snprintf(dev_name,   15, "/dev/%s", i2cN);
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "sysfs_name = |%s|, dev_name = |%s|", sysfs_name, dev_name);
   // int d = (IS_DBGTRC(debug, DDCA_TRC_NONE)) ? 1 : -1;
   bool drm_card_connector_directories_exist = sysfs_connector_directories_exist();

   bool edid_already_present_or_displaylink = false;
   businfo->flags |= I2C_BUS_PROBED;
   Error_Info *master_err = NULL;
   if (!i2c_device_exists(businfo->busno)) {
      master_err = ERRINFO_NEW(-ENOENT, "Device does not exist: /dev/i2c-%d", businfo->busno);
      goto bye;
   }

   if (!primitive_sysfs) {
      if (!businfo->driver) {
         Sysfs_I2C_Info * driver_info = get_i2c_driver_info(businfo->busno, -1);
         g_free(businfo->driver);
         businfo->driver = g_strdup(driver_info->driver);
         // perhaps save businfo->driver_version
         // assert(driver_info->adapter_class);
         if (driver_info->adapter_class && 
             !is_adapter_class_display_controller(driver_info->adapter_class) ) 
         {
               master_err = ERRINFO_NEW(DDCRC_OTHER, "Display controller for bus %d has class %s",
                   businfo->busno, driver_info->adapter_class);
         }
         free_sysfs_i2c_info(driver_info);
         if (master_err) {
            goto bye;
         }
      }
   }

   businfo->flags |= I2C_BUS_EXISTS;
   DBGTRC_NOPREFIX(debug, TRACE_GROUP,
         "initial flags = %s", i2c_interpret_bus_flags_t(businfo->flags));

   if (is_displaylink_device(businfo->busno))
      businfo->flags |= I2C_BUS_DISPLAYLINK;

   if (is_sysfs_reliable_for_busno(businfo->busno))
      businfo->flags |= I2C_BUS_SYSFS_KNOWN_RELIABLE;

   // *** Try to find the drm connector by bus number

   if (!businfo->drm_connector_name) {  // i.e. this is not a recheck
      //assert(businfo->drm_connector_found_by == DRM_CONNECTOR_NOT_CHECKED ||
      //       businfo->drm_connector_found_by == DRM_CONNECTOR_NOT_FOUND);
      businfo->drm_connector_found_by = DRM_CONNECTOR_NOT_CHECKED;
      if (drm_card_connector_directories_exist) {
         // n. will fail for MST
         DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
               "Finding DRM connector name for bus %s using busno", dev_name);
         Found_Sys_Drm_Connector res = find_sys_drm_connector_by_busno_or_edid(businfo->busno,NULL);
         if (res.connector_name) {
            g_clear_pointer(&businfo->drm_connector_name, g_free);
            businfo->drm_connector_name = res.connector_name;
            res.connector_name = NULL; // Transfer ownership
            businfo->drm_connector_found_by = DRM_CONNECTOR_FOUND_BY_BUSNO;
            businfo->drm_connector_id = res.connector_id;
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
                  "Found DRM connector name %s by busno, found_by=%s",
                  businfo->drm_connector_name,
                  drm_connector_found_by_name(businfo->drm_connector_found_by));
         }
         else {
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
                  "DRM connector not found by busno %d", businfo->busno);
         }
         free_found_sys_drm_connector_result_contents(res);
      }
   }

   // Check for drm_dp_aux* directory and set I2C_BUS_DPAUX flag.
   // Re-evaluation is necessary if flags were cleared during a disconnect event.
   if (businfo->drm_connector_name && !(businfo->flags & I2C_BUS_DPAUX) && drm_connector_has_dp_aux(businfo->drm_connector_name)) {
      businfo->flags |= I2C_BUS_DPAUX;
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Bus %d: DRM connector %s has DP AUX",
                      businfo->busno, businfo->drm_connector_name);
   }

   // *** Possibly try to get the EDID from sysfs
   if (businfo->drm_connector_name)  {   // i.e. DRM_CONNECTOR_FOUND_BY_BUSNO
      // assert(businfo->drm_connector_found_by == DRM_CONNECTOR_FOUND_BY_BUSNO);
      if ((try_get_edid_from_sysfs_first && (businfo->flags & I2C_BUS_SYSFS_KNOWN_RELIABLE)) ||
          (businfo->flags & I2C_BUS_DISPLAYLINK))   // X50 can't be read for DisplayLink, must use sysfs
      {
         Parsed_Edid * edid = get_parsed_edid_for_businfo_using_sysfs(businfo);
         if (edid) {
            businfo->edid = edid;
            businfo->flags |= I2C_BUS_SYSFS_EDID;
         }
      }
   }

   // Initial check if laptop based on DRM connector name or sysfs EDID.
   // Identified even if subsequent checks or opening the bus fail.
   if (!(businfo->flags & I2C_BUS_DISPLAYLINK)) {
      is_laptop_for_businfo(businfo);
   }

   // *** Open bus

   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Calling i2c_open_bus for /dev/i2c-%d..", businfo->busno);
   int fd = -1;
   master_err = i2c_open_bus(businfo->busno, CALLOPT_WAIT, &fd);
#ifdef ALT_LOCK_REC
   master_err = i2c_open_bus(businfo->busno, businfo->CALLOPT_WAIT, &fd);
#endif
   if (master_err) {
      businfo->open_errno = master_err->status_code;
      goto bye;
   }

   //open succeeded
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Opened bus /dev/i2c-%d", businfo->busno);
   businfo->flags |= I2C_BUS_ACCESSIBLE;
   businfo->functionality = i2c_get_functionality_flags_by_fd(fd);
   edid_already_present_or_displaylink = (businfo->edid != NULL || (businfo->flags & I2C_BUS_DISPLAYLINK));
#ifdef TEST_EDID_SMBUS
             if (EDID_Read_Uses_Smbus) {
                // for the smbus hack
                assert(businfo->functionality & I2C_FUNC_SMBUS_READ_BYTE_DATA);
             }
#endif
   if (!edid_already_present_or_displaylink) {
      assert(!businfo->edid);
      DDCA_Status ddcrc = i2c_get_parsed_edid_by_fd(fd, &businfo->edid);
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "busno=%d, i2c_get_parsed_edid_by_fd() returned %s",
                    businfo->busno, psc_desc(ddcrc));
      // NB It's quite possible that bus has no edid
      if (ddcrc == 0) {
         businfo->flags |=  I2C_BUS_X50_EDID;
      }
      else {
     //    DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "busno=%d, i2c_get_parsed_edid_by_fd() returned %s",
       //         businfo->busno, psc_desc(ddcrc));
      }
   }

   // Re-check laptop status as soon as EDID is available (possibly read from I2C bus)
   if (businfo->edid && !(businfo->flags & I2C_BUS_DISPLAYLINK)) {
      is_laptop_for_businfo(businfo);
   }

   // If there's an EDID on the bus and we don't yet have the connector name
   // based on a busno match, try EDID match
   if (!businfo->drm_connector_name && businfo->edid && drm_card_connector_directories_exist) {
      set_connector_for_businfo_using_edid(businfo);
   }

   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Bus %s: connector_name=%s, found by: %s",
         dev_name, businfo->drm_connector_name,
         drm_connector_found_by_name(businfo->drm_connector_found_by));

   if (businfo->drm_connector_found_by == DRM_CONNECTOR_NOT_CHECKED)
      businfo->drm_connector_found_by = DRM_CONNECTOR_NOT_FOUND;

   bool is_laptop = (businfo->flags & I2C_BUS_LAPTOP);

   // *** Check x37
   if (is_laptop) {
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Laptop display detected, not checking x37");
   }
   else  if (businfo->edid) {  // start, x37 check

      Monitor_Model_Key mmk = mmk_value_from_edid(businfo->edid);
      bool disabled_mmk = is_ignored_mmk(mmk);
      if (disabled_mmk) {
         businfo->flags |= I2C_BUS_DDC_DISABLED;
      }
      else {
         // The check here for slave address x37 had previously been removed.
         // It was commented out in commit 78fb4b on 4/29/2013, and the code
         // finally delete by commit f12d7a on 3/20/2020, with the following
         // comments:
         //    have seen case where laptop display reports addr 37 active, but
         //    it doesn't respond to DDC
         // 8/2017: If DDC turned off on U3011 monitor, addr x37 still detected
         // DDC checking was therefore moved entirely to the DDC layer.
         // 6/25/2023:
         // Testing for slave address x37 turns out to be needed to avoid
         // trying to reload cached display information for a display no
         // longer present

         check_x37_for_businfo(fd,businfo);
      }
   }

   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Closing bus...");
   i2c_close_bus(businfo->busno, fd, CALLOPT_ERR_MSG);

    businfo->flags |= I2C_BUS_INITIAL_CHECK_DONE;

bye:
   if ( IS_DBGTRC(debug, DDCA_TRC_NONE)) {
      // DBGTRC_NOPREFIX(true, DDCA_TRC_NONE, "busno=%d, flags = %s",
      //       businfo->busno, i2c_interpret_bus_flags_t(businfo->flags));
      i2c_dbgrpt_bus_info(businfo, /* include_sysinfo */ true, 2);
   }

   DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, master_err, "");
   return master_err;
}  // i2c_check_bus


STATIC void *
i2c_threaded_initial_checks_by_businfo(gpointer data) {
   bool debug = false;

   I2C_Bus_Info * businfo = data;
   TRACED_ASSERT(memcmp(businfo->marker, I2C_BUS_INFO_MARKER, 4) == 0 );
   DBGTRC_STARTING(debug, TRACE_GROUP, "bus = /dev/i2c-%d", businfo->busno );

   Error_Info * err = i2c_check_bus(businfo);
   // g_thread_exit(NULL);

   DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, err, "bus=/dev/i2c-%d", businfo->busno );
   free_current_traced_function_stack();
   return err;
}


/** Spawns threads to perform initial checks and waits for them all to complete.
 *
 *  @param i2c_buses   #GPtrArray of pointers to #I2C_Bus_Info
 */
STATIC void
i2c_async_scan(GPtrArray * i2c_buses) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "i2c_buses=%p, bus count=%d",
                                       i2c_buses, i2c_buses->len);

   GPtrArray * threads = g_ptr_array_new();
   for (int ndx = 0; ndx < i2c_buses->len; ndx++) {
      I2C_Bus_Info * businfo = g_ptr_array_index(i2c_buses, ndx);
      TRACED_ASSERT( memcmp(businfo->marker, I2C_BUS_INFO_MARKER, 4) == 0 );

      char buf[16];
      g_snprintf(buf, 16, "/dev/i2c-%d", businfo->busno);
      GThread * th =
      g_thread_new(
            buf,                // thread name
            i2c_threaded_initial_checks_by_businfo,
            businfo);                            // pass pointer to display ref as data
      g_ptr_array_add(threads, th);
   }
   DBGMSF(debug, "Started %d threads", threads->len);
   for (int ndx = 0; ndx < threads->len; ndx++) {
      GThread * thread = g_ptr_array_index(threads, ndx);
      Error_Info * err = g_thread_join(thread);  // implicitly unrefs the GThread
      ERRINFO_FREE_WITH_REPORT(err,IS_DBGTRC(debug, TRACE_GROUP) || is_report_ddc_errors_enabled());
   }
   DBGMSF(debug, "Threads joined");
   g_ptr_array_free(threads, true);

   DBGTRC_DONE(debug, TRACE_GROUP, "");
}


/** Loops through a list of I2C_Bus_Info, performing initial checks on each.
 *
 *  @param i2c_buses #GPtrArray of pointers to #I2C_Bus_Info
 */
void
i2c_non_async_scan(GPtrArray * i2c_buses) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "checking %d buses", i2c_buses->len);
   Error_Info * err = NULL;

   for (int ndx = 0; ndx < i2c_buses->len; ndx++) {
      I2C_Bus_Info * businfo = g_ptr_array_index(i2c_buses, ndx);
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
            "Calling i2c_check_bus() synchronously for bus %d", businfo->busno);
      err = i2c_check_bus(businfo);
      ERRINFO_FREE_WITH_REPORT(err,IS_DBGTRC(debug, TRACE_GROUP) || is_report_ddc_errors_enabled());
   }

   DBGTRC_DONE(debug, TRACE_GROUP, "");
}


//
// Attached buses
//

#ifdef ENABLE_UDEV
/** Gets the numbers of I2C devices
 *
 *  \param  include_ignorable_devices  if true, do not exclude SMBus and other ignorable devices
 *  \return sorted #Byte_Value_Array of I2C device numbers, caller is responsible for freeing
 */
Byte_Value_Array
i2c_get_device_numbers_using_udev(bool include_ignorable_devices) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP,
         "include_ignorable_devices=%s", SBOOL(include_ignorable_devices));

   Byte_Value_Array bva = bva_create();

   GPtrArray * summaries = get_i2c_devices_using_udev();
   if (summaries) {
      for (int ndx = 0; ndx < summaries->len; ndx++) {
         Udev_Device_Summary * summary = g_ptr_array_index(summaries, ndx);
         int busno = udev_i2c_device_summary_busno(summary);
         assert(busno >= 0);
         assert(busno <= 127);
         // if (!i2c_bus_is_ignored(busno))  { // done by caller
            if ( include_ignorable_devices || !sysfs_is_ignorable_i2c_device(busno) )
               bva_append(bva, busno);
         // }
      }
      free_udev_device_summaries(summaries);
   }

   char * s = bva_as_string(bva, /*as_hex*/ false, ",");
   DBGTRC_DONE(debug, TRACE_GROUP, "Returning I2C bus numbers: %s", s);
   free(s);

   return bva;
}
#endif


/** Returns the bus numbers for /dev/i2c buses that could possibly be
 *  connected to a monitor.:
 *
 *  @return array of bus numbers
 */
Byte_Value_Array i2c_detect_attached_buses() {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "");
#ifdef ENABLE_UDEV    // perhaps slightly faster   TODO: perform test
   // do not include devices with ignorable name, etc.:
   Byte_Value_Array bva0 =
            i2c_get_device_numbers_using_udev(/*include_ignorable_devices=*/ false);
#else
   Byte_Value_Array bva0 =
            i2c_get_devices_by_existence_test(/*include_ignorable_devices=*/ false);
#endif

   Byte_Value_Array bva = bva_filter(bva0, i2c_bus_is_not_excluded);
   bva_free(bva0);

   char * s = bva_as_string(bva,  false,  ", ");
   SYSLOG2(DDCA_SYSLOG_NOTICE, "I2C buses present: %s", s);
   DBGTRC_DONE(debug, DDCA_TRC_NONE, "possible i2c device bus numbers: %s", s);
   free(s);
   return bva;
}


/** Returns the bus numbers for /dev/i2c buses that could possibly be
 *  connected to a monitor.
 *
 *  @return bitset of bus numbers
 */
Bit_Set_256 i2c_detect_attached_buses_as_bitset() {
   Byte_Value_Array bva = i2c_detect_attached_buses();
   Bit_Set_256  cur_buses = bs256_from_bva(bva);
   bva_free(bva);
   return cur_buses;
}


Bit_Set_256 i2c_filter_buses_w_edid_as_bitset(BS256 bs_all_buses) {
   BS256 bs_buses_w_edid = EMPTY_BIT_SET_256;
   Bit_Set_256_Iterator iter =  bs256_iter_new(bs_all_buses);
   int bitno = bs256_iter_next(iter);
   while (bitno >= 0) {
      if (i2c_edid_exists(bitno))
         bs_buses_w_edid = bs256_insert(bs_buses_w_edid, bitno);
      bitno = bs256_iter_next(iter);
   }
   bs256_iter_free(iter);
   return bs_buses_w_edid;
}


Bit_Set_256 i2c_buses_w_edid_as_bitset() {
   BS256 bs_all_buses = i2c_detect_attached_buses_as_bitset();
   return i2c_filter_buses_w_edid_as_bitset(bs_all_buses);
}





/** Detect all currently attached buses and checks each to see if a display
 *  is connected, i.e. if an EDID is present
 *
 *  @return  array of #I2C_Bus_Info for all attached buses
 */
GPtrArray * i2c_detect_buses0() {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_I2C, "");

   // rpt_label(0, "*** Temporary code to exercise get_all_i2c_infos() ***");
   // GPtrArray * i2c_infos = get_all_i2c_info(true, -1);
   // dbgrpt_all_sysfs_i2c_info(i2c_infos, 2);

   BS256 bs_attached_buses = i2c_detect_attached_buses_as_bitset();
   Bit_Set_256_Iterator iter = bs256_iter_new(bs_attached_buses);
   GPtrArray * buses = g_ptr_array_sized_new(bs256_count(bs_attached_buses));
   while (true) {
      int busno = bs256_iter_next(iter);
      if (busno < 0)
         break;
      I2C_Bus_Info * businfo = i2c_new_bus_info(busno);
      assert(businfo->drm_connector_found_by == DRM_CONNECTOR_NOT_CHECKED);
      businfo->flags = I2C_BUS_EXISTS;
      DBGMSF(debug, "Valid bus: /dev/"I2C"-%d", busno);
      g_ptr_array_add(buses, businfo);
   }
   bs256_iter_free(iter);

   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "buses->len = %d, i2c_businfo_async_threhold=%d",
         buses->len, i2c_businfo_async_threshold);
   if (buses->len < i2c_businfo_async_threshold) {
      i2c_non_async_scan(buses);
   }
   else {
      i2c_async_scan(buses);
   }

   if (debug) {
      for (int ndx = 0; ndx < buses->len; ndx++) {
         I2C_Bus_Info * businfo = g_ptr_array_index(buses, ndx);
         i2c_dbgrpt_bus_info(businfo, true, 0);
      }
   }

   if (debug) {
      for (int ndx = 0; ndx < buses->len; ndx++) {
         I2C_Bus_Info * businfo = g_ptr_array_index(buses, ndx);
         GPtrArray * conflicts = collect_conflicting_drivers(businfo->busno, -1);
         report_conflicting_drivers(conflicts, 1);
         DBGMSG("Conflicting drivers: %s", conflicting_driver_names_string_t(conflicts));
         free_conflicting_drivers(conflicts);
      }
   }

   DBGTRC_DONE(debug, DDCA_TRC_I2C,
         "Returning: %p containing %d I2C_Bus_Info records", buses, buses->len);
   return buses;
}


I2C_Bus_Info * i2c_get_and_check_bus_info(int busno) {
   bool debug  = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "busno=%d", busno);

   bool new_info = false;
   I2C_Bus_Info* businfo =  i2c_get_bus_info(busno, &new_info);
   if (!new_info)
      i2c_reset_bus_info(businfo);
   Error_Info * err = i2c_check_bus(businfo);
   ERRINFO_FREE_WITH_REPORT(err, IS_DBGTRC(debug, DDCA_TRC_NONE) || is_report_ddc_errors_enabled());

   DBGTRC_DONE(debug, DDCA_TRC_NONE, "Returning %p, new_info=%s", businfo, SBOOL(new_info));
   return businfo;
}


/** Detect buses if not already detected.
 *
 *  Stores the result in global array all_i2c_buses and also
 *  the bitset connected_buses.
 *
 *  @return number of i2c buses
 */
int i2c_detect_buses() {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_I2C, "all_i2c_buses = %p", all_i2c_buses);

   g_mutex_lock(&all_i2c_buses_mutex);
   if (!all_i2c_buses) {
      all_i2c_buses = i2c_detect_buses0();
      g_ptr_array_set_free_func(all_i2c_buses, (GDestroyNotify) i2c_free_bus_info);
   }
   int result = all_i2c_buses->len;
   g_mutex_unlock(&all_i2c_buses_mutex);

   DBGTRC_DONE(debug, DDCA_TRC_I2C, "Returning: %d", result);
   return result;
}


// used only by main.c, not shared library, does not need mutex protection
I2C_Bus_Info * i2c_detect_single_bus(int busno) {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_I2C, "busno = %d", busno);
   I2C_Bus_Info * businfo = NULL;

   g_mutex_lock(&all_i2c_buses_mutex);
   if (i2c_device_exists(busno) ) {
      if (!all_i2c_buses) {
         all_i2c_buses = g_ptr_array_sized_new(1);
         g_ptr_array_set_free_func(all_i2c_buses, (GDestroyNotify) i2c_free_bus_info);
      }
      g_mutex_unlock(&all_i2c_buses_mutex);
      businfo = i2c_new_bus_info(busno);
      businfo->flags = I2C_BUS_EXISTS;
      Error_Info * err = i2c_check_bus(businfo);
      ERRINFO_FREE_WITH_REPORT(err, IS_DBGTRC(debug,DDCA_TRC_I2C) || is_report_ddc_errors_enabled());
      if (debug)
         i2c_dbgrpt_bus_info(businfo, true, 0);
      g_mutex_lock(&all_i2c_buses_mutex);
      g_ptr_array_add(all_i2c_buses, businfo);
   }
   g_mutex_unlock(&all_i2c_buses_mutex);

   DBGTRC_DONE(debug, DDCA_TRC_I2C, "busno=%d, returning: %p", busno, businfo);
   return businfo;
}


/** Creates a bit set in which the nth bit is set corresponding to the number
 *  of each bus in an array of #I2C_Bus_Info, possibly restricted to those buses
 *  for which a monitor is connected, i.e. for which an EDID is detected.
 *
 *  @param  businfo_array   array of I2C_Bus_Info
 *  @param  only_connected if true, only include buses having EDID
 *  @return bit set
 */
Bit_Set_256 i2c_buses_bitset_from_businfo_array(GPtrArray * businfo_array, bool only_connected) {
   bool debug = false;
   assert(businfo_array);
   DBGTRC_STARTING(debug, TRACE_GROUP, "businfo_array=%p, len=%d, only_connected=%s",
         businfo_array, businfo_array->len, SBOOL(only_connected));

   Bit_Set_256 result = EMPTY_BIT_SET_256;
   for (int ndx = 0; ndx < businfo_array->len; ndx++) {
      I2C_Bus_Info * businfo = g_ptr_array_index(businfo_array, ndx);
      // DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "businfo=%p", businfo);
      if (!only_connected || businfo->edid) {
         // DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "EDID exists");
         result = bs256_insert(result, businfo->busno);
      }
   }

   DBGTRC_DONE(debug, TRACE_GROUP, "Returning %s", bs256_to_string_decimal_t(result, "", ", "));
   return result;
}


Bit_Set_256 i2c_nonlaptop_buses_bitset_from_businfo_array(
                GPtrArray * businfo_array,
                bool        only_connected)
{
   bool debug = false;
   assert(businfo_array);
   DBGTRC_STARTING(debug, TRACE_GROUP, "businfo_array=%p, len=%d, only_connected=%s",
         businfo_array, businfo_array->len, SBOOL(only_connected));

   Bit_Set_256 result = EMPTY_BIT_SET_256;
   for (int ndx = 0; ndx < businfo_array->len; ndx++) {
      I2C_Bus_Info * businfo = g_ptr_array_index(businfo_array, ndx);
      // DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "businfo=%p", businfo);
      if ( (!only_connected || businfo->edid) && !(businfo->flags&I2C_BUS_LAPTOP)  ) {
         // DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "EDID exists");
         result = bs256_insert(result, businfo->busno);
      }
   }

   DBGTRC_DONE(debug, TRACE_GROUP, "Returning %s", bs256_to_string_decimal_t(result, "", ", "));
   return result;
}



//
// I2C Bus Inquiry
//

// Reports
//

/** Reports bus information for a single active display.
 *
 * Output is written to the current report destination.
 * Content shown is dependant on output level
 *
 * @param   businfo     bus record
 * @param   depth       logical indentation depth
 *
 * @remark
 * This function is used by detect, interrogate commands, C API
 */
void i2c_report_active_bus(I2C_Bus_Info * businfo, int depth) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "businfo=%p", businfo);
   assert(businfo);

#define DO_OUTPUT(_indent, _title_width, _title, _value) \
      rpt_vstring(_indent, "%-*s%s", _title_width, _title, _value);

   int d1 = depth+1;
   DDCA_Output_Level output_level = get_output_level();
   if (output_level >= DDCA_OL_NORMAL)
      rpt_vstring(depth, "I2C bus:  /dev/"I2C"-%d", businfo->busno);
   // will work for amdgpu, maybe others

   assert(businfo->drm_connector_found_by != DRM_CONNECTOR_NOT_CHECKED);
   // if (!(businfo->flags & I2C_BUS_DRM_CONNECTOR_CHECKED))
   //    i2c_check_businfo_connector(businfo);

   int title_width = (output_level >= DDCA_OL_VERBOSE) ? 43 : 25;
   int d = (output_level >= DDCA_OL_VERBOSE) ? d1 : depth;
   if (businfo->drm_connector_name && output_level >= DDCA_OL_NORMAL) {
      DO_OUTPUT(d, title_width, "DRM_connector:",
            (businfo->drm_connector_name) ? businfo->drm_connector_name : "Not found" );
   }

   if (output_level >= DDCA_OL_VERBOSE) {
      if (businfo->drm_connector_name) {
         char title_buf[100];
         int tw = title_width; // 35;  // title_width;
         char * attr_value = NULL;

         char * attr = "dpms";
         attr_value = i2c_get_drm_connector_attribute(businfo, attr);
         g_snprintf(title_buf, 100, "/sys/class/drm/%s/%s", businfo->drm_connector_name, attr);
         DO_OUTPUT(d, tw, title_buf, attr_value);
         free(attr_value);

         attr = "enabled";
         attr_value = i2c_get_drm_connector_attribute(businfo, attr);
         g_snprintf(title_buf, 100, "/sys/class/drm/%s/%s", businfo->drm_connector_name, attr);
         DO_OUTPUT(d, tw, title_buf, attr_value);
         free(attr_value);

         attr = "status";
         attr_value = i2c_get_drm_connector_attribute(businfo, attr);
         g_snprintf(title_buf, 100, "/sys/class/drm/%s/%s", businfo->drm_connector_name, attr);
         DO_OUTPUT(d, tw, title_buf, attr_value);
         free(attr_value);

         attr = "connector_id";
         attr_value = i2c_get_drm_connector_attribute(businfo, attr);
         g_snprintf(title_buf, 100, "/sys/class/drm/%s/%s", businfo->drm_connector_name, attr);
         DO_OUTPUT(d, tw, title_buf, attr_value);
         free(attr_value);
      }
   }

   // 08/2018 Disable.
   // Test for DDC communication is now done more sophisticatedly at the DDC level
   // The simple X37 test can have both false positives (DDC turned off in monitor but
   // X37 responsive), and false negatives (Dell P2715Q)
   // if (output_level >= DDCA_OL_NORMAL)
   // rpt_vstring(depth, "Supports DDC:    %s", sbool(businfo->flags & I2C_BUS_ADDR_0X37));

   if (output_level >= DDCA_OL_VERBOSE) {
      DO_OUTPUT(d1, title_width, "Driver:", (businfo->driver) ? businfo->driver : "Unknown");
// #ifdef DETECT_SLAVE_ADDRS
      DO_OUTPUT(d1, title_width, "I2C address 0x30 (EDID block#)  present:", sbool(businfo->flags & I2C_BUS_ADDR_X30));
// #endif
      DO_OUTPUT(d1, title_width, "EDID exists:",  sbool(businfo->flags & I2C_BUS_HAS_EDID));
      DO_OUTPUT(d1, title_width, "I2C address 0x37 (DDC) responsive:", sbool(businfo->flags & I2C_BUS_ADDR_X37));
      DO_OUTPUT(d1, title_width, "Is LVDS or EDP display:", sbool(businfo->flags & I2C_BUS_LVDS_OR_EDP));
      DO_OUTPUT(d1, title_width, "Is laptop display by EDID:", sbool(businfo->flags & I2C_BUS_APPARENT_LAPTOP));
      DO_OUTPUT(d1, title_width, "Is laptop display:",          sbool(businfo->flags & I2C_BUS_LAPTOP));

      // if ( !(businfo->flags & (I2C_BUS_EDP|I2C_BUS_LVDS)) )
      // rpt_vstring(d1, "I2C address 0x37 (DDC) responsive:  %-5s", sbool(businfo->flags & I2C_BUS_ADDR_0X37));

      char fn[PATH_MAX];     // yes, PATH_MAX is dangerous, but not as used here
      sprintf(fn, "/sys/bus/i2c/devices/i2c-%d/name", businfo->busno);
      char * sysattr_name = file_get_first_line(fn, /* verbose*/ false);
      // rpt_vstring(d1, "%-*s%s", title_width, fn, sysattr_name);
      DO_OUTPUT(d1, title_width, fn, sysattr_name);
      free(sysattr_name);
      sprintf(fn, "/sys/bus/i2c/devices/i2c-%d", businfo->busno);
      char * path = NULL;
      GET_ATTR_REALPATH(&path, fn);
      // rpt_vstring(d1, "PCI device path:                       %s", path);
      DO_OUTPUT(d1, title_width, "PCI device path:", path);
      free(path);
   }

#undef DO_OUTPUT

   if (businfo->edid) {
      if (output_level == DDCA_OL_TERSE) {
         rpt_vstring(depth, "I2C bus:          /dev/"I2C"-%d", businfo->busno);
         if (businfo->drm_connector_found_by != DRM_CONNECTOR_NOT_FOUND)
            rpt_vstring(depth, "DRM connector:    %s", businfo->drm_connector_name);
         rpt_vstring(depth, "drm_connector_id: %d", businfo->drm_connector_id);
         rpt_vstring(depth, "Monitor:          %s:%s:%s",
                            businfo->edid->mfg_id,
                            businfo->edid->model_name,
                            businfo->edid->serial_ascii);
      }
      else
         report_parsed_edid_base(businfo->edid,
                           (output_level >= DDCA_OL_VERBOSE), // was DDCA_OL_VV
                           (output_level >= DDCA_OL_VERBOSE),
                           depth);
   }
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}


static void init_i2c_bus_core_func_name_table() {
   RTTI_ADD_FUNC(i2c_buses_bitset_from_businfo_array);
   RTTI_ADD_FUNC(i2c_nonlaptop_buses_bitset_from_businfo_array);
   RTTI_ADD_FUNC(find_sys_drm_connector_by_busno_or_edid);
   RTTI_ADD_FUNC(check_x37_for_businfo);
   RTTI_ADD_FUNC(get_connector_edid);
   RTTI_ADD_FUNC(i2c_get_device_numbers_using_udev);
   RTTI_ADD_FUNC(get_parsed_edid_for_businfo_using_sysfs);
   RTTI_ADD_FUNC(i2c_async_scan);
   RTTI_ADD_FUNC(i2c_check_bus);
   RTTI_ADD_FUNC(i2c_check_edid_exists_by_dh);
   RTTI_ADD_FUNC(i2c_check_open_bus_alive);
   RTTI_ADD_FUNC(i2c_close_bus);
   RTTI_ADD_FUNC(i2c_close_bus_basic);
   RTTI_ADD_FUNC(i2c_detect_attached_buses);
   RTTI_ADD_FUNC(i2c_detect_buses);
   RTTI_ADD_FUNC(i2c_detect_buses0);
   RTTI_ADD_FUNC(i2c_detect_single_bus);
   RTTI_ADD_FUNC(i2c_detect_x37);
   RTTI_ADD_FUNC(i2c_edid_exists);
   RTTI_ADD_FUNC(i2c_enable_cross_instance_locks);
   RTTI_ADD_FUNC(i2c_get_and_check_bus_info);
   RTTI_ADD_FUNC(i2c_non_async_scan);
   RTTI_ADD_FUNC(i2c_open_bus);
   RTTI_ADD_FUNC(i2c_open_bus_basic);
   RTTI_ADD_FUNC(i2c_report_active_bus);
   RTTI_ADD_FUNC(i2c_threaded_initial_checks_by_businfo);
   RTTI_ADD_FUNC(is_adapter_class_display_controller);
   RTTI_ADD_FUNC(is_laptop_drm_connector_name);
   RTTI_ADD_FUNC(is_laptop_for_businfo);

   RTTI_ADD_FUNC(simple_rw_test);
   RTTI_ADD_FUNC(i2c_all_relevant_i2c_buses_rw);
}


void subinit_i2c_bus_core() {
   // init_sysfs_drm_connector_names();
}


void init_i2c_bus_core() {
   init_i2c_bus_core_func_name_table();
   open_failures_reported = EMPTY_BIT_SET_256;
}
