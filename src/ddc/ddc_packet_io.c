/** \file ddc_packet_io.c
 *
 *  Functions for performing DDC packet IO, using either the I2C bus API
 *  or the ADL API, as appropriate.  Handles I2C bus retry.
 */

// Copyright (C) 2014-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

// N. ddc_open_display() and ddc_close_display() handle case USB, but the
// packet functions are for I2C and ADL only.  Consider splitting.

#include "config.h"

/** \cond */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "util/dbus_util.h"
#include "public/ddcutil_types.h"

#include "util/debug_util.h"
#include "util/edid.h"
#include "util/file_util.h"
#include "util/msg_util.h"
#include "util/report_util.h"
#include "util/string_util.h"
#include "util/sysfs_util.h"
#include "util/timestamp.h"
#include "util/utilrpt.h"
/** \endcond */

#include "base/core.h"
#include "base/ddc_errno.h"
#include "base/ddc_packets.h"
#include "base/displays.h"
#include "base/dsa2.h"
#include "base/execution_stats.h"
#include "base/i2c_bus_base.h"
#include "base/parms.h"
#include "base/rtti.h"
#include "base/sleep.h"
#include "base/status_code_mgt.h"
#include "base/tuned_sleep.h"
#include "base/per_display_data.h"

#include "sysfs/sysfs_base.h"
#include "sysfs/sysfs_dpms.h"

#include "i2c/i2c_bus_core.h"
#include "i2c/i2c_strategy_dispatcher.h"

#include "vcp/vcp_feature_codes.h"

#ifdef ENABLE_USB
#include "usb/usb_displays.h"
#endif

#include "ddc/ddc_displays.h"
#include "ddc/ddc_try_data.h"

#include "ddc/ddc_packet_io.h"


// Trace class for this file
static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_DDCIO;

bool DDC_Read_Bytewise  = DEFAULT_DDC_READ_BYTEWISE;
bool simulate_null_msg_means_unsupported = false;

static GHashTable * open_displays = NULL;
static GMutex open_displays_mutex;

typedef struct {
    DDCA_IO_Path io_path;
    void *detail;
    int usb_bus;
    int usb_device;
    char *hiddev_name;
    bool disconnected;
    Monitor_Model_Key mmk;
} Dref_Snapshot;

static inline Dref_Snapshot
dref_snapshot(Display_Ref *dref)
{
   Dref_Snapshot s = {0};

    dref_lock(dref);

    s.io_path      = dref->io_path;
    s.detail       = dref->detail;
    s.usb_bus      = dref->usb_bus;
    s.usb_device   = dref->usb_device;
    s.hiddev_name  = dref->usb_hiddev_name;
    s.disconnected = dref->disconnected;

    if (dref->mmid)
        s.mmk = *dref->mmid;

    dref_unlock(dref);

    return s;
}


DDCA_Status
ddc_validate_display_handle2(Display_Handle * dh) {
   const bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "dh=%p", dh);
   
   // Validate input parameters
   if (!dh) {
      DBGTRC_RET_DDCRC(debug, TRACE_GROUP, DDCRC_ARG, "dh is NULL");
      return DDCRC_ARG;
   }
   
   if (!dh->dref) {
      DBGTRC_RET_DDCRC(debug, TRACE_GROUP, DDCRC_ARG, "dh->dref is NULL");
      return DDCRC_ARG;
   }
   
   assert(open_displays);  // open_displays should always be initialized

   DDCA_Status result = DDCRC_OK;
   
   g_mutex_lock(&dh->dref->lock);
   if (dh->dref->disconnected) {
      result = DDCRC_DISCONNECTED;
   }
   g_mutex_unlock(&dh->dref->lock);

   if (result == DDCRC_OK) {
      g_mutex_lock(&open_displays_mutex);
      if (!g_hash_table_contains(open_displays, dh)) {
         result = DDCRC_ARG;
      }
      g_mutex_unlock(&open_displays_mutex);
   }

   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, result, "dh=%s", dh_repr_p(dh));
   return result;
}


void ddc_dbgrpt_valid_display_handles(int depth) {
   rpt_vstring(depth, "Valid display handle = open_displays:");
   assert(open_displays);
   g_mutex_lock (&open_displays_mutex);
   GList * display_handles = g_hash_table_get_keys(open_displays);
   if (display_handles) {
      for (GList * cur = display_handles; cur; cur = cur->next) {
         Display_Handle * dh = cur->data;
         rpt_vstring(depth+1, "%p -> %s", dh, dh_repr(dh));
      }
   }
   else {
      rpt_vstring(depth+1, "None");
   }
   g_list_free(display_handles);
   g_mutex_unlock(&open_displays_mutex);
}


// TODO: generalize, move to more appropriate location
static bool is_drm_conformant_driver(const char * driver_name) {
   return streq(driver_name, "amdgpu") || streq(driver_name, "i915");
}

static const char * ddc_transport_tag(Display_Handle * dh) {
   if (!dh || !dh->dref) {
      return "unknown";
   }

   Display_Ref *dref = dh->dref;
   DDCA_IO_Mode io_mode;
   int busno = -1;
   uint32_t bus_flags = 0;
   char *connector_name = NULL;

   dref_lock(dref);
   io_mode = dref->io_path.io_mode;
   if (io_mode == DDCA_IO_I2C) {
      busno = dref->io_path.path.i2c_busno;
      I2C_Bus_Info *businfo = (I2C_Bus_Info *) dref->detail;
      if (businfo && memcmp(businfo->marker, I2C_BUS_INFO_MARKER, 4) == 0) {
         bus_flags = businfo->flags;
         if (businfo->drm_connector_name) {
            connector_name = g_strdup(businfo->drm_connector_name);
         }
      }
   }
   dref_unlock(dref);

   if (io_mode == DDCA_IO_USB) {
      return "usb";
   }

   if (io_mode != DDCA_IO_I2C) {
      g_free(connector_name);
      return "unknown";
   }

   bool is_dp_mst = false;
   bool is_dp_aux = false;

   if (bus_flags & I2C_BUS_MST) {
      is_dp_mst = true;
   }

   if (!is_dp_mst && connector_name) {
      if (strstr(connector_name, "DPMST")) {
         is_dp_mst = true;
      }
      else if (ascii_strcasestr(connector_name, "aux")) {
         is_dp_aux = true;
      }
   }

   if (bus_flags & I2C_BUS_DPAUX) {
      is_dp_aux = true;
   }

   if (!is_dp_mst) {
      char fn[64];
      g_snprintf(fn, sizeof(fn), "/sys/bus/i2c/devices/i2c-%d/name", busno);
      char * name = file_get_first_line(fn, false);
      if (name) {
         if (strstr(name, "DPMST")) {
            is_dp_mst = true;
         }
         else if (ascii_strcasestr(name, "aux")) {
            is_dp_aux = true;
         }
         free(name);
      }
   }

   g_free(connector_name);

   if (is_dp_mst) {
      return "dp-mst";
   }
   if (is_dp_aux) {
      return "dp-aux";
   }
   return "i2c";
}

static bool
is_verbose_output_enabled(void)
{
   return get_output_level() >= DDCA_OL_VERBOSE;
}

static void
log_verbose_event(bool enabled, const char *format, ...)
{
   if (!enabled)
      return;

   va_list args;
   va_start(args, format);
   char *message = g_strdup_vprintf(format, args);
   va_end(args);

   bool saved_suspended = msg_decoration_suspended;
   msg_decoration_suspended = true;
   rpt_vstring(0, "%s", message);
   msg_decoration_suspended = saved_suspended;

   g_free(message);
}

//
// Open/Close Display
//

__thread GPtrArray * open_displays_for_thread;

bool add_open_display_for_current_thread(Display_Handle * dh) {
   const bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "open_displays_for_thread=%p, dh=%s",
         open_displays_for_thread, dh_repr_p(dh));

   bool found = false;
   if (!open_displays_for_thread)
      open_displays_for_thread = g_ptr_array_new();
   else
      found = g_ptr_array_find(open_displays_for_thread, dh, NULL);
   if (!found) {
      g_ptr_array_add(open_displays_for_thread, dh);
   }

   DBGTRC_RET_BOOL(debug, TRACE_GROUP, !found, "dh=%s", dh_repr_p(dh));
   return !found;
}


bool remove_open_display_for_current_thread(Display_Handle * dh) {
   const bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "dh=%s", dh_repr_p(dh));

   bool found = false;
   if (open_displays_for_thread) {
      found = g_ptr_array_remove(open_displays_for_thread, dh);
      if (open_displays_for_thread->len == 0) {
         g_ptr_array_free(open_displays_for_thread, true);
         open_displays_for_thread = NULL;
      }
   }

   DBGTRC_RET_BOOL(debug, TRACE_GROUP, found, "dh=%s", dh_repr_p(dh));
   return found;
}


// ----------------------------------------------------------------------
// Helper: Poll DRM connector status post-resume
// ----------------------------------------------------------------------
static Error_Info *
wait_for_drm_connector(Display_Ref *dref, bool debug)
{
   char *driver_name = NULL;
   char *drm_connector = NULL;

   dref_lock(dref);
   if (dref->io_path.io_mode == DDCA_IO_I2C) {
      I2C_Bus_Info *businfo = dref->detail;
      if (businfo && businfo->driver) {
         driver_name = g_strdup(businfo->driver);
      }
   }
   if (dref->drm_connector) {
      drm_connector = g_strdup(dref->drm_connector);
   }
   dref_unlock(dref);

   if (!driver_name || !is_drm_conformant_driver(driver_name) ||
       !drm_connector || strlen(drm_connector) == 0) {
      g_free(driver_name);
      g_free(drm_connector);
      return NULL; // Not applicable, proceed
   }

   possibly_write_detect_to_status_by_dref(dref);
   const uint64_t elapsed_ns = ldbus_elapsed_since_resume_from_sleep_ns();
   const uint64_t elapsed_ms = (elapsed_ns == UINT64_MAX) ? UINT64_MAX : NANOS2MILLIS(elapsed_ns);
   const int max_tries = (elapsed_ms < post_resume_delay_millisec) ? 10 : 2;

   for (int tryct = 0; tryct < max_tries; tryct++) {
      char *status = NULL;
       RPT_ATTR_TEXT(-1, &status, "/sys/class/drm", drm_connector, "status");
      const bool disconnected = (status && streq(status, "disconnected"));
      free(status);

       if (!disconnected) {
          g_free(driver_name);
          g_free(drm_connector);
         return NULL; // Success, monitor is awake
       }

      if (tryct < max_tries - 1) {
         char *patience_msg = g_strdup_printf("DRM connector %s status disconnected (%s), try %d of %d",
                                               drm_connector,
                                              (elapsed_ms < post_resume_delay_millisec) ? "system recently resumed" : "standard check",
                                              tryct + 1, max_tries);
         SLEEP_MILLIS_WITH_SYSLOG(1000, "%s", patience_msg);
         g_free(patience_msg);
      } else {
         DBGTRC_NOPREFIX(debug, TRACE_GROUP, "%s still disconnected", dref_reprx_t(dref));
         SYSLOG2(DDCA_SYSLOG_WARNING, "%s still disconnected", dref_reprx_t(dref));
          g_free(driver_name);
          g_free(drm_connector);
         return ERRINFO_NEW(DDCRC_DISCONNECTED, "Display disconnected");
      }
   }

    g_free(driver_name);
    g_free(drm_connector);
   return NULL;
}

// ----------------------------------------------------------------------
// Helper: I2C initialization & bus validation
// ----------------------------------------------------------------------
static Error_Info *
open_i2c_display(Display_Ref *dref, int busno, void *dref_detail, Call_Options callopts, int *out_fd, bool debug)
{
   I2C_Bus_Info * businfo = (I2C_Bus_Info *)dref_detail;
   TRACED_ASSERT(businfo);

   // Mitigation validation track for historical memory bugs (Issue #556)
   if (memcmp(businfo, I2C_BUS_INFO_MARKER, 4) != 0) {
      dbgrpt_current_traced_function_stack(true, false, 0);
      dbgrpt_published_dref_hash("In ddc_open_display marker mismatch", 0);

      char * msg = g_strdup_printf("dref=%s, businfo->marker = |%.4s| = %s",
                dref_reprx_t(dref), (char*)businfo, hexstring_t((unsigned char*) businfo->marker, 4));
      MSG_W_SYSLOG(DDCA_SYSLOG_ERROR, "%s", msg);
      current_traced_function_stack_to_syslog(LOG_ERR, /*reverse=*/true);
      published_dref_hash_to_syslog(LOG_ERR, "In ddc_open_display() (3)");

      Error_Info *err = ERRINFO_NEW(DDCRC_INTERNAL_ERROR, "%s", msg);
      g_free(msg);
      return err;
   }

   if (!businfo->edid) {
      char * msg = g_strdup_printf("No EDID for device on bus /dev/" I2C "-%d", busno);
      MSG_W_SYSLOG(DDCA_SYSLOG_ERROR, "%s", msg);
      Error_Info *err = ERRINFO_NEW(DDCRC_EDID, "%s", msg);
      g_free(msg);
      return err;
   }

   DBGMSF(debug, "Calling i2c_open_bus() ...");
   Error_Info * err2 = i2c_open_bus(busno, callopts, out_fd);
   TRACED_ASSERT_IFF(err2, *out_fd == -1);
   if (err2) {
      return errinfo_new_with_cause(err2->status_code, err2, __func__,
                                    "Opening /dev/i2c-%d", busno);
   }

   return NULL;
}

// ----------------------------------------------------------------------
// Helper: USB initialization
// ----------------------------------------------------------------------
static Error_Info *
open_usb_display(Display_Ref *dref, char *hiddev_name, Call_Options callopts, int *out_fd, bool debug)
{
#ifdef ENABLE_USB
   DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Opening USB device: %s", hiddev_name);
   TRACED_ASSERT(dref && hiddev_name);
   
   *out_fd = usb_open_hiddev_device(hiddev_name, callopts);
   if (*out_fd < 0) {
      return ERRINFO_NEW(*out_fd, "Error opening %s", hiddev_name);
   }
   return NULL;
#else
   PROGRAM_LOGIC_ERROR("ddcutil not built with USB support");
   return ERRINFO_NEW(DDCRC_INTERNAL_ERROR, "USB not supported");
#endif
}

// ----------------------------------------------------------------------
// Helper: Cache population and handle registration
// ----------------------------------------------------------------------
static void
finalize_display_registration(Display_Handle *dh, Display_Ref *dref, DDCA_IO_Path io_path, void *dref_detail, bool debug)
{
   (void) debug;
   Parsed_Edid *edid_source = NULL;
   if (io_path.io_mode == DDCA_IO_I2C) {
      edid_source = ((I2C_Bus_Info *)dref_detail)->edid;
   }
#ifdef ENABLE_USB
   else if (io_path.io_mode == DDCA_IO_USB) {
      edid_source = usb_get_parsed_edid_by_dh(dh);
   }
#endif

   dref_lock(dref);
   if (!dref->pedid) {
      dref->pedid = copy_parsed_edid(edid_source);
   }
   
   if (!dref->pdd)
      dref->pdd = pdd_get_per_display_data(io_path, true);

   dref->flags |= DREF_OPEN;
   dref_unlock(dref);
   
   g_mutex_lock(&open_displays_mutex);
   g_hash_table_add(open_displays, dh);
   g_mutex_unlock(&open_displays_mutex);
   
   add_open_display_for_current_thread(dh);
}

/** Opens a DDC display.
 *
 *  \param  dref            display reference
 *  \param  callopts        call option flags
 *  \param  dh_loc          address at which to return display handle
 *  \return Error_Info      if error, with status
 *                            status code from  #i2c_open_bus(), #usb_open_hiddev_device()
 *                          DDCRC_LOCKED    display open in another thread
 *                          DDCRC_ALREADY_OPEN display already open in current thread
 *                          DDCRC_DISCONNECTED display has been disconnected
 *
 *  **Call_Option** flags recognized:
 *  - CALLOPT_WAIT
 */
Error_Info *
ddc_open_display(Display_Ref *dref,
                 Call_Options callopts,
                 Display_Handle **dh_loc)
{
    const bool debug = false;

    DBGTRC_STARTING(debug, TRACE_GROUP,
        "dref=%s", dref_reprx_t(dref));

    Error_Info *err = NULL;
    Display_Handle *dh = NULL;
    int fd = -1;

    /*
     * ONLY CHANGE: snapshot once
     */
    Dref_Snapshot s = dref_snapshot(dref);

    if (s.disconnected) {
        return ERRINFO_NEW(DDCRC_DISCONNECTED, "disconnected");
    }

    err = wait_for_drm_connector(dref, debug);
    if (err)
        return err;

    switch (s.io_path.io_mode) {

    case DDCA_IO_I2C:
        DBGTRC_NOPREFIX(debug, TRACE_GROUP,
            "Opening I2C %d",
            s.io_path.path.i2c_busno);

         err = open_i2c_display(dref,
                                s.io_path.path.i2c_busno,
                               s.detail,
                               callopts,
                               &fd,
                               debug);
        break;

    case DDCA_IO_USB:
        DBGTRC_NOPREFIX(debug, TRACE_GROUP,
            "Opening USB %s",
            s.hiddev_name ? s.hiddev_name : "(unknown)");

         err = open_usb_display(dref, s.hiddev_name, callopts, &fd, debug);
        break;

    default:
        err = ERRINFO_NEW(DDCRC_INTERNAL_ERROR,
                          "unknown io mode");
        break;
    }

    if (!err) {
        dh = create_base_display_handle(fd, dref);
         finalize_display_registration(dh, dref, s.io_path, s.detail, debug);
    }

    *dh_loc = dh;

    DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, err,
        "dh=%p", dh);

    return err;
}


/** Closes a DDC display.
 *
 *  @param  dh  display handle
 *  @return NULL if no error, #Error_Info struct if error
 *
 *  @remark
 *  Logs underlying status code if error.
 */
Error_Info *
ddc_close_display(Display_Handle *dh)
{
    const bool debug = false;

    if (!dh)
        return ERRINFO_NEW(DDCRC_ARG, "Display handle is NULL");

    if (!dh->dref)
        return ERRINFO_NEW(DDCRC_ARG, "Display handle has no dref");

    DBGTRC_STARTING(debug, TRACE_GROUP,
        "dh=%s, dref=%s, fd=%d",
        dh_repr_p(dh),
        dref_repr_t(dh->dref),
        dh->fd);

    Display_Ref *dref = dh->dref;
    Error_Info *err = NULL;
    Status_Errno rc = 0;

    /*
     * =========================================================
     * PHASE 1: CLOSE DEVICE (NO dref access here)
     * =========================================================
     */

    if (dh->fd == -1) {
        err = ERRINFO_NEW(DDCRC_INVALID_OPERATION,
                          "invalid display handle");
        goto cleanup;
    }

     DDCA_IO_Path io_path;
     char *usb_hiddev_name = NULL;

     dref_lock(dref);
     io_path = dref->io_path;
     if (io_path.io_mode == DDCA_IO_USB && dref->usb_hiddev_name) {
        usb_hiddev_name = g_strdup(dref->usb_hiddev_name);
     }
     dref_unlock(dref);

     switch (io_path.io_mode) {

    case DDCA_IO_I2C:
         rc = i2c_close_bus(io_path.path.i2c_busno,
                           dh->fd,
                           CALLOPT_NONE);
        break;

    case DDCA_IO_USB:
#ifdef ENABLE_USB
        rc = usb_close_device(dh->fd,
                               usb_hiddev_name,
                              CALLOPT_NONE);
#else
        rc = DDCRC_INVALID_OPERATION;
#endif
        break;

    default:
        rc = DDCRC_INVALID_OPERATION;
        break;
    }

    g_free(usb_hiddev_name);

    if (rc != 0) {
        err = ERRINFO_NEW(rc, "device close failed");
    }

    dh->fd = -1;

    /*
     * =========================================================
     * PHASE 2: UPDATE DREF STATE (LOCKED)
     * =========================================================
     */

    dref_lock(dref);

    dref->flags &= ~DREF_OPEN;

    dref_unlock(dref);

    /*
     * =========================================================
     * PHASE 3: REGISTRY UPDATE (SEPARATE LOCK DOMAIN)
     * =========================================================
     */

    g_mutex_lock(&open_displays_mutex);
    g_hash_table_remove(open_displays, dh);
    g_mutex_unlock(&open_displays_mutex);

    remove_open_display_for_current_thread(dh);

    /*
     * =========================================================
     * PHASE 4: FREE HANDLE
     * =========================================================
     */

cleanup:
    free_display_handle(dh);

    DBGTRC_RET_ERRINFO(debug, TRACE_GROUP,
        err,
        "dref=%s",
        dref_repr_t(dref));

    return err;
}


// Handles common case where the return value of ddc_close_display is ignored
void ddc_close_display_wo_return(Display_Handle * dh) {
   Error_Info * err = ddc_close_display(dh);
   if (err) {
      MSG_W_SYSLOG(DDCA_SYSLOG_ERROR, "%s: %s", err->detail, psc_desc(err->status_code));
      ERRINFO_FREE_WITH_REPORT(err, true);
   }
}


/** Closes all open displays, ignoring any errors */
void ddc_close_all_displays() {
   const bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");
   assert(open_displays);

   g_mutex_lock(&open_displays_mutex);
   const int open_display_count = g_hash_table_size(open_displays);
   GList * display_handles = g_hash_table_get_keys(open_displays);
   g_mutex_unlock(&open_displays_mutex);

   DBGTRC_NOPREFIX(debug, TRACE_GROUP,
                   "Closing %d open displays",
                   open_display_count);

   for (GList * cur = display_handles; cur; cur = cur->next) {
      Display_Handle * dh = cur->data;
      ddc_close_display_wo_return(dh);
   }
   g_list_free(display_handles);

   g_mutex_lock(&open_displays_mutex);
   const bool all_closed = (g_hash_table_size(open_displays) == 0);
   g_mutex_unlock(&open_displays_mutex);
   TRACED_ASSERT(all_closed);

   DBGTRC_DONE(debug, TRACE_GROUP, "");
}


void ddc_close_all_displays_for_current_thread(bool error_if_open) {
   const bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");

   int closed_ct = 0;
   if (open_displays_for_thread) {
      while (open_displays_for_thread && open_displays_for_thread->len > 0) {
         Display_Handle * dh = g_ptr_array_index(open_displays_for_thread, 0);
         if (error_if_open) {
        	 SYSLOG2(DDCA_SYSLOG_ERROR,"Closing %s that should not be open", dh_repr_p(dh) );
         }
         closed_ct++;
         ddc_close_display_wo_return(dh);
      }
   }

   DBGTRC_DONE(debug, TRACE_GROUP, "Closed %d open display handles", closed_ct);
}

typedef
DDCA_Status (*Write_Read_Raw_Function)(
         Display_Handle * dh,
         DDC_Packet *     request_packet_ptr,
         int              max_read_bytes,
         Byte *           readbuf,
         int *            pbytes_received
        );


//
// Write and read operations that take DDC_Packets
//

/* Writes a DDC request packet to an open I2C bus
 * and returns the raw response.
 *
 * Arguments:
 *   dh               display handle for open I2C bus
 *   request_packet_ptr   DDC packet to write
 *   max_read_bytes   maximum number of bytes to read
 *   readbuf          where to return response
 *   pbytes_received  where to write count of bytes received
 *                    (always equal to max_read_bytes
 *
 * Returns:
 *   0 if success
 *   -errno if error in write
 *   DDCRC_READ_ALL_ZERO
 */
// not static so that function can appear in backtrace
DDCA_Status ddc_i2c_write_read_raw(
         Display_Handle * dh,
         DDC_Packet *     request_packet_ptr,
         bool             read_bytewise,
         int              max_read_bytes,
         Byte *           readbuf,
         int *            pbytes_received
        )
{
   const bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "dh=%s, read_bytewise=%s, max_read_bytes=%d, readbuf=%p",
                              dh_repr(dh), SBOOL(read_bytewise), max_read_bytes, readbuf );

   if (IS_DBGTRC(debug, TRACE_GROUP)) {
      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "request_packet_ptr->raw_bytes: %s",
                                 hexstring3_t(request_packet_ptr->raw_bytes->bytes,
                                              request_packet_ptr->raw_bytes->len,
                                              " ", 1, false) );
   }
   TRACED_ASSERT(dh);
   TRACED_ASSERT(dh->dref);
   TRACED_ASSERT(dh && dh->dref && dh->dref->io_path.io_mode == DDCA_IO_I2C);
   // This function should not be called for USB


#ifndef NDEBUG
   Byte slave_addr = request_packet_ptr->raw_bytes->bytes[0];      // 0x6e
   TRACED_ASSERT(slave_addr >> 1 == 0x37);
#endif

   CHECK_DEFERRED_SLEEP(dh);
   Status_Errno_DDC rc =
         invoke_i2c_writer(
                           dh->fd,
                           0x37,
                           get_packet_len(request_packet_ptr)-1,
                           get_packet_start(request_packet_ptr)+1 );
   DBGMSF(debug, "invoke_i2c_writer() returned %d", rc);
   if (rc == 0) {
      TUNED_SLEEP_WITH_TRACE(dh, SE_WRITE_TO_READ, "Called from ddc_i2c_write_read_raw");

      CHECK_DEFERRED_SLEEP(dh);
      rc = invoke_i2c_reader(dh->fd, 0x37, read_bytewise, max_read_bytes, readbuf);

      if (rc == 0) {
         TUNED_SLEEP_WITH_TRACE(dh, SE_POST_READ, "Called from ddc_i2c_write_read_raw");
         if (IS_DBGTRC(debug, TRACE_GROUP)) {
            DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Response bytes: %s",
                                   hexstring3_t(readbuf, max_read_bytes, " ", 1, false) );
         }
         if (pbytes_received) {
            *pbytes_received = max_read_bytes;
         }
      }

      if (rc == 0 && all_bytes_zero(readbuf, max_read_bytes)) {
         DDCMSG(debug, "All zero response detected in %s", __func__);
         rc = DDCRC_READ_ALL_ZERO;
      }
   }
   if (rc < 0) {
      COUNT_STATUS_CODE(rc);
   }

   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, rc, "");
   return rc;
}


/**
 * Result of evaluating retry policy for a DDC error.
 *
 * This structure separates retry-policy decisions from retry-state
 * accounting maintained by ddc_write_read_with_retry().
 */
typedef struct {
   bool retryable;                ///< operation should be retried
   bool counts_as_null_response;  ///< contributes to null-response tracking
   bool counts_as_all_zero;       ///< contributes to all-zero tracking
   bool fatal_io_error;           ///< indicates probable transport failure
} Retry_Evaluation;


/**
 * Retry state accumulated across retry attempts.
 */
typedef struct {
   int         null_response_ct;      ///< DDCRC_NULL_RESPONSE count
   int         all_zero_response_ct;  ///< DDCRC_READ_ALL_ZERO count
   int         actual_tries;          ///< number of attempts performed
   DDCA_Status last_status;           ///< status from last attempt
   bool        retryable;             ///< final retryability state
} Retry_state;


/**
 * Evaluates retry policy for a DDC error.
 *
 * Responsibilities:
 *   - classify retryability
 *   - identify retry accounting categories
 *   - identify fatal transport errors
 *
 * Does not:
 *   - mutate retry state
 *   - perform logging side effects outside diagnostics
 *   - modify retry counters
 *
 * \param psc                     status code to evaluate
 * \param dh                      display handle
 * \param expected_response_type  expected DDC response type
 * \param expected_subtype        expected subtype
 * \param flags                   write/read flags
 * \param debug                   debug tracing enabled
 *
 * \return populated Retry_Evaluation structure
 */
static Retry_Evaluation
evaluate_ddc_error(
      DDCA_Status          psc,
      Display_Handle *     dh,
      Byte                 expected_response_type,
      Byte                 expected_subtype,
      DDC_Write_Read_Flags flags,
      bool                 debug)
{
   Retry_Evaluation result = {
      .retryable               = true,
      .counts_as_null_response = false,
      .counts_as_all_zero      = false,
      .fatal_io_error          = false
   };

   bool all_zero_response_ok =
         flags & Write_Read_Flag_All_Zero_Response_Ok;
     Dref_Flags dref_flags = 0;

     if (dh && dh->dref) {
        dref_lock(dh->dref);
        dref_flags = dh->dref->flags;
        dref_unlock(dh->dref);
     }

   DBGMSF(debug,
         "Evaluating DDC error: %s",
         psc_desc(psc));

   COUNT_RETRYABLE_STATUS_CODE(psc);

   switch (psc) {

   case DDCRC_NULL_RESPONSE:
      {
         assert(!(dh->testing_unsupported_feature_active &&
             (dref_flags &
                  DREF_DDC_USES_NULL_RESPONSE_FOR_UNSUPPORTED)));

         bool may_mean_unsupported =
               !dh->testing_unsupported_feature_active &&
               (
                  (
                     expected_response_type ==
                        DDC_PACKET_TYPE_QUERY_VCP_RESPONSE
                     &&
                      (dref_flags &
                        DREF_DDC_USES_NULL_RESPONSE_FOR_UNSUPPORTED)
                  )
                  ||
                  expected_response_type ==
                     DDC_PACKET_TYPE_TABLE_READ_RESPONSE
               );

         result.counts_as_null_response =
               may_mean_unsupported;

         result.retryable = true;

         DBGTRC_NOPREFIX(debug, TRACE_GROUP,
               "DDCRC_NULL_RESPONSE: "
               "may_mean_unsupported=%s, "
               "retryable=%s",
               sbool(may_mean_unsupported),
               sbool(result.retryable));
      }
      break;

   case DDCRC_READ_ALL_ZERO:

      result.counts_as_all_zero = true;
      result.retryable          = !all_zero_response_ok;

      DBGTRC_NOPREFIX(debug, TRACE_GROUP,
            "DDCRC_READ_ALL_ZERO: "
            "all_zero_response_ok=%s, "
            "retryable=%s",
            sbool(all_zero_response_ok),
            sbool(result.retryable));
      break;

   case -EIO:
   case -EREMOTEIO:
   result.retryable      = true;
   result.fatal_io_error = true;
   DBGTRC_NOPREFIX(debug, TRACE_GROUP,
         "Transport error, retrying: %s",
         psc_name_code(psc));
   break;

   case -EBADF:
   case -ENXIO:
      result.retryable    = false;
      result.fatal_io_error = true;

      DBGTRC_NOPREFIX(debug, TRACE_GROUP,
            "Fatal transport error: %s",
            psc_name_code(psc));
      break;

   case -EBUSY:
      result.retryable = true;
      result.fatal_io_error = false;
      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Bus busy, retrying: %s", psc_name_code(psc));
      break;

   default:

      result.retryable = true;

      DBGTRC_NOPREFIX(debug, TRACE_GROUP,
            "Default retry policy: retryable=%s "
            "for status=%s",
            sbool(result.retryable),
            psc_name_code(psc));
      break;
   }

   return result;
}

typedef Error_Info * (*Retryable_Operation)(void *);

typedef struct {
   Display_Handle * dh;
   DDC_Packet *     request_packet_ptr;
   int              max_read_bytes;
   Byte             expected_response_type;
   Byte             expected_subtype;
   DDC_Write_Read_Flags flags;
   DDC_Packet **    response_packet_ptr_loc;
   bool             read_bytewise;
} Retry_Callback_context;

static Error_Info *
execute_with_retry(
      Display_Handle *        dh,
      Retryable_Operation     operation,
      Retry_Callback_context *ctx,
      int                     max_tries,
      Retry_state *           retry_state,
      Error_Info **           try_errors,
      bool                    debug);

typedef struct {
   Retry_state state;
   Error_Info * master_error;
   Error_Info * try_errors[MAX_MAX_TRIES];
} Retry_Execution_Result;

static int
clamp_max_tries(int max_tries)
{
   TRACED_ASSERT(max_tries >= 1);

   if (max_tries > MAX_MAX_TRIES) {
      max_tries = MAX_MAX_TRIES;
   }

   return max_tries;
}

static Retry_Execution_Result
run_retry_operation(
      Display_Handle *        dh,
      Retryable_Operation     operation,
      Retry_Callback_context *ctx,
      int                     max_tries,
      bool                    debug)
{
   Retry_Execution_Result result = {0};

   result.state.last_status = DDCRC_OTHER;
   result.state.retryable = true;
   result.master_error =
      execute_with_retry(
            dh,
            operation,
            ctx,
            max_tries,
            &result.state,
            result.try_errors,
            debug);

   return result;
}

static int
collect_retry_errors(
      Error_Info ** try_errors,
      int           try_count,
      Error_Info ** errors_found)
{
   int errct = 0;

   for (int ndx = 0; ndx < try_count; ndx++) {
      if (try_errors[ndx]) {
         errors_found[errct++] = try_errors[ndx];
      }
   }

   return errct;
}

static void
free_completed_retry_errors(
      Error_Info ** try_errors,
      int           completed_tries,
      bool          debug)
{
   for (int ndx = 0; ndx < completed_tries; ndx++) {
      BASE_ERRINFO_FREE_WITH_REPORT(
            try_errors[ndx],
            IS_DBGTRC(debug, TRACE_GROUP));
   }
}

static Error_Info *
execute_with_retry(
      Display_Handle * dh,
      Retryable_Operation operation,
      Retry_Callback_context * ctx,
      int max_tries,
      Retry_state * retry_state,
      Error_Info ** try_errors,
      bool debug)
{
   Error_Info * master_error = NULL;
   const int ddcrc_null_response_max = 3;
   const bool log_events = debug || is_verbose_output_enabled();
   const bool is_write_read = (ctx->response_packet_ptr_loc != NULL);
   const char * op_name = is_write_read ? "write-read" : "write-only";
   Per_Display_Data *pdd = NULL;

   dref_lock(dh->dref);
   pdd = dh->dref->pdd;
   dref_unlock(dh->dref);

   for (int tryctr = 1;
        tryctr <= max_tries;
        tryctr++)
   {
      retry_state->actual_tries = tryctr;

      DBGTRC_NOPREFIX(debug, TRACE_GROUP,
            "Starting retry attempt %d/%d, "
            "last_status=%s, "
            "retryable=%s, "
            "sleep_multiplier=%5.2f",
            tryctr,
            max_tries,
            psc_name_code(retry_state->last_status),
            sbool(retry_state->retryable),
             pdd_get_adjusted_sleep_multiplier(pdd));

         log_verbose_event(
            log_events,
            "DDC %s attempt %d/%d starting (feature=0x%02x)",
            op_name,
            tryctr,
            max_tries,
            ctx->expected_subtype);

      Error_Info * cur_excp = operation(ctx);
      DDCA_Status psc =
            cur_excp
               ? cur_excp->status_code
               : DDCRC_OK;

      retry_state->last_status = psc;
      try_errors[tryctr - 1] = cur_excp;

      if (psc == DDCRC_OK) {
         log_verbose_event(
            log_events,
            "DDC %s attempt %d/%d succeeded",
            op_name,
            tryctr,
            max_tries);
         break;
      }

      log_verbose_event(
         log_events,
         "DDC %s attempt %d/%d failed: %s",
         op_name,
         tryctr,
         max_tries,
         psc_name_code(psc));

      Retry_Evaluation eval =
            evaluate_ddc_error(
                  psc,
                  dh,
                  ctx->expected_response_type,
                  ctx->expected_subtype,
                  ctx->flags,
                  debug);

      if (eval.counts_as_null_response) {
         retry_state->null_response_ct++;

         if (retry_state->null_response_ct >
               ddcrc_null_response_max)
         {
            retry_state->retryable = false;

            MSG_W_SYSLOG(
                  DDCA_SYSLOG_WARNING,
                  "Feature 0x%02x, "
                  "maximum DDCRC_NULL_RESPONSE "
                  "retries exceeded (%d)",
                  ctx->expected_subtype,
                  ddcrc_null_response_max);
         }
      }

      if (eval.counts_as_all_zero) {
         retry_state->all_zero_response_ct++;
      }

      retry_state->retryable = eval.retryable;

      if ((psc == -EIO || psc == -ENXIO || psc == -EREMOTEIO) &&
          execution_mode == MODE_LIBDDCUTIL)
      {
         Error_Info * err = i2c_check_open_bus_alive(dh);
         if (err) {
            if (err->status_code == DDCRC_DISCONNECTED)
            {
                dref_lock(dh->dref);
                dh->dref->disconnected = true;
                dref_unlock(dh->dref);
            }
            master_error = err;
            goto finalize;
         }
      }

      if (!retry_state->retryable) {
         log_verbose_event(
               log_events,
               "DDC %s stopping retries at attempt %d: non-retryable status %s",
               op_name,
               tryctr,
               psc_name_code(psc));
         break;
      }

      int remaining_tries = max_tries - tryctr;
      if (remaining_tries > 0) {
         int adjusted_remaining = remaining_tries;

         if (psc == DDCRC_NULL_RESPONSE) {
            adjusted_remaining =
                  ddcrc_null_response_max -
                  retry_state->null_response_ct;

            if (adjusted_remaining < 0) {
               adjusted_remaining = 0;
            }
         }

         pdd_note_retryable_failure_by_dh(
               dh,
               psc,
               adjusted_remaining);

         if (eval.fatal_io_error || psc == -EBUSY) {
            log_verbose_event(
               log_events,
               "DDC %s recovery delay before retry (status=%s)",
               op_name,
               psc_name_code(psc));
            TUNED_SLEEP_WITH_TRACE(
                  dh,
                  SE_POST_WRITE,
                  "Retry recovery delay");
         }
      }
   }

finalize:
   return master_error;
}

static Error_Info *
write_read_retry_operation(void * arg)
{
   Retry_Callback_context * ctx = arg;
   return ddc_write_read(
         ctx->dh,
         ctx->request_packet_ptr,
         ctx->read_bytewise,
         ctx->max_read_bytes,
         ctx->expected_response_type,
         ctx->expected_subtype,
         ctx->response_packet_ptr_loc);
}

static Error_Info *
write_only_retry_operation(void * arg)
{
   Retry_Callback_context * ctx = arg;
   return ddc_write_only(
         ctx->dh,
         ctx->request_packet_ptr);
}

/**
 * Performs a single DDC write/read transaction without retry logic.
 *
 * Responsibilities:
 *   - transmit DDC request packet
 *   - receive raw response bytes
 *   - create typed response packet
 *   - interpret parsed response
 *
 * Does not:
 *   - perform retries
 *   - apply retry policy
 *   - update retry statistics
 *
 * Ownership:
 *   On success, caller owns *response_packet_ptr_loc and must
 *   release it using free_ddc_packet().
 *
 * \param dh                      display handle
 * \param request_packet_ptr      request packet to transmit
 * \param read_bytewise           use bytewise I2C reads
 * \param max_read_bytes          maximum response size
 * \param expected_response_type  expected DDC response type
 * \param expected_subtype        expected response subtype
 * \param response_packet_ptr_loc where to store parsed response packet
 *
 * \return NULL on success, Error_Info* on failure
 */
Error_Info *
ddc_write_read(
      Display_Handle * dh,
      DDC_Packet *     request_packet_ptr,
      bool             read_bytewise,
      int              max_read_bytes,
      Byte             expected_response_type,
      Byte             expected_subtype,
      DDC_Packet **    response_packet_ptr_loc
     )
{
   const bool debug = false;

   if (!dh || !dh->dref || !request_packet_ptr || !response_packet_ptr_loc) {
      return ERRINFO_NEW(DDCRC_ARG, "Invalid arguments to ddc_write_read");
   }

   DBGTRC_STARTING(debug, TRACE_GROUP,
         "dh=%s, "
         "read_bytewise=%s, "
         "max_read_bytes=%d, "
         "expected_response_type=0x%02x, "
         "expected_subtype=0x%02x",
         dh_repr(dh),
         SBOOL(read_bytewise),
         max_read_bytes,
         expected_response_type,
         expected_subtype);

   DBGTRC_NOPREFIX(debug, TRACE_GROUP,
         "Adding 1 to max_read_bytes "
         "to allow for double-0x6e quirk");

   max_read_bytes++;

   Byte * readbuf = calloc(1, max_read_bytes);
   if (!readbuf) {
      return ERRINFO_NEW(DDCRC_OTHER,
                        "Unable to allocate response buffer for ddc_write_read");
   }

   int bytes_received = max_read_bytes;

   *response_packet_ptr_loc = NULL;

   char * feature_name = get_feature_name_by_id_only(expected_subtype);
   char *connector_name_alloc = NULL;
   if (dh->dref) {
      dref_lock(dh->dref);
      if (dh->dref->drm_connector && dh->dref->drm_connector[0]) {
         connector_name_alloc = g_strdup(dh->dref->drm_connector);
      }
      dref_unlock(dh->dref);
   }
   const char * connector_name =
         connector_name_alloc ? connector_name_alloc : "unknown";
   const char * transport_name = ddc_transport_tag(dh);
   uint64_t tx_time_nanos = cur_monotonic_nanosec();
   DDCMSG(debug, "TX %s (%s,%s): type=0x%02x, feature=0x%02x (%s), len=%d, bytes=%s",
                 filename_for_fd_t(dh->fd),
                 connector_name,
                 transport_name,
                 request_packet_ptr->type,
                 expected_subtype,
                 feature_name ? feature_name : "Unknown",
                 request_packet_ptr->raw_bytes->len,
                 hexstring_t(request_packet_ptr->raw_bytes->bytes,
                             request_packet_ptr->raw_bytes->len));

   DDCA_Status psc =
      ddc_i2c_write_read_raw(
            dh,
            request_packet_ptr,
            read_bytewise,
            max_read_bytes,
            readbuf,
            &bytes_received);

   if (psc < 0) {

      DBGTRC_NOPREFIX(debug, TRACE_GROUP,
            "ddc_i2c_write_read_raw() failed: %s",
            psc_desc(psc));

      free(readbuf);

      Error_Info * excp =
            ERRINFO_NEW(psc, NULL);

      DBGTRC_RET_ERRINFO_STRUCT(
            debug,
            TRACE_GROUP,
            excp,
            response_packet_ptr_loc,
            dbgrpt_packet);

       g_free(connector_name_alloc);

      return excp;
   }

   psc = create_ddc_typed_response_packet(
            readbuf,
            bytes_received,
            expected_response_type,
            expected_subtype,
            __func__,
            response_packet_ptr_loc);

   DBGTRC_NOPREFIX(debug, TRACE_GROUP,
         "create_ddc_typed_response_packet() "
         "returned %s, "
         "*response_packet_ptr_loc=%p",
         ddcrc_desc_t(psc),
         *response_packet_ptr_loc);

   uint64_t rx_delta_us = NANOS2MICROS(cur_monotonic_nanosec() - tx_time_nanos);
   double rx_delta_ms = rx_delta_us / 1000.0;

   if (psc == DDCRC_OK && *response_packet_ptr_loc) {
      DDC_Packet * pkt = *response_packet_ptr_loc;
      DDCMSG(debug, "RX %s (%s,%s): type=0x%02x, feature=0x%02x (%s), len=%d, bytes=%s __DDCDELTA_MS=%.3f",
                    filename_for_fd_t(dh->fd),
              connector_name,
              transport_name,
                    pkt->type,
                    expected_subtype,
                    feature_name ? feature_name : "Unknown",
                    pkt->raw_bytes->len,
              hexstring_t(pkt->raw_bytes->bytes,
                    pkt->raw_bytes->len),
              rx_delta_ms);
   }
   else if (psc != DDCRC_OK) {
      DDCMSG(debug, "RX error %s (%s,%s): feature=0x%02x (%s): %s, bytes=%s __DDCDELTA_MS=%.3f",
                    filename_for_fd_t(dh->fd),
              connector_name,
              transport_name,
                    expected_subtype,
                    feature_name ? feature_name : "Unknown",
                    psc_desc(psc),
              hexstring_t(readbuf, bytes_received),
              rx_delta_ms);
   }

   /*
    * DDC_Packet owns an internal copy of the raw bytes,
    * therefore readbuf may be freed immediately after
    * packet creation.
    */
   free(readbuf);
   g_free(connector_name_alloc);

   if (psc == DDCRC_OK &&
       simulate_null_msg_means_unsupported)
   {
      DDC_Packet * pkt =
            *response_packet_ptr_loc;

      if (pkt &&
          pkt->type ==
             DDC_PACKET_TYPE_QUERY_VCP_RESPONSE)
      {
         Parsed_Nontable_Vcp_Response * resp =
               pkt->parsed.nontable_response;

         if (resp->valid_response &&
             !resp->supported_opcode)
         {
            DBGMSG(
               "Setting DDCRC_NULL_RESPONSE "
               "for unsupported feature 0x%02x",
               resp->vcp_code);

            psc = DDCRC_NULL_RESPONSE;
         }
      }
   }

   if (psc != DDCRC_OK) {

      DBGTRC_NOPREFIX(debug, TRACE_GROUP,
            "Response parsing failed: %s",
            psc_name_code(psc));

      if (*response_packet_ptr_loc) {

         free_ddc_packet(
               *response_packet_ptr_loc);

         *response_packet_ptr_loc = NULL;
      }

      Error_Info * excp =
            ERRINFO_NEW(psc, NULL);

      DBGTRC_RET_ERRINFO_STRUCT(
            debug,
            TRACE_GROUP,
            excp,
            response_packet_ptr_loc,
            dbgrpt_packet);

      return excp;
   }

   DBGTRC_RET_ERRINFO_STRUCT(
         debug,
         TRACE_GROUP,
         NULL,
         response_packet_ptr_loc,
         dbgrpt_packet);

   return NULL;
}


/**
 * Wraps ddc_write_read() with retry handling.
 *
 * Responsibilities:
 *   - retry orchestration
 *   - retry accounting
 *   - unsupported-feature heuristics
 *   - synthesized retry status generation
 *   - retry statistics tracking
 *
 * Final retry status normalization:
 *
 * DDCRC_RETRIES_EXCEEDED
 *    Retries exhausted while failures remained retryable.
 *
 * DDCRC_ALL_TRIES_ZERO
 *    All attempts returned DDCRC_READ_ALL_ZERO.
 *
 * DDCRC_DETERMINED_UNSUPPORTED
 *    Repeated null responses interpreted as unsupported feature.
 *
 * DDCRC_ALL_RESPONSES_NULL
 *    Excessive DDCRC_NULL_RESPONSE retries exceeded threshold.
 *
 * \param dh                      display handle
 * \param request_packet_ptr      DDC request packet
 * \param max_read_bytes          maximum response size
 * \param expected_response_type  expected response type
 * \param expected_subtype        expected response subtype
 * \param flags                   DDC write/read flags
 * \param response_packet_ptr_loc where to return response packet
 * \param explicit_max_tries      overrides configured retry count if > 0
 *
 * \return NULL on success, Error_Info* on failure
 */
Error_Info *
ddc_write_read_with_retry(
         Display_Handle * dh,
         DDC_Packet *     request_packet_ptr,
         int              max_read_bytes,
         Byte             expected_response_type,
         Byte             expected_subtype,
         DDC_Write_Read_Flags flags,
         DDC_Packet **    response_packet_ptr_loc,
         int              explicit_max_tries
        )
{
   const bool debug = false;
   const bool log_events = debug || is_verbose_output_enabled();

   DBGTRC_STARTING(debug, TRACE_GROUP,
         "dh=%s, "
         "max_read_bytes=%d, "
         "expected_response_type=0x%02x, "
         "expected_subtype=0x%02x",
         dh_repr(dh),
         max_read_bytes,
         expected_response_type,
         expected_subtype);

      DDCA_IO_Mode io_mode;
      Per_Display_Data * pdd = NULL;
      Dref_Flags dref_flags = 0;

      dref_lock(dh->dref);
      io_mode = dh->dref->io_path.io_mode;
      pdd = dh->dref->pdd;
      dref_flags = dh->dref->flags;
      dref_unlock(dh->dref);

      TRACED_ASSERT(io_mode == DDCA_IO_I2C);

   int max_tries =
      (explicit_max_tries > 0)
         ? explicit_max_tries
         : try_data_get_maxtries2(
               WRITE_READ_TRIES_OP);
   max_tries = clamp_max_tries(max_tries);

      log_verbose_event(
         log_events,
         "DDC write-read starting: feature=0x%02x, expected_type=0x%02x, max_tries=%d",
         expected_subtype,
         expected_response_type,
         max_tries);

   Retry_Callback_context retry_ctx = {
      .dh = dh,
      .request_packet_ptr = request_packet_ptr,
      .max_read_bytes = max_read_bytes,
      .expected_response_type = expected_response_type,
      .expected_subtype = expected_subtype,
      .flags = flags,
      .response_packet_ptr_loc = response_packet_ptr_loc,
      .read_bytewise = DDC_Read_Bytewise
   };

   Retry_Execution_Result retry_result =
      run_retry_operation(
            dh,
            write_read_retry_operation,
            &retry_ctx,
            max_tries,
            debug);
   Retry_state * retry_state = &retry_result.state;
   Error_Info * master_error = retry_result.master_error;

   const int ddcrc_null_response_max = 3;

   DDCA_Status final_status =
         master_error
            ? master_error->status_code
            : retry_state->last_status;

   const bool unsupported_by_null_responses =
      (
         (
            (dref_flags &
               DREF_DDC_USES_NULL_RESPONSE_FOR_UNSUPPORTED)
            ||
            expected_response_type ==
               DDC_PACKET_TYPE_TABLE_READ_RESPONSE
         )
         &&
         !(flags & Write_Read_Flag_Capabilities)
         &&
         retry_state->null_response_ct ==
            retry_state->actual_tries
      );

   if (!master_error &&
       retry_state->last_status < 0)
   {
      if (retry_state->retryable) {
         final_status = DDCRC_RETRIES_EXCEEDED;
      } else if (
            retry_state->all_zero_response_ct ==
            max_tries)
      {
         final_status = DDCRC_ALL_TRIES_ZERO;
      } else if (unsupported_by_null_responses) {
         DBGTRC_NOPREFIX(debug, TRACE_GROUP,
               "Converting repeated "
               "DDCRC_NULL_RESPONSE "
               "to DDCRC_DETERMINED_UNSUPPORTED");
         final_status = DDCRC_DETERMINED_UNSUPPORTED;
      } else if (
            retry_state->null_response_ct >
            ddcrc_null_response_max)
      {
         final_status = DDCRC_ALL_RESPONSES_NULL;
      }

      Error_Info * errors_found[MAX_MAX_TRIES];
      int errct =
         collect_retry_errors(
               retry_result.try_errors,
               retry_state->actual_tries,
               errors_found);

      master_error =
         errinfo_new_with_causes(
               final_status,
               errors_found,
               errct,
               __func__,
               NULL);

      if (final_status !=
            retry_result.try_errors[
               retry_state->actual_tries - 1]
                  ->status_code)
      {
         COUNT_STATUS_CODE(final_status);
      }
   }

   if (!master_error) {
      TRACED_ASSERT(
            retry_result.try_errors[
               retry_state->actual_tries - 1]
               == NULL);

      free_completed_retry_errors(
            retry_result.try_errors,
            retry_state->actual_tries - 1,
            debug);
   }

   pdd_record_final(pdd, final_status, retry_state->actual_tries);
   try_data_record_tries2(
         dh,
         WRITE_READ_TRIES_OP,
         final_status,
         retry_state->actual_tries);

      log_verbose_event(
         log_events,
         "DDC write-read completed: status=%s, tries=%d",
         psc_name_code(final_status),
         retry_state->actual_tries);

   DBGTRC_DONE(debug, TRACE_GROUP,
         "Returning: "
         "status=%s, "
         "tries=%d, "
         "response_packet=%p, "
         "master_error=%s",
         psc_name_code(final_status),
         retry_state->actual_tries,
         *response_packet_ptr_loc,
         errinfo_summary(master_error));

   TRACED_ASSERT_IFF(
         !master_error,
         *response_packet_ptr_loc);

   return master_error;
}

/* Writes a DDC request packet to an open I2C bus.
 *
 * Arguments:
 *   fh                  Linux file handle for open I2C bus
 *   request_packet_ptr  DDC packet to write
 *
 * Returns:
 *   0 if success
 *   -errno if error
 */
static Status_Errno_DDC
ddc_i2c_write_only(
         Display_Handle * dh,
         DDC_Packet *  request_packet_ptr
        )
{
   const bool debug = false;
   int fh = dh->fd;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");
   if (debug)
      dbgrpt_packet(request_packet_ptr, 2);

   if (IS_DBGTRC(debug, TRACE_GROUP)) {
      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "request_packet_ptr->raw_bytes: %s",
                                 hexstring3_t(request_packet_ptr->raw_bytes->bytes,
                                              request_packet_ptr->raw_bytes->len,
                                              " ", 1, false) );
   }
   const Byte slave_address = 0x37;

   CHECK_DEFERRED_SLEEP(dh);
   Status_Errno_DDC rc =
         invoke_i2c_writer(fh,
                           slave_address,
                           get_packet_len(request_packet_ptr)-1,
                           get_packet_start(request_packet_ptr)+1 );
   if (rc < 0) {
      log_status_code(rc, __func__);
   } else {
      Sleep_Event_Type sleep_type =
            (request_packet_ptr->type == DDC_PACKET_TYPE_SAVE_CURRENT_SETTINGS )
               ? SE_POST_SAVE_SETTINGS
               : SE_POST_WRITE;
      TUNED_SLEEP_WITH_TRACE(dh, sleep_type, "Called from ddc_i2c_write_only");
   }
   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, rc, "");
   return rc;
}


/* Writes a DDC request packet to a monitor
 *
 * \param  dh                  Display_Handle for open I2C or ADL device
 * \param  request_packet_ptr  DDC packet to write
 * \return NULL if success, #Error_Info struct if error
 *
 * @todo
 * Eliminate this function, it used to route to the ADL version as
 * well as ddc_i2c_write_only()
 */
Error_Info *
ddc_write_only(
      Display_Handle * dh,
      DDC_Packet *     request_packet_ptr)
{
   const bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");

   DDCA_IO_Mode io_mode;
   dref_lock(dh->dref);
   io_mode = dh->dref->io_path.io_mode;
   dref_unlock(dh->dref);
   TRACED_ASSERT(io_mode == DDCA_IO_I2C);

   DDCA_Status psc = ddc_i2c_write_only(dh, request_packet_ptr);
   Error_Info *  ddc_excp = (psc) ? ERRINFO_NEW(psc,NULL) : NULL;

   DBGTRC_DONE(debug, TRACE_GROUP, "Returning: %s", errinfo_summary(ddc_excp));
   return ddc_excp;
}


/* Wraps ddc_write_only() in retry logic.
 *
 *  \param  dh                  display handle (for either I2C or ADL device)
 *  \param  request_packet_ptr  DDC packet to write
 *  \return pointer to #Error_Info struct if failure, NULL if success
 *
 *  The maximum number of tries allowed has been set in global variable
 *  max_write_only_exchange_tries.
 */
Error_Info *
ddc_write_only_with_retry(
      Display_Handle * dh,
      DDC_Packet *     request_packet_ptr)
{
   const bool debug = false;
   const bool log_events = debug || is_verbose_output_enabled();
   DBGTRC_STARTING(debug, TRACE_GROUP, "" );

   DDCA_IO_Mode io_mode;
   Per_Display_Data * pdd = NULL;
   dref_lock(dh->dref);
   io_mode = dh->dref->io_path.io_mode;
   pdd = dh->dref->pdd;
   dref_unlock(dh->dref);

   TRACED_ASSERT(io_mode == DDCA_IO_I2C);

   int max_tries = try_data_get_maxtries2(WRITE_ONLY_TRIES_OP);
   max_tries = clamp_max_tries(max_tries);

      log_verbose_event(
         log_events,
         "DDC write-only starting: type=0x%02x, max_tries=%d",
         request_packet_ptr ? request_packet_ptr->type : 0,
         max_tries);

   Retry_Callback_context retry_ctx = {
      .dh = dh,
      .request_packet_ptr = request_packet_ptr,
      .max_read_bytes = 0,
      .expected_response_type = DDC_PACKET_TYPE_NONE,
      .expected_subtype = 0,
      .flags = Write_Read_Flags_None,
      .response_packet_ptr_loc = NULL,
      .read_bytewise = false
   };

   Retry_Execution_Result retry_result =
      run_retry_operation(
            dh,
            write_only_retry_operation,
            &retry_ctx,
            max_tries,
            debug);
   Retry_state * retry_state = &retry_result.state;
   Error_Info * ddc_excp = retry_result.master_error;

   DDCA_Status psc =
      ddc_excp
         ? ddc_excp->status_code
         : retry_state->last_status;

   if (!ddc_excp &&
       retry_state->last_status < 0)
   {
      if (retry_state->retryable) {
         psc = DDCRC_RETRIES_EXCEEDED;
      }
      Error_Info * errors_found[MAX_MAX_TRIES];
      int errct =
         collect_retry_errors(
               retry_result.try_errors,
               retry_state->actual_tries,
               errors_found);
      ddc_excp =
         errinfo_new_with_causes(
               psc,
               errors_found,
               errct,
               __func__,
               NULL);
            if (psc != retry_result.try_errors[retry_state->actual_tries - 1]->status_code)
         COUNT_STATUS_CODE(psc);
   }

   if (!ddc_excp) {
            free_completed_retry_errors(
               retry_result.try_errors,
               retry_state->actual_tries - 1,
               debug);
   }

            pdd_record_final(pdd, psc, retry_state->actual_tries);
   try_data_record_tries2(
         dh,
         WRITE_ONLY_TRIES_OP,
         psc,
               retry_state->actual_tries);

      log_verbose_event(
         log_events,
         "DDC write-only completed: status=%s, tries=%d",
         psc_name_code(psc),
         retry_state->actual_tries);
   DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, ddc_excp, "");
   return ddc_excp;
}


static void
init_ddc_packet_io_func_name_table() {
   RTTI_ADD_FUNC(ddc_open_display);
   RTTI_ADD_FUNC(ddc_close_display);
   RTTI_ADD_FUNC(ddc_i2c_write_read_raw);
   RTTI_ADD_FUNC(ddc_i2c_write_only);
   RTTI_ADD_FUNC(ddc_write_read);
   RTTI_ADD_FUNC(ddc_write_read_with_retry);
   RTTI_ADD_FUNC(ddc_write_only);
   RTTI_ADD_FUNC(ddc_write_only_with_retry);
   RTTI_ADD_FUNC(ddc_validate_display_handle2);
   RTTI_ADD_FUNC(add_open_display_for_current_thread);
   RTTI_ADD_FUNC(remove_open_display_for_current_thread);
   RTTI_ADD_FUNC(ddc_close_all_displays_for_current_thread);
}


void
init_ddc_packet_io() {
   init_ddc_packet_io_func_name_table();
   g_mutex_init(&open_displays_mutex);

   open_displays = g_hash_table_new(g_direct_hash, NULL);
}

void
terminate_ddc_packet_io(bool wait) {
   if (wait && open_displays) {
      g_hash_table_destroy(open_displays);
      open_displays = NULL;
      g_mutex_clear(&open_displays_mutex);
   }
}
