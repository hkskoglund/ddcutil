/** @file dw_recheck.h
 *
 *  Process the queue of display references added in
 *  the main loop for which DDC communication was
 *  not immediately detected as  enabled.
 */

// Copyright (C) 2025-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DW_RECHECK_H_
#define DW_RECHECK_H_

#include <stdint.h>
#include <glib-2.0/glib.h>

#include "base/displays.h"

#define RECHECK_QUEUE_ENTRY_MARKER "RQEM"

typedef struct {
   char     marker[4];
   uint64_t initial_ts_nanos;
   int      busno;
   char     drm_connector_name[32];
} Recheck_Queue_Entry;

extern GAsyncQueue * recheck_queue;

void     dw_put_recheck_queue(Display_Ref * dref);
void     dw_free_recheck_queue_entry(Recheck_Queue_Entry * entry);
gpointer dw_recheck_displays_func(gpointer data);

void     init_dw_recheck();

#endif /* DW_RECHECK_H_ */
