/** @file dw_common.c */

// Copyright (C) 2018-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"
#include "public/ddcutil_types.h"

/** \cond */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <glib-2.0/glib.h>
#include <libudev.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "util/common_inlines.h"
#include "util/coredefs.h"
#include "util/data_structures.h"
#include "util/debug_util.h"
#include "util/file_util.h"
#include "util/glib_string_util.h"
#include "util/glib_util.h"
#include "util/i2c_util.h"
#include "util/libdrm_aux_util.h"
#include "util/linux_util.h"
#include "util/msg_util.h"
#include "util/report_util.h"
#include "util/string_util.h"
#include "util/sysfs_util.h"
#include "util/traced_function_stack.h"
#include "util/udev_util.h"

#include "base/core.h"
#include "base/displays.h"
#include "base/ddc_errno.h"
#include "base/drm_connector_state.h"
#include "base/dw_base.h"
#include "base/i2c_bus_base.h"
#include "base/linux_errno.h"
#include "base/rtti.h"
#include "base/sleep.h"
/** \endcond */

#include "sysfs/sysfs_base.h"
#include "sysfs/sysfs_dpms.h"
#include "sysfs/sysfs_sys_drm_connector.h"

#include "i2c/i2c_bus_core.h"

#include "ddc/ddc_displays.h"
#include "ddc/ddc_packet_io.h"
#include "ddc/ddc_vcp.h"

#include "dw_status_events.h"
#include "dw_dref.h"
#include "dw_recheck.h" // For dw_put_recheck_queue
#ifdef USE_X11
#include "dw_xevent.h"
#endif

#include "dw_common.h"

// Trace class for this file
static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

uint16_t  udev_watch_loop_millisec       = DEFAULT_UDEV_WATCH_LOOP_MILLISEC;
uint16_t  poll_watch_loop_millisec       = DEFAULT_POLL_WATCH_LOOP_MILLISEC;
uint16_t  xevent_watch_loop_millisec     = DEFAULT_XEVENT_WATCH_LOOP_MILLISEC;

bool      terminate_watch_thread         = false;
bool      terminate_using_x11_event      = false;
GMutex    master_dw_mutex;
bool      watch_laptops                  = false;

Bus_Machine_Context bus_status_machines[256];
#define STABILIZATION_THRESHOLD 6       
#define STABILIZATION_THRESHOLD_FAST 3  

const char * bus_status_state_name(Bus_Status_State state) {
   char * name = "UNKNOWN";
   switch (state) {
   case BUS_ST_EMPTY:     name = "BUS_ST_EMPTY";     break;
   case BUS_ST_ATTACHING: name = "BUS_ST_ATTACHING"; break;
   case BUS_ST_READY:     name = "BUS_ST_READY";     break;
   case BUS_ST_DETACHING: name = "BUS_ST_DETACHING"; break;
   }
   return name;
}

uint32_t dw_calc_watch_loop_millisec(DDC_Watch_Mode watch_mode) {
   switch (watch_mode) {
   case Watch_Mode_Udev:   return udev_watch_loop_millisec;
   case Watch_Mode_Xevent: return xevent_watch_loop_millisec;
   case Watch_Mode_Poll:   return poll_watch_loop_millisec;
   default:
        PROGRAM_LOGIC_ERROR("Unexpected or unresolved watch_mode: %d", watch_mode);
        return 0;
   }
}

uint32_t dw_split_sleep(int watch_loop_millisec) {
   assert(watch_loop_millisec > 0);
   uint64_t max_sleep_microsec = watch_loop_millisec * (uint64_t)1000;
   uint64_t sleep_step_microsec = 200000;     // 200 ms
   uint64_t slept_microsec = 0;
   while (slept_microsec < max_sleep_microsec && !terminate_watch_thread) {
      uint64_t remaining = max_sleep_microsec - slept_microsec;
      uint64_t current_step = MIN(sleep_step_microsec, remaining);
      usleep(current_step);
      slept_microsec += current_step;
   }
   return slept_microsec / 1000;
}


void dw_free_watch_displays_data(Watch_Displays_Data * wdd) {
   if (wdd) {
      assert( memcmp(wdd->marker, WATCH_DISPLAYS_DATA_MARKER, 4) == 0 );
      wdd->marker[3] = 'x';
#ifdef USE_X11
      if (wdd->evdata)
         dw_deinit_xevent_screen_change_notification(wdd->evdata);
#endif
      free(wdd);
   }
}


void dw_free_recheck_displays_data(Recheck_Displays_Data * rdd) {
   if (rdd) {
      assert( memcmp(rdd->marker, RECHECK_DISPLAYS_DATA_MARKER, 4) == 0 );
      rdd->marker[3] = 'x';
      free(rdd);
   }
}


Callback_Displays_Data * dw_new_callback_displays_data() {
   Callback_Displays_Data * cdd = calloc(1, sizeof(Callback_Displays_Data));
   cdd->main_process_id = PID();
   return cdd;
}


void dw_free_callback_displays_data(Callback_Displays_Data * cdd) {
   if (cdd) {
      assert( memcmp(cdd->marker, CALLBACK_DISPLAYS_DATA_MARKER, 4) == 0 );
      cdd->marker[3] = 'x';
      free(cdd);
   }
}


void dw_emit_deferred_events(GArray * deferred_events) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Emitting %d deferred events", deferred_events->len);
   for (int ndx = 0; ndx < deferred_events->len; ndx++) {
      DDCA_Display_Status_Event evt = g_array_index(deferred_events, DDCA_Display_Status_Event, ndx);
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Emitting deferred event %s", display_status_event_repr_t(evt));
      dw_emit_display_status_record(evt);
   }
   g_array_remove_range(deferred_events,0, deferred_events->len);
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}


static bool is_slow_i2c_bus(int busno) {
   char * bus_name = get_i2c_device_sysfs_name(busno);
   bool slow = false;
   if (bus_name) {
      // Check for strings associated with slow DP-Aux or MST interfaces
      if (strstr(bus_name, "aux") || strstr(bus_name, "DPMST")) {
         slow = true;
      }
      free(bus_name);
   }
   return slow;
}

/** Performs per-bus state machine updates based on hardware sampling.
 *  Only emits events when a state transition becomes stable.
 *
 *  @param full_scan         if true, check all 256 buses. If false,
 *                           only check buses that are not in EMPTY state.
 */
void dw_update_bus_state_machine(bool full_scan) {
   bool debug = false;
   for (int i = 0; i < 256; i++) {
      if (terminate_watch_thread)
         break;
      Bus_Machine_Context *ctx = &bus_status_machines[i];

      if (!full_scan && ctx->state == BUS_ST_EMPTY)
         continue;

      bool hardware_present = i2c_device_exists(i) && i2c_edid_exists(i);

      switch (ctx->state) {
      case BUS_ST_EMPTY:
         if (hardware_present) {
            I2C_Bus_Info *businfo = i2c_get_and_check_bus_info(i);
            bool is_laptop = (businfo && (businfo->flags & I2C_BUS_LAPTOP));
            
            ctx->is_slow_bus = !is_laptop && is_slow_i2c_bus(i);
            ctx->stabilization_threshold = ctx->is_slow_bus ? STABILIZATION_THRESHOLD : STABILIZATION_THRESHOLD_FAST;

            if (!watch_laptops && is_laptop) {
               ctx->state = BUS_ST_READY;
               ctx->consistent_samples = 0;
               DBGTRC(debug, TRACE_GROUP, "Bus %d: EMPTY -> READY (ignoring laptop display)", i);
               SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d: ignoring laptop display (I2C_BUS_LAPTOP set)", i);
            } else {
               ctx->state = BUS_ST_ATTACHING;
               ctx->consistent_samples = 1;
               DBGTRC(debug, TRACE_GROUP, "Bus %d: EMPTY -> ATTACHING (threshold=%d)", i, ctx->stabilization_threshold);
               SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d: EMPTY -> ATTACHING (threshold=%d)", i, ctx->stabilization_threshold);
            }
         }
         break;

      case BUS_ST_ATTACHING:
         if (hardware_present) {
            ctx->consistent_samples++;
            if (ctx->consistent_samples >= ctx->stabilization_threshold) {
               DBGTRC(debug, TRACE_GROUP, "Bus %d stabilized: ATTACHED (ctx: state=%s, samples=%d)", i, bus_status_state_name(ctx->state), ctx->consistent_samples);
               SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d stabilized: ATTACHED (ctx: state=%s, samples=%d)", i, bus_status_state_name(ctx->state), ctx->consistent_samples);
               I2C_Bus_Info *businfo = i2c_get_and_check_bus_info(i);
               if (!watch_laptops && businfo && (businfo->flags & I2C_BUS_LAPTOP)) {
                  DBGTRC(debug, TRACE_GROUP, "Bus %d stabilized: ATTACHED (ignoring laptop display for DDC recheck)", i);
                  SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d stabilized: ATTACHED (ignoring laptop display for DDC recheck)", i);
                  ctx->state = BUS_ST_READY;
               } else if (businfo && businfo->edid) {
                  Display_Ref* dref = dw_add_display_by_businfo(businfo);
                  if (dref) {
                     ctx->state = BUS_ST_READY;
                     DBGTRC(debug, TRACE_GROUP, "Bus %d: ATTACHING -> READY", i);
                     SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d: ATTACHING -> READY", i);

                     // If DDC isn't working but is expected to, put it in the recheck queue.
                     // Do not emit a connection event yet; this prevents the client (e.g. PowerDevil)
                     // from triggering a full redetection which would terminate the recheck thread.
                     // The recheck thread will emit both CONNECTED and ENABLED events on success.
                     if (!(dref->flags & DREF_DDC_COMMUNICATION_WORKING) &&
                         (businfo->flags & I2C_BUS_ADDR_X37) && !(businfo->flags & I2C_BUS_LAPTOP)) {
                        SYSLOG2(DDCA_SYSLOG_NOTICE, "DDC not working for %s. Adding to recheck queue. ", dref_reprx_t(dref));
                        dw_put_recheck_queue(dref);
                     } else {
                           dw_emit_or_queue_display_status_event(
                              DDCA_EVENT_DISPLAY_CONNECTED,
                              businfo->drm_connector_name,
                              dref,
                              dref->io_path,
                              NULL);
                           if (dref->flags & DREF_DDC_COMMUNICATION_WORKING) {
                              dw_emit_or_queue_display_status_event(
                                 DDCA_EVENT_DDC_ENABLED,
                                 businfo->drm_connector_name,
                                 dref,
                                 dref->io_path,
                                 NULL);
                           }
                     }
                  }
               }
            }
         } else {
            ctx->state = BUS_ST_EMPTY;
            ctx->consistent_samples = 0;
            DBGTRC(debug, TRACE_GROUP, "Bus %d: ATTACHING -> EMPTY (hardware lost during stabilization)", i);
            SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d: ATTACHING -> EMPTY (hardware lost during stabilization)", i);
         }
         break;

      case BUS_ST_READY:
         {
            I2C_Bus_Info *businfo = i2c_find_bus_info_by_busno(i);
            bool is_laptop = (businfo && (businfo->flags & I2C_BUS_LAPTOP));

            if (!watch_laptops && is_laptop && hardware_present) {
               break;
            }

            Display_Ref *dref = GET_DREF_BY_BUSNO(i, /* ignore_invalid */ true);
            if (!dref) {
               // Display_Ref was marked disconnected by an external thread (e.g. I2C failure in main thread).
               dref = GET_DREF_BY_BUSNO(i, /* ignore_invalid */ false);
               DBGTRC(debug, TRACE_GROUP, "Bus %d: Display_Ref %p lost while in READY state. Transitioning to EMPTY.", i, (void*)dref);
               SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d: Display_Ref lost while in READY state. Transitioning to EMPTY.", i);
               if (dref) {
                  if (watch_laptops || !is_laptop) {
                     dw_emit_or_queue_display_status_event(DDCA_EVENT_DISPLAY_DISCONNECTED,
                                                          dref->drm_connector, dref, dref->io_path, NULL);
                  }
               }
               ctx->state = BUS_ST_EMPTY;
               ctx->consistent_samples = 0;
               break;
            }
            if (!hardware_present) {
               if (is_laptop && !watch_laptops) {
                  ctx->state = BUS_ST_EMPTY;
                  ctx->consistent_samples = 0;
                  DBGTRC(debug, TRACE_GROUP, "Bus %d: READY -> EMPTY (ignoring laptop display disappearance)", i);
                  SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d: ignoring laptop display disappearance", i);
                  if (businfo) i2c_reset_bus_info(businfo);
               } else {
                  ctx->state = BUS_ST_DETACHING;
                  ctx->consistent_samples = 1;
                  DBGTRC(debug, TRACE_GROUP, "Bus %d: READY -> DETACHING", i);
                  SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d: READY -> DETACHING", i);
               }
            }
         }
         break;

      case BUS_ST_DETACHING:
         if (!hardware_present) {
            ctx->consistent_samples++;
            if (ctx->consistent_samples >= ctx->stabilization_threshold) {
               DBGTRC(debug, TRACE_GROUP, "Bus %d stabilized: DETACHED (ctx: state=%s, samples=%d)", i, bus_status_state_name(ctx->state), ctx->consistent_samples);
               SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d stabilized: DETACHED (ctx: state=%s, samples=%d)", i, bus_status_state_name(ctx->state), ctx->consistent_samples);
               I2C_Bus_Info *businfo = i2c_find_bus_info_by_busno(i);
               if (businfo) {
                  if (!watch_laptops && (businfo->flags & I2C_BUS_LAPTOP)) {
                     DBGTRC(debug, TRACE_GROUP, "Bus %d stabilized: DETACHED (ignoring laptop display)", i);
                     SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d stabilized: DETACHED (ignoring laptop display)", i);
                     i2c_reset_bus_info(businfo);
                  } else {
                  Display_Ref* dref = dw_remove_display_by_businfo(businfo);
                  if (dref) {
                     dw_emit_or_queue_display_status_event(DDCA_EVENT_DISPLAY_DISCONNECTED,
                                                          dref->drm_connector, dref, dref->io_path, NULL);
                  }
                  }
               }
               ctx->state = BUS_ST_EMPTY;
               ctx->consistent_samples = 0;
               DBGTRC(debug, TRACE_GROUP, "Bus %d: DETACHING -> EMPTY", i);
               SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d: DETACHING -> EMPTY", i);
            }
         } else {
            // Hardware reappeared during detachment stabilization. 
            // If we still have a valid Display_Ref, we can just go back to READY.
            // If the Display_Ref was marked disconnected (e.g. by a failed I2C 
            // operation in the main thread), we must transition to EMPTY to 
            // force creation of a new Display_Ref.
            Display_Ref *dref = GET_DREF_BY_BUSNO(i, /* ignore_invalid */ true);
            if (dref) {
               ctx->state = BUS_ST_READY;
               DBGTRC(debug, TRACE_GROUP, "Bus %d: DETACHING -> READY (hardware reappeared during stabilization)", i);
               SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d: DETACHING -> READY (hardware reappeared during stabilization)", i);
               // No need to re-emit CONNECTED/ENABLED here as they were never retracted 
               // by the watch thread's state machine.
            } else {
               ctx->state = BUS_ST_EMPTY;
               DBGTRC(debug, TRACE_GROUP, "Bus %d: DETACHING -> EMPTY (hardware reappeared but Display_Ref was lost)", i);
               SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d: DETACHING -> EMPTY (hardware reappeared but Display_Ref was lost)", i);
            }
            ctx->consistent_samples = 0;
         }
         break;
      }
   }
}

bool dw_has_any_transitional_bus_machines() {
   for (int i = 0; i < 256; i++) {
      if (bus_status_machines[i].state == BUS_ST_ATTACHING ||
          bus_status_machines[i].state == BUS_ST_DETACHING)
         return true;
   }
   return false;
}

void dw_clear_bus_state_machine() {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");

   for (int i = 0; i < 256; i++) {
      bus_status_machines[i].state = BUS_ST_EMPTY;
      bus_status_machines[i].consistent_samples = 0;
      bus_status_machines[i].stabilization_threshold = STABILIZATION_THRESHOLD;
      bus_status_machines[i].is_slow_bus = false;
   }
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}

void dw_sync_bus_state_machine_with_current_displays() {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");

   dw_clear_bus_state_machine();
   g_mutex_lock(&all_display_refs_mutex);
   if (all_display_refs) {
      for (int i = 0; i < all_display_refs->len; i++) {
         Display_Ref * dref = g_ptr_array_index(all_display_refs, i);
         if (dref && !dref->disconnected && dref->io_path.io_mode == DDCA_IO_I2C) {
            int busno = dref->io_path.path.i2c_busno;
            if (busno >= 0 && busno < 256) {
               bus_status_machines[busno].state = BUS_ST_READY;
               bool is_laptop = false;
               I2C_Bus_Info * businfo = i2c_find_bus_info_by_busno(busno);
               if (businfo && (businfo->flags & I2C_BUS_LAPTOP)) {
                  is_laptop = true;
               }
               if (is_laptop) {
                  bus_status_machines[busno].is_slow_bus = false;
               } else {
                  bus_status_machines[busno].is_slow_bus = is_slow_i2c_bus(busno);
               }
               DBGTRC(debug, TRACE_GROUP, "Synced Bus %d to READY", busno);
            }
         }
      }
   }
   g_mutex_unlock(&all_display_refs_mutex);

   // Also sync laptop displays that are already identified but not in all_display_refs
   if (all_i2c_buses) {
      for (int i = 0; i < all_i2c_buses->len; i++) {
         I2C_Bus_Info * businfo = g_ptr_array_index(all_i2c_buses, i);
         if (businfo && (businfo->flags & I2C_BUS_LAPTOP)) {
            int busno = businfo->busno;
            if (busno >= 0 && busno < 256) {
               bus_status_machines[busno].state = BUS_ST_READY;
               bus_status_machines[busno].is_slow_bus = false; // Laptop bus is fast
               DBGTRC(debug, TRACE_GROUP, "Synced laptop bus %d to READY", busno);
            }
         }
      }
   }
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}

GMutex       active_callback_threads_mutex;
GHashTable * active_callback_threads;


void record_active_callback_thread(GThread* pthread){
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "pthread=%p", pthread);

   g_mutex_lock(&active_callback_threads_mutex);
   if (!active_callback_threads)
      active_callback_threads = g_hash_table_new(g_direct_hash, g_direct_equal);
   g_hash_table_add(active_callback_threads, pthread);
   g_mutex_unlock(&active_callback_threads_mutex);

   DBGTRC_DONE(debug, TRACE_GROUP, "pthread=%p", pthread);
}


void remove_active_callback_thread(GThread* pthread){
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "pthread=%p", pthread);

   if (active_callback_threads) {
      g_hash_table_remove(active_callback_threads, pthread);
   }

   DBGTRC_DONE(debug, TRACE_GROUP, "pthread=%p", pthread);
}


int  active_callback_thread_ct() {
   int ct = 0;
   if (active_callback_threads)
      ct = g_hash_table_size(active_callback_threads);
   return ct;
}


void init_dw_common() {
   RTTI_ADD_FUNC(bus_status_state_name);
   RTTI_ADD_FUNC(dw_emit_deferred_events);
   RTTI_ADD_FUNC(dw_update_bus_state_machine);
   RTTI_ADD_FUNC(dw_clear_bus_state_machine);
   RTTI_ADD_FUNC(dw_has_any_transitional_bus_machines);
   RTTI_ADD_FUNC(dw_sync_bus_state_machine_with_current_displays);
   RTTI_ADD_FUNC(record_active_callback_thread);
   RTTI_ADD_FUNC(remove_active_callback_thread);
   RTTI_ADD_FUNC(active_callback_thread_ct);

   g_mutex_init(&master_dw_mutex);
   dw_sync_bus_state_machine_with_current_displays();
}
