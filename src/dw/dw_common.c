/** @file dw_common.c
 *
 * Refactored state machine version.
 *
 * This implementation minimizes thread usage by handling the recheck logic
 * for non-responsive monitors synchronously within the watch loop using the
 * BUS_ST_RECHECKING state, eliminating the need for dedicated background 
 * recheck threads.
 */

// Copyright (C) 2018-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"
#include "public/ddcutil_types.h"

/** \cond */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <glib.h>
#include <gio/gio.h>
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
#include "util/sysfs_filter_functions.h"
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

#include "dw_common.h"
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

/* =========================
 * Trace
 * ========================= */

static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

/* =========================
 * Global state
 * ========================= */

DW_Context dw_ctx = {
   .udev_loop_ms = DEFAULT_UDEV_WATCH_LOOP_MILLISEC,
   .poll_loop_ms = DEFAULT_POLL_WATCH_LOOP_MILLISEC,
   .xevent_loop_ms = DEFAULT_XEVENT_WATCH_LOOP_MILLISEC,
   .retry_sleep_factor_ms = WATCH_RETRY_THREAD_SLEEP_FACTOR_MILLISEC,
   .is_sleeping = false,
   .resume_scan_needed = false,
   .watch_cancellable = NULL,
   .last_scan_nanos = 0,
   .enable_laptop_watch = false,
   .active_threads = NULL,
};

typedef enum {
   PROBE_REQUIRED,
   PROBE_ASSUME_PRESENT,
   PROBE_ASSUME_ABSENT,
} Probe_Mode;

typedef struct {
    Probe_Mode mode;
    bool refresh_businfo;
    bool hardware_responsive;
} Probe_Result;

typedef struct {
    Bus_Transition transition;
    bool perform_recheck;
    uint32_t elapsed_ms;
} Bus_Pipeline_Result;

#define DW_STABILIZATION_MS_DP_AUX 3000    // for unstable/slow buses
#define DW_STABILIZATION_MS_STANDARD 1500  // for typical buses

/* =========================
 * Utilities
 * ========================= */

/** Returns a string representation of a Bus_Status_State.
 * * @param  state  The state to convert.
 * @return A constant string representing the state name.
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
 * * @param  watch_mode  The current watch mode (Udev, Xevent, or Poll).
 * @return The loop interval in milliseconds.
 */
uint32_t dw_calc_watch_loop_millisec(DW_Context *ctx, DDC_Watch_Mode watch_mode) {
   switch (watch_mode) {
   case Watch_Mode_Udev:   return ctx->udev_loop_ms;
   case Watch_Mode_Xevent: return ctx->xevent_loop_ms;
   case Watch_Mode_Poll:   return ctx->poll_loop_ms;
   default:
      PROGRAM_LOGIC_ERROR("Unexpected or unresolved watch_mode: %d", watch_mode);
      return DEFAULT_POLL_WATCH_LOOP_MILLISEC;
   }
}

/** Performs a sleep that can be interrupted by the termination signal.
 * * @param  watch_loop_millisec  Total desired sleep time.
 * @return The actual number of milliseconds slept.
 */
uint32_t dw_split_sleep(DW_Context *ctx, int watch_loop_millisec) {
   assert(watch_loop_millisec > 0);
   
   if (ctx->watch_cancellable) {
       GPollFD poll_fd;
       if (g_cancellable_make_pollfd(ctx->watch_cancellable, &poll_fd)) {
           g_poll(&poll_fd, 1, watch_loop_millisec);
       } else {
           g_usleep(watch_loop_millisec * 1000);
       }
   }

   return watch_loop_millisec;
}

/* =========================
 * Data Management
 * ========================= */

/** Frees a Watch_Displays_Data structure and associated X11 resources.
 * @param wdd Pointer to the structure to free.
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

/* ============================================================
 * LAYER 1 — Hardware Snapshot Layer (PURE READS)
 * ============================================================ */

static bool is_unstable_i2c_bus(int busno, I2C_Bus_Info *businfo)
{
   if (!businfo) {
      businfo = i2c_find_bus_info_by_busno(busno);
   }

   if (businfo) {
      if (businfo->flags & I2C_BUS_DPAUX) {
         return true;
      }
      if (businfo->drm_connector_name && (ascii_strcasestr(businfo->drm_connector_name, "aux") != NULL || 
                                          strstr(businfo->drm_connector_name, "DPMST") != NULL)) {
         return true;
      }
   }

   // Fallback to sysfs only if connector mapping metadata is unavailable
   char fn[64];
   g_snprintf(fn, sizeof(fn), "/sys/bus/i2c/devices/i2c-%d/name", busno);
   char *name = file_get_first_line(fn, false);
   bool result = false;
   if (name) {
      result = (ascii_strcasestr(name, "aux") != NULL || strstr(name, "DPMST") != NULL);
      free(name);
   }
   return result;
}

static bool in_post_resume_window(void)
{
   uint64_t elapsed_resume_ns =
      ldbus_elapsed_since_resume_from_sleep_ns();

   return (elapsed_resume_ns != UINT64_MAX &&
           NANOS2MILLIS(elapsed_resume_ns) < post_resume_delay_millisec);
}


static Probe_Mode determine_probe_mode(
      const I2C_Bus_Info *businfo,
      Bus_Status_State current_state,
      bool force_ddc_probe,
      Bus_Snapshot *snapshot)
{
   if (!businfo || !businfo->drm_connector_name)
      return PROBE_REQUIRED;

   if (force_ddc_probe)
      possibly_write_detect_to_status_by_businfo((I2C_Bus_Info*) businfo);

   snapshot->drm_status = I2C_GET_DRM_STATUS(businfo);
   snapshot->drm_dpms   = I2C_GET_DRM_DPMS(businfo);

   const char *status = snapshot->drm_status;
   if (!status)
      return PROBE_REQUIRED;

   if (streq(status, "disconnected") &&
       !force_ddc_probe &&
       current_state != BUS_ST_ATTACHING &&
       !in_post_resume_window())
   {
      return PROBE_ASSUME_ABSENT;
   }

   if (streq(status, "connected") &&
       current_state == BUS_ST_READY &&
       !force_ddc_probe)
   {
      return PROBE_ASSUME_PRESENT;
   }

   return PROBE_REQUIRED;
}


static bool perform_probe(
      DW_Context *ctx,
      int busno,
      I2C_Bus_Info *businfo)
{
   if (!ctx->enable_laptop_watch &&
       businfo &&
       (businfo->flags & I2C_BUS_LAPTOP))
   {
      return false;
   }

   return i2c_edid_exists(busno);
}

static Probe_Result evaluate_probe(
    DW_Context *ctx,
    I2C_Bus_Info *businfo,
    Bus_Status_State current_state,
    Bus_Snapshot *snapshot,
    int busno,
    bool force_ddc_probe)
{
    Probe_Result r = {
        .mode = PROBE_REQUIRED,
        .refresh_businfo = false,
        .hardware_responsive = false
    };

    Probe_Mode mode =
        determine_probe_mode(
            businfo,
            current_state,
            force_ddc_probe,
            snapshot);

    r.mode = mode;

    switch (mode) {

    case PROBE_ASSUME_PRESENT:
        r.hardware_responsive = true;
        break;

    case PROBE_ASSUME_ABSENT:
        r.hardware_responsive = false;
        break;

    case PROBE_REQUIRED:
        r.hardware_responsive =
            perform_probe(ctx, busno, businfo);

        r.refresh_businfo = r.hardware_responsive;
        break;
    }

    return r;
}

/** Captures the current hardware state for a specific I2C bus.
 * * @param  busno     The bus to check.
 * @param  snapshot  Output structure to fill with hardware details.
 * @param  force_ddc_probe If true, bypass sysfs status optimizations.
 */
void dw_snapshot_hardware(
    DW_Context *ctx,
    int busno,
    Bus_Snapshot *snapshot,
    Bus_Status_State current_state,
    bool force_ddc_probe)
{
    memset(snapshot, 0, sizeof(Bus_Snapshot));

    bool hardware_exists = i2c_device_exists(busno);

    I2C_Bus_Info *businfo = NULL;

    if (hardware_exists) {

        businfo = i2c_find_bus_info_by_busno(busno);

        Probe_Result result =
            evaluate_probe(
                ctx,
                businfo,
                current_state,
                snapshot,
                busno,
                force_ddc_probe);

        if (!hardware_exists || !result.hardware_responsive) {

            snapshot->businfo = NULL;
            snapshot->hardware_present = false;

        } else {

            if (result.refresh_businfo) {
                businfo = i2c_get_and_check_bus_info(busno);
            }

            snapshot->businfo = businfo;

            snapshot->hardware_present =
                (businfo && businfo->edid != NULL);
        }
    }

    snapshot->is_laptop =
        (snapshot->businfo &&
         (snapshot->businfo->flags & I2C_BUS_LAPTOP));

    Display_Ref *dref =
        GET_DREF_BY_BUSNO(busno, false);

    if (dref) {
       Display_Ref_Snapshot dref_state;
       dref_snapshot(dref, &dref_state);
       snapshot->dref_exists = !dref_state.disconnected;
       snapshot->ddc_working =
          (dref_state.flags & DREF_DDC_COMMUNICATION_WORKING);
       dref_snapshot_clear(&dref_state);
    }

    if (dref)
        dref_unref(dref);
}

/* ============================================================
 * LAYERS 2 & 3 — Unified Pure Policy & State Machine
 * ============================================================ */

/** Implements the pure state transition logic combined with evaluation policy.
 * * @param  state        Current machine state.
 * @param  elapsed_ms   Milliseconds elapsed in current state.
 * @param  snapshot     Current hardware status snapshot.
 * @param  unstable_bus Checked topology flag indicating a slow/unstable connection.
 * @return A transition object describing the next state and required side effects.
 */
Bus_Transition dw_step_bus_machine(
      DW_Context *ctx,
      Bus_Status_State state,
      uint32_t elapsed_ms,
      const Bus_Snapshot *snapshot,
      bool unstable_bus)
{
   // Policy filtering: Immediately drop tracking if the bus configuration is ignored
   if (!ctx->enable_laptop_watch && snapshot->is_laptop) {
      return (Bus_Transition){ .next_state = BUS_ST_EMPTY };
   }

   int stabilization_ms = unstable_bus ? DW_STABILIZATION_MS_DP_AUX : DW_STABILIZATION_MS_STANDARD;
   Bus_Transition transition = { .next_state = state };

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
          } else if (elapsed_ms >= stabilization_ms) {
              transition.next_state = BUS_ST_READY;
              transition.emit_connected = true;
          }
       }
       break;

   case BUS_ST_READY:
      if (!snapshot->hardware_present)
         transition.next_state = BUS_ST_DETACHING;
      else if (!snapshot->dref_exists)
         transition.next_state = BUS_ST_ATTACHING;
      break;

   case BUS_ST_DETACHING:
      if (snapshot->hardware_present) {
         transition.next_state = BUS_ST_READY;
      } else if (elapsed_ms >= stabilization_ms) {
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

/** Updates the internal state machine context for a bus.
 *  This function is fast and must be called while holding the DW_Context mutex.
 */
static void update_bus_state(int busno,
                             Bus_Machine_Context *ctx,
                             const Bus_Transition *transition,
                             const Bus_Snapshot *snapshot)
{
   uint64_t now = cur_monotonic_nanosec();

   if (transition->next_state != ctx->state) {
      SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d: state machine transition %s -> %s",
              busno, bus_status_state_name(ctx->state), bus_status_state_name(transition->next_state));
      ctx->state = transition->next_state;
      ctx->state_start_nanos = now;
      ctx->last_recheck_nanos = 0;
   }

   if (snapshot->drm_status) {
      g_free(ctx->sysfs_status);
      ctx->sysfs_status = g_strdup(snapshot->drm_status);
   }
   if (snapshot->drm_dpms) {
      g_free(ctx->sysfs_dpms);
      ctx->sysfs_dpms = g_strdup(snapshot->drm_dpms);
   }
}

/** Performs hardware I/O and emits events based on a transition.
 *  This function may be slow and must be called WITHOUT holding the DW_Context mutex.
 */
static void execute_bus_actions(int busno,
                                DW_Context *dw_subsystem_ctx,
                                Bus_Machine_Context *ctx,
                                const Bus_Transition *transition,
                                const Bus_Snapshot *snapshot,
                                bool perform_recheck)
{
   bool debug = false;

   if (perform_recheck) {
       uint64_t now = cur_monotonic_nanosec();
       uint32_t elapsed_ms = NANOS2MILLIS(now - ctx->state_start_nanos);
       Display_Ref * dref = GET_DREF_BY_BUSNO(busno, false);
       if (!dref && snapshot->businfo) {
           dref = dw_add_display_by_businfo(snapshot->businfo);
       }
       
       if (dref && !snapshot->ddc_working) {
          DBGTRC(debug, TRACE_GROUP, "Bus %d: triggering DDC probe (elapsed %u ms)", busno, elapsed_ms);
          Error_Info * err = ddc_initial_checks_by_dref(dref, false);
          ERRINFO_FREE_WITH_REPORT(err, is_report_ddc_errors_enabled());
       }
       if (dref) dref_unref(dref);
   }

   if (transition->emit_connected) {
      Display_Ref * dref = GET_DREF_BY_BUSNO(busno, false);
      if (!dref && snapshot->businfo) {
          dref = dw_add_display_by_businfo(snapshot->businfo);
      }
      if (dref) {
         bool ddc_working = false;
         char *model_name = NULL;
         char *drm_connector = NULL;
         DDCA_IO_Path io_path;

         dref_lock(dref);
         ddc_working = (dref->flags & DREF_DDC_COMMUNICATION_WORKING);
         if (dref->pedid && dref->pedid->model_name[0]) {
            model_name = g_strdup(dref->pedid->model_name);
         }
         if (dref->drm_connector) {
            drm_connector = g_strdup(dref->drm_connector);
         }
         io_path = dref->io_path;
         if (ddc_working) {
            dref->dispno = ++dispno_max;
         }
         dref_unlock(dref);

          SYSLOG2(DDCA_SYSLOG_NOTICE, "Bus %d CONNECTED (model: %s, ddc_working: %s)",
               busno, model_name ? model_name : "N/A", sbool(ddc_working));
          dw_emit_display_status_event(
            dw_subsystem_ctx, DDCA_EVENT_DISPLAY_CONNECTED, drm_connector, dref, io_path);
          if (ddc_working) {
             dw_emit_display_status_event(
              dw_subsystem_ctx, DDCA_EVENT_DDC_ENABLED, drm_connector, dref, io_path);
          }
         g_free(model_name);
         g_free(drm_connector);
          dref_unref(dref);
          ddc_syslog_all_display_refs(dw_subsystem_ctx, "After display connected");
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
              char *drm_connector = NULL;
              DDCA_IO_Path io_path;

              dref_lock(removed_dref);
              if (removed_dref->drm_connector) {
                 drm_connector = g_strdup(removed_dref->drm_connector);
              }
              io_path = removed_dref->io_path;
              dref_unlock(removed_dref);

            dw_emit_display_status_event(
                 dw_subsystem_ctx, DDCA_EVENT_DISPLAY_DISCONNECTED, drm_connector, removed_dref, io_path);
              g_free(drm_connector);
            dref_unref(removed_dref);
            ddc_syslog_all_display_refs(dw_subsystem_ctx, "After display disconnected");
         }
      }
   }
}

static bool filter_bus(
    DW_Context *ctx,
    int bus,
    int target_bus,
    Bit_Set_256 existing)
{
    Bus_Machine_Context *m = &ctx->machines[bus];

    if ((target_bus == -1 &&
         !bs256_contains(existing, bus) &&
         m->state == BUS_ST_EMPTY))
        return false;

    if (i2c_bus_is_excluded(bus))
        return false;

    I2C_Bus_Info *info = i2c_find_bus_info_by_busno(bus);

    if (!ctx->enable_laptop_watch &&
        info &&
        (info->flags & I2C_BUS_LAPTOP))
        return false;

    return true;
}

static bool capture_snapshot(
    DW_Context *ctx,
    int bus,
    bool force,
    Bus_Snapshot *out)
{
    memset(out, 0, sizeof(*out));

    Bus_Status_State state;

    g_mutex_lock(&ctx->mutex);
    state = ctx->machines[bus].state;
    g_mutex_unlock(&ctx->mutex);

    dw_snapshot_hardware(ctx, bus, out, state, force);

    return true;
}

static void free_snapshot(Bus_Snapshot *snapshot)
{
    if (!snapshot)
        return;

    g_free(snapshot->drm_status);
    g_free(snapshot->drm_dpms);

    snapshot->drm_status = NULL;
    snapshot->drm_dpms = NULL;
}

static Bus_Pipeline_Result compute_transition(
    DW_Context *ctx,
    int bus,
    uint64_t now,
    const Bus_Snapshot *snap)
{
    Bus_Pipeline_Result r = {0};

    Bus_Machine_Context *m = &ctx->machines[bus];

    if (snap->hardware_present &&
        m->state == BUS_ST_EMPTY &&
        m->state_start_nanos == 0)
    {
        m->unstable_bus =
            is_unstable_i2c_bus(bus, snap->businfo);
    }

    r.elapsed_ms =
        NANOS2MILLIS(now - m->state_start_nanos);

    r.transition =
        dw_step_bus_machine(ctx, m->state, r.elapsed_ms,
                            snap, m->unstable_bus);

    /* recheck logic moved here (no side effects yet) */
    r.perform_recheck =
        (r.transition.next_state == BUS_ST_RECHECKING) &&
        !snap->ddc_working &&
        (now - m->last_recheck_nanos >= MILLIS2NANOS(1000));

    return r;
}

static void apply_and_emit(
    DW_Context *dw,
    int bus,
    const Bus_Snapshot *snap,
    const Bus_Pipeline_Result *r)
{
    Bus_Machine_Context *m = &dw->machines[bus];

    g_mutex_lock(&dw->mutex);

    if (r->perform_recheck)
        m->last_recheck_nanos = cur_monotonic_nanosec();

    update_bus_state(bus, m, &r->transition, snap);

    g_mutex_unlock(&dw->mutex);

    execute_bus_actions(bus, dw, m,
                        &r->transition,
                        snap,
                        r->perform_recheck);
}

/* ============================================================
 * MAIN ENTRY (Flattened & Optimized Orchestration Loop)
 * ============================================================ */

/** Iterates through all potential DDC/CI buses and updates their state machines.
 * * @param  target_bus  The specific bus number to update (0-255). 
 * If -1, performs a scan of all relevant buses.
 */
void dw_update_bus_state_machine(DW_Context *ctx, int target_bus, bool force)
{
    uint64_t scan_now = cur_monotonic_nanosec();

    if (target_bus == -1) {
        SLEEP_MILLIS_SIMPLE(100);
        ctx->last_scan_nanos = scan_now;
    }

    Bit_Set_256 existing =
        (target_bus == -1)
        ? dw_get_present_i2c_buses()
        : EMPTY_BIT_SET_256;

    int start = (target_bus >= 0) ? target_bus : 0;
    int end   = (target_bus >= 0) ? target_bus + 1 : I2C_BUS_MAX;

    for (int bus = start; bus < end; bus++) {

        if (g_cancellable_is_cancelled(ctx->watch_cancellable))
            break;

        if (!filter_bus(ctx, bus, target_bus, existing))
            continue;

        Bus_Snapshot snap;
        if (!capture_snapshot(ctx, bus, force, &snap))
            continue;

        scan_now = cur_monotonic_nanosec();

        Bus_Pipeline_Result r =
            compute_transition(ctx, bus, scan_now, &snap);

        apply_and_emit(ctx, bus, &snap, &r);
        free_snapshot(&snap);
    }
}

/* ============================================================
 * Synchronization and Thread Tracking
 * ============================================================ */

/** Synchronizes the internal state machine with the current global Display_Ref list.
 */
void dw_sync_bus_state_machine_with_current_displays(DW_Context *ctx) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");

   dw_clear_bus_state_machine(ctx);
   g_mutex_lock(&all_display_refs_mutex);
   if (all_display_refs) {
      for (int i = 0; i < all_display_refs->len; i++) {
         Display_Ref *dref = g_ptr_array_index(all_display_refs, i);
         bool disconnected = true;
         DDCA_IO_Path io_path = {0};

         if (dref) {
            Display_Ref_Snapshot dref_state;
            dref_snapshot(dref, &dref_state);
            disconnected = dref_state.disconnected;
            io_path = dref_state.io_path;
            dref_snapshot_clear(&dref_state);
         }

         if (dref && !disconnected && io_path.io_mode == DDCA_IO_I2C) {
            int busno = io_path.path.i2c_busno;
            if (busno >= 0 && busno < I2C_BUS_MAX) {
               bool is_laptop = false;
               I2C_Bus_Info *businfo = i2c_find_bus_info_by_busno(busno);
               if (businfo && (businfo->flags & I2C_BUS_LAPTOP)) {
                  is_laptop = true;
               }
               if (is_laptop && !ctx->enable_laptop_watch) {
                  continue;
               }

               ctx->machines[busno].state = BUS_ST_READY;
               ctx->machines[busno].state_start_nanos = cur_monotonic_nanosec();
               ctx->machines[busno].unstable_bus = !is_laptop && is_unstable_i2c_bus(busno, businfo);
               DBGTRC(debug, TRACE_GROUP, "Synced Bus %d to READY", busno);
            }
         }
      }
   }
   g_mutex_unlock(&all_display_refs_mutex);

   DBGTRC_DONE(debug, TRACE_GROUP, "");
}

void record_active_callback_thread(DW_Context *ctx, GThread *pthread) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "pthread=%p", pthread);

   g_mutex_lock(&ctx->active_threads_mutex);
   if (!ctx->active_threads)
      ctx->active_threads = g_hash_table_new(g_direct_hash, g_direct_equal);
   g_hash_table_add(ctx->active_threads, pthread);
   g_mutex_unlock(&ctx->active_threads_mutex);

   DBGTRC_DONE(debug, TRACE_GROUP, "pthread=%p", pthread);
}

void remove_active_callback_thread(DW_Context *ctx, GThread *pthread) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "pthread=%p", pthread);

   g_mutex_lock(&ctx->active_threads_mutex);
   if (ctx->active_threads) {
      g_hash_table_remove(ctx->active_threads, pthread);
   }
   g_mutex_unlock(&ctx->active_threads_mutex);

   DBGTRC_DONE(debug, TRACE_GROUP, "pthread=%p", pthread);
}

int active_callback_thread_ct(DW_Context *ctx) {
   int ct = 0;
   g_mutex_lock(&ctx->active_threads_mutex);
   if (ctx->active_threads)
      ct = g_hash_table_size(ctx->active_threads);
   g_mutex_unlock(&ctx->active_threads_mutex);
   return ct;
}

/* =========================
 * Initialization & Context Management
 * ========================= */

void init_dw_common() {
   RTTI_ADD_FUNC(bus_status_state_name);
   RTTI_ADD_FUNC(dw_calc_watch_loop_millisec);
   RTTI_ADD_FUNC(dw_split_sleep);
   RTTI_ADD_FUNC(dw_free_watch_displays_data);

   RTTI_ADD_FUNC(dw_update_bus_state_machine);
   RTTI_ADD_FUNC(dw_clear_bus_state_machine);
   RTTI_ADD_FUNC(dw_has_any_transitional_bus_machines);
   RTTI_ADD_FUNC(dw_sync_bus_state_machine_with_current_displays);

   RTTI_ADD_FUNC(record_active_callback_thread);
   RTTI_ADD_FUNC(remove_active_callback_thread);

   g_mutex_init(&dw_ctx.mutex);
   g_mutex_init(&dw_ctx.active_threads_mutex);

   dw_clear_bus_state_machine(&dw_ctx);
}

bool dw_has_any_transitional_bus_machines(DW_Context *ctx)
{
   for (int i = 0; i < I2C_BUS_MAX; i++) {
      if (ctx->machines[i].state == BUS_ST_ATTACHING ||
          ctx->machines[i].state == BUS_ST_DETACHING ||
          ctx->machines[i].state == BUS_ST_RECHECKING)
         return true;
   }
   return false;
}

void dw_clear_bus_state_machine(DW_Context *ctx)
{
   for (int i = 0; i < I2C_BUS_MAX; i++) {
      g_free(ctx->machines[i].sysfs_status);
      g_free(ctx->machines[i].sysfs_dpms);
      ctx->machines[i].sysfs_status = NULL;
      ctx->machines[i].sysfs_dpms = NULL;
      ctx->machines[i].state = BUS_ST_EMPTY;
      ctx->machines[i].state_start_nanos = 0;
      ctx->machines[i].last_recheck_nanos = 0;
   }
}
