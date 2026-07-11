/** @file dw_worker.h */

// Copyright (C) 2024-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DW_WORKER_H_
#define DW_WORKER_H_

#include "dw_common.h"

#include <stdbool.h>

void dw_worker_init(void);
void dw_worker_deinit(void);
void dw_worker_queue_bus_scan(DW_Context *ctx, int busno, bool force);
void dw_worker_queue_full_scan(DW_Context *ctx, bool force);

#endif /* DW_WORKER_H_ */