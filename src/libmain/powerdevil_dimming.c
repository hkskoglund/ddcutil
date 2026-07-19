/** \file powerdevil_dimming.c
 *  Scheduled display dimming when running under KDE Powerdevil.
 */

#include "powerdevil_dimming.h"

#include <glib.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>

#include "public/ddcutil_c_api.h"
#include "public/ddcutil_types.h"
#include "public/ddcutil_status_codes.h"
#include "util/xdg_util.h"

#define VCP_CODE_BRIGHTNESS 0x10

typedef struct {
    bool enabled;
    int dim_percent;
    int start_hour;
    int start_minute;
    double duration_hours;
} DimmingConfig;

static GHashTable *original_brightness_map = NULL;

static bool is_time_in_interval(int cur_h, int cur_m, int start_h, int start_m, double dur_hours) {
    int cur_minutes = cur_h * 60 + cur_m;
    int start_minutes = start_h * 60 + start_m;
    int dur_minutes = (int)(dur_hours * 60.0);
    int end_minutes = start_minutes + dur_minutes;

    if (end_minutes < 24 * 60) {
        return (cur_minutes >= start_minutes && cur_minutes < end_minutes);
    } else {
        int wrapped_end_minutes = end_minutes % (24 * 60);
        return (cur_minutes >= start_minutes || cur_minutes < wrapped_end_minutes);
    }
}

static char *get_display_unique_key(const DDCA_Display_Info *info) {
    return g_strdup_printf("%s_%s_%s", info->mfg_id, info->model_name, info->sn);
}

static void apply_dimming(int dim_percent) {
    DDCA_Display_Info_List *dlist = NULL;
    if (ddca_get_display_info_list2(false, &dlist) != DDCRC_OK || !dlist) {
        return;
    }
    for (int i = 0; i < dlist->ct; i++) {
        DDCA_Display_Info *info = &dlist->info[i];
        char *key = get_display_unique_key(info);
        DDCA_Display_Handle dh = NULL;
        if (ddca_open_display2(info->dref, false, &dh) == DDCRC_OK) {
            DDCA_Non_Table_Vcp_Value valrec;
            if (ddca_get_non_table_vcp_value(dh, VCP_CODE_BRIGHTNESS, &valrec) == DDCRC_OK) {
                uint16_t max_val = (valrec.mh << 8) | valrec.ml;
                uint16_t cur_val = (valrec.sh << 8) | valrec.sl;

                gpointer orig_val_ptr = g_hash_table_lookup(original_brightness_map, key);
                uint16_t orig_val;
                if (orig_val_ptr) {
                    orig_val = (uint16_t)GPOINTER_TO_INT(orig_val_ptr);
                } else {
                    orig_val = cur_val;
                    g_hash_table_insert(original_brightness_map, g_strdup(key), GINT_TO_POINTER((int)orig_val));
                }

                int dim_reduction = (max_val * dim_percent) / 100;
                int dimmed_val = (int)orig_val - dim_reduction;
                if (dimmed_val < 0) dimmed_val = 0;

                uint8_t hi = (dimmed_val >> 8) & 0xFF;
                uint8_t lo = dimmed_val & 0xFF;
                if ((uint16_t)dimmed_val != cur_val) {
                    ddca_set_non_table_vcp_value2(dh, VCP_CODE_BRIGHTNESS, hi, lo);
                    syslog(LOG_NOTICE, "Powerdevil Dimming: Enforced dimming for display %s (original %d, current %d) to %d",
                           key, orig_val, cur_val, dimmed_val);
                }
            }
            ddca_close_display(dh);
        }
        g_free(key);
    }
    ddca_free_display_info_list(dlist);
}

static void restore_brightness(void) {
    DDCA_Display_Info_List *dlist = NULL;
    if (ddca_get_display_info_list2(false, &dlist) != DDCRC_OK || !dlist) {
        return;
    }
    for (int i = 0; i < dlist->ct; i++) {
        DDCA_Display_Info *info = &dlist->info[i];
        char *key = get_display_unique_key(info);
        gpointer orig_val_ptr;
        if (g_hash_table_lookup_extended(original_brightness_map, key, NULL, &orig_val_ptr)) {
            uint16_t orig_val = (uint16_t)GPOINTER_TO_INT(orig_val_ptr);
            DDCA_Display_Handle dh = NULL;
            if (ddca_open_display2(info->dref, false, &dh) == DDCRC_OK) {
                uint8_t hi = (orig_val >> 8) & 0xFF;
                uint8_t lo = orig_val & 0xFF;
                ddca_set_non_table_vcp_value2(dh, VCP_CODE_BRIGHTNESS, hi, lo);
                syslog(LOG_NOTICE, "Powerdevil Dimming: Restored display %s to %d", key, orig_val);
                ddca_close_display(dh);
            }
        }
        g_free(key);
    }
    ddca_free_display_info_list(dlist);
    g_hash_table_remove_all(original_brightness_map);
}

static gpointer powerdevil_dimming_thread(gpointer data) {
    DimmingConfig config = *(DimmingConfig *)data;
    g_free(data);

    original_brightness_map = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    bool is_currently_dimmed = false;

    syslog(LOG_NOTICE, "Powerdevil Dimming Thread: Started (Start: %02d:%02d, Duration: %.2f hours, Dim: %d%%)", 
           config.start_hour, config.start_minute, config.duration_hours, config.dim_percent);

    while (true) {
        GDateTime *now = g_date_time_new_now_local();
        int cur_h = g_date_time_get_hour(now);
        int cur_m = g_date_time_get_minute(now);
        g_date_time_unref(now);

        bool should_be_dimmed = is_time_in_interval(cur_h, cur_m, config.start_hour, config.start_minute, config.duration_hours);

        if (should_be_dimmed) {
            apply_dimming(config.dim_percent);
            is_currently_dimmed = true;
        } else if (is_currently_dimmed) {
            restore_brightness();
            is_currently_dimmed = false;
        }

        g_usleep(60 * G_USEC_PER_SEC);
    }
    return NULL;
}

static bool load_dimming_config(DimmingConfig *config) {
    char *config_fn = find_xdg_config_file("ddcutil", "ddcutilrc");
    if (!config_fn) {
    char *config_path = xdg_config_path();
    char *config_home_file = xdg_config_home_file("ddcutil", "ddcutilrc");
    const char *xdg_config_home = getenv("XDG_CONFIG_HOME");
    const char *xdg_config_dirs = getenv("XDG_CONFIG_DIRS");
    const char *home = getenv("HOME");
    int access_rc = (config_home_file) ? access(config_home_file, R_OK) : -1;

        syslog(LOG_NOTICE,
               "Powerdevil Dimming: Not starting thread because config file ddcutilrc was not found in XDG config paths");
        syslog(LOG_NOTICE,
               "Powerdevil Dimming: Runtime env HOME=%s XDG_CONFIG_HOME=%s XDG_CONFIG_DIRS=%s",
               home ? home : "(unset)",
               xdg_config_home ? xdg_config_home : "(unset)",
               xdg_config_dirs ? xdg_config_dirs : "(unset)");
        syslog(LOG_NOTICE,
               "Powerdevil Dimming: Resolved config search path=%s candidate_home_file=%s access(R_OK)=%d",
               config_path ? config_path : "(null)",
               config_home_file ? config_home_file : "(null)",
               access_rc);

        g_free(config_path);
        g_free(config_home_file);
        return false;
    }

    GKeyFile *key_file = g_key_file_new();
    GError *error = NULL;
    if (!g_key_file_load_from_file(key_file, config_fn, G_KEY_FILE_NONE, &error)) {
        syslog(LOG_WARNING,
               "Powerdevil Dimming: Failed to load config file %s: %s",
               config_fn,
               (error && error->message) ? error->message : "unknown error");
        g_key_file_free(key_file);
        g_clear_error(&error);
        free(config_fn);
        return false;
    }

    config->enabled = g_key_file_get_boolean(key_file, "powerdevil_dimming", "enabled", &error);
    if (error) {
        config->enabled = false;
        g_clear_error(&error);
    }

    config->dim_percent = g_key_file_get_integer(key_file, "powerdevil_dimming", "dim_percent", &error);
    if (error) {
        config->dim_percent = 40;
        g_clear_error(&error);
    }

    config->duration_hours = g_key_file_get_double(key_file, "powerdevil_dimming", "duration_hours", &error);
    if (error) {
        config->duration_hours = 8.0;
        g_clear_error(&error);
    }

    char *time_str = g_key_file_get_string(key_file, "powerdevil_dimming", "start_time", &error);
    if (time_str) {
        if (sscanf(time_str, "%d:%d", &config->start_hour, &config->start_minute) != 2) {
            config->start_hour = 22;
            config->start_minute = 0;
        }
        g_free(time_str);
    } else {
        config->start_hour = 22;
        config->start_minute = 0;
        g_clear_error(&error);
    }

    if (!config->enabled) {
        syslog(LOG_NOTICE,
               "Powerdevil Dimming: Config file %s loaded, but [powerdevil_dimming] enabled is false or missing",
               config_fn);
    } else {
        syslog(LOG_NOTICE,
               "Powerdevil Dimming: Config loaded from %s (enabled=true, start=%02d:%02d, duration=%.2f hours, dim=%d%%)",
               config_fn,
               config->start_hour,
               config->start_minute,
               config->duration_hours,
               config->dim_percent);
    }

    g_key_file_free(key_file);
    free(config_fn);
    return config->enabled;
}

void powerdevil_dimming_init(void) {
    DimmingConfig *config = g_new0(DimmingConfig, 1);
    if (load_dimming_config(config)) {
        GThread *thread = g_thread_new("powerdevil_dimming", powerdevil_dimming_thread, config);
        if (!thread) {
            syslog(LOG_ERR, "Powerdevil Dimming: Failed to create dimming thread");
            g_free(config);
        }
    } else {
        g_free(config);
    }
}
