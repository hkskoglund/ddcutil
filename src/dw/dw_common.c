/** @file dw_common.c - refactored state machine version */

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
#include <stdatomic.h>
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
#include "util/dbus_util.h"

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
#include "sysfs/sysfs_i2c_info.h"

#include "i2c/i2c_bus_core.h"

#include "ddc/ddc_displays.h"
#include "ddc/ddc_display_ref_reports.h"
#include "ddc/ddc_initial_checks.h"
#include "ddc/ddc_packet_io.h"
#include "ddc/ddc_vcp.h"

#include "dw_status_events.h"
#include "dw_dref.h"
#ifdef USE_X11
#include "dw_xevent.h"
#endif
#include "dw_poll.h"

#include "dw_common.h"

/* =========================
 * Trace
 * ========================= */

static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

/* =========================
 * Global state
 * ========================= */

Bus_Machine_Context bus_status_machines[256];

uint16_t udev_watch_loop_millisec = DEFAULT_UDEV_WATCH_LOOP_MILLISEC;
uint16_t poll_watch_loop_millisec = DEFAULT_POLL_WATCH_LOOP_MILLISEC;
uint16_t xevent_watch_loop_millisec = DEFAULT_XEVENT_WATCH_LOOP_MILLISEC;

_Atomic bool is_system_preparing_for_sleep = false;
_Atomic bool dw_resume_scan_needed = false;

_Atomic bool terminate_watch_thread = false;
_Atomic bool terminate_using_x11_event = false;
_Atomic uint64_t last_bus_scan_nanos = 0;
GMutex master_dw_mutex;
bool watch_laptops = false;

#define STABILIZATION_MS 3000       // for unstable/slow buses
#define STABILIZATION_MS_FAST 1000  // for typical buses

/* =========================
 * Utilities
 * ========================= */

/** Returns a string representation of a Bus_Status_State.
 * 
 *  @param  state  The state to convert.
 *  @return A constant string representing the state name.
 */
const char *bus_status_state_name(Bus_Status_State state) {
   const char *name = "UNKNOWN";
   switch (state) {
   case BUS_ST_EMPTY:     name = "BUS_ST_EMPTY";     break;
   case BUS_ST_ATTACHING: name = "BUS_ST_ATTACHING"; break;
   case BUS_ST_READY:     name = "BUS_ST_READY";     break;
   case BUS_ST_DETACHING: name = "BUS_ST_DETACHING"; break;
   case BUS_ST_RECHECKING: name = "BUS_ST_RECHECKING"; break;
   }
   return name;
}

/** Calculates the polling interval based on the active watch mode.
 * 
 *  @param  watch_mode  The current watch mode (Udev, Xevent, or Poll).
 *  @return The loop interval in milliseconds.
 */
uint32_t dw_calc_watch_loop_millisec(DDC_Watch_Mode watch_mode) {
   switch (watch_mode) {
   case Watch_Mode_Udev:   return udev_watch_loop_millisec;
   case Watch_Mode_Xevent: return xevent_watch_loop_millisec;
   case Watch_Mode_Poll:   return poll_watch_loop_millisec;
   default:
      PROGRAM_LOGIC_ERROR("Unexpected or unresolved watch_mode: %d", watch_mode);
      return DEFAULT_POLL_WATCH_LOOP_MILLISEC;
   }
}

/** Performs a sleep that can be interrupted by the termination signal.
 * 
 *  @param  watch_loop_millisec  Total desired sleep time.
 *  @return The actual number of milliseconds slept.
 */
uint32_t dw_split_sleep(int watch_loop_millisec) {
   assert(watch_loop_millisec > 0);
   uint64_t max_sleep_microsec = watch_loop_millisec * (uint64_t)1000;
   uint64_t sleep_step_microsec = 200000; // 200 ms
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "watch_loop_millisec=%d", watch_loop_millisec);

   uint64_t slept_microsec = 0;
   while (slept_microsec < max_sleep_microsec && !terminate_watch_thread) {
      uint64_t remaining = max_sleep_microsec - slept_microsec;
      uint64_t current_step = MIN(sleep_step_microsec, remaining);
      usleep(current_step);
      slept_microsec += current_step;
   }
   DBGTRC_DONE(debug, TRACE_GROUP, "slept_millisec=%u", (uint32_t)(slept_microsec / 1000));
   return slept_microsec / 1000;
}

/* =========================
 * Data Management
 * ========================= */

/** Frees a Watch_Displays_Data structure and associated X11 resources.
 *  @param wdd Pointer to the structure to free.
 */
void dw_free_watch_displays_data(Watch_Displays_Data *wdd) {
   if (wdd) {
      assert(memcmp(wdd->marker, WATCH_DISPLAYS_DATA_MARKER, 4) == 0);
      wdd->marker[3] = 'x';
#ifdef USE_X11
      if (wdd->evdata)
         dw_deinit_xevent_screen_change_notification(wdd->evdata);
#endif
      free(wdd);
   }
}

/** Allocates and initializes a new Callback_Displays_Data structure.
 *  @return Pointer to the new structure.
 */
Callback_Displays_Data *dw_new_callback_displays_data() {
   Callback_Displays_Data *cdd = calloc(1, sizeof(Callback_Displays_Data));
   assert(cdd);
   memcpy(cdd->marker, CALLBACK_DISPLAYS_DATA_MARKER, 4);
   cdd->main_process_id = PID();
   return cdd;
}

/** Frees a Callback_Displays_Data structure.
 *  @param cdd Pointer to the structure to free.
 */
void dw_free_callback_displays_data(Callback_Displays_Data *cdd) {
   if (cdd) {
      assert(memcmp(cdd->marker, CALLBACK_DISPLAYS_DATA_MARKER, 4) == 0);
      cdd->marker[3] = 'x';
      free(cdd);
   }
}

/** Emits all status events currently stored in a deferred queue.
 * 
 *  @param  deferred_events  GArray containing DDCA_Display_Status_Event items.
 */
void dw_emit_deferred_events(GArray *deferred_events) {
   assert(deferred_events);
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Emitting %d deferred events", deferred_events->len);
   for (int ndx = 0; ndx < deferred_events->len; ndx++) {
      DDCA_Display_Status_Event evt = g_array_index(deferred_events, DDCA_Display_Status_Event, ndx);
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Emitting deferred event %s", display_status_event_repr_t(evt));
      dw_emit_display_status_record(evt);
   }
   g_array_remove_range(deferred_events, 0, deferred_events->len);
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}

/* ============================================================
 * LAYER 1 — Hardware Snapshot Layer (PURE READS)
 * ============================================================ */

typedef struct {
   bool hardware_present;
   I2C_Bus_Info *businfo;
   bool is_laptop;
   bool dref_exists;
   bool ddc_working;
   char *drm_status;
   char *drm_dpms;
} Bus_Snapshot;

static bool is_unstable_i2c_bus(int busno, const char *bus_name)
{
   // Heuristic check based on the I2C adapter name
   if (bus_name && (ascii_strcasestr(bus_name, "aux") != NULL || 
                    strstr(bus_name, "DPMST") != NULL)) {
      return true;
   }

   // Definitive check: does the associated DRM connector have a DP AUX directory?
   I2C_Bus_Info *businfo = i2c_find_bus_info_by_busno(busno);
   if (businfo && (businfo->flags & I2C_BUS_DPAUX)) {
      return true;
   }
   return false;
}

/** Captures the current hardware state for a specific I2C bus.
 * 
 *  @param  busno     The bus to check.
 *  @param  snapshot  Output structure to fill with hardware details.
 *  @param  force_ddc_probe If true, bypass sysfs status optimizations.
 */
static void snapshot_hardware(int busno, Bus_Snapshot *snapshot, Bus_Status_State current_state, bool force_ddc_probe)
{
   memset(snapshot, 0, sizeof(Bus_Snapshot));
   bool hardware_exists = i2c_device_exists(busno);
   bool hardware_responsive = false;

   if (hardware_exists) {
      // Efficiency optimization: use sysfs 'status' if we have cached connector info
      // to avoid expensive I2C transactions that wake up the GPU.
      I2C_Bus_Info *cached_businfo = i2c_find_bus_info_by_busno(busno);
      bool skip_ddc_probe = false;

      if (cached_businfo && cached_businfo->drm_connector_name) {
         if (force_ddc_probe) {
            // Force the DRM driver to re-evaluate physical connectivity.
            possibly_write_detect_to_status_by_businfo(cached_businfo);
         }
         snapshot->drm_status = I2C_GET_DRM_STATUS(cached_businfo);
         snapshot->drm_dpms = I2C_GET_DRM_DPMS(cached_businfo);

         // Modulo Nvidia proprietary driver bug where status is always "disconnected".
         bool is_nvidia = (cached_businfo->driver && streq(cached_businfo->driver, "nvidia"));
         if (!is_nvidia) {
            const char *status = snapshot->drm_status;
            if (status) {
               uint64_t elapsed_resume_ns = ldbus_elapsed_since_resume_from_sleep_ns();
               bool in_resume_window = (elapsed_resume_ns != UINT64_MAX && 
                                        NANOS2MILLIS(elapsed_resume_ns) < post_resume_delay_millisec);

               if (streq(status, "disconnected") && !in_resume_window && !force_ddc_probe && current_state != BUS_ST_ATTACHING) {
                   skip_ddc_probe = true;
               }
               // If we are already READY and sysfs says connected, trust it to save power
               // unless the monitor is supposed to be active (On). For active monitors,
               // we probe DDC to detect input switching or turning the monitor off.
               else if (streq(status, "connected") && current_state == BUS_ST_READY && !force_ddc_probe &&
                        snapshot->drm_dpms && !streq(snapshot->drm_dpms, "On")) {
                  hardware_responsive = true;
                  skip_ddc_probe = true;
               }
            }
         }
      }

      if (!skip_ddc_probe) {
         // If we aren't watching laptops, and we know this is a laptop bus from cached info,
         // we can skip the expensive EDID read.
         bool skip_laptop_probe = false;
         if (!watch_laptops && cached_businfo && (cached_businfo->flags & I2C_BUS_LAPTOP)) {
            skip_laptop_probe = true;
         }
         if (!skip_laptop_probe)
            hardware_responsive = i2c_edid_exists(busno);
      }
   }

   if (hardware_exists && hardware_responsive) {
      snapshot->businfo = i2c_get_and_check_bus_info(busno);
      // Ensure presence is confirmed against the refreshed record (e.g. EDID read didn't fail)
      snapshot->hardware_present = (snapshot->businfo && snapshot->businfo->edid != NULL);
   } else {
      snapshot->businfo = i2c_find_bus_info_by_busno(busno);
      snapshot->hardware_present = false;
   }
   snapshot->is_laptop = (snapshot->businfo && (snapshot->businfo->flags & I2C_BUS_LAPTOP));

   // Check if an active (non-disconnected) Display_Ref already exists for this bus.
   // Use ignore_invalid=false to find displays even if DDC is not yet verified (dispno == -1).
   Display_Ref * dref = GET_DREF_BY_BUSNO(busno, false);
   snapshot->dref_exists = (dref && !dref->disconnected);
   snapshot->ddc_working = (dref && (dref->flags & DREF_DDC_COMMUNICATION_WORKING));
}

/* ============================================================
 * LAYER 2 — Policy Layer (PURE DECISIONS)
 * ============================================================ */

typedef struct {
   bool ignore_bus;
   int stabilization_ms;
} Bus_Policy;

/** Evaluates filtering and stabilization policy for a bus.
 * 
 *  @param  busno     The bus number.
 *  @param  snapshot  Current hardware state.
 *  @param  unstable_bus Whether the bus is known to be slow or unstable.
 *  @return The policy to apply to this bus.
 */
static Bus_Policy policy_eval(int busno, const Bus_Snapshot *snapshot, bool unstable_bus)
{
   Bus_Policy policy = {0};

   if (!watch_laptops && snapshot->is_laptop) {
      policy.ignore_bus = true;
      return policy;
   }

   policy.stabilization_ms =
      unstable_bus ? STABILIZATION_MS : STABILIZATION_MS_FAST;

   return policy;
}

/* ============================================================
 * LAYER 3 — Pure State Machine
 * ============================================================ */

typedef struct {
   Bus_Status_State next_state;
   bool emit_connected;
   bool emit_disconnected;
} Bus_Transition;

/** Implements the pure state transition logic for the bus state machine.
 * 
 *  @param  state     Current machine state.
 *  @param  elapsed_ms Milliseconds elapsed in current state.
 *  @param  snapshot  Current hardware status.
 *  @param  policy    Applied policy (thresholds/ignore rules).
 *  @return A transition object describing the next state and side effects.
 */
static Bus_Transition step_machine(
      Bus_Status_State state,
      uint32_t elapsed_ms,
      const Bus_Snapshot *snapshot,
      const Bus_Policy *policy)
{
   Bus_Transition transition = {0};
   transition.next_state = state;

   if (policy->ignore_bus) {
      transition.next_state = BUS_ST_EMPTY;
      return transition;
   }

   switch (state) {

   case BUS_ST_EMPTY:
      if (snapshot->hardware_present) {
         if (snapshot->ddc_working || snapshot->is_laptop) {
            transition.next_state = BUS_ST_READY;
            transition.emit_connected = true;
         } else {
            transition.next_state = BUS_ST_ATTACHING;
         }
      }
      break;

   case BUS_ST_ATTACHING:
      if (!snapshot->hardware_present) {
         transition.next_state = BUS_ST_EMPTY;
      } else if (snapshot->ddc_working || snapshot->is_laptop) {
         transition.next_state = BUS_ST_READY;
         transition.emit_connected = true;
      } else {
         // Move to rechecking phase to handle DDC verification and stabilization
         transition.next_state = BUS_ST_RECHECKING;
      }
      break;

   case BUS_ST_RECHECKING:
       if (!snapshot->hardware_present) {
           transition.next_state = BUS_ST_DETACHING;
       } else {
          if (snapshot->ddc_working) {
              transition.next_state = BUS_ST_READY;
              transition.emit_connected = true;
          } else if (elapsed_ms >= policy->stabilization_ms) {
              // Stabilization timeout exceeded. Move to READY state even if DDC 
              // communication is not working (e.g. DDC/CI disabled in monitor OSD).
              transition.next_state = BUS_ST_READY;
              transition.emit_connected = true;
          }
       }
       break;

   case BUS_ST_READY:
      if (!snapshot->hardware_present)
         transition.next_state = BUS_ST_DETACHING;
      else if (!snapshot->dref_exists)
         transition.next_state = BUS_ST_ATTACHING; // Re-stabilize lost DDC
      break;

   case BUS_ST_DETACHING:
      if (snapshot->hardware_present) {
         transition.next_state = BUS_ST_READY;
      } else if (elapsed_ms >= policy->stabilization_ms) {
         transition.next_state = BUS_ST_EMPTY;
         transition.emit_disconnected = true;
      }
      break;
   }

   return transition;
}

/* ============================================================
 * LAYER 4 — Side Effects Layer (ALL LOGGING + IO)
 * ============================================================ */

/** Applies the results of a state machine transition, performing I/O and logging.
 * 
 *  @param  busno       The bus number.
 *  @param  ctx         The persistent context for this bus's machine.
 *  @param  transition  The transition to apply.
 *  @param  snapshot    The hardware status used for the transition.
 */
static void apply_transition(int busno,
                             Bus_Machine_Context *ctx,
                             const Bus_Transition *transition,
                             const Bus_Snapshot *snapshot,
                             const Bus_Policy *policy)
{
   bool debug = false;
   uint64_t now = cur_monotonic_nanosec();

   if (transition->next_state != ctx->state) {
      DBGTRC(debug, TRACE_GROUP,
            "Bus %d: state machine transition %s -> %s",
            busno,
            bus_status_state_name(ctx->state),
            bus_status_state_name(transition->next_state));
      SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d: state machine transition %s -> %s",
              busno,
              bus_status_state_name(ctx->state),
              bus_status_state_name(transition->next_state));
      ctx->state = transition->next_state;
      ctx->state_start_nanos = now;
      ctx->last_recheck_nanos = 0;
   }

   if (snapshot->drm_status || snapshot->drm_dpms) {
      g_free(ctx->sysfs_status);
      ctx->sysfs_status = g_strdup(snapshot->drm_status);
      g_free(ctx->sysfs_dpms);
      ctx->sysfs_dpms = g_strdup(snapshot->drm_dpms);
   }

   if (ctx->state == BUS_ST_RECHECKING) {
       uint32_t elapsed_ms = NANOS2MILLIS(now - ctx->state_start_nanos);
       // Rate limit DDC probes to 1 second intervals (matching previous dw_recheck.c logic)
       if (now - ctx->last_recheck_nanos >= MILLIS2NANOS(1000)) {
           ctx->last_recheck_nanos = now;
           Display_Ref * dref = GET_DREF_BY_BUSNO(busno, false);
           if (!dref && snapshot->businfo) {
               dref = dw_add_display_by_businfo(snapshot->businfo);
           }
           
           if (dref && !snapshot->ddc_working) {
              DBGTRC(debug, TRACE_GROUP, "Bus %d: triggering DDC probe (elapsed %u ms)", busno, elapsed_ms);
              // Release global lock for slow DDC probe to enable parallel health checks
              g_mutex_unlock(&master_dw_mutex);
              dref_lock(dref);
              dref->flags &= ~(DREF_DDC_COMMUNICATION_WORKING | DREF_DDC_COMMUNICATION_CHECKED | DREF_DDC_BUSY);
              Error_Info * err = ddc_initial_checks_by_dref(dref, false);
              dref_unlock(dref);
              g_mutex_lock(&master_dw_mutex);
              ERRINFO_FREE_WITH_REPORT(err, is_report_ddc_errors_enabled());
           }
       }
   }

   if (transition->emit_connected) {
      Display_Ref * dref = GET_DREF_BY_BUSNO(busno, false);
      if (dref) {
          bool ddc_working = (dref->flags & DREF_DDC_COMMUNICATION_WORKING);
          SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d CONNECTED (model: %s, ddc_working: %s)",
                  busno, dref->pedid ? dref->pedid->model_name : "N/A", sbool(ddc_working));
          
          if (ddc_working) {
              dref->dispno = ++dispno_max;
          }
          
          dw_emit_or_queue_display_status_event(
             DDCA_EVENT_DISPLAY_CONNECTED,
             dref->drm_connector,
             dref,
             dref->io_path,
             NULL);
          if (ddc_working) {
             dw_emit_or_queue_display_status_event(
                DDCA_EVENT_DDC_ENABLED,
                dref->drm_connector,
                dref,
                dref->io_path,
                NULL);
          }
          ddc_syslog_all_display_refs("After display connected");
      }
   }
   if (transition->emit_disconnected) {
      I2C_Bus_Info *businfo = i2c_find_bus_info_by_busno(busno);
      if (businfo) {
         SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d DISCONNECTED (status: %s, dpms: %s)",
                 busno, ctx->sysfs_status ? ctx->sysfs_status : "unknown",
                 ctx->sysfs_dpms ? ctx->sysfs_dpms : "unknown");
         Display_Ref *removed_dref = dw_remove_display_by_businfo(businfo);
         if (removed_dref) {
            dw_emit_or_queue_display_status_event(
               DDCA_EVENT_DISPLAY_DISCONNECTED,
               removed_dref->drm_connector,
               removed_dref,
               removed_dref->io_path,
               NULL);
            ddc_syslog_all_display_refs("After display disconnected");
         }
      }
   }
}

/* ============================================================
 * MAIN ENTRY (now deterministic orchestration)
 * ============================================================ */

/** Iterates through all potential DDC/CI buses and updates their state machines.
 * 
 *  @param  target_bus  The specific bus number to update (0-255). 
 *                      If -1, performs a scan of all relevant buses.
 */
void dw_update_bus_state_machine(int target_bus)
{
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "target_bus=%d, thread_id="PRItid, target_bus, TID());
   uint64_t now = cur_monotonic_nanosec();

   if (target_bus == -1) {
      // Debounce delay to let sysfs/drivers settle during full discovery
      SLEEP_MILLIS_SIMPLE(100);
      last_bus_scan_nanos = cur_monotonic_nanosec();
   }

   bool targeted_scan = (target_bus != -1);
   int start = (target_bus >= 0) ? target_bus : 0;
   int end   = (target_bus >= 0) ? target_bus + 1 : 256;

   for (int i = start; i < end; i++) {
      if (terminate_watch_thread)
         break;

      Bus_Machine_Context *ctx = &bus_status_machines[i];
      Bus_Status_State current_state;
      bool unstable_bus;

      // Access shared context state under lock
      g_mutex_lock(&master_dw_mutex);
      current_state = ctx->state;
      unstable_bus = ctx->unstable_bus;
      g_mutex_unlock(&master_dw_mutex);

      // If we're not watching laptops, and this is a known laptop bus, skip it.
      if (!watch_laptops) {
         I2C_Bus_Info * cached_businfo = i2c_find_bus_info_by_busno(i);
         if (cached_businfo && (cached_businfo->flags & I2C_BUS_LAPTOP))
            continue;
      }

      Bus_Snapshot snapshot;
      // Slow I/O (Identity Verification via EDID) performed outside global lock
      snapshot_hardware(i, &snapshot, current_state, targeted_scan);

      g_mutex_lock(&master_dw_mutex);
      // Determine instability status once if not already known.
      if (snapshot.hardware_present && ctx->state == BUS_ST_EMPTY) {
         char fn[64];
         g_snprintf(fn, sizeof(fn), "/sys/bus/i2c/devices/i2c-%d/name", i);
         char *bus_name = file_get_first_line(fn, false);
         ctx->unstable_bus = is_unstable_i2c_bus(i, bus_name);
         SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d (%s): Detected unstable_bus = %s", i, bus_name ? bus_name : "unknown", sbool(ctx->unstable_bus));
         free(bus_name);
         unstable_bus = ctx->unstable_bus;
      }

      Bus_Policy policy = policy_eval(i, &snapshot, unstable_bus);
      uint32_t elapsed_ms = NANOS2MILLIS(now - ctx->state_start_nanos);

      Bus_Transition transition = step_machine(ctx->state, elapsed_ms, &snapshot, &policy);

      // State transition and result application (side effects) under global lock
      apply_transition(i, ctx, &transition, &snapshot, &policy);
      g_mutex_unlock(&master_dw_mutex);

      // Cleanup strings allocated in snapshot_hardware
      g_free(snapshot.drm_status);
      g_free(snapshot.drm_dpms);
   }
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}

/* ============================================================
 * Synchronization and Thread Tracking
 * ============================================================ */

/** Synchronizes the internal state machine with the current global Display_Ref list.
 * 
 *  Used after a full library rescan to ensure the state machine starts in the 
 *  READY state for displays already known to the library.
 */
void dw_sync_bus_state_machine_with_current_displays() {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");

   dw_clear_bus_state_machine();
   g_mutex_lock(&all_display_refs_mutex);
   if (all_display_refs) {
      for (int i = 0; i < all_display_refs->len; i++) {
         Display_Ref *dref = g_ptr_array_index(all_display_refs, i);
         if (dref && !dref->disconnected && dref->io_path.io_mode == DDCA_IO_I2C) {
            int busno = dref->io_path.path.i2c_busno;
            if (busno >= 0 && busno < 256) {
               bool is_laptop = false;
               I2C_Bus_Info *businfo = i2c_find_bus_info_by_busno(busno);
               if (businfo && (businfo->flags & I2C_BUS_LAPTOP)) {
                  is_laptop = true;
               }
               if (is_laptop && !watch_laptops) {
                  continue;
               }

               bus_status_machines[busno].state = BUS_ST_READY;
               bus_status_machines[busno].state_start_nanos = cur_monotonic_nanosec();
               bus_status_machines[busno].unstable_bus = !is_laptop && is_unstable_i2c_bus(busno, NULL);
               DBGTRC(debug, TRACE_GROUP, "Synced Bus %d to READY", busno);
            }
         }
      }
   }
   g_mutex_unlock(&all_display_refs_mutex);

   // Also sync laptop displays that are already identified but not in all_display_refs
   if (all_i2c_buses) {
      for (int i = 0; i < all_i2c_buses->len; i++) {
         I2C_Bus_Info *businfo = g_ptr_array_index(all_i2c_buses, i);
         if (businfo && (businfo->flags & I2C_BUS_LAPTOP) && watch_laptops) {
            int busno = businfo->busno;
            if (busno >= 0 && busno < 256) {
               bus_status_machines[busno].state = BUS_ST_READY;
               bus_status_machines[busno].state_start_nanos = cur_monotonic_nanosec();
               bus_status_machines[busno].unstable_bus = is_unstable_i2c_bus(busno, NULL);
               DBGTRC(debug, TRACE_GROUP, "Synced laptop bus %d to READY", busno);
            }
         }
      }
   }
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}

static GMutex active_callback_threads_mutex;
static GHashTable *active_callback_threads = NULL;

/** Records a thread as actively executing a user callback.
 *  @param pthread The thread handle.
 */
void record_active_callback_thread(GThread *pthread) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "pthread=%p", pthread);

   g_mutex_lock(&active_callback_threads_mutex);
   if (!active_callback_threads)
      active_callback_threads = g_hash_table_new(g_direct_hash, g_direct_equal);
   g_hash_table_add(active_callback_threads, pthread);
   g_mutex_unlock(&active_callback_threads_mutex);

   DBGTRC_DONE(debug, TRACE_GROUP, "pthread=%p", pthread);
}

/** Removes a thread from the active callback registry.
 *  @param pthread The thread handle.
 */
void remove_active_callback_thread(GThread *pthread) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "pthread=%p", pthread);

   g_mutex_lock(&active_callback_threads_mutex);
   if (active_callback_threads) {
      g_hash_table_remove(active_callback_threads, pthread);
   }
   g_mutex_unlock(&active_callback_threads_mutex);

   DBGTRC_DONE(debug, TRACE_GROUP, "pthread=%p", pthread);
}

/** Returns the count of threads currently executing user callbacks.
 *  @return The number of active callback threads.
 */
int active_callback_thread_ct() {
   int ct = 0;
   g_mutex_lock(&active_callback_threads_mutex);
   if (active_callback_threads)
      ct = g_hash_table_size(active_callback_threads);
   g_mutex_unlock(&active_callback_threads_mutex);
   return ct;
}

/* =========================
 * Initialization
 * ========================= */

/** Initializes RTTI, mutexes, and global state for the common display watch logic.
 */
void init_dw_common() {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");

   RTTI_ADD_FUNC(bus_status_state_name);
   RTTI_ADD_FUNC(dw_calc_watch_loop_millisec);
   RTTI_ADD_FUNC(dw_split_sleep);
   RTTI_ADD_FUNC(dw_free_watch_displays_data);
   RTTI_ADD_FUNC(dw_new_callback_displays_data);
   RTTI_ADD_FUNC(dw_free_callback_displays_data);
   RTTI_ADD_FUNC(dw_emit_deferred_events);

   RTTI_ADD_FUNC(dw_update_bus_state_machine);
   RTTI_ADD_FUNC(dw_clear_bus_state_machine);
   RTTI_ADD_FUNC(dw_has_any_transitional_bus_machines);
   RTTI_ADD_FUNC(dw_sync_bus_state_machine_with_current_displays);

   RTTI_ADD_FUNC(record_active_callback_thread);
   RTTI_ADD_FUNC(remove_active_callback_thread);
   RTTI_ADD_FUNC(active_callback_thread_ct);

   g_mutex_init(&master_dw_mutex);
   g_mutex_init(&active_callback_threads_mutex);

   dw_clear_bus_state_machine();

   DBGTRC_DONE(debug, TRACE_GROUP, "");
}

/* ============================================================
 * Remaining functions unchanged (logically safe)
 * ============================================================ */

/** Checks if any bus is currently in a transitional state (Attaching or Detaching).
 *  @return true if at least one bus machine is not in a stable state.
 */
bool dw_has_any_transitional_bus_machines()
{
   for (int i = 0; i < 256; i++) {
      if (bus_status_machines[i].state == BUS_ST_ATTACHING ||
          bus_status_machines[i].state == BUS_ST_DETACHING ||
          bus_status_machines[i].state == BUS_ST_RECHECKING)
         return true;
   }
   return false;
}

/** Checks if any active (non-disconnected) Display_Ref is in an invalid state 
 *  (e.g. DDC not yet verified).
 *  @return true if at least one such Display_Ref exists.
 */
bool dw_has_any_invalid_active_nonlaptop_displays()
{
   bool result = false;
   g_mutex_lock(&all_display_refs_mutex);
   if (all_display_refs) {
      for (int i = 0; i < all_display_refs->len; i++) {
         Display_Ref * dref = g_ptr_array_index(all_display_refs, i);
         if (dref && !dref->disconnected && dref->dispno <= 0) {
            I2C_Bus_Info * businfo = dref->detail;
            if (businfo && !(businfo->flags & I2C_BUS_LAPTOP)) {
               result = true;
               break;
            }
         }
      }
   }
   g_mutex_unlock(&all_display_refs_mutex);
   return result;
}

/** Resets all bus state machines to the EMPTY state.
 */
void dw_clear_bus_state_machine()
{
   for (int i = 0; i < 256; i++) {
      g_free(bus_status_machines[i].sysfs_status);
      g_free(bus_status_machines[i].sysfs_dpms);
      bus_status_machines[i].sysfs_status = NULL;
      bus_status_machines[i].sysfs_dpms = NULL;
      bus_status_machines[i].state = BUS_ST_EMPTY;
      bus_status_machines[i].state_start_nanos = 0;
      bus_status_machines[i].last_recheck_nanos = 0;
   }
}