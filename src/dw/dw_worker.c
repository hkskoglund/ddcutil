/** @file dw_worker.c */

// Copyright (C) 2024-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"
#include <glib.h>
#include <gio/gio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include "util/data_structures.h"
#include "util/debug_util.h"
#include "base/core.h"
#include "dw_common.h"
#include "dw_poll.h"
#include "dw_worker.h"

static GThreadPool * dw_prober_pool = NULL;
static GMutex        prober_pool_mutex;
static _Atomic bool  bus_probes_pending[I2C_BUS_MAX];
static _Atomic bool  full_scan_is_queued = false;

typedef struct {
   DW_Context *ctx;
   int target_bus;
   bool force;
} DW_Update_Task;

/** Parallel worker that executes the state machine update for a single bus. */
static void dw_prober_worker(gpointer data, gpointer user_data) {
    (void)user_data;
    DW_Update_Task *task = (DW_Update_Task *)data;
    if (!task) return;
    int bus = task->target_bus;
    bool force = task->force;
    
    if (!g_cancellable_is_cancelled(task->ctx->watch_cancellable)) {
        invoke_process_screen_change_event(task->ctx, bus, force);
    }

    if (bus >= 0 && bus < I2C_BUS_MAX) {
        atomic_store(&bus_probes_pending[bus], false);
    }
    free(task);
}

/** Initializes the worker thread pool. */
void dw_worker_init(void) {
    g_mutex_lock(&prober_pool_mutex);
    if (!dw_prober_pool) {
        GError *err = NULL;
        dw_prober_pool = g_thread_pool_new(dw_prober_worker, NULL, 4, FALSE, &err);
        if (!dw_prober_pool) {
            SYSLOG2(DDCA_SYSLOG_ERROR, "Failed to create display watch prober pool: %s", err->message);
            g_error_free(err);
        }
    }
    g_mutex_unlock(&prober_pool_mutex);
}

/** Shuts down the worker thread pool. */
void dw_worker_deinit(void) {
    g_mutex_lock(&prober_pool_mutex);
    if (dw_prober_pool) {
        g_thread_pool_free(dw_prober_pool, TRUE, TRUE);
        dw_prober_pool = NULL;
    }
    g_mutex_unlock(&prober_pool_mutex);
}

/** Internal helper to allocate and push a task. */
static void push_bus_task_internal(DW_Context *ctx, int busno, bool force) {
    if (g_cancellable_is_cancelled(ctx->watch_cancellable)) 
        return;

    if (!atomic_exchange(&bus_probes_pending[busno], true)) {
        DW_Update_Task *task = malloc(sizeof(DW_Update_Task));
        if (task) {
            task->ctx = ctx;
            task->target_bus = busno;
            task->force = force;
            GError *err = NULL;
            if (!g_thread_pool_push(dw_prober_pool, task, &err)) {
                SYSLOG2(DDCA_SYSLOG_ERROR, "Worker pool push failed: %s", err->message);
                g_error_free(err);
                atomic_store(&bus_probes_pending[busno], false);
                free(task);
            }
        } else {
            atomic_store(&bus_probes_pending[busno], false);
        }
    }
}

/** Queues a probe task for a specific I2C bus. */
void dw_worker_queue_bus_scan(DW_Context *ctx, int busno, bool force) {
    if (busno < 0 || busno >= I2C_BUS_MAX) return;

    g_mutex_lock(&prober_pool_mutex);
    if (!dw_prober_pool) {
        g_mutex_unlock(&prober_pool_mutex);
        invoke_process_screen_change_event(ctx, busno, force);
        return;
    }
    push_bus_task_internal(ctx, busno, force);
    g_mutex_unlock(&prober_pool_mutex);
}

/** Queues probe tasks for all existing and tracked I2C buses. */
void dw_worker_queue_full_scan(DW_Context *ctx, bool force) {
    g_mutex_lock(&prober_pool_mutex);
    if (!dw_prober_pool) {
        g_mutex_unlock(&prober_pool_mutex);
        invoke_process_screen_change_event(ctx, -1, force);
        return;
    }

    if (g_cancellable_is_cancelled(ctx->watch_cancellable))
        return;

    if (!atomic_exchange(&full_scan_is_queued, true)) {
        Bit_Set_256 existing = dw_get_present_i2c_buses();
        for (int i = 0; i < I2C_BUS_MAX; i++) {
            if (bs256_contains(existing, i) || ctx->machines[i].state != BUS_ST_EMPTY) {
                push_bus_task_internal(ctx, i, force);
            }
        }
        atomic_store(&full_scan_is_queued, false);
    }
    g_mutex_unlock(&prober_pool_mutex);
}