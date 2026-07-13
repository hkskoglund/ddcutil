/** @file api_displays.c */

// Copyright (C) 2018-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"

#include <assert.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#include "public/ddcutil_types.h"
#include "public/ddcutil_status_codes.h"
#include "public/ddcutil_c_api.h"

#include "util/linux_util.h"
#include "util/report_util.h"
#include "util/string_util.h"
#include "util/sysfs_util.h"

#include "base/core.h"
#include "base/dsa2.h"
#include "base/displays.h"
#include "base/dw_base.h"
#include "base/monitor_model_key.h"
#include "base/parms.h"
#include "base/per_display_data.h"
#include "base/rtti.h"

#include "sysfs/sysfs_conflicting_drivers.h"
#include "sysfs/sysfs_dpms.h"
#include "sysfs/sysfs_sys_drm_connector.h"

#include "ddc/ddc_display_ref_reports.h"
#include "ddc/ddc_display_selection.h"
#include "ddc/ddc_displays.h"
#include "ddc/ddc_packet_io.h"
#include "ddc/ddc_vcp_version.h"

#include "dw/dw_common.h"
#include "dw/dw_main.h"
#include "dw/dw_status_events.h"

#include "libmain/api_base_internal.h"
#include "libmain/api_error_info_internal.h"

#include "libmain/api_displays_internal.h"


// Trace class for this file
static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_API;
#ifdef WATCH_DISPLAYS
   static GMutex redetect_mutex = {0};
#endif
#define REPORT_TITLE_WIDTH 22
#define EDID_SIZE 128
#define DDCCI_PATH_BUFSIZE 32


static inline bool valid_display_handle(Display_Handle * dh) {
   return (dh && memcmp(dh->marker, DISPLAY_HANDLE_MARKER, 4) == 0);
}

/** Validates an opaque #DDCA_Display_Ref, returning the corresponding
 *  #Display_Ref if successful.
 *
 *  @param  ddca_dref DDCA_Display_Ref
 *  @param  dh_loc    address at which to return the underlying Display_Handle.
 *  @retval DDCRC_OK
 *  @retval DDCRC_ARG
 *  @retval DDCRC_DISCONNECTED
 *
 */
DDCA_Status ddci_validate_ddca_display_ref2(
      DDCA_Display_Ref        ddca_dref,
      Dref_Validation_Options validation_options,
      Display_Ref           **dref_loc)
{
   bool debug = false;

   DBGTRC_STARTING(
      debug, DDCA_TRC_NONE,
      "ddca_dref=%p, validation_options=0x%02x, dref_loc=%p",
      (void *)ddca_dref,
      validation_options,
      (void *)dref_loc);

   if (dref_loc)
      *dref_loc = NULL;

   if (debug)
      dbgrpt_published_dref_hash("published_dref_hash", 1);

   Display_Ref *dref = dref_from_published_ddca_dref(ddca_dref);

   DBGTRC_NOPREFIX(
      debug, DDCA_TRC_NONE,
      "dref_from_ddca_dref() returned %s",
      dref_reprx_t(dref));

   if (!dref) {
      DBGTRC_NOPREFIX(
         debug, DDCA_TRC_NONE,
         "Unrecognized external display ref %p",
         (void *)ddca_dref);

      SYSLOG2(
         DDCA_SYSLOG_WARNING,
         "Unrecognized external display ref %p",
         (void *)ddca_dref);

      DBGTRC_RET_DDCRC(
         debug, DDCA_TRC_NONE,
         DDCRC_ARG,
         "ddca_dref=%p",
         (void *)ddca_dref);

      return DDCRC_ARG;
   }

   if (memcmp(dref->marker, DISPLAY_REF_MARKER, sizeof(dref->marker)) != 0) {
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Invalid marker");

      SYSLOG2(
         DDCA_SYSLOG_WARNING,
         "Invalid marker for %s",
         dref_reprx_t(dref));

      DBGTRC_RET_DDCRC(
         debug, DDCA_TRC_NONE,
         DDCRC_ARG,
         "ddca_dref=%p",
         (void *)ddca_dref);

      return DDCRC_ARG;
   }

   if (dref->disconnected) {
      char *msg = g_strdup_printf(
         "disconnected set for %s!",
         dref_reprx_t(dref));

      DBGTRC_NOPREFIX(true, DDCA_TRC_NONE, "%s", msg);
      SYSLOG2(DDCA_SYSLOG_WARNING, "%s", msg);
      g_free(msg);

      DBGTRC_RET_DDCRC(
         debug, DDCA_TRC_NONE,
         DDCRC_DISCONNECTED,
         "ddca_dref=%p",
         (void *)ddca_dref);

      return DDCRC_DISCONNECTED;
   }

   if (!(dref->flags & DREF_DDC_COMMUNICATION_WORKING) &&
       !(validation_options & DREF_VALIDATE_DDC_COMMUNICATION_FAILURE_OK))
   {
      DBGTRC_NOPREFIX(
         true,
         DDCA_TRC_NONE,
         "DREF_DDC_COMMUNICATION_WORKING not set!");

      DBGTRC_RET_DDCRC(
         debug,
         DDCA_TRC_NONE,
         DDCRC_INVALID_DISPLAY,
         "ddca_dref=%p",
         (void *)ddca_dref);

      return DDCRC_INVALID_DISPLAY;
   }

   DDCA_Status result =
      ddc_validate_display_ref2(dref, validation_options);

   if (result == DDCRC_OK && dref_loc)
      *dref_loc = dref;

   if (result == DDCRC_OK && dref_loc) {
      DBGTRC_RET_DDCRC(
         debug,
         DDCA_TRC_NONE,
         result,
         "ddca_dref=%p, *dref_loc=%p -> %s",
         (void *)ddca_dref,
         (void *)*dref_loc,
         dref_reprx_t(*dref_loc));
   }
   else {
      DBGTRC_RET_DDCRC(
         debug,
         DDCA_TRC_NONE,
         result,
         "ddca_dref=%p",
         (void *)ddca_dref);
   }

   return result;
}


/** Validates an opaque #DDCA_Display_Handle, returning the corresponding
 *  #Display_Handle if successful.
 *
 *  @param  ddca_dh  DDCA_Display_Handle
 *  @param  dh_loc   address at which to return the underlying Display_Handle.
 *  @return status code
 */
DDCA_Status validate_ddca_display_handle(DDCA_Display_Handle ddca_dh, Display_Handle** dh_loc) {
   if (dh_loc)
      *dh_loc = NULL;
   Display_Handle * dh = (Display_Handle *)ddca_dh;
   DDCA_Status result = DDCRC_ARG;
   if (dh && memcmp(dh->marker, DISPLAY_HANDLE_MARKER,4) == 0) {
      result = ddc_validate_display_handle2(dh);
   }
   if (result == DDCRC_OK && dh_loc)
      *dh_loc = dh;
   return result;
}


/** Validates an opaque #DDCA_Display_Handle, returning the corresponding
 *  #Display_Handle if successful.
 *
 *  @param  ddca_dh  DDCA_Display_Handle
 *  @param  dh_loc   address at which to return the underlying Display_Handle.
 *  @return Error_Info struct if unsuccessful
 */
Error_Info * validate_ddca_display_handle_erec(
      DDCA_Display_Handle ddca_dh, Display_Handle** dh_loc)
{
   Error_Info * erec = NULL;
   DDCA_Status ddcrc = validate_ddca_display_handle(ddca_dh, dh_loc);
   if (ddcrc != 0)
      erec = ERRINFO_NEW(ddcrc, "");
   return erec;
}


// forward declarations
STATIC void dbgrpt_display_info(const DDCA_Display_Info * dinfo, int depth);
STATIC void dbgrpt_display_info_list(const DDCA_Display_Info_List * dlist, int depth);

//
// Display Identifiers
//

DDCA_Status
ddca_create_dispno_display_identifier(
      int                      dispno,
      DDCA_Display_Identifier* did_loc)
{
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "dispno=%d", dispno);
   API_PRECOND(did_loc);
   *did_loc = NULL;
   Display_Identifier* did = create_dispno_display_identifier(dispno);
   if (!did) {
      API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, DDCRC_OTHER, "");
   }
   *did_loc = (DDCA_Display_Identifier)did;
   API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, DDCRC_OK, "");
}


DDCA_Status
ddca_create_busno_display_identifier(
      int busno,
      DDCA_Display_Identifier* did_loc)
{
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "busno=%d", busno);
   API_PRECOND(did_loc);
   *did_loc = NULL;
   Display_Identifier* did = create_busno_display_identifier(busno);
   if (!did) {
      API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, DDCRC_OTHER, "");
   }
   *did_loc = (DDCA_Display_Identifier)did;
   API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, DDCRC_OK, "");
}


DDCA_Status
ddca_create_mfg_model_sn_display_identifier(
      const char*              mfg_id,
      const char*              model_name,
      const char*              serial_ascii,
      DDCA_Display_Identifier* did_loc)
{
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");
   API_PRECOND(did_loc);
   *did_loc = NULL;
   DDCA_Status rc = DDCRC_OK;

   // break up the invalid argument tests for clarity

   // At least 1 argument must be specified
   if (  ( !mfg_id       || strlen(mfg_id)       == 0)  &&
         ( !model_name   || !*model_name)               &&
         ( !serial_ascii || !*serial_ascii)
      )
      rc = DDCRC_ARG;

   // check if any arguments are too long
   else if (
        (model_name   && strlen(model_name)   >= EDID_MODEL_NAME_FIELD_SIZE)  ||
        (mfg_id       && strlen(mfg_id)       >= EDID_MFG_ID_FIELD_SIZE)      ||
        (serial_ascii && strlen(serial_ascii) >= EDID_SERIAL_ASCII_FIELD_SIZE)
      )
      rc = DDCRC_ARG;

   else {
      *did_loc = (DDCA_Display_Identifier)create_mfg_model_sn_display_identifier(
                                             mfg_id, model_name, serial_ascii);
      if (!*did_loc)
         rc = DDCRC_OTHER;
   }
   API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, rc, "");
}


DDCA_Status
ddca_create_edid_display_identifier(
      const Byte *              edid,
      DDCA_Display_Identifier * did_loc)    // 128 byte EDID
{
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");
   API_PRECOND(did_loc);
   *did_loc = NULL;
   DDCA_Status rc = DDCRC_OK;
   if (edid == NULL) {
      rc = DDCRC_ARG;
      *did_loc = NULL;
   }
   else {
      *did_loc = (DDCA_Display_Identifier)create_edid_display_identifier(edid);
      if (!*did_loc)
         rc = DDCRC_OTHER;
   }
   API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, rc, "");
}


DDCA_Status
ddca_create_usb_display_identifier(
      int                      bus,
      int                      device,
      DDCA_Display_Identifier* did_loc)
{
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");
   API_PRECOND(did_loc);
   *did_loc = NULL;
   Display_Identifier* did = create_usb_display_identifier(bus, device);
   if (!did) {
      API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, DDCRC_OTHER, "");
   }
   *did_loc = (DDCA_Display_Identifier)did;
   API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, DDCRC_OK, "");
}


DDCA_Status
ddca_create_usb_hiddev_display_identifier(
      int                      hiddev_devno,
      DDCA_Display_Identifier* did_loc)
{
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");
   API_PRECOND(did_loc);
   *did_loc = NULL;
   Display_Identifier* did = create_usb_hiddev_display_identifier(hiddev_devno);
   if (!did) {
      API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, DDCRC_OTHER, "");
   }
   *did_loc = (DDCA_Display_Identifier)did;
   API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, DDCRC_OK, "");
}


DDCA_Status
ddca_free_display_identifier(
      DDCA_Display_Identifier did)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, NORESPECT_QUIESCE, "did=%p", did);

   DDCA_Status rc = DDCRC_OK;
   Display_Identifier * pdid = (Display_Identifier *) did;
   if (pdid) {
      if ( memcmp(pdid->marker, DISPLAY_IDENTIFIER_MARKER, 4) != 0 )
         rc = DDCRC_ARG;
      else
         free_display_identifier(pdid);
   }

   API_EPILOG_BEFORE_RETURN(debug, NORESPECT_QUIESCE, rc, "");
   return rc;
}


const char *
ddca_did_repr(DDCA_Display_Identifier ddca_did) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "did=%p", ddca_did);
   char * result = NULL;
   Display_Identifier * pdid = (Display_Identifier *) ddca_did;
   if (pdid != NULL && memcmp(pdid->marker, DISPLAY_IDENTIFIER_MARKER, 4) == 0 )  {
      result = did_repr(pdid);
   }
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %s", result);
   return result;
}


//
// Display References
//

DDCA_Status
ddci_get_display_ref(
      DDCA_Display_Identifier did,
      DDCA_Display_Ref*       dref_loc)
{
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "dref_loc=%p", dref_loc);

   *dref_loc = NULL;
   DDCA_Status rc = DDCRC_OK;
   ddc_ensure_displays_detected();

   Display_Identifier * pdid = (Display_Identifier *) did;
   if (!pdid || memcmp(pdid->marker, DISPLAY_IDENTIFIER_MARKER, 4) != 0 )  {
      rc = DDCRC_ARG;
   }
   else {
      Display_Selector * dsel = display_id_to_dsel(pdid);
      Display_Ref* dref;
      dref = ddc_find_display_ref_by_selector(dsel);
      dsel_free(dsel);
      DBGMSF(debug, "ddc_find_display_ref_by_selector() returned %s", dref_repr_t(dref));
      if (dref) {
         DDCA_Display_Ref ddca_dref = dref_to_ddca_dref(dref);
         add_published_dref_id_by_dref(dref);
         *dref_loc = ddca_dref;
      }
      else
         rc = DDCRC_INVALID_DISPLAY;
   }

   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, rc, "*dref_loc=%p", *dref_loc);
   TRACED_ASSERT( (rc==0 && *dref_loc) || (rc!=0 && !*dref_loc) );
   return rc;
}


DDCA_Status
ddca_get_display_ref(
      DDCA_Display_Identifier did,
      DDCA_Display_Ref*       dref_loc)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE, "did=%p, dref_loc=%p", did, dref_loc);
   assert(library_initialized);
   API_PRECOND_W_EPILOG(dref_loc);

  DDCA_Status rc = ddci_get_display_ref(did, dref_loc);

  API_EPILOG_BEFORE_RETURN(debug, RESPECT_QUIESCE, rc,
                       "*dref_loc=%p", *dref_loc);
  return rc;
}


// deprecated
DDCA_Status
ddca_create_display_ref(
      DDCA_Display_Identifier did,
      DDCA_Display_Ref*       dref_loc)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE, "did=%p, dref_loc=%p", did, dref_loc);
   assert(library_initialized);
   API_PRECOND_W_EPILOG(dref_loc);

   DDCA_Status rc = ddci_get_display_ref(did, dref_loc);

   API_EPILOG_BEFORE_RETURN(debug, RESPECT_QUIESCE, rc,
                        "*dref_loc=%p", *dref_loc);
   return rc;
}

DDCA_Status
ddca_redetect_displays() {
   bool debug = false;
   API_PROLOGX(debug, NORESPECT_QUIESCE, "");

   if (dw_is_running_under_powerdevil()) {
      SYSLOG2(DDCA_SYSLOG_NOTICE, "ddca_redetect_displays(): PowerDevil detected - forced early exit (EXPERIMENTAL)");
      API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, DDCRC_OK, "Forced early exit for PowerDevil");
   }

   DDCA_Status ddcrc = DDCRC_OK;
   Error_Info * erec = NULL;
#ifdef WATCH_DISPLAYS
   if (g_mutex_trylock(&redetect_mutex)) {
      quiesce_api();
      erec = dw_redetect_displays(&dw_ctx);
      ddcrc = ERRINFO_STATUS(erec);
      unquiesce_api();
      g_mutex_unlock(&redetect_mutex);
   }
   else {
      SYSLOG2(DDCA_SYSLOG_ERROR, "Calling ddca_redetect_displays() when already active");
      ddcrc = DDCRC_INVALID_OPERATION;
   }
#else
   ddcrc = DDCRC_INVALID_OPERATION;
   SYSLOG2(DDCA_SYSLOG_ERROR, "ddca_redetect_displays() unsupported - libddcutil not built with support for watching display connection changes");
#endif

   if (erec) {
      save_thread_error_detail(error_info_to_ddca_detail(erec));
      errinfo_free(erec);
   }
   API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, ddcrc, "");
}


const char *
ddca_dref_repr(const DDCA_Display_Ref ddca_dref) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "ddca_dref=%p", ddca_dref);

   Display_Ref * dref = dref_from_published_ddca_dref(ddca_dref);
   char * result = (dref) ? dref_reprx_t(dref) : "Invalid DDCA_Display_Ref";

   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "ddca_dref=%p, returning: %s", ddca_dref, result);
   return result;
}


void
ddca_dbgrpt_display_ref(
      const DDCA_Display_Ref ddca_dref,
      int              depth)
{
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "ddca_dref = %p, depth=%d", ddca_dref, depth);
   Display_Ref * dref = (Display_Ref *)ddca_dref;
   if (dref && memcmp(dref->marker, DISPLAY_REF_MARKER, 4) == 0) {
      rpt_vstring(depth, "DDCA_Display_Ref at %p:", dref);
      dbgrpt_display_ref(dref, true, depth+1);
   }
   else {
      rpt_vstring(depth, "Not a display ref: %p", dref);
   }
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "");
}


DDCA_Status
ddca_report_display_by_dref(
      const DDCA_Display_Ref ddca_dref,
      int              depth)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE, "ddca_dref=%p", ddca_dref);
   assert(library_initialized);

   Display_Ref * dref = NULL;
   DDCA_Status rc = ddci_validate_ddca_display_ref2(ddca_dref,  DREF_VALIDATE_EDID,  &dref);
   if (rc == DDCRC_OK)
      ddc_report_display_by_dref(dref, depth);

   API_EPILOG_BEFORE_RETURN(debug, RESPECT_QUIESCE, rc, "");
   return rc;
}


DDCA_Status
ddca_validate_display_ref(DDCA_Display_Ref ddca_dref, bool require_not_asleep)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE, "ddca_dref = %p", ddca_dref);
   assert(library_initialized);

   Display_Ref * dref = NULL;
   DDCA_Status rc = DDCRC_ARG;
   if (ddca_dref) {
      Dref_Validation_Options opts = DREF_VALIDATE_EDID;
      if (require_not_asleep)
         opts |= DREF_VALIDATE_AWAKE;
      rc = ddci_validate_ddca_display_ref2(ddca_dref, opts, &dref);
   }
   API_EPILOG_BEFORE_RETURN(debug, RESPECT_QUIESCE, rc, "");
   return rc;
}


//
// Open and close display
//

/** Options for opening a DDCA_Display_Ref
 *
 *  This is a vestigial remnant of what was once a larger set of options.
 */

typedef enum {
   DDC_OPENOPT_NONE             = 0,
   DDC_OPENOPT_WAIT             = 1,
} DDC_Open_Options;


STATIC
Error_Info *
ddci_open_display3(
      DDCA_Display_Ref      ddca_dref,
      DDC_Open_Options      options,
      DDCA_Display_Handle * dh_loc)
{
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_API,
          "ddca_dref=%p, options=0x%02x, dh_loc=%p, on thread %" PRIu64,
          ddca_dref, options, dh_loc, get_thread_id());

   DBGTRC_NOPREFIX(debug, DDCA_TRC_API,
          "library_initialized=%s, ddc_displays_already_detected() = %s",
          sbool(library_initialized), sbool(ddc_displays_already_detected()));
   TRACED_ASSERT(library_initialized);
   TRACED_ASSERT(ddc_displays_already_detected());

   Display_Ref * dref = NULL;
   *dh_loc = NULL;        // in case of error
   DDCA_Status rc = DDCRC_OK;
   Error_Info * err = NULL;
   Display_Ref * dref0 = dref_from_published_ddca_dref(ddca_dref);
   if (!dref0) {
      err = ERRINFO_NEW(DDCRC_INVALID_DISPLAY, "Unknown display ref");
   }
   else {
      rc = ddci_validate_ddca_display_ref2(
            ddca_dref, DREF_VALIDATE_EDID | DREF_VALIDATE_AWAKE, &dref);
      if (rc) {
         err = ERRINFO_NEW(DDCRC_INVALID_DISPLAY,
               "Invalid display ref, ddci_validate_ddca_display_ref2 returned %s", psc_desc(rc));
      }
      else {
         Display_Handle * dh;
         Call_Options callopts = CALLOPT_NONE;
         if (options & DDC_OPENOPT_WAIT)
            callopts |= CALLOPT_WAIT;
         err = ddc_open_display(dref,  callopts, &dh);
         if (err) {
            char * old_detail = err->detail;
            err->detail = g_strdup_printf("%s%sInternal display ref: %s",
                                          (old_detail) ? old_detail : "",
                                          (old_detail) ? ", " : "",
                                          dref_reprx_t(dref));
            free(old_detail);
         }
         else {
            *dh_loc = (DDCA_Display_Handle)dh;
         }
      }
   }

   DBGTRC_RET_ERRINFO(debug, DDCA_TRC_API, err, "*dh_loc=%p -> %s", *dh_loc, dh_repr((Display_Handle *)*dh_loc));
   TRACED_ASSERT_IFF(!err, *dh_loc);
   return err;
}


DDCA_Status
ddca_open_display2(
      DDCA_Display_Ref      ddca_dref,
      bool                  wait,
      DDCA_Display_Handle * dh_loc)
{
   bool debug = false;
   free_thread_error_detail();
#ifdef NUMERIC_DDCA_DISPLAY_REF
   API_PROLOGX(debug, RESPECT_QUIESCE,
           "ddca_dref=%p, wait=%s, dh_loc=%p, on thread %" PRIu64,
           ddca_dref, SBOOL(wait), dh_loc, get_thread_id());
#else
   API_PROLOGX(debug, RESPECT_QUIESCE,
           "ddca_dref=%p, wait=%s, dh_loc=%p, on thread %d",
           ddca_dref, SBOOL(wait), dh_loc, get_thread_id());
#endif
   API_PRECOND_W_EPILOG(dh_loc);

   Error_Info * err = ddci_open_display3(ddca_dref,
                             (wait) ? DDC_OPENOPT_WAIT : DDC_OPENOPT_NONE,
                             dh_loc);
   int ddcrc = 0;
   if (err) {
      ddcrc = err->status_code;
      DDCA_Error_Detail * public_error_detail = error_info_to_ddca_detail(err);
      errinfo_free_with_report(err, debug, __func__);
      save_thread_error_detail(public_error_detail);
   }

   API_EPILOG_BEFORE_RETURN(debug, RESPECT_QUIESCE, ddcrc,
                        "*dh_loc=%p -> %s", *dh_loc, dh_repr((Display_Handle *)*dh_loc));
   TRACED_ASSERT_IFF(ddcrc==0, *dh_loc);
   return ddcrc;

}


DDCA_Status
ddca_close_display(DDCA_Display_Handle ddca_dh) {
   bool debug = false;
   free_thread_error_detail();
   DDCA_Status rc = DDCRC_OK;
   Error_Info * err = NULL;
   Display_Handle * dh = (Display_Handle *) ddca_dh;
   API_PROLOGX(debug, NORESPECT_QUIESCE, "dh = %s", dh_repr(dh));
   if (dh) {
      if (memcmp(dh->marker, DISPLAY_HANDLE_MARKER, 4) != 0 )  {
         err = ERRINFO_NEW(DDCRC_ARG, "Invalid display handle");
      }
      else {
         err = ddc_close_display(dh);
      }
   }

   if (err) {
      rc = err->status_code;
      DDCA_Error_Detail * public_error_detail = error_info_to_ddca_detail(err);
      errinfo_free_with_report(err, debug, __func__);
      save_thread_error_detail(public_error_detail);
   }

   API_EPILOG_BEFORE_RETURN(debug, NORESPECT_QUIESCE, rc, "");
   return rc;
}


//
// Display Handle
//

const char *
ddci_dh_repr(DDCA_Display_Handle ddca_dh) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "dh=%p", ddca_dh);
   char * repr = NULL;
   Display_Handle * dh = (Display_Handle *) ddca_dh;
   if (valid_display_handle(dh))
      repr = dh_repr(dh);
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %s", repr);
   return repr;
}


const char *
ddca_dh_repr(DDCA_Display_Handle ddca_dh) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "dh=%p", ddca_dh);
   const char * result = ddci_dh_repr(ddca_dh);
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %s", result);
   return result;
}


DDCA_Display_Ref
ddca_display_ref_from_handle(
      DDCA_Display_Handle   ddca_dh)
{
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "dh=%p", ddca_dh);
   DDCA_Display_Ref result = NULL;
   Display_Handle * dh = (Display_Handle *) ddca_dh;
   if (valid_display_handle(dh))
      result = dref_to_ddca_dref(dh->dref);
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %p", result);
   return result;
}


DDCA_Status
ddca_get_mccs_version_by_dh(
      DDCA_Display_Handle     ddca_dh,
      DDCA_MCCS_Version_Spec* p_spec)
{
   bool debug = false;
   API_PROLOGX(debug, true, "");
   free_thread_error_detail();
   assert(library_initialized);
   API_PRECOND_W_EPILOG(p_spec);
   DDCA_Status rc = DDCRC_OK;
   Display_Handle * dh = (Display_Handle *) ddca_dh;
   if (dh == NULL || memcmp(dh->marker, DISPLAY_HANDLE_MARKER, 4) != 0 )  {
      rc = DDCRC_ARG;
      p_spec->major = 0;
      p_spec->minor = 0;
   }
   else {
      DDCA_MCCS_Version_Spec vspec = get_vcp_version_by_dh(dh);
      p_spec->major = vspec.major;
      p_spec->minor = vspec.minor;
      rc = 0;
   }
   API_EPILOG_BEFORE_RETURN(debug, true, rc, "");
   return rc;
}


//
// Display Info
//

STATIC
 void ddci_init_display_info_common(Display_Ref * dref, DDCA_Display_Info * curinfo) {
   memcpy(curinfo->marker, DDCA_DISPLAY_INFO_MARKER, 4);
   curinfo->dispno        = dref->dispno;

   curinfo->path = dref->io_path;
   if (dref->io_path.io_mode == DDCA_IO_USB) {
      curinfo->usb_bus    = dref->usb_bus;
      curinfo->usb_device = dref->usb_device;
   }

   DDCA_MCCS_Version_Spec vspec = DDCA_VSPEC_UNKNOWN;
   if (dref->dispno > 0 && (dref->flags&DREF_DDC_COMMUNICATION_WORKING)) {
      vspec = get_vcp_version_by_dref(dref);
   }
   memcpy(   curinfo->edid_bytes, dref->pedid->bytes, EDID_SIZE);
   G_STRLCPY(curinfo->mfg_id,     dref->pedid->mfg_id,       EDID_MFG_ID_FIELD_SIZE);
   G_STRLCPY(curinfo->model_name, dref->pedid->model_name,   EDID_MODEL_NAME_FIELD_SIZE);
   G_STRLCPY(curinfo->sn,         dref->pedid->serial_ascii, DDCA_EDID_SN_ASCII_FIELD_SIZE);
   curinfo->product_code   = dref->pedid->product_code;
   curinfo->vcp_version    = vspec;
   curinfo->dref           = dref_to_ddca_dref(dref);
}


STATIC
 void ddci_init_display_info(Display_Ref * dref, DDCA_Display_Info * curinfo) {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_API, "dref=%s, curinfo=%p", dref_reprx_t(dref),curinfo);
   ddci_init_display_info_common(dref, curinfo);
   DBGTRC_DONE(debug, DDCA_TRC_API, "dref=%s", dref_reprx_t(dref));
}


STATIC
DDCA_Drm_Connector_Found_By drm_to_ddca_connector_found_by(Drm_Connector_Found_By drm_value) {
   DDCA_Drm_Connector_Found_By ddca_value = DDCA_DRM_CONNECTOR_NOT_FOUND;  // pointless initialization to avoid compiler warning
   assert(drm_value != DRM_CONNECTOR_NOT_CHECKED);
   switch (drm_value) {
   case DRM_CONNECTOR_NOT_FOUND:      ddca_value = DDCA_DRM_CONNECTOR_NOT_FOUND;      break;
   case DRM_CONNECTOR_FOUND_BY_BUSNO: ddca_value = DDCA_DRM_CONNECTOR_FOUND_BY_BUSNO; break;
   case DRM_CONNECTOR_FOUND_BY_EDID:  ddca_value = DDCA_DRM_CONNECTOR_FOUND_BY_EDID;  break;
   case DRM_CONNECTOR_NOT_CHECKED:    assert(false);
   }
   return ddca_value;
}


STATIC
 void ddci_init_display_info2(Display_Ref * dref, DDCA_Display_Info2 * curinfo) {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_API, "dref=%s, curinfo=%p", dref_reprx_t(dref),curinfo);
   ddci_init_display_info_common(dref, (DDCA_Display_Info *)curinfo);

   // Additional fields in DDCA_Display_Info2 but not DDCA_Display_Info

   if (dref->io_path.io_mode == DDCA_IO_I2C) {
      I2C_Bus_Info * businfo = dref->detail;
      if (businfo->drm_connector_name) {
         G_STRLCPY(curinfo->drm_card_connector, businfo->drm_connector_name, DDCA_DRM_CONNECTOR_FIELD_SIZE);
         curinfo->drm_card_connector_found_by =  drm_to_ddca_connector_found_by(businfo->drm_connector_found_by);
         curinfo->drm_connector_id = businfo->drm_connector_id;
      }
      else {
         curinfo->drm_card_connector[0] = '\0';
         curinfo->drm_card_connector_found_by = DDCA_DRM_CONNECTOR_NOT_FOUND;
         curinfo->drm_connector_id = -1;
      }
   }

   DBGTRC_DONE(debug, DDCA_TRC_API, "dref=%s", dref_reprx_t(dref));
}


DDCA_Status
ddca_get_display_info(
      DDCA_Display_Ref  ddca_dref,
      DDCA_Display_Info ** dinfo_loc)
{
   bool debug = false;

   Display_Ref * dref0 = dref_from_published_ddca_dref(ddca_dref);

   // causes return DDCRC_UNINTIALIZED: called after explicit ddca_init()/init2() call failed
   API_PROLOGX(debug, RESPECT_QUIESCE, "ddca_dref=%p, dref0=%s", ddca_dref, dref_reprx_t(dref0));
   // causes return DDCRC_ARG if dinfo_loc == NULL
   API_PRECOND_W_EPILOG(dinfo_loc);
   DDCA_Status ddcrc = DDCRC_OK;

   {
      Display_Ref * dref = NULL;
      ddcrc = ddci_validate_ddca_display_ref2_helper(ddca_dref,
               DREF_VALIDATE_EDID | DREF_VALIDATE_DDC_COMMUNICATION_FAILURE_OK,
               &dref);
      if (ddcrc == 0) {
         DDCA_Display_Info * info = calloc(1, sizeof(DDCA_Display_Info));
         if (info) {
            ddci_init_display_info(dref, info);
            *dinfo_loc = info;
         }
         else {
            ddcrc = DDCRC_OTHER;
         }
      }
   }

   API_EPILOG_BEFORE_RETURN(debug, RESPECT_QUIESCE, ddcrc, "ddca_dref=%p, dref=%s", ddca_dref, dref_reprx_t(dref0));
   return ddcrc;
}



DDCA_Status
ddca_get_display_info2(
      DDCA_Display_Ref      ddca_dref,
      DDCA_Display_Info2 ** dinfo_loc)
{
   bool debug = false;

   Display_Ref * dref0 = dref_from_published_ddca_dref(ddca_dref);

   // causes return DDCRC_UNINTIALIZED: called after explicit ddca_init()/init2() call failed
   API_PROLOGX(debug, RESPECT_QUIESCE, "ddca_dref=%p, dref0=%s", ddca_dref, dref_reprx_t(dref0));
   // causes return DDCRC_ARG if dinfo_loc == NULL
   API_PRECOND_W_EPILOG(dinfo_loc);
   DDCA_Status ddcrc = DDCRC_OK;

   {
      Display_Ref * dref = NULL;
      ddcrc = ddci_validate_ddca_display_ref2_helper(ddca_dref,
               DREF_VALIDATE_EDID | DREF_VALIDATE_DDC_COMMUNICATION_FAILURE_OK,
               &dref);
      if (ddcrc == 0) {
         DDCA_Display_Info2 * info = calloc(1, sizeof(DDCA_Display_Info2));
         if (info) {
            ddci_init_display_info2(dref, info);
            *dinfo_loc = info;
         }
         else {
            ddcrc = DDCRC_OTHER;
         }
      }
   }

   API_EPILOG_BEFORE_RETURN(debug, RESPECT_QUIESCE, ddcrc, "ddca_dref=%p, dref=%s", ddca_dref, dref_reprx_t(dref0));
   return ddcrc;
}


STATIC void
set_ddca_error_detail_from_open_errors(const char * api_func) {
   bool debug = false;
   GPtrArray * errs = ddc_get_bus_open_errors();
   if (errs && errs->len > 0) {
      Error_Info * master_error = ERRINFO_NEW(DDCRC_OTHER, "Error(s) opening ddc devices");
      MSG_W_SYSLOG(DDCA_SYSLOG_ERROR, "Setting client error detail for %s, Error(s) opening ddc devices", api_func);
      for (int ndx = 0; ndx < errs->len; ndx++) {
         Bus_Open_Error * cur = g_ptr_array_index(errs, ndx);
         Error_Info * errinfo = NULL;
         if (cur->io_mode == DDCA_IO_I2C) {
            errinfo = ERRINFO_NEW(cur->error, "Error %s opening /dev/i2c-%d",
                                             psc_desc(cur->error), cur->devno);
            MSG_W_SYSLOG(DDCA_SYSLOG_ERROR, "   Error %s opening /dev/i2c-%d",
                                             psc_desc(cur->error), cur->devno);
         }
         else {
            errinfo = ERRINFO_NEW(cur->error, "Error %s opening /dev/usb/hiddev%d %s",
                                             psc_desc(cur->error), cur->devno, (cur->detail) ? cur->detail : "");
            MSG_W_SYSLOG(DDCA_SYSLOG_ERROR, "   Error %s opening /dev/usb/hiddev%d %s",
                  psc_desc(cur->error), cur->devno, (cur->detail) ? cur->detail : "");
         }
         errinfo_add_cause(master_error, errinfo);
      }
      DDCA_Error_Detail * public_error_detail = error_info_to_ddca_detail(master_error);
      errinfo_free_with_report(master_error, debug, __func__);
      save_thread_error_detail(public_error_detail);
   }
}


STATIC void
bus_open_errors_to_syslog(const char * api_func) {
   GPtrArray * errs = ddc_get_bus_open_errors();
   if (errs && errs->len > 0) {
      SIMPLE_SYSLOG(LOG_ERR, "Error(s) opening ddc devices");
      for (int ndx = 0; ndx < errs->len; ndx++) {
         Bus_Open_Error * cur = g_ptr_array_index(errs, ndx);
         if (cur->io_mode == DDCA_IO_I2C) {
            syslog(LOG_ERR, "   Error %s opening /dev/i2c-%d",
                                             psc_desc(cur->error), cur->devno);
         }
         else {
            syslog(LOG_ERR, "   Error %s opening /dev/usb/hiddev%d %s",
                  psc_desc(cur->error), cur->devno, (cur->detail) ? cur->detail : "");
         }
      }
   }
}




DDCA_Status
ddca_get_display_refs(
      bool                include_invalid_displays,
      DDCA_Display_Ref**  drefs_loc)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE, "include_invalid_displays=%s", SBOOL(include_invalid_displays));
   API_PRECOND_W_EPILOG(drefs_loc);
   *drefs_loc = NULL;

   int dref_ct = 0;
   DDCA_Status ddcrc = DDCRC_OK;
   ddc_ensure_displays_detected();
   GPtrArray * filtered_displays = ddc_get_filtered_display_refs(
                                      include_invalid_displays,
                                      false);  // include_removed_drefs
   if (!filtered_displays) {
      ddcrc = DDCRC_OTHER;
      goto epilog;
   }

   DDCA_Display_Ref * result_list = calloc(filtered_displays->len + 1,sizeof(DDCA_Display_Ref));
   if (!result_list) {
      g_ptr_array_free(filtered_displays, true);
      ddcrc = DDCRC_OTHER;
      goto epilog;
   }

   DDCA_Display_Ref * cur_ddca_dref = result_list;
   for (int ndx = 0; ndx < filtered_displays->len; ndx++) {
         Display_Ref * dref = g_ptr_array_index(filtered_displays, ndx);
         *cur_ddca_dref = dref_to_ddca_dref(dref);
         add_published_dref_id_by_dref(dref);
         cur_ddca_dref++;
   }
   *cur_ddca_dref = NULL; // terminating NULL ptr, redundant since calloc()
   dref_ct = filtered_displays->len;
   g_ptr_array_free(filtered_displays, true);

   if (IS_DBGTRC(debug, DDCA_TRC_API|DDCA_TRC_DDC )) {
      DBGMSG("          *drefs_loc=%p", drefs_loc);
      DDCA_Display_Ref * cur_ddca_dref = result_list;
      while (*cur_ddca_dref) {
         Display_Ref * dref = dref_from_published_ddca_dref(*cur_ddca_dref);
         DBGMSG("          DDCA_Display_Ref %p -> display %d", *cur_ddca_dref, dref->dispno);
         cur_ddca_dref++;
      }
      dbgrpt_published_dref_hash(__func__, 1);
   }
   else {
      SIMPLE_SYSLOG(LOG_INFO, "Returned DDCA_Display_Ref list: ");
      cur_ddca_dref = result_list;
      while (*cur_ddca_dref) {
         Display_Ref * dref = dref_from_published_ddca_dref(*cur_ddca_dref);
         SIMPLE_SYSLOG(LOG_INFO, "   DDCA_Display_Ref %s", dref_reprx_t(dref));
         cur_ddca_dref++;
      }
      bus_open_errors_to_syslog(__func__);
   }

   if (ddcrc == DDCRC_OK) {
      *drefs_loc = result_list;
   }

epilog:
   set_ddca_error_detail_from_open_errors(__func__);
   API_EPILOG_RET_DDCRC(debug, RESPECT_QUIESCE, ddcrc, "*drefs_loc=%p, returned list has %d displays",
         *drefs_loc, dref_ct);
}


DDCA_Status
ddca_get_display_info_list2(
      bool                      include_invalid_displays,
      DDCA_Display_Info_List**  dlist_loc)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE, "");

   int filtered_ct = 0;
   API_PRECOND_W_EPILOG(dlist_loc);
   *dlist_loc = NULL;

   DDCA_Status ddcrc = DDCRC_OK;
   ddc_ensure_displays_detected();
   GPtrArray * filtered_displays = ddc_get_filtered_display_refs(
                                      include_invalid_displays,
                                      false);  // include_removed_drefs
   if (!filtered_displays) {
      ddcrc = DDCRC_OTHER;
      goto epilog;
   }

   if (filtered_displays->len > 1024) { // Enforce a sane maximum
      g_ptr_array_free(filtered_displays, true);
      ddcrc = DDCRC_OTHER;
      goto epilog;
   }

   filtered_ct = filtered_displays->len;

   size_t array_size, reqd_size;
   if (__builtin_mul_overflow((size_t)filtered_ct, sizeof(DDCA_Display_Info), &array_size) ||
       __builtin_add_overflow(offsetof(DDCA_Display_Info_List, info), array_size, &reqd_size)) {
      g_ptr_array_free(filtered_displays, true);
      ddcrc = DDCRC_OTHER;
      goto epilog;
   }
   DBGMSF(debug, "reqd_size=%zu", reqd_size);
   DDCA_Display_Info_List * result_list = calloc(1,reqd_size);
   if (!result_list) {
      g_ptr_array_free(filtered_displays, true);
      ddcrc = DDCRC_OTHER;
      goto epilog;
   }
   result_list->ct = filtered_ct;
   DBGMSF(debug, "sizeof(DDCA_Display_Info) = %zu, sizeof(Display_Info_List) = %zu, "
                 "reqd_size=%zu, filtered_ct=%d, offsetof(DDCA_Display_Info_List,info) = %zu",
           sizeof(DDCA_Display_Info),
           sizeof(DDCA_Display_Info_List),
           reqd_size, filtered_ct, offsetof(DDCA_Display_Info_List,info));

   DDCA_Display_Info * curinfo = &result_list->info[0];
   for (int ndx = 0; ndx < filtered_displays->len; ndx++) {
      Display_Ref * dref = g_ptr_array_index(filtered_displays, ndx);

      DBGMSF(debug, "dref=%p, curinfo=%p", dref, curinfo);
      ddci_init_display_info(dref, curinfo);
      add_published_dref_id_by_dref(dref);
      curinfo++;
   }
   g_ptr_array_free(filtered_displays, true);

   if (IS_DBGTRC(debug, DDCA_TRC_API|DDCA_TRC_DDC )) {
      DBGMSG("Final result list %p", result_list);
      dbgrpt_display_info_list(result_list, 2);
      dbgrpt_published_dref_hash(__func__, 1);
   }

epilog:
   set_ddca_error_detail_from_open_errors(__func__);
   if (ddcrc == DDCRC_OK) {
      *dlist_loc = result_list;
   }

   API_EPILOG_RET_DDCRC(debug, RESPECT_QUIESCE, ddcrc, "Returned list has %d displays", filtered_ct);
}


void
ddca_free_display_info(DDCA_Display_Info * info_rec) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "info_rec=%p", info_rec);
   if (info_rec && memcmp(info_rec->marker, DDCA_DISPLAY_INFO_MARKER, 4) == 0) {
      info_rec->marker[3] = 'x';
      free(info_rec);
   }
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "");
   DISABLE_API_CALL_TRACING();
}


void
ddca_free_display_info2(DDCA_Display_Info2 * info_rec) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "info_rec=%p", info_rec);
   if (info_rec && memcmp(info_rec->marker, DDCA_DISPLAY_INFO_MARKER, 4) == 0) {
      info_rec->marker[3] = 'x';
      free(info_rec);
   }
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "");
   DISABLE_API_CALL_TRACING();
}


void
ddca_free_display_info_list(DDCA_Display_Info_List * dlist) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "dlist=%p", dlist);
   if (dlist) {
      for (int ndx = 0; ndx < dlist->ct; ndx++) {
          DDCA_Display_Info * info_rec = &dlist->info[ndx];
          if (memcmp(info_rec->marker, DDCA_DISPLAY_INFO_MARKER, 4) == 0)
             info_rec->marker[3] = 'x';
      }
      free(dlist);
   }
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "");
   DISABLE_API_CALL_TRACING();
}


static DDCA_Status
ddci_report_display_info(const DDCA_Display_Info * dinfo,
      int                 depth)
{
   bool debug = false;
   API_PROLOGX(debug, NORESPECT_QUIESCE, "dinfo=%p, dinfo->dispno=%d, depth=%d",
                                         dinfo, dinfo->dispno, depth);
   DDCA_Status rc = DDCRC_OK;
   API_PRECOND_W_EPILOG(dinfo);
   API_PRECOND_W_EPILOG(memcmp(dinfo->marker, DDCA_DISPLAY_INFO_MARKER, 4) == 0);
   if (rc != DDCRC_OK) {
      goto bye;
   }
   
   int d0 = depth;
   int d1 = depth+1;
   int d2 = depth+2;
   if (dinfo->dispno == DISPNO_BUSY)
      rpt_vstring(d0, "Busy display - Cannot communicate DDC");
   else
      rpt_label(  d0, "Invalid display - Does not support DDC");
   switch(dinfo->path.io_mode) {
   case (DDCA_IO_I2C):
         rpt_vstring(d1, "%-*s /dev/i2c-%d", REPORT_TITLE_WIDTH, "I2C bus:", dinfo->path.path.i2c_busno);
         break;
   case (DDCA_IO_USB):
         rpt_vstring(d1, "%-*s %d.%d", REPORT_TITLE_WIDTH, "USB bus device:",
                           dinfo->usb_bus, dinfo->usb_device);
         rpt_vstring(d1, "%-*s /dev/usb/hiddev%d", REPORT_TITLE_WIDTH, "USB hiddev device:", dinfo->path.path.hiddev_devno);
         break;
   }

   // workaround, including drm_connector in DDCA_Display_Info would break API
   Display_Ref * dref = dref_from_published_ddca_dref(dinfo->dref);
   if (dref) {   // should never fail, but just in case
      if (dref->drm_connector_id > 0)
         rpt_vstring(d1, "%-*s %s (id: %d)",  REPORT_TITLE_WIDTH, "DRM connector:", dref->drm_connector, dref->drm_connector_id);
      else
         rpt_vstring(d1, "%-*s %s",  REPORT_TITLE_WIDTH, "DRM connector:", dref->drm_connector);
   }

   rpt_vstring(d1, "%-*s %s", REPORT_TITLE_WIDTH, "Mfg id:",dinfo->mfg_id);
   rpt_vstring(d1, "%-*s %s", REPORT_TITLE_WIDTH, "Model:", dinfo->model_name);
   rpt_vstring(d1, "%-*s %u", REPORT_TITLE_WIDTH, "Product code:", dinfo->product_code);
   rpt_vstring(d1, "%-*s %s", REPORT_TITLE_WIDTH, "Serial number:",  dinfo->sn);

   // binary SN is not part of DDCA_Display_Info
   Parsed_Edid * edid = create_parsed_edid(dinfo->edid_bytes);
   if (edid) {     // should never fail, but being ultra-cautious
      // Binary serial number is typically 0x00000000 or 0x01010101, but occasionally
      // useful for differentiating displays that share a generic ASCII "serial number"
      rpt_vstring(d1,"%-*s %"PRIu32" (0x%08x)", REPORT_TITLE_WIDTH, "Binary serial number:",
                     edid->serial_binary, edid->serial_binary);
      free_parsed_edid(edid);
   }

   rpt_vstring(d1, "EDID:");
   GPtrArray * edid_lines = g_ptr_array_new_with_free_func(g_free);
   hex_dump_indented_collect(edid_lines, dinfo->edid_bytes, EDID_SIZE, 0);
   for (int ndx = 0; ndx < edid_lines->len; ndx++) {
      rpt_vstring(d2, "%s", (char *) g_ptr_array_index(edid_lines, ndx));
   }
   g_ptr_array_free(edid_lines, true);

   rpt_vstring(d1, "%-*s %s", REPORT_TITLE_WIDTH, "VCP Version:", format_vspec(dinfo->vcp_version));

   if (dinfo->dispno == DISPNO_BUSY) {
      Display_Ref * dref_info = (Display_Ref *) dinfo->dref;
      int busno = dref_info->io_path.path.i2c_busno;
      GPtrArray * conflicts = collect_conflicting_drivers(busno, -1);
      if (conflicts && conflicts->len > 0) {
         rpt_vstring(d1, "I2C bus is busy. Likely conflicting driver(s): %s",
                           conflicting_driver_names_string_t(conflicts));
         free_conflicting_drivers(conflicts);
      }
      else {
         struct stat stat_buf;
         char buf[DDCCI_PATH_BUFSIZE];
         g_snprintf(buf, DDCCI_PATH_BUFSIZE, "/dev/bus/ddcci/%d", busno);
         int rc = stat(buf, &stat_buf);
         if (rc == 0)
            rpt_label(d1, "I2C bus is busy. Likely conflict with driver ddcci.");
      }
      rpt_vstring(d1, "Consider using option --force-slave-address.");
   }
bye:
   API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, rc, "");
}


DDCA_Status
ddca_report_display_info(
      const DDCA_Display_Info * dinfo,
      int                 depth)
{
	return ddci_report_display_info(dinfo, depth);
}


DDCA_Status
ddca_report_display_info2(
      const DDCA_Display_Info2 * dinfo,
      int                  depth)
{
   return ddci_report_display_info((DDCA_Display_Info*) dinfo, depth);
}


STATIC void
dbgrpt_display_info(
      const DDCA_Display_Info * dinfo,
      int                 depth)
{
   bool debug = false;
   DBGMSF(debug, "Starting. dinfo=%p", dinfo);
   ddci_report_display_info(dinfo, depth);
   int d1 = depth+1;

   rpt_vstring(d1, "dref:                %s", dref_repr_t(dinfo->dref));
   if (dinfo->dref) {  // paranoid, should never be NULL
      rpt_vstring(d1, "VCP Version (dref xdf): %s", format_vspec_verbose(((Display_Ref*)dinfo->dref)->vcp_version_xdf));
   }
   DBGMSF(debug, "Done.");
}

void
ddca_report_display_info_list(
      const DDCA_Display_Info_List * dlist,
      int                      depth)
{
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");
   DBGMSF(debug, "Starting.  dlist=%p, depth=%d", dlist, depth);

   int d1 = depth+1;
   rpt_vstring(depth, "Found %d displays", dlist->ct);
   for (int ndx=0; ndx<dlist->ct; ndx++) {
      ddci_report_display_info(&dlist->info[ndx], d1);
   }
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "");
}


STATIC void
dbgrpt_display_info_list(
      const DDCA_Display_Info_List * dlist,
      int                      depth)
{
   bool debug = false;
   DBGMSF(debug, "Starting.  dlist=%p, depth=%d", dlist, depth);

   int d1 = depth+1;
   rpt_vstring(depth, "Found %d displays", dlist->ct);
   for (int ndx=0; ndx<dlist->ct; ndx++) {
      dbgrpt_display_info(&dlist->info[ndx], d1);
   }
   DBGMSF(debug, "Done.");
}


//
// Reports
//

// TODO: deprecate, does not respect quiesced
int
ddca_report_displays(bool include_invalid_displays, int depth) {
   bool debug = false;
   API_PROLOG(debug, NORESPECT_QUIESCE, "");
   int display_ct = 0;
   if (!library_initialization_failed) {
      display_ct = ddc_report_displays(include_invalid_displays, depth);
   }
   DBGTRC_NOPREFIX(debug, DDCA_TRC_API, "Returning: %d", display_ct);
   DISABLE_API_CALL_TRACING();
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, ""); // hack
   return display_ct;
}


//
// Display Status Change Communication
//

DDCA_Status
ddca_register_display_status_callback(DDCA_Display_Status_Callback_Func func) {
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE, "func=%p", func);

#ifdef WATCH_DISPLAYS
   DDCA_Status result = DDCRC_INVALID_OPERATION;
 #ifdef ENABLE_UDEV
    if (check_all_video_adapters_implement_drm())
       result = dw_register_display_status_callback(func);
 #endif
#else
    DDCA_Status result = DDCRC_UNIMPLEMENTED;
#endif

   API_EPILOG_RET_DDCRC(debug, RESPECT_QUIESCE, result, "func=%p", func);
   return result;
}


DDCA_Status
ddca_unregister_display_status_callback(DDCA_Display_Status_Callback_Func func) {
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE, "func=%p", func);

#ifdef WATCH_DISPLAYS
   DDCA_Status result = dw_unregister_display_status_callback(func);
#else
   DDCA_Status result = DDCRC_UNIMPLEMENTED;
#endif

   API_EPILOG_RET_DDCRC(debug, RESPECT_QUIESCE, result, "func=%p", func);
   return result;
}


const char *
   ddca_display_event_type_name(DDCA_Display_Event_Type event_type) {
#ifdef WATCH_DISPLAYS
      return dw_display_event_type_name(event_type);
#else
      return NULL;
#endif
}

//
// Sleep Multiplier Control
//

DDCA_Status
ddca_set_display_sleep_multiplier(
      DDCA_Display_Ref      ddca_dref,
      DDCA_Sleep_Multiplier multiplier)
{
   bool debug = false;
   free_thread_error_detail();
    API_PROLOGX(debug, RESPECT_QUIESCE, "ddca_dref=%p", ddca_dref);

    assert(library_initialized);
    Display_Ref * dref = NULL;
    DDCA_Status rc = ddci_validate_ddca_display_ref2(ddca_dref,  DREF_VALIDATE_EDID,  &dref);
    if (rc == DDCRC_OK) {
       Per_Display_Data * pdd = dref->pdd;
       if (multiplier >= 0.0 && multiplier <= 10.0) {
          pdd_reset_multiplier(pdd, multiplier);
       }
       else
          rc = DDCRC_ARG;
    }
    API_EPILOG_BEFORE_RETURN(debug, RESPECT_QUIESCE, rc, "");
    return rc;
}


DDCA_Status
ddca_get_current_display_sleep_multiplier(
      DDCA_Display_Ref        ddca_dref,
      DDCA_Sleep_Multiplier*  multiplier_loc)
{
   bool debug = false;
   free_thread_error_detail();
    API_PROLOGX(debug, NORESPECT_QUIESCE, "ddca_dref=%p", ddca_dref);

    assert(library_initialized);
    API_PRECOND_W_EPILOG(multiplier_loc);

    Display_Ref * dref = NULL;
    DDCA_Status rc = ddci_validate_ddca_display_ref2(ddca_dref,  DREF_VALIDATE_EDID,  &dref);
    if (rc == DDCRC_OK) {
       Per_Display_Data * pdd = dref->pdd;
       *multiplier_loc        = pdd->final_successful_adjusted_sleep_multiplier;
    }
    API_EPILOG_BEFORE_RETURN(debug, NORESPECT_QUIESCE, rc, "");
    return rc;
}


bool
ddca_enable_dynamic_sleep(bool onoff)
{
   bool debug = false;
   API_PROLOG(debug, NORESPECT_QUIESCE, "");
   free_thread_error_detail();

   bool old = pdd_is_dynamic_sleep_enabled();
   pdd_enable_dynamic_sleep_all(onoff);

   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %s", sbool(old));
   return old;
}


bool ddca_is_dynamic_sleep_enabled()
{
   bool debug = false;
   API_PROLOG(debug, NORESPECT_QUIESCE, "");
   free_thread_error_detail();

   bool result = pdd_is_dynamic_sleep_enabled();

   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %s", sbool(result));
   return result;
}


//
// Module initialization
//

void init_api_displays(void) {
   RTTI_ADD_FUNC(ddca_close_display);
   RTTI_ADD_FUNC(ddca_free_display_identifier);
   RTTI_ADD_FUNC(ddca_get_display_info_list2);
   RTTI_ADD_FUNC(ddca_get_display_info);
   RTTI_ADD_FUNC(ddca_get_display_info2);
   RTTI_ADD_FUNC(ddci_get_display_ref);
   RTTI_ADD_FUNC(ddca_get_display_ref);
   RTTI_ADD_FUNC(ddca_create_display_ref);
   RTTI_ADD_FUNC(ddca_get_display_refs);
   RTTI_ADD_FUNC(ddca_open_display2);
   RTTI_ADD_FUNC(ddci_open_display3);
   RTTI_ADD_FUNC(ddca_redetect_displays);
   RTTI_ADD_FUNC(ddca_report_display_by_dref);
   RTTI_ADD_FUNC(ddca_register_display_status_callback);
   RTTI_ADD_FUNC(ddca_unregister_display_status_callback);
   RTTI_ADD_FUNC(ddci_init_display_info);
   RTTI_ADD_FUNC(ddci_init_display_info2);
   RTTI_ADD_FUNC(ddci_validate_ddca_display_ref2);
   RTTI_ADD_FUNC(ddca_validate_display_ref);
}
