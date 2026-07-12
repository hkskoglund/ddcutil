/** @file api_displays_internal.h
 *
 *  For use only by other api_... files.
 */

// Copyright (C) 2015-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later
 
#ifndef API_DISPLAYS_INTERNAL_H_
#define API_DISPLAYS_INTERNAL_H_

#include "public/ddcutil_types.h"

#include "base/core.h"
#include "base/displays.h"
#include "ddc/ddc_displays.h"    // for Dref_Validation_Options

#include "libmain/api_base_internal.h"

DDCA_Status      ddci_validate_ddca_display_ref2(
      DDCA_Display_Ref        ddca_dref,
      Dref_Validation_Options validation_options,
      Display_Ref**           dref_loc);

DDCA_Status  validate_ddca_display_handle(     DDCA_Display_Handle ddca_dh, Display_Handle** dh_loc);
Error_Info * validate_ddca_display_handle_erec(DDCA_Display_Handle ddca_dh, Display_Handle** dh_loc);

static inline Error_Info * validate_ddca_display_handle_erec_helper(DDCA_Display_Handle ddca_dh, Display_Handle ** dh_out) {
   assert(library_initialized);
   free_thread_error_detail();
   if (dh_out) *dh_out = NULL;
   return validate_ddca_display_handle_erec(ddca_dh, dh_out);
}

static inline DDCA_Status validate_ddca_display_handle_helper(DDCA_Display_Handle ddca_dh, Display_Handle ** dh_out) {
   assert(library_initialized);
   DDCA_Status rc = 0;
   if (dh_out) *dh_out = NULL;
   free_thread_error_detail();
   rc = validate_ddca_display_handle(ddca_dh, dh_out);
   return rc;
}

static inline DDCA_Status ddci_validate_ddca_display_ref2_helper(
      DDCA_Display_Ref ddca_dref,
      Dref_Validation_Options validation_options,
      Display_Ref ** dref_out)
{
   assert(library_initialized);
   if (dref_out) *dref_out = NULL;
   free_thread_error_detail();
   return ddci_validate_ddca_display_ref2(ddca_dref, validation_options, dref_out);
}

/* Helper functions `validate_ddca_display_handle_helper` and
 * `ddci_validate_ddca_display_ref2_helper` replace the previous
 * `WITH_VALIDATED_DH3` and `WITH_VALIDATED_DR4` macros. */




const char *
ddci_dh_repr(DDCA_Display_Handle ddca_dh);

void init_api_displays(void);

#endif /* API_DISPLAYS_INTERNAL_H_ */
