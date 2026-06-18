/** @file ddc_display_ref_reports.h  */

// Copyright (C) 2014-2022 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DDC_DISPLAY_REF_REPORTS_H_
#define DDC_DISPLAY_REF_REPORTS_H_

#include <glib-2.0/glib.h>
#include <stdbool.h>

/** Forward declaration of the internal context struct. */
typedef struct dw_context_s DW_Context;

#include "base/displays.h"

/** 
 * @brief Reports information about a display specified by a Display_Ref.
 * @param dref Pointer to the display reference.
 * @param depth Logical indentation depth for the report.
 */
void ddc_report_display_by_dref(Display_Ref * dref, int depth);

/** 
 * @brief Reports information about all detected displays.
 * @param include_invalid_displays If true, include displays that do not support DDC.
 * @param depth Logical indentation depth for the report.
 * @return Total number of displays reported.
 */
int  ddc_report_displays(bool include_invalid_displays, int depth);

/** 
 * @brief Emits a debug report for a single display reference.
 * @param dref Pointer to the display reference.
 * @param depth Logical indentation depth.
 */
void ddc_dbgrpt_display_ref(const Display_Ref * dref, int depth);

/** 
 * @brief Emits a debug report for an array of display references.
 * @param msg Header message for the report.
 * @param ptrarray GPtrArray containing @ref Display_Ref pointers.
 * @param depth Logical indentation depth.
 */
void ddc_dbgrpt_drefs(const char * msg, GPtrArray* ptrarray, int depth);

/** 
 * @brief Writes status of all display references to the system log.
 * @param ctx Display watch context (optional), used to check watch policy.
 * @param msg Header message for the log entry.
 */
void ddc_syslog_all_display_refs(DW_Context *ctx, const char * msg);

/** @brief Initializes the display reference reporting subsystem. */
void init_ddc_display_ref_reports();

#endif /* DDC_DISPLAY_REF_REPORTS_H_ */
