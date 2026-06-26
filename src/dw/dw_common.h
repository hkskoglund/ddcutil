/** @file dw_common.h */

// Copyright (C) 2018-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DW_COMMON_H_
#define DW_COMMON_H_

#include <stdbool.h>
#include <stdint.h>
#include <glib.h>
#include <gio/gio.h>
#include <stdatomic.h>
#include <sys/types.h>

#include "util/data_structures.h"
#include "util/linux_util.h"
#include "base/displays.h"
#include "base/parms.h"

#ifdef USE_X11
#include "dw_xevent.h"
#endif

typedef enum Bus_Status_State {
    BUS_ST_EMPTY,
    BUS_ST_ATTACHING,
    BUS_ST_READY,
    BUS_ST_DETACHING,
    BUS_ST_RECHECKING,
} Bus_Status_State;

typedef struct Bus_Machine_Context {
    Bus_Status_State state;
    uint64_t         state_start_nanos;
    uint64_t         last_recheck_nanos;
    bool             unstable_bus;
    char * sysfs_status;
    char * sysfs_dpms;
} Bus_Machine_Context;

/** Consolidates global mutable state for the display-watch subsystem. */
typedef struct dw_context_s {
    Bus_Machine_Context machines[I2C_BUS_MAX];
    
    // Timing configuration
    uint16_t udev_loop_ms;
    uint16_t poll_loop_ms;
    uint16_t xevent_loop_ms;
    int      retry_sleep_factor_ms;
    
    // Atomic flags
    _Atomic bool     is_sleeping;
    _Atomic bool     resume_scan_needed;
    _Atomic uint64_t last_scan_nanos;
    
    bool             enable_laptop_watch;
    GCancellable * watch_cancellable;
    
    // Protected by mutex
    GMutex           mutex;
    GHashTable * active_threads; 
} DW_Context;

/** Captures the hardware state for logic evaluation. */
typedef struct Bus_Snapshot {
    bool hardware_present;
    I2C_Bus_Info *businfo;
    bool is_laptop;
    bool dref_exists;
    bool ddc_working;
    char *drm_status; // Dynamically allocated; caller must free
    char *drm_dpms;   // Dynamically allocated; caller must free
} Bus_Snapshot;

typedef struct Bus_Transition {
    Bus_Status_State next_state;
    bool emit_connected;
    bool emit_disconnected;
} Bus_Transition;

#define WATCH_DISPLAYS_DATA_MARKER "WDDM"
typedef struct Watch_Displays_Data {
    char                    marker[4];
    DW_Context * ctx;
    pid_t                   main_process_id;
    pid_t                   main_thread_id;
    DDCA_Display_Event_Class event_classes;
    DDC_Watch_Mode          watch_mode;
    int                     watch_loop_millisec;
#ifdef USE_X11
    XEvent_Data * evdata;
#endif
    Bit_Set_256             prev_existing_buses;
} Watch_Displays_Data;

extern DW_Context dw_ctx;

void init_dw_common(void);
const char * bus_status_state_name(Bus_Status_State state);

// Timing & Lifecycle
uint32_t dw_calc_watch_loop_millisec(DW_Context *ctx, DDC_Watch_Mode watch_mode);
uint32_t dw_split_sleep(DW_Context *ctx, int watch_loop_millisec);
void dw_free_watch_displays_data(Watch_Displays_Data *wdd);

// State Machine
Bus_Transition dw_step_bus_machine(
      DW_Context *ctx,
      Bus_Status_State state,
      uint32_t elapsed_ms,
      const Bus_Snapshot *snapshot,
      bool unstable_bus);

void dw_update_bus_state_machine(DW_Context *ctx, int target_bus, bool force);
bool dw_has_any_transitional_bus_machines(DW_Context *ctx);
void dw_clear_bus_state_machine(DW_Context *ctx);
void dw_sync_bus_state_machine_with_current_displays(DW_Context *ctx);

// Thread Tracking
void record_active_callback_thread(DW_Context *ctx, GThread* thread);
void remove_active_callback_thread(DW_Context *ctx, GThread* thread);

#endif /* DW_COMMON_H_ */