#include "actions.h"
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "ui/ui.h"
#include "lvgl.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "display/esp32_s3.h"
#include "esp_system.h"
#include <math.h>
#include <sys/time.h>
#include <time.h>
#include <esp_err.h>
#define NVS_NAMESPACE "settings"
#include "hmi_ui_sync.h"
#include "screens.h"   // for objects if you need them

// Stop print confirmation declarations
extern bool ui_is_print_active(void);
extern void ui_notify_print_stopped(void);
extern void marlin_set_resume_pending(bool pending);

// ========== Popup ==========
static lv_obj_t *pause_popup = NULL;
static lv_obj_t *btn_resume = NULL;

static lv_obj_t *filament_popup = NULL;
static lv_obj_t *btn_purge = NULL;
static lv_obj_t *btn_continue = NULL;

static lv_obj_t *insert_filament_popup = NULL;
static lv_obj_t *btn_ok = NULL;

static bool s_print_paused = false;
static void apply_pause_resume_visuals(bool paused);

void print_state_set_paused(bool paused)
{
    s_print_paused = paused;
    apply_pause_resume_visuals(paused);   // updates button label/color
}

static bool s_pausing_in_progress = false;

static bool s_insert_filament_active = false;

void print_state_set_insert(bool active)
{
    s_insert_filament_active = active;
}

bool print_state_is_insert(void)
{
    return s_insert_filament_active;
}

bool print_state_is_paused(void)
{
    return s_print_paused;
}

bool ui_is_pause_popup_visible(void)
{
    if (pause_popup == NULL) {
        return false;
    }
    return !lv_obj_has_flag(pause_popup, LV_OBJ_FLAG_HIDDEN);
}

bool ui_is_filament_popup_visible(void)
{
    if (filament_popup == NULL) {
        return false;
    }
    return !lv_obj_has_flag(filament_popup, LV_OBJ_FLAG_HIDDEN);
}

bool ui_is_insert_filament_popup_visible(void)
{
    if (insert_filament_popup == NULL) {
        return false;
    }
    return !lv_obj_has_flag(insert_filament_popup, LV_OBJ_FLAG_HIDDEN);
}
extern bool ui_is_print_active(void);
extern void marlin_set_resume_pending(bool pending);
extern bool marlin_consume_resume_pending(void);
extern void send_gcode(const char *cmd);
extern void jog_screen_set_status(const char *msg);
extern void pid_indicator_done(void);

static lv_obj_t *pid_indicator = NULL;
static lv_timer_t *pid_blink_timer = NULL;
static bool pid_running = false;
static lv_obj_t *s_save_prompt_box = NULL;
static bool s_z_auto_align_enabled = false;
static bool s_abl_enabled = false;
static bool nvs_load_bool(const char *key, bool default_val);
void create_pause_popup(void);
void show_pause_popup(bool show);

void print_state_set_insert(bool active);

static lv_timer_t *sensor_poll_timer = NULL;

static void sensor_poll_cb(lv_timer_t *timer)
{
    send_gcode("M412 P");
}

#define LOG_TEXTAREA_MAX_CHARS 2500
#define LOG_TEXTAREA_TRIM_BATCH 500
static int s_brightness = 70;   // 0–100
float s_fade_height = 10.0f;
float s_home_x = 0.0f;
float s_home_y = 0.0f;
float s_home_z = 0.0f;

static bool is_routine_telemetry_line(const char *s)
{
    if (s == NULL || s[0] == '\0') {
        return true;
    }
    if (strstr(s, "M105") != NULL) {
        return true;
    }
    if (strncmp(s, "ok T:", 5) == 0 || strncmp(s, "T:", 2) == 0) {
        return true;
    }
    if (strstr(s, "BD:") != NULL) {
        return true;
    }
    return false;
}

static void set_file_browser_locked_async_cb(void *user_data)
{
    bool locked = (user_data != NULL);
    lv_obj_t *list_obj = objects.file_browser_list;
    if (list_obj == NULL) {
        return;
    }

    if (locked) {
        lv_obj_add_state(list_obj, LV_STATE_DISABLED);
        lv_obj_clear_flag(list_obj, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_opa(list_obj, LV_OPA_40, LV_PART_MAIN | LV_STATE_DEFAULT);
    } else {
        lv_obj_clear_state(list_obj, LV_STATE_DISABLED);
        lv_obj_add_flag(list_obj, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_opa(list_obj, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_DEFAULT);
    }
}

void ui_set_file_browser_locked(bool locked)
{
    lv_async_call(set_file_browser_locked_async_cb, (void *)(uintptr_t)(locked ? 1 : 0));
}

// Safe float parser. Returns true only if the string is a valid number.
static bool parse_float_safe(const char *text, float *out)
{
    if (text == NULL || text[0] == '\0') {
        return false;
    }

    char *end = NULL;
    float val = strtof(text, &end);

    // Must consume the whole string and not be NaN/Inf
    if (end == text || *end != '\0' || !isfinite(val)) {
        return false;
    }

    *out = val;
    return true;
}

static void style_confirm_msgbox_dark(lv_obj_t *mbox)
{
    if (!mbox) {
        return;
    }

    /* Dim/dark modal backdrop created automatically when parent == NULL */
    lv_obj_t *modal_bg = lv_obj_get_parent(mbox);
    if (modal_bg) {
        lv_obj_set_style_bg_color(modal_bg, lv_color_hex(0x0B0E14), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(modal_bg, LV_OPA_70, LV_PART_MAIN);
    }

    /* Dialog card itself (#181C24 to match DeepDarkScreen) */
    lv_obj_set_style_bg_color(mbox, lv_color_hex(0x181C24), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(mbox, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(mbox, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(mbox, lv_color_hex(0x4A90E2), LV_PART_MAIN);
    lv_obj_set_style_radius(mbox, 8, LV_PART_MAIN);
    lv_obj_set_style_text_color(mbox, lv_color_hex(0xFEFDFD), LV_PART_MAIN);

    /* Title and text elements inside msgbox */
    lv_obj_t *title = lv_msgbox_get_title(mbox);
    if (title) {
        lv_obj_set_style_text_color(title, lv_color_hex(0xFEFDFD), LV_PART_MAIN);
    }
    lv_obj_t *text = lv_msgbox_get_text(mbox);
    if (text) {
        lv_obj_set_style_text_color(text, lv_color_hex(0xE2E8F0), LV_PART_MAIN);
    }

    /* Yes / Cancel button matrix */
    lv_obj_t *btns = lv_msgbox_get_btns(mbox);
    if (btns) {
        lv_obj_set_style_bg_color(btns, lv_color_hex(0x181C24), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(btns, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_bg_color(btns, lv_color_hex(0x28303D), LV_PART_ITEMS);
        lv_obj_set_style_bg_opa(btns, LV_OPA_COVER, LV_PART_ITEMS);
        lv_obj_set_style_border_width(btns, 1, LV_PART_ITEMS);
        lv_obj_set_style_border_color(btns, lv_color_hex(0x6C7A89), LV_PART_ITEMS);
        lv_obj_set_style_text_color(btns, lv_color_hex(0xFEFDFD), LV_PART_ITEMS);
    }
}

static void power_off_confirm_cb(lv_event_t *e)
{
    lv_obj_t *mbox = lv_event_get_current_target(e);
    uint16_t btn = lv_msgbox_get_active_btn(mbox);
    if (btn == 0) {                 // "Yes"
        send_gcode("M81");
    }
    lv_msgbox_close(mbox);
}

static void reboot_confirm_cb(lv_event_t *e)
{
    lv_obj_t *mbox = lv_event_get_current_target(e);
    uint16_t btn = lv_msgbox_get_active_btn(mbox);
    if (btn == 0) {                 // "Yes"
        send_gcode("M997");
    }
    lv_msgbox_close(mbox);
}

void action_power_off_button_main_screen(lv_event_t *e)
{
    (void)e;
    static const char *btns[] = {"Yes", "Cancel", NULL};
    lv_obj_t *mbox = lv_msgbox_create(NULL, "Power Off",
    "Turn the printer off?",
    btns, false);
    style_confirm_msgbox_dark(mbox);
    lv_obj_center(mbox);
    lv_obj_add_event_cb(mbox, power_off_confirm_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

void action_reboot_button_main_screen(lv_event_t *e)
{
    (void)e;
    static const char *btns[] = {"Yes", "Cancel", NULL};
    lv_obj_t *mbox = lv_msgbox_create(NULL, "Reboot",
    "Reboot the printer?",
    btns, false);
    style_confirm_msgbox_dark(mbox);
    lv_obj_center(mbox);
    lv_obj_add_event_cb(mbox, reboot_confirm_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

// Prototype for the reusable numpad
void show_numpad_for(lv_obj_t *target_label);

static void cap_textarea_length(lv_obj_t *ta, size_t max_chars)
{
    if (ta == NULL) {
        return;
    }

    const char *txt = lv_textarea_get_text(ta);
    if (txt == NULL) {
        return;
    }

    size_t len = strlen(txt);
    if (len <= max_chars) {
        return;
    }

    size_t to_remove = len - max_chars;
    if (to_remove < LOG_TEXTAREA_TRIM_BATCH && len > LOG_TEXTAREA_TRIM_BATCH) {
        to_remove = LOG_TEXTAREA_TRIM_BATCH;
    }

    size_t cut = to_remove;
    while (cut < len && txt[cut - 1] != '\n') {
        cut++;
    }
    if (cut > len) {
        cut = len;
    }

    lv_textarea_set_cursor_pos(ta, 0);
    for (size_t i = 0; i < cut; i++) {
        lv_textarea_del_char_forward(ta);
    }
}

// NVS
static void nvs_save_bool(const char *key, bool value)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        nvs_set_u8(handle, key, value ? 1 : 0);
        err = nvs_commit(handle);
        ESP_LOGI("NVS", "Commit %s = %s", key, err == ESP_OK ? "OK" : "FAIL");
        nvs_close(handle);
    } else {
        ESP_LOGE("NVS", "Open failed: %s", esp_err_to_name(err));
    }
}

static bool nvs_load_bool(const char *key, bool default_val)
{
    nvs_handle_t handle;
    uint8_t val = default_val ? 1 : 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u8(handle, key, &val);
        nvs_close(handle);
    }
    return val != 0;
}

static void nvs_save_u8(const char *key, uint8_t value)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_u8(handle, key, value);
        nvs_commit(handle);
        nvs_close(handle);
    }
}

static uint8_t nvs_load_u8(const char *key, uint8_t default_val)
{
    nvs_handle_t handle;
    uint8_t val = default_val;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u8(handle, key, &val);
        nvs_close(handle);
    }
    return val;
}

void settings_screen_sync_toggles(void)
{
    // Z auto-align (local only)
    if (objects.z_auto_align_switch_settings_screen) {
        if (s_z_auto_align_enabled) {
            lv_obj_add_state(objects.z_auto_align_switch_settings_screen, LV_STATE_CHECKED);
        } else {
            lv_obj_clear_state(objects.z_auto_align_switch_settings_screen, LV_STATE_CHECKED);
        }
    }

    // ABL (local only)
    if (objects.abl_toggle_settings_screen) {
        if (s_abl_enabled) {
            lv_obj_add_state(objects.abl_toggle_settings_screen, LV_STATE_CHECKED);
        } else {
            lv_obj_clear_state(objects.abl_toggle_settings_screen, LV_STATE_CHECKED);
        }
    }

    // Motion Sensor
    if (objects.motion_sensor_toggle_settings_screen) {
        bool on = nvs_load_bool("motion_sensor", false);
        if (on) {
            lv_obj_add_state(objects.motion_sensor_toggle_settings_screen, LV_STATE_CHECKED);
            send_gcode("M412 S1 L10");
            nvs_save_bool("filament_sensor", true);
        } else {
            lv_obj_clear_state(objects.motion_sensor_toggle_settings_screen, LV_STATE_CHECKED);
        }
    }

    // Filament sensor – only ever enable
    if (objects.filament_sensor_toggle_settings_screen) {
        bool on = nvs_load_bool("filament_sensor", true);
        if (on) {
            lv_obj_add_state(objects.filament_sensor_toggle_settings_screen, LV_STATE_CHECKED);
            send_gcode("M412 S1");
        } else {
            lv_obj_clear_state(objects.filament_sensor_toggle_settings_screen, LV_STATE_CHECKED);
            send_gcode("M412 S0");
        }
    }

    // Auto-Power-Off-On
    if (objects.auto_power_off_toggle_settings_screen) {
        bool on = nvs_load_bool("auto_power_off", true);
        if (on) {
            lv_obj_add_state(objects.auto_power_off_toggle_settings_screen, LV_STATE_CHECKED);
            send_gcode("M85 S200");
        } else {
            lv_obj_clear_state(objects.auto_power_off_toggle_settings_screen, LV_STATE_CHECKED);
            send_gcode("M85 S0");
        }
    }



    // Power-loss recovery
    if (objects.power_recovery_toggle_settings_screen) {
        bool on = nvs_load_bool("power_recovery", true);
        if (on) {
            lv_obj_add_state(objects.power_recovery_toggle_settings_screen, LV_STATE_CHECKED);
            send_gcode("M413 S1");
        } else {
            lv_obj_clear_state(objects.power_recovery_toggle_settings_screen, LV_STATE_CHECKED);
            send_gcode("M413 S0");
        }
    }

    // Serial always-on
    if (objects.serial_always_on_toggle_settings_screen) {
        bool on = nvs_load_bool("serial_always_on", true);
        if (on) {
            lv_obj_add_state(objects.serial_always_on_toggle_settings_screen, LV_STATE_CHECKED);
            send_gcode("M155 S2");
        } else {
            lv_obj_clear_state(objects.serial_always_on_toggle_settings_screen, LV_STATE_CHECKED);
            send_gcode("M155 S0");
        }
    }
}

void settings_load_from_nvs(void)
{
    s_z_auto_align_enabled = nvs_load_bool("z_auto_align", false);
    s_abl_enabled          = nvs_load_bool("abl", false);

    // Restore brightness
    s_brightness = nvs_load_u8("brightness", 70);
    int pwm = (s_brightness * 255) / 100;
    set_backlight_brightness(pwm);

    if (objects.display_brightness_slider_settings_screen) {
        lv_slider_set_value(objects.display_brightness_slider_settings_screen, s_brightness, LV_ANIM_OFF);
    }
    if (objects.display_brightness_settings_screen) {
        lv_label_set_text_fmt(objects.display_brightness_settings_screen, "%d%%", s_brightness);
    }

    ESP_LOGI("NVS", "Loaded z_auto_align=%d abl=%d brightness=%d",
    s_z_auto_align_enabled, s_abl_enabled, s_brightness);
    settings_screen_sync_toggles();
}

// ========== REUSABLE NUMERIC KEYPAD ==========
static lv_obj_t *numpad = NULL;
static lv_obj_t *numpad_ta = NULL;
static lv_obj_t *numpad_target = NULL;

static void numpad_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_READY && numpad_target != NULL) {
        const char *txt = lv_textarea_get_text(numpad_ta);
        if (txt && txt[0] != '\0') {
            lv_label_set_text(numpad_target, txt);
        }
    }

    if (numpad) {
        lv_obj_add_flag(numpad, LV_OBJ_FLAG_HIDDEN);
    }
    numpad_target = NULL;
}

void show_numpad_for(lv_obj_t *target_label)
{
    if (target_label == NULL) {
        return;
    }

    numpad_target = target_label;

    if (numpad == NULL) {
        numpad = lv_keyboard_create(lv_scr_act());
        lv_obj_set_size(numpad, 420, 320);
        lv_obj_align(numpad, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_bg_color(numpad, lv_color_hex(0x1A1A1A), 0);
        lv_obj_set_style_border_width(numpad, 2, 0);
        lv_obj_set_style_border_color(numpad, lv_color_hex(0x00F4FF), 0);

        // Number map
        static const char *num_map[] = {
            "1", "2", "3", "\n",
            "4", "5", "6", "\n",
            "7", "8", "9", "\n",
            "-", "0", ".", LV_SYMBOL_BACKSPACE, "\n",
            LV_SYMBOL_OK, LV_SYMBOL_CLOSE, ""
        };

        // Control map — must not be NULL
        static const lv_btnmatrix_ctrl_t num_ctrl[] = {
            1, 1, 1,
            1, 1, 1,
            1, 1, 1,
            1, 1, 1, 1,
            2, 2
        };

        lv_keyboard_set_map(numpad, LV_KEYBOARD_MODE_USER_1, num_map, num_ctrl);
        lv_keyboard_set_mode(numpad, LV_KEYBOARD_MODE_USER_1);

        numpad_ta = lv_textarea_create(numpad);
        lv_obj_set_size(numpad_ta, 380, 40);
        lv_obj_align(numpad_ta, LV_ALIGN_TOP_MID, 0, -52);   // moved up
        lv_obj_set_style_text_align(numpad_ta, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(numpad_ta, &lv_font_montserrat_24, 0);
        lv_keyboard_set_textarea(numpad, numpad_ta);
        lv_obj_set_style_pad_top(numpad, 64, LV_PART_MAIN);
        lv_obj_add_event_cb(numpad, numpad_event_cb, LV_EVENT_READY, NULL);
        lv_obj_add_event_cb(numpad, numpad_event_cb, LV_EVENT_CANCEL, NULL);
    }

    const char *current = lv_label_get_text(target_label);
    lv_textarea_set_text(numpad_ta, (current && current[0]) ? current : "");

    lv_obj_clear_flag(numpad, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(numpad);
}

static void append_and_scroll_textarea(lv_obj_t *ta, const char *msg)
{
    if (ta == NULL || msg == NULL || msg[0] == '\0') {
        return;
    }

    cap_textarea_length(ta, LOG_TEXTAREA_MAX_CHARS);
    lv_textarea_add_text(ta, msg);
    lv_textarea_add_text(ta, "\n");
    lv_textarea_set_cursor_pos(ta, LV_TEXTAREA_CURSOR_LAST);
}

void ui_report_marlin_status(const char *msg)
{
    if (msg == NULL || msg[0] == '\0' || is_routine_telemetry_line(msg)) {
        return;
    }

    if (objects.print_status_log != NULL) {
        append_and_scroll_textarea(objects.print_status_log, msg);
    }
    if (objects.print_status_log_print_screen != NULL) {
        append_and_scroll_textarea(objects.print_status_log_print_screen, msg);
    }
    if (objects.status_log_jog_screen != NULL) {
        lv_textarea_set_text(objects.status_log_jog_screen, msg);
    }

    // New: Settings screen log
    if (objects.print_status_log_setting_screen != NULL) {
        append_and_scroll_textarea(objects.print_status_log_setting_screen, msg);
    }
}

static void save_prompt_btn_cb(lv_event_t *e)
{
    (void)e;
    const char *action = (const char *)lv_event_get_user_data(e);

    if (action != NULL && strcmp(action, "SAVE") == 0) {
        jog_screen_set_status("Saving settings to EEPROM (M500)...");
        send_gcode("M500");
    }

    if (s_save_prompt_box != NULL) {
        lv_obj_del_async(s_save_prompt_box);
        s_save_prompt_box = NULL;
    }
}

void ui_show_save_eeprom_prompt(const char *reason)
{
    if (s_save_prompt_box != NULL) {
        return; // Already open
    }

    // Always float on top of whatever screen is active
    lv_obj_t *parent = lv_layer_top();
    if (parent == NULL) {
        return;
    }

    s_save_prompt_box = lv_obj_create(parent);
    lv_obj_set_size(s_save_prompt_box, 360, 150);
    lv_obj_center(s_save_prompt_box);
    lv_obj_set_style_bg_color(s_save_prompt_box, lv_color_hex(0x1E242B), 0);
    lv_obj_set_style_border_color(s_save_prompt_box, lv_color_hex(0x00F4FF), 0);
    lv_obj_set_style_border_width(s_save_prompt_box, 2, 0);

    lv_obj_t *lbl = lv_label_create(s_save_prompt_box);
    lv_label_set_text_fmt(lbl, "%s\nSave to EEPROM (M500)?",
    (reason && reason[0]) ? reason : "Calibration complete.");
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, 14);

    lv_obj_t *btn_save = lv_btn_create(s_save_prompt_box);
    lv_obj_set_size(btn_save, 140, 44);
    lv_obj_align(btn_save, LV_ALIGN_BOTTOM_LEFT, 20, -14);
    lv_obj_set_style_bg_color(btn_save, lv_color_hex(0x008855), 0);
    lv_obj_add_event_cb(btn_save, save_prompt_btn_cb, LV_EVENT_CLICKED, (void *)"SAVE");

    lv_obj_t *lbl_save = lv_label_create(btn_save);
    lv_label_set_text(lbl_save, "Save M500");
    lv_obj_center(lbl_save);

    lv_obj_t *btn_skip = lv_btn_create(s_save_prompt_box);
    lv_obj_set_size(btn_skip, 140, 44);
    lv_obj_align(btn_skip, LV_ALIGN_BOTTOM_RIGHT, -20, -14);
    lv_obj_set_style_bg_color(btn_skip, lv_color_hex(0x444C56), 0);
    lv_obj_add_event_cb(btn_skip, save_prompt_btn_cb, LV_EVENT_CLICKED, (void *)"SKIP");

    lv_obj_t *lbl_skip = lv_label_create(btn_skip);
    lv_label_set_text(lbl_skip, "Skip");
    lv_obj_center(lbl_skip);
}

static bool s_z_homed = false;

static void jog_update_z_up_state(void)
{
    if (objects.z_up_button_jog_screen == NULL) {
        return;
    }

    if (s_z_homed) {
        lv_obj_clear_state(objects.z_up_button_jog_screen, LV_STATE_DISABLED);
        lv_obj_set_style_opa(objects.z_up_button_jog_screen, LV_OPA_COVER,
        LV_PART_MAIN | LV_STATE_DEFAULT);
    } else {
        lv_obj_add_state(objects.z_up_button_jog_screen, LV_STATE_DISABLED);
        lv_obj_set_style_opa(objects.z_up_button_jog_screen, LV_OPA_40,
        LV_PART_MAIN | LV_STATE_DEFAULT);
    }
}

void jog_mark_z_homed(bool homed)
{
    s_z_homed = homed;
    jog_update_z_up_state();
}

void jog_reset_z_homed(const char *reason)
{
    s_z_homed = false;
    jog_update_z_up_state();
    if (reason != NULL && reason[0] != '\0' && objects.status_log_jog_screen != NULL) {
        lv_textarea_set_text(objects.status_log_jog_screen, reason);
    }
}

extern QueueHandle_t log_queue;

typedef struct {
    uint16_t tx, ty;  // raw touch coords
    uint16_t px, py;  // expected screen coords
} cal_point_t;

static lv_obj_t *keyboard = NULL;
static const char *TAG = "TIME";

void load_time_setting_screen(void)
{
    struct tm now = {};
    time_t t = time(NULL);
    localtime_r(&t, &now);

    lv_roller_set_selected(objects.roller_hour,   now.tm_hour,       LV_ANIM_OFF);
    lv_roller_set_selected(objects.roller_minute, now.tm_min,        LV_ANIM_OFF);
    lv_roller_set_selected(objects.roller_day,    now.tm_mday,       LV_ANIM_OFF);
    lv_roller_set_selected(objects.roller_month,  now.tm_mon,        LV_ANIM_OFF);
    lv_roller_set_selected(objects.roller_year,   now.tm_year - 126, LV_ANIM_OFF);  // 2026-1900=126

    loadScreen(SCREEN_ID_TIME_DATE_SETTING_SCREEN);
}

void action_save_time_setting(lv_event_t *e)
{
    (void)e;
    int hour   = lv_roller_get_selected(objects.roller_hour);
    int minute = lv_roller_get_selected(objects.roller_minute);
    int day    = lv_roller_get_selected(objects.roller_day) ;
    int month  = lv_roller_get_selected(objects.roller_month) + 1;
    int year   = lv_roller_get_selected(objects.roller_year) + 2026;

    struct tm time_to_set = {};
    time_to_set.tm_year  = year - 1900;
    time_to_set.tm_mon   = month - 1;
    time_to_set.tm_mday  = day;
    time_to_set.tm_hour  = hour;
    time_to_set.tm_min   = minute;
    time_to_set.tm_sec   = 0;

    if (bm8563_set_time(rtc_handle, &time_to_set) == ESP_OK) {
        // Sync ESP32 system clock
        time_t t = mktime(&time_to_set);
        struct timeval now = { .tv_sec = t, .tv_usec = 0 };
        settimeofday(&now, NULL);

        ESP_LOGI(TAG, "Time saved: %04d-%02d-%02d %02d:%02d",
        year, month, day, hour, minute);
    } else {
        ESP_LOGE(TAG, "Failed to write time to BM8563.");
    }

    loadScreen(SCREEN_ID_MAIN_SCREEN);
}

// Action triggered when the user taps "Back" or returns from the time setting screen
void action_return_to_main(lv_event_t *e)
{
    action_save_time_setting(e);
}

// Action triggered when the user taps "Save & Apply " on the time setting screen
void action_save_time_button_time_date_setting_screen(lv_event_t *e)
{
    action_save_time_setting(e);
}

// Action triggered when the user taps "CANCEL" on the time setting screen
void action_cancel_time_settings(lv_event_t *e)
{
    (void)e;
    ESP_LOGI("TIME", "Time setting cancel action triggered.");
    loadScreen(SCREEN_ID_MAIN_SCREEN);
}

void action_time_date_setting_screen(lv_event_t *e)
{
    (void)e;
    ESP_LOGI("TIME", "Time setting action triggered.");
    load_time_setting_screen();
}

// Clock update timer callback
void update_clock_labels_timer(lv_timer_t *timer)
{
    (void)timer;
    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);

    char time_str[16];
    char date_str[16];

    // Format time (e.g., "03:45 PM")
    strftime(time_str, sizeof(time_str), "%I:%M %p", &timeinfo);

    // Format date (e.g., "11/06/2026")
    strftime(date_str, sizeof(date_str), "%m/%d/%Y", &timeinfo);

    // Update UI labels safely using objects structure
    if (objects.time_label_main_screen) {
        lv_label_set_text(objects.time_label_main_screen, time_str);
    }
    if (objects.date_year_label_main_screen) {
        lv_label_set_text(objects.date_year_label_main_screen, date_str);
    }

    if (objects.time_label_print_screen) {
        lv_label_set_text(objects.time_label_print_screen, time_str);
    }
    if (objects.date_year_label_print_screen) {
        lv_label_set_text(objects.date_year_label_print_screen, date_str);
    }

    if (objects.time_label_time_date_setting_screen) {
        lv_label_set_text(objects.time_label_time_date_setting_screen, time_str);
    }
    if (objects.date_year_label_time_date_setting_screen) {
        lv_label_set_text(objects.date_year_label_time_date_setting_screen, date_str);
    }
}

static bool calibration_mode = false;
static int cal_step = 0;

static const cal_point_t expected_targets[4] = {
    { .px = 45,  .py = 92  },
    { .px = 755, .py = 92  },
    { .px = 755, .py = 440 },
    { .px = 45,  .py = 440 }
};

static cal_point_t active_cal_pts[4];

// ---- Affine solve + verify  ----

typedef struct {
    float a, b, c;  // x_screen = a*rx + b*ry + c
    float d, e, f;  // y_screen = d*rx + e*ry + f
} affine_t;

// Solve 3x3 system M*x = r using Cramer's rule
static bool solve3(const float m[9], const float r[3], float out[3])
{
    float m00 = m[0], m01 = m[1], m02 = m[2];
    float m10 = m[3], m11 = m[4], m12 = m[5];
    float m20 = m[6], m21 = m[7], m22 = m[8];
    float r0 = r[0], r1 = r[1], r2 = r[2];

    float det = m00 * (m11 * m22 - m12 * m21)
    - m01 * (m10 * m22 - m12 * m20)
    + m02 * (m10 * m21 - m11 * m20);
    if (fabsf(det) < 1e-6f) {
        return false;
    }

    out[0] = (r0 * (m11 * m22 - m12 * m21)
    - m01 * (r1 * m22 - m12 * r2)
    + m02 * (r1 * m21 - m11 * r2)) / det;

    out[1] = (m00 * (r1 * m22 - m12 * r2)
    - r0 * (m10 * m22 - m12 * m20)
    + m02 * (m10 * r2 - r1 * m20)) / det;

    out[2] = (m00 * (m11 * r2 - m12 * r1)
    - m01 * (m10 * r2 - r1 * m20)
    + r0 * (m10 * m21 - m11 * m20)) / det;

    return true;
}

// Compute affine from 3 raw→screen point pairs
static bool affine_from_3(const cal_point_t *pts, affine_t *m)
{
    // x system: a*rx + b*ry + c = sx
    float mx[9] = {
        (float)pts[0].tx, (float)pts[0].ty, 1.0f,
        (float)pts[1].tx, (float)pts[1].ty, 1.0f,
        (float)pts[2].tx, (float)pts[2].ty, 1.0f
    };
    float rx[3] = { (float)pts[0].px, (float)pts[1].px, (float)pts[2].px };
    float ry[3] = { (float)pts[0].py, (float)pts[1].py, (float)pts[2].py };
    float sol[3];

    if (!solve3(mx, rx, sol)) {
        return false;
    }
    m->a = sol[0]; m->b = sol[1]; m->c = sol[2];

    // y system: d*rx + e*ry + f = sy
    if (!solve3(mx, ry, sol)) {
        return false;
    }
    m->d = sol[0]; m->e = sol[1]; m->f = sol[2];
    return true;
}

// Apply affine: raw → screen
static void affine_apply(const affine_t *m, float rx, float ry, float *sx, float *sy)
{
    *sx = m->a * rx + m->b * ry + m->c;
    *sy = m->d * rx + m->e * ry + m->f;
}

static void show_only_crosshair(int index)
{
    lv_obj_add_flag(objects.crosshair_1, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(objects.crosshair_2, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(objects.crosshair_3, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(objects.crosshair_4, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *ch = NULL;
    if (index == 0) {
        ch = objects.crosshair_1;
    } else if (index == 1) {
        ch = objects.crosshair_2;
    } else if (index == 2) {
        ch = objects.crosshair_3;
    } else if (index == 3) {
        ch = objects.crosshair_4;
    }
    if (ch) {
        lv_obj_clear_flag(ch, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_img_recolor(ch, lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_img_recolor_opa(ch, LV_OPA_COVER, 0);
    }
}

void action_on_calibration_touch(lv_event_t *e)
{
    (void)e;
    if (!calibration_mode || cal_step >= 4) {
        return;
    }

    static uint32_t last_tap = 0;
    uint32_t now = xTaskGetTickCount();
    if (now - last_tap < pdMS_TO_TICKS(800)) {
        lv_label_set_text(objects.cal_status_label, "Too fast – wait a moment");
        ESP_LOGW(TAG, "Too fast – restarting calibration");
        goto reject;
    }
    last_tap = now;

    lv_indev_t *indev = lv_indev_get_act();
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    uint16_t raw_x = p.x;
    uint16_t raw_y = p.y;

    if (cal_step > 0) {
        int dx = abs((int)raw_x - (int)active_cal_pts[cal_step - 1].tx);
        int dy = abs((int)raw_y - (int)active_cal_pts[cal_step - 1].ty);
        if (dx < 30 && dy < 30) {
            lv_label_set_text(objects.cal_status_label, "Too close to last point");
            ESP_LOGW(TAG, "Too close to last point – restarting");
            goto reject;
        }
    }

    const uint16_t exp_raw_x[4] = {60, 770, 770, 60};
    const uint16_t exp_raw_y[4] = {100, 100, 440, 440};
    if (abs((int)raw_x - exp_raw_x[cal_step]) > 150 ||
    abs((int)raw_y - exp_raw_y[cal_step]) > 150) {
        lv_label_set_text(objects.cal_status_label, "Tap closer to the cross-hair");
        ESP_LOGW(TAG, "Too far from cross-hair – restarting");
        goto reject;
    }

    // Accepted
    active_cal_pts[cal_step].tx = raw_x;
    active_cal_pts[cal_step].ty = raw_y;
    active_cal_pts[cal_step].px = expected_targets[cal_step].px;
    active_cal_pts[cal_step].py = expected_targets[cal_step].py;

    // Turn current cross-hair green
    lv_obj_t *ch = NULL;
    if (cal_step == 0) {
        ch = objects.crosshair_1;
    } else if (cal_step == 1) {
        ch = objects.crosshair_2;
    } else if (cal_step == 2) {
        ch = objects.crosshair_3;
    } else if (cal_step == 3) {
        ch = objects.crosshair_4;
    }
    if (ch) {
        lv_obj_set_style_img_recolor(ch, lv_color_hex(0x00FF00), 0);
        lv_obj_set_style_img_recolor_opa(ch, LV_OPA_COVER, 0);
    }

    ESP_LOGI(TAG, "Point %d/4 accepted", cal_step + 1);
    lv_label_set_text(objects.cal_status_label, "Good press next cross-hair");
    cal_step++;

    // Show only the next cross-hair
    if (cal_step < 4) {
        show_only_crosshair(cal_step);
    }

    if (cal_step >= 4) {
        affine_t m;
        if (!affine_from_3(active_cal_pts, &m)) {
            ESP_LOGE(TAG, "Calibration failed – start over");
            lv_label_set_text(objects.cal_status_label, "Calibration failed – start over");
            goto reject;
        }

        float vx, vy;
        affine_apply(&m, (float)active_cal_pts[3].tx, (float)active_cal_pts[3].ty, &vx, &vy);
        int vdx = (int)(vx - (float)active_cal_pts[3].px);
        int vdy = (int)(vy - (float)active_cal_pts[3].py);

        ESP_LOGI(TAG, "Verify: expected (%d,%d) got (%.1f,%.1f) err=(%d,%d)",
        active_cal_pts[3].px, active_cal_pts[3].py, vx, vy, vdx, vdy);

        if (vdx * vdx + vdy * vdy > 30 * 30) {
            // Turn first cross-hair red
            if (objects.crosshair_1) {
                lv_obj_set_style_img_recolor(objects.crosshair_1, lv_color_hex(0xFF0000), 0);
                lv_obj_set_style_img_recolor_opa(objects.crosshair_1, LV_OPA_COVER, 0);
            }
            lv_label_set_text(objects.cal_status_label, "Last touch failed – please try again");
            cal_step = 1;               // retry the first point
            show_only_crosshair(1);
            return;
        }

        touch_save_calibration(active_cal_pts);
        calibration_mode = false;
        lv_label_set_text(objects.cal_status_label, "Calibration saved – rebooting");
        ESP_LOGI(TAG, "Calibration verified and saved – rebooting");
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
    return;

    reject:
    cal_step = 0;
    calibration_mode = true;
    show_only_crosshair(0);
    lv_label_set_text(objects.cal_status_label, "Calibration reset – start again");
}

// Action triggered when the user taps "START CAL" on the calibration screen
void action_start_calibration_clicked(lv_event_t *e)
{
    (void)e;
    calibration_mode = true;
    cal_step = 0;
    show_only_crosshair(0);
    lv_label_set_text(objects.cal_status_label, "Tap the cross-hair");
    ESP_LOGI(TAG, "Calibration started – tap near each cross-hair");
}

// Action triggered when the user taps "CANCEL" on the calibration screen
void action_on_cancel_calibration(lv_event_t *e)
{
    (void)e;
    calibration_mode = false;
    cal_step = 0;
    ESP_LOGI("CAL", "Calibration cancel action triggered.");
    loadScreen(SCREEN_ID_MAIN_SCREEN);
}

void action_show_gcode_popup(lv_event_t *e)
{
    (void)e;
    if (!objects.gcode_popup) return;
    lv_obj_clear_flag(objects.gcode_popup, LV_OBJ_FLAG_HIDDEN);
}

void action_hide_gcode_popup(lv_event_t *e)
{
    (void)e;
    lv_obj_add_flag(objects.gcode_popup, LV_OBJ_FLAG_HIDDEN);
}

void action_send_btn_m119(lv_event_t *e)
{
    (void)e;
    send_gcode("M119");
}
void action_send_btn_m114(lv_event_t *e)
{
    (void)e;
    send_gcode("M114");
}
void action_send_btn_m122(lv_event_t *e)
{
    (void)e;
    send_gcode("M122");
}
void action_send_btn_m105(lv_event_t *e)
{
    (void)e;
    send_gcode("M105");
}
void action_send_btn_m503(lv_event_t *e)
{
    (void)e;
    send_gcode("M503");
}
void action_send_btn_g28(lv_event_t *e)
{
    (void)e;
    send_gcode("G28");
}
void action_send_btn_g29(lv_event_t *e)
{
    (void)e;
    send_gcode("G29");
}
void action_send_btn_m84(lv_event_t *e)
{
    (void)e;
    send_gcode("M84");
}
void action_send_btn_m112(lv_event_t *e)
{
    (void)e;
    send_gcode("M112");
}

void action_send_custom_gcode(lv_event_t *e)
{
    (void)e;
    const char *txt = lv_textarea_get_text(objects.custom_gcode);
    if (txt && txt[0]) {
        send_gcode(txt);
        lv_textarea_set_text(objects.custom_gcode, "");
    }
    if (keyboard) {
        lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    }
}

void action_clear_custom_gcode(lv_event_t *e)
{
    (void)e;
    lv_textarea_set_text(objects.custom_gcode, "");
    if (keyboard) {
        lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    }
}

static void keyboard_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {          // user pressed the keyboard’s OK/checkmark
        if (keyboard) {
            lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static const char *gcode_map[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "G", "M", "X", "Y", "Z", "E", "F", "S", "U", "V", "\n",
    " ", ".", "-", LV_SYMBOL_BACKSPACE, "\n",
    LV_SYMBOL_OK, ""
};

static const lv_btnmatrix_ctrl_t gcode_ctrl[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 1, 1, 1,
    2
};

void action_show_keyboard(lv_event_t *e)
{
    (void)e;
    if (keyboard == NULL) {
        keyboard = lv_keyboard_create(lv_scr_act());
        lv_obj_set_size(keyboard, 800, 200);
        lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, -200);
        lv_keyboard_set_textarea(keyboard, objects.custom_gcode);
        lv_keyboard_set_map(keyboard, LV_KEYBOARD_MODE_USER_1, gcode_map, gcode_ctrl);
        lv_keyboard_set_mode(keyboard, LV_KEYBOARD_MODE_USER_1);
        lv_obj_add_event_cb(keyboard, keyboard_event_cb, LV_EVENT_READY, NULL);
    }
    lv_obj_clear_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
}

//File browser buttons

void action_clear_log(lv_event_t *e)
{
    (void)e;
    if (objects.print_status_log) {
        lv_textarea_set_text(objects.print_status_log, "");
    }
}

extern void hmi_sort_and_refresh_files(int mode);
extern void hmi_file_browser_reset_root(void);

static int sort_mode = 0;

void action_sort_files(lv_event_t *e)
{
    (void)e;
    if (ui_is_print_active()) {
        return;
    }

    sort_mode = (sort_mode + 1) % 2; // 0: A -> Z, 1: Z -> A
    hmi_sort_and_refresh_files(sort_mode);
    ESP_LOGI("UI", "Sorted files: %s", (sort_mode == 0) ? "A-Z" : "Z-A");
}

void action_refresh_file_list_button(lv_event_t *e)
{
    (void)e;
    if (ui_is_print_active()) {
        return; // Prevent M22/M21/M20 from interrupting an active print
    }

    hmi_file_browser_reset_root();

    if (objects.file_browser_list) {
        lv_obj_clean(objects.file_browser_list);
    }

    send_gcode("M22");   // Release media
    vTaskDelay(pdMS_TO_TICKS(100));
    send_gcode("M21");   // Re-initialize media slot
    vTaskDelay(pdMS_TO_TICKS(100));
    send_gcode("M20 L"); // Request root file list
}

void action_usb_mount_button_main_screen(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        if (ui_is_print_active()) {
            return;
        }
        // Release before re-mounting so a stale USB handle resets cleanly
        send_gcode("M22 U");
        send_gcode("M21 U");
    }
}
void action_job_label_print_screen(lv_event_t *e)
{
    (void)e;
    // TODO: Implement action job_label_print_screen here
}

void action_fan_speed_slider_print_screen(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *slider = lv_event_get_target(e);
    int pct = lv_slider_get_value(slider); // Assumes slider range is 0..100

    // 1. Update the percentage label live while dragging
    if (code == LV_EVENT_VALUE_CHANGED && objects.fan_speed_percentage != NULL) {
        lv_label_set_text_fmt(objects.fan_speed_percentage, "%d%%", pct);
    }

    // 2. Send M106 once when the finger lifts (or value finishes changing) so UART isn't flooded
    if (code == LV_EVENT_RELEASED) {
        int pwm = (pct * 255 + 50) / 100;
        char cmd[24];
        snprintf(cmd, sizeof(cmd), "M106 S%d\n", pwm);
        // Replace the line below with your actual UART send call:
        send_gcode(cmd);
    }
}

void action_fan_speed_percentage(lv_event_t *e)
{
    (void)e;
    // TODO: Implement action fan_speed_percentage here
}

static void stop_print_confirm_cb(lv_event_t *e)
{
    lv_obj_t *mbox = lv_event_get_current_target(e);
    uint16_t btn = lv_msgbox_get_active_btn(mbox);
    if (btn == 0) {  // "Yes"
        // Clear print/pause/filament/browser lock state
        ui_notify_print_stopped();
        // Abort SD/USB print in Marlin
        send_gcode("M524");
        // Optional safe stop cleanup: turn off hotend, bed, and part fan
        send_gcode("M104 S0");
        send_gcode("M140 S0");
        send_gcode("M106 S0");
        // Safe relative Z lift before X park/home
        send_gcode("G91");
        send_gcode("G1 Z10 F600");
        send_gcode("G90");
        send_gcode("G28 X");
    }
    lv_msgbox_close(mbox);
}

void action_stop_button_print_screen(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        static const char *btns[] = {"Yes", "Cancel", NULL};
        lv_obj_t *mbox = lv_msgbox_create(NULL, "Stop Print",
        "Cancel Print Job?",
        btns, false);
        style_confirm_msgbox_dark(mbox);
        lv_obj_center(mbox);
        lv_obj_add_event_cb(mbox, stop_print_confirm_cb, LV_EVENT_VALUE_CHANGED, NULL);
    }
}

static void lift_z_before_home(void)
{
    send_gcode("G91");
    send_gcode("G1 Z10 F600");
    send_gcode("G90");
}

void action_home_all_button_print_screen(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_CLICKED) {
        lift_z_before_home();
        send_gcode("G28");
    }
}

void action_home_x_button_print_screen(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_CLICKED) {
        lift_z_before_home();
        send_gcode("G28 X");
    }
}

void action_home_y_button_print_screen(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_CLICKED) {
        lift_z_before_home();
        send_gcode("G28 Y");
    }
}

void action_home_z_button_print_screen(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_CLICKED) {
        lift_z_before_home();
        send_gcode("G28 Z");
    }
}

// ─── Fine-Tuning Target Temps ────────────────────────────────────────────────

static bool s_dragging_nozzle = false;
static TickType_t s_nozzle_hold_until = 0;

static bool s_dragging_bed = false;
static TickType_t s_bed_hold_until = 0;

bool ui_should_ignore_nozzle_sync(void)
{
    return s_dragging_nozzle || (xTaskGetTickCount() < s_nozzle_hold_until);
}

bool ui_should_ignore_bed_sync(void)
{
    return s_dragging_bed || (xTaskGetTickCount() < s_bed_hold_until);
}

void action_nozzle_arc_print_screen(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *arc = lv_event_get_target(e);
    if (arc == NULL) {
        return;
    }

    int32_t target_c = lv_arc_get_value(arc);

    // Clamp to sane range (optional but recommended)
    if (target_c < 0) {
        target_c = 0;
    }
    if (target_c > 300) {
        target_c = 300;
    }

    if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
        s_dragging_nozzle = true;
        if (objects.nozzle_arc_target_print_screen) {
            lv_label_set_text_fmt(objects.nozzle_arc_target_print_screen, "%ld°", (long)target_c);
        }
    } else if (code == LV_EVENT_VALUE_CHANGED) {
        if (objects.nozzle_arc_target_print_screen) {
            lv_label_set_text_fmt(objects.nozzle_arc_target_print_screen, "%ld°", (long)target_c);
        }
    } else if (code == LV_EVENT_RELEASED) {
        s_dragging_nozzle = false;
        // Longer holdoff so Marlin's next M105 can't snap the arc back
        s_nozzle_hold_until = xTaskGetTickCount() + pdMS_TO_TICKS(3500);

        // Force the arc value (prevents any visual jump)
        lv_arc_set_value(arc, target_c);

        if (objects.nozzle_arc_target_print_screen) {
            lv_label_set_text_fmt(objects.nozzle_arc_target_print_screen, "%ld°", (long)target_c);
        }

        // Send the real command
        char cmd[24];
        snprintf(cmd, sizeof(cmd), "M104 S%ld", (long)target_c);
        send_gcode(cmd);

        ESP_LOGI("TEMP", "Nozzle target set to %ld°C", (long)target_c);
    }
}

void action_bed_arc_print_screen(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *arc = lv_event_get_target(e);
    if (arc == NULL) {
        return;
    }

    int32_t target_c = lv_arc_get_value(arc);

    // Clamp to sane range
    if (target_c < 0) {
        target_c = 0;
    }
    if (target_c > 120) {
        target_c = 120;
    }

    if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
        s_dragging_bed = true;
        if (objects.bed_arc_target_print_screen) {
            lv_label_set_text_fmt(objects.bed_arc_target_print_screen, "%ld°", (long)target_c);
        }
    } else if (code == LV_EVENT_VALUE_CHANGED) {
        if (objects.bed_arc_target_print_screen) {
            lv_label_set_text_fmt(objects.bed_arc_target_print_screen, "%ld°", (long)target_c);
        }
    } else if (code == LV_EVENT_RELEASED) {
        s_dragging_bed = false;
        // Longer holdoff
        s_bed_hold_until = xTaskGetTickCount() + pdMS_TO_TICKS(3500);
        // Force the arc value
        lv_arc_set_value(arc, target_c);

        if (objects.bed_arc_target_print_screen) {
            lv_label_set_text_fmt(objects.bed_arc_target_print_screen, "%ld°", (long)target_c);
        }

        // Send the real command
        char cmd[24];
        snprintf(cmd, sizeof(cmd), "M140 S%ld", (long)target_c);
        send_gcode(cmd);

        ESP_LOGI("TEMP", "Bed target set to %ld°C", (long)target_c);
    }
}

// ─── Pause/Resume Print ─────────────────────────────────────────────────────────────

static void apply_pause_resume_visuals(bool paused)
{
    lv_obj_t *btn_obj = objects.pause_button_print_screen;
    lv_obj_t *label_obj = objects.pause_resume_button_label;

    if (label_obj != NULL) {
        lv_label_set_text(label_obj, paused ? "RESUME" : "PAUSE");
        lv_obj_set_style_text_color(label_obj, lv_color_hex(0xffffff), LV_PART_MAIN);
    }
    if (btn_obj != NULL) {
        uint32_t bg_hex = paused ? 0x08ed05U : 0xfba002U;
        lv_obj_set_style_bg_color(btn_obj, lv_color_hex(bg_hex), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(btn_obj, LV_OPA_COVER, LV_PART_MAIN);
    }
}
static void set_pause_btn_busy_async_cb(void *user_data)
{
    bool busy = (user_data != NULL);
    lv_obj_t *btn_obj = objects.pause_button_print_screen;
    if (btn_obj == NULL) {
        return;
    }

    if (busy) {
        lv_obj_add_state(btn_obj, LV_STATE_DISABLED);
        lv_obj_clear_flag(btn_obj, LV_OBJ_FLAG_CLICKABLE);
    } else {
        lv_obj_clear_state(btn_obj, LV_STATE_DISABLED);
        lv_obj_add_flag(btn_obj, LV_OBJ_FLAG_CLICKABLE);
    }
}

static void set_pause_btn_busy(bool busy)
{
    lv_async_call(set_pause_btn_busy_async_cb, (void *)(uintptr_t)(busy ? 1 : 0));
}

void marlin_set_pausing_in_progress(bool active)
{
    s_pausing_in_progress = active;
    set_pause_btn_busy(active);
    ESP_LOGI("RESUME", "pausing_in_progress=%d", active ? 1 : 0);
}

void action_pause_resume_button_label(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }

    if (!print_state_is_paused()) {
        send_gcode("M25");
        print_state_set_paused(true);
        marlin_set_pausing_in_progress(true);
    } else {
        marlin_set_pausing_in_progress(false);
        marlin_set_resume_pending(true);
        send_gcode("M108");
        send_gcode("M876 S1");
        print_state_set_paused(false);
        show_pause_popup(false);
    }
}

void action_preheat_button_print_screen(lv_event_t *e)
{
    (void)e;

    const int32_t petg_nozzle_c = 235;
    const int32_t petg_bed_c    = 70;

    s_nozzle_hold_until = xTaskGetTickCount() + pdMS_TO_TICKS(2000);
    s_bed_hold_until    = xTaskGetTickCount() + pdMS_TO_TICKS(2000);

    if (objects.nozzle_arc_print_screen != NULL) {
        lv_arc_set_value(objects.nozzle_arc_print_screen, petg_nozzle_c);
    }
    if (objects.bed_arc_print_screen != NULL) {
        lv_arc_set_value(objects.bed_arc_print_screen, petg_bed_c);
    }
    if (objects.nozzle_arc_target_print_screen != NULL) {
        lv_label_set_text_fmt(objects.nozzle_arc_target_print_screen, "%ld°", (long)petg_nozzle_c);
    }
    if (objects.bed_arc_target_print_screen != NULL) {
        lv_label_set_text_fmt(objects.bed_arc_target_print_screen, "%ld°", (long)petg_bed_c);
    }

    send_gcode("M104 S235");
    send_gcode("M140 S70");
}

void action_cool_button_print_screen(lv_event_t *e)
{
    (void)e;

    s_nozzle_hold_until = xTaskGetTickCount() + pdMS_TO_TICKS(2000);
    s_bed_hold_until    = xTaskGetTickCount() + pdMS_TO_TICKS(2000);

    if (objects.nozzle_arc_print_screen != NULL) {
        lv_arc_set_value(objects.nozzle_arc_print_screen, 0);
    }
    if (objects.bed_arc_print_screen != NULL) {
        lv_arc_set_value(objects.bed_arc_print_screen, 0);
    }
    if (objects.nozzle_arc_target_print_screen != NULL) {
        lv_label_set_text(objects.nozzle_arc_target_print_screen, "0°");
    }
    if (objects.bed_arc_target_print_screen != NULL) {
        lv_label_set_text(objects.bed_arc_target_print_screen, "0°");
    }

    send_gcode("M104 S0");
    send_gcode("M140 S0");
}

static int s_tune_flow_pct = 100;
static int s_tune_speed_pct = 100;

static void tune_refresh_labels(void)
{
    if (objects.tune_flow_label != NULL) {
        lv_label_set_text_fmt(objects.tune_flow_label, "Flow: %d%%", s_tune_flow_pct);
    }
    if (objects.tune_speed_label != NULL) {
        lv_label_set_text_fmt(objects.tune_speed_label, "Speed: %d%%", s_tune_speed_pct);
    }
}

void open_tune_popup(void)
{
    if (objects.tune_popup != NULL) {
        tune_refresh_labels();
        lv_obj_clear_flag(objects.tune_popup, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(objects.tune_popup);
    }
}

void action_tune_button_print_screen(lv_event_t *e)
{
    (void)e;
    open_tune_popup();
}

void action_close_tune_popup_button(lv_event_t *e)
{
    (void)e;
    if (objects.tune_popup != NULL) {
        lv_obj_add_flag(objects.tune_popup, LV_OBJ_FLAG_HIDDEN);
    }
}

void action_babystep_up(lv_event_t *e)
{
    (void)e;
    send_gcode("M290 Z+0.02");
}

void action_babystep_down(lv_event_t *e)
{
    (void)e;
    send_gcode("M290 Z-0.02");
}

void action_flow_up(lv_event_t *e)
{
    (void)e;
    s_tune_flow_pct += 5;
    if (s_tune_flow_pct > 150) {
        s_tune_flow_pct = 150;
    }
    tune_refresh_labels();

    char cmd[32];
    snprintf(cmd, sizeof(cmd), "M221 S%d", s_tune_flow_pct);
    send_gcode(cmd);
}

void action_flow_down(lv_event_t *e)
{
    (void)e;
    s_tune_flow_pct -= 5;
    if (s_tune_flow_pct < 50) {
        s_tune_flow_pct = 50;
    }
    tune_refresh_labels();

    char cmd[32];
    snprintf(cmd, sizeof(cmd), "M221 S%d", s_tune_flow_pct);
    send_gcode(cmd);
}

void action_speed_up(lv_event_t *e)
{
    (void)e;
    s_tune_speed_pct += 10;
    if (s_tune_speed_pct > 250) {
        s_tune_speed_pct = 250;
    }
    tune_refresh_labels();

    char cmd[32];
    snprintf(cmd, sizeof(cmd), "M220 S%d", s_tune_speed_pct);
    send_gcode(cmd);
}

void action_speed_down(lv_event_t *e)
{
    (void)e;
    s_tune_speed_pct -= 10;
    if (s_tune_speed_pct < 20) {
        s_tune_speed_pct = 20;
    }
    tune_refresh_labels();

    char cmd[32];
    snprintf(cmd, sizeof(cmd), "M220 S%d", s_tune_speed_pct);
    send_gcode(cmd);
}

void action_save_tune_popup_button(lv_event_t *e)
{
    (void)e;
    send_gcode("M500");
}

// ============================================================================
// FILAMENT CHANGE SCREEN (SCREEN_ID_FILAMENT_CHANGE_SCREEN = 6)
// ============================================================================

#define FILAMENT_MIN_EXTRUDE_TEMP  180.0f
#define FILAMENT_LOAD_FAST_MM      60.0f
#define FILAMENT_LOAD_PRIME_MM     20.0f
#define FILAMENT_UNLOAD_TIP_MM      5.0f
#define FILAMENT_UNLOAD_RETRACT_MM 75.0f

static float s_filament_step_mm = 5.0f;
static float s_filament_nozzle_cur = 0.0f;
static float s_filament_nozzle_tgt = 0.0f;

static void filament_set_status(const char *msg)
{
    if (objects.ready_label_filament_change_screen != NULL) {
        lv_label_set_text(objects.ready_label_filament_change_screen, msg);
    }
}

static void filament_highlight_step_buttons(void)
{
    struct {
        lv_obj_t *btn;
        float val;
    } steps[] = {
        { objects.steps_per_1mm_button_filament_change_screen,   1.0f },
        { objects.steps_per_5mm_button_filament_change_screen,   5.0f },
        { objects.steps_per_50mm_button_filament_change_screen, 50.0f },
        { objects.steps_per_100mm_button_filament_change_screen, 100.0f },
    };

    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        if (steps[i].btn == NULL) {
            continue;
        }
        bool active = (s_filament_step_mm == steps[i].val);
        lv_obj_set_style_border_color(
        steps[i].btn,
        active ? lv_color_hex(0x00f4ff) : lv_color_hex(0x555555),
        LV_PART_MAIN | LV_STATE_DEFAULT
        );
        lv_obj_set_style_border_width(
        steps[i].btn,
        active ? 2 : 1,
        LV_PART_MAIN | LV_STATE_DEFAULT
        );
    }
}

// Call this from your M105 temperature update handler in main.cpp
void filament_screen_update_temps(float current_t, float target_t)
{
    s_filament_nozzle_cur = current_t;
    s_filament_nozzle_tgt = target_t;

    char buf[16];

    if (objects.nozzle_temp_label_filament_change_screen != NULL) {
        snprintf(buf, sizeof(buf), "%.0f°", current_t);
        lv_label_set_text(objects.nozzle_temp_label_filament_change_screen, buf);
    }

    if (objects.arc_temp_filament_change_screen != NULL) {
        int32_t arc_val = (int32_t)(current_t + 0.5f);
        if (arc_val < 0) {
            arc_val = 0;
        }
        if (arc_val > 300) {
            arc_val = 300;
        }
        lv_arc_set_value(objects.arc_temp_filament_change_screen, arc_val);
    }

    if (objects.temp_ok_label_filament_change_screen != NULL) {
        if (current_t >= FILAMENT_MIN_EXTRUDE_TEMP) {
            lv_label_set_text(objects.temp_ok_label_filament_change_screen, "TEMP OK");
            lv_obj_set_style_text_color(
            objects.temp_ok_label_filament_change_screen,
            lv_color_hex(0x00f4ff),
            LV_PART_MAIN | LV_STATE_DEFAULT
            );
        } else {
            lv_label_set_text(objects.temp_ok_label_filament_change_screen, "COLD (<180C)");
            lv_obj_set_style_text_color(
            objects.temp_ok_label_filament_change_screen,
            lv_color_hex(0xfba002),
            LV_PART_MAIN | LV_STATE_DEFAULT
            );
        }
    }
}

static bool filament_check_temp_ready(void)
{
    if (s_filament_nozzle_cur < FILAMENT_MIN_EXTRUDE_TEMP) {
        filament_set_status("COLD - PREHEAT FIRST");
        return false;
    }
    return true;
}

// --- Navigation ---
void action_change_filament_button_print_screen(lv_event_t *e)
{
    (void)e;
    filament_highlight_step_buttons();
    filament_set_status("READY");
    loadScreen(SCREEN_ID_FILAMENT_CHANGE_SCREEN);
}

void action_back_print_screen_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    loadScreen(SCREEN_ID_PRINT_SCREEN);
}
// --- Step Size Selection (1mm / 5mm / 50mm / 100mm) ---

void action_steps_per_1mm_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    s_filament_step_mm = 1.0f;
    filament_highlight_step_buttons();
    filament_set_status("STEP: 1 MM");
}

void action_steps_per_5mm_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    s_filament_step_mm = 5.0f;
    filament_highlight_step_buttons();
    filament_set_status("STEP: 5 MM");
}

void action_steps_per_50mm_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    s_filament_step_mm = 50.0f;
    filament_highlight_step_buttons();
    filament_set_status("STEP: 50 MM");
}

void action_steps_per_100mm_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    s_filament_step_mm = 100.0f;
    filament_highlight_step_buttons();
    filament_set_status("STEP: 100 MM");
}

// --- Temperature Presets (PLA / PETG / Cooldown) ---
void action_pla_temp_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M104 S210");
    filament_set_status("HEATING PLA (210C)");
}

void action_petg_temp_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M104 S240");
    filament_set_status("HEATING PETG (240C)");
}

void action_cooldown_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M104 S0");
    filament_set_status("HEATER OFF");
}
// --- Manual Extrude / Retract (Uses Selected Step Size) ---

void action_extrude_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    if (!filament_check_temp_ready()) {
        return;
    }

    char cmd[32];
    send_gcode("M83");
    snprintf(cmd, sizeof(cmd), "G1 E%.1f F240", s_filament_step_mm);
    send_gcode(cmd);
    send_gcode("M82");

    snprintf(cmd, sizeof(cmd), "EXTRUDE +%.0f MM", s_filament_step_mm);
    filament_set_status(cmd);
}

void action_retract_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    if (!filament_check_temp_ready()) {
        return;
    }

    char cmd[32];
    send_gcode("M83");
    snprintf(cmd, sizeof(cmd), "G1 E-%.1f F600", s_filament_step_mm);
    send_gcode(cmd);
    send_gcode("M82");

    snprintf(cmd, sizeof(cmd), "RETRACT -%.0f MM", s_filament_step_mm);
    filament_set_status(cmd);
}
// --- Automated Load / Unload Sequences ---

void action_filament_load_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    if (!filament_check_temp_ready()) {
        return;
    }

    char cmd[32];
    send_gcode("M83");
    snprintf(cmd, sizeof(cmd), "G1 E%.1f F600", FILAMENT_LOAD_FAST_MM);
    send_gcode(cmd);
    snprintf(cmd, sizeof(cmd), "G1 E%.1f F180", FILAMENT_LOAD_PRIME_MM);
    send_gcode(cmd);
    send_gcode("M82");

    filament_set_status("LOADING FILAMENT...");
}

void action_filament_unload_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    if (!filament_check_temp_ready()) {
        return;
    }

    char cmd[32];
    send_gcode("M83");
    snprintf(cmd, sizeof(cmd), "G1 E%.1f F200", FILAMENT_UNLOAD_TIP_MM);
    send_gcode(cmd);
    snprintf(cmd, sizeof(cmd), "G1 E-%.1f F1200", FILAMENT_UNLOAD_RETRACT_MM);
    send_gcode(cmd);
    send_gcode("M82");

    filament_set_status("UNLOADING FILAMENT...");
}

// --- Emergency / Quick Stop for Extrude & Retract ---
void action_stop_extrude_button_filament_change_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M410");
    send_gcode("M82");
    filament_set_status("STOPPED");
}

// --- JOG SCREEN------

static float s_jog_step = 0.1f;

// Highlight the active step button with a cyan border (#00f4ff) and dim the others
static void jog_update_step_highlights(void)
{
    lv_obj_t *btns[4] = {
        objects.step_size_button_01_jog_screen,
        objects.step_size_button_1mm_jog_screen,
        objects.step_size_button_10mm_jog_screen,
        objects.step_size_button_100mm_jog_screen
    };
    float vals[4] = { 0.1f, 1.0f, 10.0f, 100.0f };

    for (int i = 0; i < 4; i++) {
        if (btns[i] != NULL) {
            bool active = (s_jog_step == vals[i]);
            lv_obj_set_style_border_width(btns[i], active ? 2 : 1, LV_PART_MAIN | LV_STATE_DEFAULT);
            lv_obj_set_style_border_color(
            btns[i],
            active ? lv_color_hex(0x00f4ff) : lv_color_hex(0x555555),
            LV_PART_MAIN | LV_STATE_DEFAULT
            );
        }
    }
}

// Call this whenever Marlin replies to M114, e.g. "X:123.45 Y:98.70 Z:15.20 E:0.00 Count X:..."
void jog_screen_update_positions(float x, float y, float z)
{
    char buf[24];

    if (objects.x_position_label_jog_screen != NULL) {
        snprintf(buf, sizeof(buf), "%.2f", x);
        lv_label_set_text(objects.x_position_label_jog_screen, buf);
    }
    if (objects.y_position_label_jog_screen != NULL) {
        snprintf(buf, sizeof(buf), "%.2f", y);
        lv_label_set_text(objects.y_position_label_jog_screen, buf);
    }
    if (objects.z_position_label_jog_screen != NULL) {
        snprintf(buf, sizeof(buf), "%.2f", z);
        lv_label_set_text(objects.z_position_label_jog_screen, buf);
    }
}

// Helper to execute a single relative axis jog safely and query position
static void jog_axis_relative(char axis, float delta, int feedrate)
{
    char cmd[48];
    send_gcode("G91");
    snprintf(cmd, sizeof(cmd), "G0 %c%.2f F%d", axis, delta, feedrate);
    send_gcode(cmd);
    send_gcode("G90");
    send_gcode("M114");
}
// --- Step Size Buttons ---

void action_step_size_button_01_jog_screen(lv_event_t *e)
{
    (void)e;
    s_jog_step = 0.1f;
    jog_update_step_highlights();
}

void action_step_size_button_1mm_jog_screen(lv_event_t *e)
{
    (void)e;
    s_jog_step = 1.0f;
    jog_update_step_highlights();
}

void action_step_size_button_10mm_jog_screen(lv_event_t *e)
{
    (void)e;
    s_jog_step = 10.0f;
    jog_update_step_highlights();
}

void action_step_size_button_100mm_jog_screen(lv_event_t *e)
{
    (void)e;
    s_jog_step = 100.0f;
    jog_update_step_highlights();
}

// --- Directional Jog Buttons ---
void action_x_left_button_jog_screen(lv_event_t *e)
{
    (void)e;
    jog_axis_relative('X', -s_jog_step, 3000);
}

void action_x_right_button_jog_screen(lv_event_t *e)
{
    (void)e;
    jog_axis_relative('X', s_jog_step, 3000);
}

void action_y_up_button_jog_screen(lv_event_t *e)
{
    (void)e;
    jog_axis_relative('Y', s_jog_step, 3000);
}

void action_y_down_button_jog_screen(lv_event_t *e)
{
    (void)e;
    jog_axis_relative('Y', -s_jog_step, 3000);
}

// --- Z HotEnd crash protection ---
// Helper to display status/errors in the Jog screen status box
void jog_screen_set_status(const char *msg)
{
    if (msg == NULL) {
        return;
    }
    if (objects.status_log_jog_screen == NULL) {
        ESP_LOGW("JOG_LOG", "status_log_jog_screen is NULL; msg='%s'", msg);
        return;
    }
    ESP_LOGI("JOG_LOG", "Setting status_log_jog_screen: %s", msg);
    lv_textarea_set_text(objects.status_log_jog_screen, msg);
}

void action_z_up_button_jog_screen(lv_event_t *e)
{
    (void)e;
    if (!s_z_homed) {
        jog_screen_set_status("BLOCKED: Home Z (G28 Z) before raising bed (Z-)");
        return;
    }
    // Cap toward-nozzle (Z-) jogs at 10mm for safety
    float z_step = (s_jog_step > 10.0f) ? 10.0f : s_jog_step;
    jog_axis_relative('Z', -z_step, 600);
}

void action_z_down_button_jog_screen(lv_event_t *e)
{
    (void)e;
    float z_step = s_jog_step;
    // Allow full step up to 100mm when moving bed down (Z+) away from nozzle
    jog_axis_relative('Z', z_step, 600);
}
// --- Homing, Calibration & Motors ---

void action_x_home_button_jog_screen(lv_event_t *e)
{
    (void)e;
    jog_screen_set_status("Homing X (G28 X)...");
    send_gcode("G28 X");
    send_gcode("M114");
}

void action_y_home_button_jog_screen(lv_event_t *e)
{
    (void)e;
    jog_screen_set_status("Homing Y (G28 Y)...");
    send_gcode("G28 Y");
    send_gcode("M114");
}

void action_z_home_button_jog_screen(lv_event_t *e)
{
    (void)e;
    s_z_homed = true;
    jog_screen_set_status("Homing Z (G28 Z)...");
    send_gcode("G28 Z");
    send_gcode("M114");
}

void action_all_home_button_jog_screen(lv_event_t *e)
{
    (void)e;
    s_z_homed = true;
    jog_screen_set_status("Homing All (G28)...");
    send_gcode("G28");
    send_gcode("M114");
}

void action_z_auto_align_button_jog_screen(lv_event_t *e)
{
    (void)e;
    jog_screen_set_status("Running Z Auto-Align (G34)...");
    send_gcode("G34");
    send_gcode("M114");
}

void action_auto_bed_level_button_jog_screen(lv_event_t *e)
{
    (void)e;
    jog_screen_set_status("Running Auto Bed Level (G29)...");
    send_gcode("G29");
    send_gcode("M114");
}

// Save Auto-Bed Level mesh & Z-offset to EEPROM
void action_save_button_jog_screen(lv_event_t *e)
{
    (void)e;
    jog_screen_set_status("Saving settings to EEPROM (M500)...");
    send_gcode("M500");
}

void action_motors_off_button_jog_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M84");
}

// --- Navigation ---
void action_back_main_button_jog_screen(lv_event_t *e)
{
    (void)e;
    // Switch back to your main/console screen here, e.g.:
    loadScreen(SCREEN_ID_MAIN_SCREEN);
}

void jog_screen_on_enter(void)
{
    s_jog_step = 0.1f;
    jog_update_step_highlights();

    // Enable or disable Z Auto Align button based on the Settings toggle
    if (objects.z_auto_align_button_jog_screen) {
        if (s_z_auto_align_enabled) {
            lv_obj_clear_state(objects.z_auto_align_button_jog_screen, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(objects.z_auto_align_button_jog_screen, LV_STATE_DISABLED);
        }
    }

    // Enable or disable Auto Bed Level button based on the Settings toggle
    if (objects.auto_bed_level_button_jog_screen) {
        if (s_abl_enabled) {
            lv_obj_clear_state(objects.auto_bed_level_button_jog_screen, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(objects.auto_bed_level_button_jog_screen, LV_STATE_DISABLED);
        }
    }

    if (objects.jog_screen != NULL) {
        lv_scr_load(objects.jog_screen);
    }

    send_gcode("M114");
}

void action_jog_screen(lv_event_t *e)
{
    (void)e;
    jog_screen_on_enter();
}

void action_save_settings_button_settings_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M500");
}

void action_restore_printer_settings_button_settings_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M501");
}

void action_default_printer_settings_button_settings_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M502");
}

void action_load_defaults_button_more_settings_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M502");
}

void action_load_defaults_button_xtra_settings_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M502");
}

void action_load_defaults_button_motion_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M502");
}

void action_setting_screen(lv_event_t *e)
{
    (void)e;
    settings_screen_sync_toggles();
    loadScreen(SCREEN_ID_SETTING_SCREEN);
}

void action_screen_calibrate(lv_event_t *e)
{
    (void)e;
    loadScreen(SCREEN_ID_SCREEN_CALIBRATE);
}

void action_main_screen(lv_event_t *e)
{
    (void)e;
    loadScreen(SCREEN_ID_MAIN_SCREEN);
    ui_set_file_browser_locked(ui_is_print_active());
}

void action_print_screen(lv_event_t *e)
{
    (void)e;
    loadScreen(SCREEN_ID_PRINT_SCREEN);
}

void action_motion_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M503");
    loadScreen(SCREEN_ID_MOTION_SCREEN);
}

void action_more_settings_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M503");
    loadScreen(SCREEN_ID_MORE_SETTINGS_SCREEN);
}

void action_xtra_settings_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M503");
    loadScreen(SCREEN_ID_XTRA_SETTINGS_SCREEN);
}

void action_stepper_driver_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M503");
    loadScreen(SCREEN_ID_STEPPER_DRIVER_SCREEN);
}

void action_z_stepper_driver_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M503");
    loadScreen(SCREEN_ID_Z_STEPPER_DRIVER_SCREEN);
}

void action_info_screen(lv_event_t *e)
{
    (void)e;
    // Switch back to your main/console screen here, e.g.:
    loadScreen(SCREEN_ID_INFO_SCREEN);
}

// ========== MOTION SETTINGS SAVE ==========
void action_save_button_motion_screen(lv_event_t *e)
{
    (void)e;

    float steps_x, steps_y, steps_z, steps_e;
    float accel_x, accel_y, accel_z, accel_e;
    float feed_x,  feed_y,  feed_z,  feed_e;
    float jerk_x,  jerk_y,  jerk_z,  jerk_e;
    float junction;

    // Validate every field first
    if (!parse_float_safe(lv_label_get_text(objects.x_steps_label_motion_screen), &steps_x) ||
    !parse_float_safe(lv_label_get_text(objects.y_steps_label_motion_screen), &steps_y) ||
    !parse_float_safe(lv_label_get_text(objects.z_steps_label_motion_screen), &steps_z) ||
    !parse_float_safe(lv_label_get_text(objects.e_steps_label_motion_screen), &steps_e) ||

    !parse_float_safe(lv_label_get_text(objects.x_max_acceleration_label_motion_screen), &accel_x) ||
    !parse_float_safe(lv_label_get_text(objects.y_max_acceleration_label_motion_screen), &accel_y) ||
    !parse_float_safe(lv_label_get_text(objects.z_max_acceleration_label_motion_screen), &accel_z) ||
    !parse_float_safe(lv_label_get_text(objects.e_max_acceleration_label_motion_screen), &accel_e) ||

    !parse_float_safe(lv_label_get_text(objects.x_max_feed_rate_label_motion_screen), &feed_x) ||
    !parse_float_safe(lv_label_get_text(objects.y_max_feed_rate_label_motion_screen), &feed_y) ||
    !parse_float_safe(lv_label_get_text(objects.z_max_feed_rate_label_motion_screen), &feed_z) ||
    !parse_float_safe(lv_label_get_text(objects.e_max_feed_rate_label_motion_screen), &feed_e) ||

    !parse_float_safe(lv_label_get_text(objects.x_jerk_label_motion_screen), &jerk_x) ||
    !parse_float_safe(lv_label_get_text(objects.y_jerk_label_motion_screen), &jerk_y) ||
    !parse_float_safe(lv_label_get_text(objects.z_jerk_label_motion_screen), &jerk_z) ||
    !parse_float_safe(lv_label_get_text(objects.e_jerk_label_motion_screen), &jerk_e) ||

    !parse_float_safe(lv_label_get_text(objects.junction_deviation_label_motion_screen), &junction)) {
        ui_report_marlin_status("Invalid number in Motion Settings");
        return;
    }

    char buf[160];

    snprintf(buf, sizeof(buf), "M92 X%.2f Y%.2f Z%.2f E%.2f", steps_x, steps_y, steps_z, steps_e);
    send_gcode(buf);

    snprintf(buf, sizeof(buf), "M201 X%.0f Y%.0f Z%.0f E%.0f", accel_x, accel_y, accel_z, accel_e);
    send_gcode(buf);

    snprintf(buf, sizeof(buf), "M203 X%.2f Y%.2f Z%.2f E%.2f", feed_x, feed_y, feed_z, feed_e);
    send_gcode(buf);

    snprintf(buf, sizeof(buf), "M205 X%.2f Y%.2f Z%.2f E%.2f J%.3f", jerk_x, jerk_y, jerk_z, jerk_e, junction);
    send_gcode(buf);

    send_gcode("M500");
    ui_report_marlin_status("Motion settings saved (M500)");
}
// ========== MORE SETTINGS SAVE ==========
void action_save_button_more_settings_screen(lv_event_t *e)
{
    (void)e;

    float accel_print, accel_retract, accel_travel;
    float retract_len, retract_swap, retract_feed, retract_zlift;
    float recover_len, recover_xtra_swap, recover_swap, recover_feed;

    if (!parse_float_safe(lv_label_get_text(objects.print_acceleration_label_more_settings_screen), &accel_print) ||
    !parse_float_safe(lv_label_get_text(objects.e_retraction_acceleration_label_more_settings_screen), &accel_retract) ||
    !parse_float_safe(lv_label_get_text(objects.travel_acceleration_label_more_settings_screen), &accel_travel) ||

    !parse_float_safe(lv_label_get_text(objects.retract_length_label_more_settings_screen), &retract_len) ||
    !parse_float_safe(lv_label_get_text(objects.retract_swap_length_label_more_settings_screen), &retract_swap) ||
    !parse_float_safe(lv_label_get_text(objects.retract_feed_rate_label_more_settings_screen), &retract_feed) ||
    !parse_float_safe(lv_label_get_text(objects.z_lift_on_retraction_label_more_settings_screen), &retract_zlift) ||

    !parse_float_safe(lv_label_get_text(objects.xtra_length_label_more_settings_screen), &recover_len) ||
    !parse_float_safe(lv_label_get_text(objects.xtra_swap_length_label_more_settings_screen), &recover_xtra_swap) ||
    !parse_float_safe(lv_label_get_text(objects.recovery_feedrate_label_more_settings_screen), &recover_swap) ||
    !parse_float_safe(lv_label_get_text(objects.swap_recovery_feedrate_label_more_settings_screen), &recover_feed)) {
        ui_report_marlin_status("Invalid number in More Settings");
        return;
    }

    char buf[160];

    snprintf(buf, sizeof(buf), "M204 P%.0f R%.0f T%.0f", accel_print, accel_retract, accel_travel);
    send_gcode(buf);

    snprintf(buf, sizeof(buf), "M207 S%.2f W%.2f F%.0f Z%.2f", retract_len, retract_swap, retract_feed, retract_zlift);
    send_gcode(buf);

    snprintf(buf, sizeof(buf), "M208 S%.2f W%.2f F%.0f", recover_len, recover_swap, recover_feed);
    send_gcode(buf);

    send_gcode("M500");
    ui_report_marlin_status("More settings saved (M500)");
}

// ========== XTRA SETTINGS SAVE ==========
void action_save_button_xtra_settings_screen(lv_event_t *e)
{
    (void)e;

    float hot_kp, hot_ki, hot_kd;
    float bed_kp, bed_ki, bed_kd;
    float probe_x, probe_y, probe_z;

    if (!parse_float_safe(lv_label_get_text(objects.hotend_kp_label_xtra_settings_screen), &hot_kp) ||
    !parse_float_safe(lv_label_get_text(objects.hotend_ki_label_xtra_settings_screen), &hot_ki) ||
    !parse_float_safe(lv_label_get_text(objects.hotend_kd_label_xtra_settings_screen), &hot_kd) ||

    !parse_float_safe(lv_label_get_text(objects.bed_kp_label_xtra_settings_screen), &bed_kp) ||
    !parse_float_safe(lv_label_get_text(objects.bed_ki_label_xtra_settings_screen), &bed_ki) ||
    !parse_float_safe(lv_label_get_text(objects.bed_kd_label_xtra_settings_screen), &bed_kd) ||

    !parse_float_safe(lv_label_get_text(objects.x_probe_offset_label_xtra_settings_screen), &probe_x) ||
    !parse_float_safe(lv_label_get_text(objects.y_probe_offset_label_xtra_settings_screen), &probe_y) ||
    !parse_float_safe(lv_label_get_text(objects.z_probe_offset_label_xtra_settings_screen), &probe_z)) {
        ui_report_marlin_status("Invalid number in Xtra Settings");
        return;
    }

    // Basic sanity for PID (optional)
    if (hot_kp < 0 || hot_ki < 0 || hot_kd < 0 ||
    bed_kp < 0 || bed_ki < 0 || bed_kd < 0) {
        ui_report_marlin_status("PID values cannot be negative");
        return;
    }

    char buf[128];

    snprintf(buf, sizeof(buf), "M301 P%.2f I%.2f D%.2f", hot_kp, hot_ki, hot_kd);
    send_gcode(buf);

    snprintf(buf, sizeof(buf), "M304 P%.2f I%.2f D%.2f", bed_kp, bed_ki, bed_kd);
    send_gcode(buf);

    snprintf(buf, sizeof(buf), "M851 X%.2f Y%.2f Z%.2f", probe_x, probe_y, probe_z);
    send_gcode(buf);

    send_gcode("M500");
    ui_report_marlin_status("Xtra settings saved (M500)");
}

// Motion Settings
void action_x_steps_label_motion_screen(lv_event_t *e)
{
    (void)e;
    ESP_LOGI("NUMPAD", "X steps label pressed");
    ui_report_marlin_status("Numpad triggered");
    show_numpad_for(objects.x_steps_label_motion_screen);
}

void action_y_steps_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.y_steps_label_motion_screen);
}

void action_z_steps_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.z_steps_label_motion_screen);
}

void action_e_steps_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.e_steps_label_motion_screen);
}

// ========== Remaining Motion Settings fields ==========
void action_x_max_acceleration_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.x_max_acceleration_label_motion_screen);
}
void action_y_max_acceleration_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.y_max_acceleration_label_motion_screen);
}
void action_z_max_acceleration_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.z_max_acceleration_label_motion_screen);
}
void action_e_max_acceleration_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.e_max_acceleration_label_motion_screen);
}

void action_x_max_feed_rate_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.x_max_feed_rate_label_motion_screen);
}
void action_y_max_feed_rate_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.y_max_feed_rate_label_motion_screen);
}
void action_z_max_feed_rate_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.z_max_feed_rate_label_motion_screen);
}
void action_e_max_feed_rate_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.e_max_feed_rate_label_motion_screen);
}

void action_x_jerk_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.x_jerk_label_motion_screen);
}
void action_y_jerk_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.y_jerk_label_motion_screen);
}
void action_z_jerk_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.z_jerk_label_motion_screen);
}
void action_e_jerk_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.e_jerk_label_motion_screen);
}

void action_junction_deviation_label_motion_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.junction_deviation_label_motion_screen);
}

// ========== More Settings fields ==========
void action_print_acceleration_label_more_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.print_acceleration_label_more_settings_screen);
}
void action_e_retraction_acceleration_label_more_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.e_retraction_acceleration_label_more_settings_screen);
}
void action_travel_acceleration_label_more_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.travel_acceleration_label_more_settings_screen);
}

void action_retract_length_label_more_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.retract_length_label_more_settings_screen);
}
void action_retract_swap_length_label_more_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.retract_swap_length_label_more_settings_screen);
}
void action_retract_feed_rate_label_more_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.retract_feed_rate_label_more_settings_screen);
}
void action_z_lift_on_retraction_label_more_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.z_lift_on_retraction_label_more_settings_screen);
}

void action_xtra_length_label_more_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.xtra_length_label_more_settings_screen);
}
void action_xtra_swap_length_label_more_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.xtra_swap_length_label_more_settings_screen);
}
void action_recovery_feedrate_label_more_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.recovery_feedrate_label_more_settings_screen);
}
void action_swap_recovery_feedrate_label_more_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.swap_recovery_feedrate_label_more_settings_screen);
}

// ========== Xtra Settings fields ==========
void action_hotend_kp_label_xtra_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.hotend_kp_label_xtra_settings_screen);
}
void action_hotend_ki_label_xtra_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.hotend_ki_label_xtra_settings_screen);
}
void action_hotend_kd_label_xtra_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.hotend_kd_label_xtra_settings_screen);
}

void action_bed_kp_label_xtra_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.bed_kp_label_xtra_settings_screen);
}
void action_bed_ki_label_xtra_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.bed_ki_label_xtra_settings_screen);
}
void action_bed_kd_label_xtra_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.bed_kd_label_xtra_settings_screen);
}

void action_x_probe_offset_label_xtra_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.x_probe_offset_label_xtra_settings_screen);
}
void action_y_probe_offset_label_xtra_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.y_probe_offset_label_xtra_settings_screen);
}
void action_z_probe_offset_label_xtra_settings_screen(lv_event_t *e)
{
    (void)e;
    show_numpad_for(objects.z_probe_offset_label_xtra_settings_screen);
}

// ========== PID POPUP ==========
static lv_obj_t *pid_popup = NULL;
static lv_obj_t *pid_temp_label = NULL;
static int pid_target_extruder = 0;   // 0 = hotend, -1 = bed

static void pid_popup_close(void)
{
    if (pid_popup) {
        lv_obj_add_flag(pid_popup, LV_OBJ_FLAG_HIDDEN);
    }
}

static void pid_blink_cb(lv_timer_t *t)
{
    (void)t;
    if (pid_indicator == NULL) {
        return;
    }
    if (lv_obj_has_flag(pid_indicator, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_clear_flag(pid_indicator, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(pid_indicator, LV_OBJ_FLAG_HIDDEN);
    }
}

static void pid_indicator_start(void)
{
    pid_running = true;
    if (pid_blink_timer == NULL) {
        pid_blink_timer = lv_timer_create(pid_blink_cb, 400, NULL);
    }
    lv_obj_clear_flag(pid_indicator, LV_OBJ_FLAG_HIDDEN);
}

static void pid_indicator_stop(void)
{
    pid_running = false;
    if (pid_blink_timer) {
        lv_timer_del(pid_blink_timer);
        pid_blink_timer = NULL;
    }
    if (pid_indicator) {
        lv_obj_add_flag(pid_indicator, LV_OBJ_FLAG_HIDDEN);
    }
}

static void pid_start_cb(lv_event_t *e)
{
    (void)e;
    if (pid_temp_label == NULL) {
        return;
    }

    const char *txt = lv_label_get_text(pid_temp_label);
    float temp = 200.0f;
    if (txt && txt[0]) {
        temp = strtof(txt, NULL);
    }

    char buf[32];
    if (pid_target_extruder == 0) {
        snprintf(buf, sizeof(buf), "M303 E0 S%.0f C8", temp);
    } else {
        snprintf(buf, sizeof(buf), "M303 E-1 S%.0f C8", temp);
    }
    send_gcode(buf);
    ui_report_marlin_status(buf);
    pid_indicator_start();
}

static void pid_save_cb(lv_event_t *e)
{
    (void)e;
    send_gcode("M500");
    ui_report_marlin_status("PID values saved (M500)");
    pid_popup_close();
    pid_indicator_stop();
}

static void pid_cancel_cb(lv_event_t *e)
{
    (void)e;
    pid_popup_close();
    pid_indicator_stop();
}

static void pid_temp_click_cb(lv_event_t *e)
{
    (void)e;
    show_numpad_for(pid_temp_label);
}

void show_pid_popup(int extruder, float default_temp)
{
    pid_target_extruder = extruder;

    if (pid_popup == NULL) {
        pid_popup = lv_obj_create(lv_scr_act());
        lv_obj_set_size(pid_popup, 380, 260);
        // Move to the right side
        lv_obj_align(pid_popup, LV_ALIGN_RIGHT_MID, -20, 0);
        lv_obj_set_style_bg_color(pid_popup, lv_color_hex(0x1E242B), 0);
        lv_obj_set_style_border_color(pid_popup, lv_color_hex(0x00F4FF), 0);
        lv_obj_set_style_border_width(pid_popup, 2, 0);
        lv_obj_set_style_radius(pid_popup, 10, 0);

        lv_obj_t *title = lv_label_create(pid_popup);
        lv_label_set_text(title, "PID Autotune");
        lv_obj_set_style_text_color(title, lv_color_hex(0x00F4FF), 0);
        lv_obj_set_style_text_font(title, &lv_font_montserrat_22, 0);
        lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 12);

        lv_obj_t *temp_title = lv_label_create(pid_popup);
        lv_label_set_text(temp_title, "Target Temp:");
        lv_obj_set_style_text_color(temp_title, lv_color_white(), 0);
        lv_obj_align(temp_title, LV_ALIGN_TOP_LEFT, 30, 55);

        pid_temp_label = lv_label_create(pid_popup);
        lv_obj_set_size(pid_temp_label, 120, 40);
        lv_obj_align(pid_temp_label, LV_ALIGN_TOP_RIGHT, -30, 52);
        lv_obj_set_style_bg_color(pid_temp_label, lv_color_hex(0x333333), 0);
        lv_obj_set_style_bg_opa(pid_temp_label, LV_OPA_COVER, 0);
        lv_obj_set_style_text_align(pid_temp_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_pad_top(pid_temp_label, 6, 0);   // tweak this value
        lv_obj_set_style_text_font(pid_temp_label, &lv_font_montserrat_24, 0);
        lv_obj_set_style_text_color(pid_temp_label, lv_color_white(), 0);
        lv_obj_add_flag(pid_temp_label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(pid_temp_label, pid_temp_click_cb, LV_EVENT_CLICKED, NULL);

        // Red indicator (hidden until PID starts)
        pid_indicator = lv_obj_create(pid_popup);
        lv_obj_set_size(pid_indicator, 18, 18);
        lv_obj_align(pid_indicator, LV_ALIGN_TOP_RIGHT, -15, 12);
        lv_obj_set_style_radius(pid_indicator, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(pid_indicator, lv_color_hex(0xFF3333), 0);
        lv_obj_set_style_border_width(pid_indicator, 0, 0);
        lv_obj_add_flag(pid_indicator, LV_OBJ_FLAG_HIDDEN);

        // CANCEL button
        lv_obj_t *btn_cancel = lv_btn_create(pid_popup);
        lv_obj_set_size(btn_cancel, 140, 48);
        lv_obj_align(btn_cancel, LV_ALIGN_BOTTOM_LEFT, 20, -65);
        lv_obj_set_style_bg_color(btn_cancel, lv_color_hex(0xCC6600), 0);  // orange
        lv_obj_add_event_cb(btn_cancel, pid_cancel_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lbl_cancel = lv_label_create(btn_cancel);
        lv_label_set_text(lbl_cancel, "CANCEL");
        lv_obj_center(lbl_cancel);

        // START button
        lv_obj_t *btn_start = lv_btn_create(pid_popup);
        lv_obj_set_size(btn_start, 140, 48);
        lv_obj_align(btn_start, LV_ALIGN_BOTTOM_LEFT, 20, -5);
        lv_obj_set_style_bg_color(btn_start, lv_color_hex(0x008855), 0);
        lv_obj_add_event_cb(btn_start, pid_start_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lbl_start = lv_label_create(btn_start);
        lv_label_set_text(lbl_start, "START");
        lv_obj_center(lbl_start);

        // SAVE button (only this one closes the popup)
        lv_obj_t *btn_save = lv_btn_create(pid_popup);
        lv_obj_set_size(btn_save, 140, 48);
        lv_obj_align(btn_save, LV_ALIGN_BOTTOM_RIGHT, -20, -5);
        lv_obj_set_style_bg_color(btn_save, lv_color_hex(0x0066AA), 0);
        lv_obj_add_event_cb(btn_save, pid_save_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lbl_save = lv_label_create(btn_save);
        lv_label_set_text(lbl_save, "SAVE");
        lv_obj_center(lbl_save);
    }

    char buf[16];
    snprintf(buf, sizeof(buf), "%.0f", default_temp);
    lv_label_set_text(pid_temp_label, buf);

    lv_obj_clear_flag(pid_popup, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(pid_popup);
}

// Call these from your existing PID buttons
void action_manual_hotend_pid_button_settings_screen(lv_event_t *e)
{
    (void)e;
    show_pid_popup(0, 200.0f);   // Hotend, default 200 °C
}

void action_manual_bed_pid_button_settings_screen(lv_event_t *e)
{
    (void)e;
    show_pid_popup(-1, 60.0f);   // Bed, default 60 °C
}

// ========== Settings Screen Toggles ==========

void action_motion_sensor_toggle_settings_screen(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);

    nvs_save_bool("motion_sensor", on);

    if (on) {
        // Motion on → also force filament sensor on
        send_gcode("M412 S1 L10");
        nvs_save_bool("filament_sensor", true);

        // Update the filament switch UI if it exists
        if (objects.filament_sensor_toggle_settings_screen) {
            lv_obj_add_state(objects.filament_sensor_toggle_settings_screen, LV_STATE_CHECKED);
        }
    } else {
        // Motion off → switch only (filament still on)
        send_gcode("M412 S1 L0");
    }

    send_gcode("M500");
}

void action_auto_power_off_toggle_settings_screen(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    nvs_save_bool("auto_power_off", on);
    send_gcode(on ? "M85 S200" : "M85 S0");
    send_gcode("M500");
}

void action_power_recovery_toggle_settings_screen(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    nvs_save_bool("power_recovery", on);
    send_gcode(on ? "M413 S1" : "M413 S0");
    send_gcode("M500");
}


void action_filament_sensor_toggle_settings_screen(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);

    nvs_save_bool("filament_sensor", on);

    if (on) {
        send_gcode("M412 S1");
    } else {
        // Filament off → also force motion off
        send_gcode("M412 S0");
        nvs_save_bool("motion_sensor", false);

        if (objects.motion_sensor_toggle_settings_screen) {
            lv_obj_clear_state(objects.motion_sensor_toggle_settings_screen, LV_STATE_CHECKED);
        }
    }

    send_gcode("M500");
}

void action_abl_toggle_settings_screen(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    s_abl_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    nvs_save_bool("abl", s_abl_enabled);
    ESP_LOGI("NVS", "Saved abl=%d", s_abl_enabled);

    if (objects.auto_bed_level_button_jog_screen) {
        if (s_abl_enabled) {
            lv_obj_clear_state(objects.auto_bed_level_button_jog_screen, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(objects.auto_bed_level_button_jog_screen, LV_STATE_DISABLED);
        }
    }
}

void action_serial_always_on_toggle_settings_screen(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    nvs_save_bool("serial_always_on", on);
    send_gcode(on ? "M155 S2" : "M155 S0");
    send_gcode("M500");
}

void action_z_auto_align_switch_settings_screen(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    s_z_auto_align_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    nvs_save_bool("z_auto_align", s_z_auto_align_enabled);
    ESP_LOGI("NVS", "Saved z_auto_align=%d", s_z_auto_align_enabled);

    if (objects.z_auto_align_button_jog_screen) {
        if (s_z_auto_align_enabled) {
            lv_obj_clear_state(objects.z_auto_align_button_jog_screen, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(objects.z_auto_align_button_jog_screen, LV_STATE_DISABLED);
        }
    }
}

// ========== Z Fade Height Popup ==========
static lv_obj_t *fade_popup = NULL;
static lv_obj_t *fade_value_label = NULL;

static void fade_popup_close(void)
{
    if (fade_popup) {
        lv_obj_add_flag(fade_popup, LV_OBJ_FLAG_HIDDEN);
    }
}

static void fade_save_cb(lv_event_t *e)
{
    (void)e;
    const char *txt = lv_label_get_text(fade_value_label);
    float val = 10.0f;
    if (txt && txt[0]) {
        val = strtof(txt, NULL);
    }

    char buf[32];
    snprintf(buf, sizeof(buf), "M420 Z%.2f", val);
    send_gcode(buf);
    send_gcode("M500");
    ui_report_marlin_status("Z Fade Height saved");
    fade_popup_close();
}

static void fade_value_click_cb(lv_event_t *e)
{
    (void)e;
    show_numpad_for(fade_value_label);
}

void show_fade_popup(void)
{
    if (fade_popup == NULL) {
        fade_popup = lv_obj_create(lv_scr_act());
        lv_obj_set_size(fade_popup, 340, 200);
        lv_obj_align(fade_popup, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_bg_color(fade_popup, lv_color_hex(0x1E242B), 0);
        lv_obj_set_style_border_color(fade_popup, lv_color_hex(0x00F4FF), 0);
        lv_obj_set_style_border_width(fade_popup, 2, 0);
        lv_obj_set_style_radius(fade_popup, 10, 0);

        lv_obj_t *title = lv_label_create(fade_popup);
        lv_label_set_text(title, "Z Fade Height");
        lv_obj_set_style_text_color(title, lv_color_hex(0x00F4FF), 0);
        lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
        lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 12);

        fade_value_label = lv_label_create(fade_popup);
        lv_obj_set_size(fade_value_label, 140, 40);
        lv_obj_align(fade_value_label, LV_ALIGN_CENTER, 0, -10);
        lv_obj_set_style_bg_color(fade_value_label, lv_color_hex(0x333333), 0);
        lv_obj_set_style_bg_opa(fade_value_label, LV_OPA_COVER, 0);
        lv_obj_set_style_text_align(fade_value_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(fade_value_label, &lv_font_montserrat_22, 0);
        lv_obj_set_style_text_color(fade_value_label, lv_color_white(), 0);
        lv_obj_add_flag(fade_value_label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(fade_value_label, fade_value_click_cb, LV_EVENT_CLICKED, NULL);

        lv_obj_t *btn_save = lv_btn_create(fade_popup);
        lv_obj_set_size(btn_save, 120, 44);
        lv_obj_align(btn_save, LV_ALIGN_BOTTOM_MID, 0, -16);
        lv_obj_set_style_bg_color(btn_save, lv_color_hex(0x0066AA), 0);
        lv_obj_add_event_cb(btn_save, fade_save_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lbl = lv_label_create(btn_save);
        lv_label_set_text(lbl, "SAVE");
        lv_obj_center(lbl);
    }

    char buf[16];
    snprintf(buf, sizeof(buf), "%.2f", s_fade_height);
    lv_label_set_text(fade_value_label, buf);

    lv_obj_clear_flag(fade_popup, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(fade_popup);
}

// ========== Home Offset Popup ==========
static lv_obj_t *home_popup = NULL;
static lv_obj_t *home_x_label = NULL;
static lv_obj_t *home_y_label = NULL;
static lv_obj_t *home_z_label = NULL;

static void home_popup_close(void)
{
    if (home_popup) {
        lv_obj_add_flag(home_popup, LV_OBJ_FLAG_HIDDEN);
    }
}

static void home_save_cb(lv_event_t *e)
{
    (void)e;
    float x = strtof(lv_label_get_text(home_x_label), NULL);
    float y = strtof(lv_label_get_text(home_y_label), NULL);
    float z = strtof(lv_label_get_text(home_z_label), NULL);

    char buf[48];
    snprintf(buf, sizeof(buf), "M206 X%.2f Y%.2f Z%.2f", x, y, z);
    send_gcode(buf);
    send_gcode("M500");
    ui_report_marlin_status("Home Offset saved");
    home_popup_close();
}

static void home_x_click_cb(lv_event_t *e)
{
    (void)e;
    show_numpad_for(home_x_label);
}
static void home_y_click_cb(lv_event_t *e)
{
    (void)e;
    show_numpad_for(home_y_label);
}
static void home_z_click_cb(lv_event_t *e)
{
    (void)e;
    show_numpad_for(home_z_label);
}

void show_home_offset_popup(void)
{
    if (home_popup == NULL) {
        home_popup = lv_obj_create(lv_scr_act());
        lv_obj_set_size(home_popup, 380, 240);
        lv_obj_align(home_popup, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_bg_color(home_popup, lv_color_hex(0x1E242B), 0);
        lv_obj_set_style_border_color(home_popup, lv_color_hex(0x00F4FF), 0);
        lv_obj_set_style_border_width(home_popup, 2, 0);
        lv_obj_set_style_radius(home_popup, 10, 0);

        lv_obj_t *title = lv_label_create(home_popup);
        lv_label_set_text(title, "Home Offset");
        lv_obj_set_style_text_color(title, lv_color_hex(0x00F4FF), 0);
        lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
        lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 10);

        // X
        lv_obj_t *lx = lv_label_create(home_popup);
        lv_label_set_text(lx, "X:");
        lv_obj_set_style_text_color(lx, lv_color_white(), 0);
        lv_obj_align(lx, LV_ALIGN_TOP_LEFT, 30, 55);
        home_x_label = lv_label_create(home_popup);
        lv_obj_set_size(home_x_label, 100, 36);
        lv_obj_align(home_x_label, LV_ALIGN_TOP_RIGHT, -30, 50);
        lv_obj_set_style_bg_color(home_x_label, lv_color_hex(0x333333), 0);
        lv_obj_set_style_bg_opa(home_x_label, LV_OPA_COVER, 0);
        lv_obj_set_style_text_align(home_x_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(home_x_label, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(home_x_label, lv_color_white(), 0);
        lv_obj_add_flag(home_x_label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(home_x_label, home_x_click_cb, LV_EVENT_CLICKED, NULL);

        // Y
        lv_obj_t *ly = lv_label_create(home_popup);
        lv_label_set_text(ly, "Y:");
        lv_obj_set_style_text_color(ly, lv_color_white(), 0);
        lv_obj_align(ly, LV_ALIGN_TOP_LEFT, 30, 100);
        home_y_label = lv_label_create(home_popup);
        lv_obj_set_size(home_y_label, 100, 36);
        lv_obj_align(home_y_label, LV_ALIGN_TOP_RIGHT, -30, 95);
        lv_obj_set_style_bg_color(home_y_label, lv_color_hex(0x333333), 0);
        lv_obj_set_style_bg_opa(home_y_label, LV_OPA_COVER, 0);
        lv_obj_set_style_text_align(home_y_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(home_y_label, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(home_y_label, lv_color_white(), 0);
        lv_obj_add_flag(home_y_label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(home_y_label, home_y_click_cb, LV_EVENT_CLICKED, NULL);

        // Z
        lv_obj_t *lz = lv_label_create(home_popup);
        lv_label_set_text(lz, "Z:");
        lv_obj_set_style_text_color(lz, lv_color_white(), 0);
        lv_obj_align(lz, LV_ALIGN_TOP_LEFT, 30, 145);
        home_z_label = lv_label_create(home_popup);
        lv_obj_set_size(home_z_label, 100, 36);
        lv_obj_align(home_z_label, LV_ALIGN_TOP_RIGHT, -30, 140);
        lv_obj_set_style_bg_color(home_z_label, lv_color_hex(0x333333), 0);
        lv_obj_set_style_bg_opa(home_z_label, LV_OPA_COVER, 0);
        lv_obj_set_style_text_align(home_z_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(home_z_label, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(home_z_label, lv_color_white(), 0);
        lv_obj_add_flag(home_z_label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(home_z_label, home_z_click_cb, LV_EVENT_CLICKED, NULL);

        lv_obj_t *btn_save = lv_btn_create(home_popup);
        lv_obj_set_size(btn_save, 120, 40);
        lv_obj_align(btn_save, LV_ALIGN_BOTTOM_MID, 0, -12);
        lv_obj_set_style_bg_color(btn_save, lv_color_hex(0x0066AA), 0);
        lv_obj_add_event_cb(btn_save, home_save_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lbl = lv_label_create(btn_save);
        lv_label_set_text(lbl, "SAVE");
        lv_obj_center(lbl);
    }

    char buf[16];
    snprintf(buf, sizeof(buf), "%.2f", s_home_x);
    lv_label_set_text(home_x_label, buf);
    snprintf(buf, sizeof(buf), "%.2f", s_home_y);
    lv_label_set_text(home_y_label, buf);
    snprintf(buf, sizeof(buf), "%.2f", s_home_z);
    lv_label_set_text(home_z_label, buf);

    lv_obj_clear_flag(home_popup, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(home_popup);
}

// ========== Pause Resume Popup ==========

static void resume_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        marlin_set_pausing_in_progress(false);
        marlin_set_resume_pending(true);
        ESP_LOGI("RESUME", "Resume tapped -> sending M108 (M876 S1 armed for Paused prompt)");
        send_gcode("M108");
        send_gcode("M876 S1");
        show_pause_popup(false);
    }
}

void create_pause_popup(void)
{
    pause_popup = lv_obj_create(lv_layer_top());
    lv_obj_set_size(pause_popup, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(pause_popup, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(pause_popup, LV_OPA_70, 0);
    lv_obj_set_style_border_width(pause_popup, 0, 0);
    lv_obj_add_flag(pause_popup, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *box = lv_obj_create(pause_popup);
    lv_obj_set_size(box, 300, 200);
    lv_obj_center(box);
    lv_obj_set_style_bg_color(box, lv_color_hex(0x2c2c2c), 0);
    lv_obj_set_style_radius(box, 12, 0);

    lv_obj_t *label = lv_label_create(box);
    lv_label_set_text(label, "Paused");
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, 15);
    lv_obj_set_style_text_color(label, lv_color_hex(0xffffff), 0);

    btn_resume = lv_btn_create(box);
    lv_obj_set_size(btn_resume, 130, 45);
    lv_obj_align(btn_resume, LV_ALIGN_BOTTOM_MID, 0, -15);
    lv_obj_set_style_bg_color(btn_resume, lv_color_hex(0x08ed05), 0);
    lv_obj_add_event_cb(btn_resume, resume_event_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_resume = lv_label_create(btn_resume);
    lv_label_set_text(lbl_resume, "Resume");
    lv_obj_center(lbl_resume);
    lv_obj_set_style_text_color(lbl_resume, lv_color_hex(0x000000), 0);
}

void show_pause_popup(bool show)
{

    if (show) {
        if (pause_popup == NULL) {
            create_pause_popup();
        }
        if (pause_popup != NULL) {
            lv_obj_clear_flag(pause_popup, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(pause_popup);
        }
    } else if (pause_popup != NULL) {
        lv_obj_add_flag(pause_popup, LV_OBJ_FLAG_HIDDEN);
    }
}

// ========== Insert Filament Popup ==========

static void insert_filament_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        send_gcode("M108");
        send_gcode("M876 S1");
        show_insert_filament_popup(false);
        show_pause_popup(false);
        print_state_set_insert(false);
        print_state_set_paused(false);
    }
}

void create_insert_filament_popup(void)
{
    insert_filament_popup = lv_obj_create(lv_layer_top());
    lv_obj_set_size(insert_filament_popup, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(insert_filament_popup, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(insert_filament_popup, LV_OPA_70, 0);
    lv_obj_set_style_border_width(insert_filament_popup, 0, 0);
    lv_obj_add_flag(insert_filament_popup, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *box = lv_obj_create(insert_filament_popup);
    lv_obj_set_size(box, 320, 200);
    lv_obj_center(box);
    lv_obj_set_style_bg_color(box, lv_color_hex(0x2c2c2c), 0);
    lv_obj_set_style_radius(box, 12, 0);

    lv_obj_t *label = lv_label_create(box);
    lv_label_set_text(label, "Insert Filament");
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, 15);
    lv_obj_set_style_text_color(label, lv_color_hex(0xffffff), 0);

    btn_ok = lv_btn_create(box);
    lv_obj_set_size(btn_ok, 130, 45);
    lv_obj_align(btn_ok, LV_ALIGN_BOTTOM_MID, 0, -15);
    lv_obj_set_style_bg_color(btn_ok, lv_color_hex(0x08ed05), 0);
    lv_obj_add_event_cb(btn_ok, insert_filament_event_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_ok = lv_label_create(btn_ok);
    lv_label_set_text(lbl_ok, "OK");
    lv_obj_center(lbl_ok);
    lv_obj_set_style_text_color(lbl_ok, lv_color_hex(0x000000), 0);
}

void show_insert_filament_popup(bool show)
{

    if (show) {
        if (insert_filament_popup == NULL) {
            create_insert_filament_popup();
        }
        if (insert_filament_popup != NULL) {
            lv_obj_clear_flag(insert_filament_popup, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(insert_filament_popup);
        }
    } else if (insert_filament_popup != NULL) {
        lv_obj_add_flag(insert_filament_popup, LV_OBJ_FLAG_HIDDEN);
    }
}

// ========== Filament change Popup ==========

static void purge_more_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        send_gcode("M876 S0");
    }
}

static void continue_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        send_gcode("M876 S1");
        send_gcode("M108");
        show_filament_popup(false);
        print_state_set_paused(false);
        show_pause_popup(false);

    }
}

void create_filament_popup(void)
{
    filament_popup = lv_obj_create(lv_layer_top());
    lv_obj_set_size(filament_popup, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(filament_popup, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(filament_popup, LV_OPA_70, 0);
    lv_obj_set_style_border_width(filament_popup, 0, 0);
    lv_obj_add_flag(filament_popup, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *box = lv_obj_create(filament_popup);
    lv_obj_set_size(box, 300, 200);
    lv_obj_center(box);
    lv_obj_set_style_bg_color(box, lv_color_hex(0x2c2c2c), 0);
    lv_obj_set_style_radius(box, 12, 0);

    lv_obj_t *label = lv_label_create(box);
    lv_label_set_text(label, "Filament Change");
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, 15);
    lv_obj_set_style_text_color(label, lv_color_hex(0xffffff), 0);

    btn_purge = lv_btn_create(box);
    lv_obj_set_size(btn_purge, 110, 45);
    lv_obj_align(btn_purge, LV_ALIGN_BOTTOM_LEFT, 5, -15);
    lv_obj_set_style_bg_color(btn_purge, lv_color_hex(0xfba002), 0);
    lv_obj_add_event_cb(btn_purge, purge_more_event_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_purge = lv_label_create(btn_purge);
    lv_label_set_text(lbl_purge, "PurgeMore");
    lv_obj_center(lbl_purge);
    lv_obj_set_style_text_color(lbl_purge, lv_color_hex(0x000000), 0);

    btn_continue = lv_btn_create(box);
    lv_obj_set_size(btn_continue, 110, 45);
    lv_obj_align(btn_continue, LV_ALIGN_BOTTOM_RIGHT, -5, -15);
    lv_obj_set_style_bg_color(btn_continue, lv_color_hex(0x08ed05), 0);
    lv_obj_add_event_cb(btn_continue, continue_event_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_cont = lv_label_create(btn_continue);
    lv_label_set_text(lbl_cont, "Continue");
    lv_obj_center(lbl_cont);
    lv_obj_set_style_text_color(lbl_cont, lv_color_hex(0x000000), 0);
}

void show_filament_popup(bool show)
{

    if (show) {
        if (filament_popup == NULL) {
            create_filament_popup();
        }
        if (filament_popup != NULL) {
            lv_obj_clear_flag(filament_popup, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(filament_popup);
        }
    } else if (filament_popup != NULL) {
        lv_obj_add_flag(filament_popup, LV_OBJ_FLAG_HIDDEN);
    }
}

// ========== Button handlers ==========
void action_z_fade_height_button_settings_screen(lv_event_t *e)
{
    (void)e;
    show_fade_popup();
}

void action_home_offset_button_settings_screen(lv_event_t *e)
{
    (void)e;
    show_home_offset_popup();
}


void action_display_brightness_slider_settings_screen(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);   // 0–100
    s_brightness = value;

    // Update the percentage label
    if (objects.display_brightness_settings_screen) {
        lv_label_set_text_fmt(objects.display_brightness_settings_screen, "%d%%", value);
    }

    // Convert 0–100 to the range your backlight function expects (usually 0–255)
    int pwm = (value * 255) / 100;
    set_backlight_brightness(pwm);          // from esp32_s3.c

    // Save on release so we don’t write NVS on every tiny move
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        nvs_save_u8("brightness", (uint8_t)value);
    }
}

// ========== X Driver Controls ==========

void action_x_rms_current_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.x_rms_current) {
        lv_label_set_text_fmt(objects.x_rms_current, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M906 X%d", value);
        send_gcode(buf);
    }
}

void action_x_stallguard_threshold_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.x_stallguard_threshold) {
        lv_label_set_text_fmt(objects.x_stallguard_threshold, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M914 X%d", value);
        send_gcode(buf);
    }
}

void action_x_hybrid_threshold_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.x_hybrid_threshold) {
        lv_label_set_text_fmt(objects.x_hybrid_threshold, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M913 X%d", value);
        send_gcode(buf);
    }
}

void action_x_stealthchop_toggle(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    send_gcode(on ? "M569 S1 X" : "M569 S0 X");
}

// ========== Y Driver Controls ==========

void action_y_rms_current_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.y_rms_current) {
        lv_label_set_text_fmt(objects.y_rms_current, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M906 Y%d", value);
        send_gcode(buf);
    }
}

void action_y_stallguard_threshold_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.y_stallguard_threshold) {
        lv_label_set_text_fmt(objects.y_stallguard_threshold, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M914 Y%d", value);
        send_gcode(buf);
    }
}

void action_y_hybrid_threshold_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.y_hybrid_threshold) {
        lv_label_set_text_fmt(objects.y_hybrid_threshold, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M913 Y%d", value);
        send_gcode(buf);
    }
}

void action_y_stealthchop_toggle(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    send_gcode(on ? "M569 S1 Y" : "M569 S0 Y");
}

// ========== E0 Driver Controls ==========

void action_e0_rms_current_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.e0_rms_current) {
        lv_label_set_text_fmt(objects.e0_rms_current, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M906 E%d", value);
        send_gcode(buf);
    }
}

void action_e0_stallguard_threshold_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.e0_stallguard_threshold) {
        lv_label_set_text_fmt(objects.e0_stallguard_threshold, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M914 E%d", value);
        send_gcode(buf);
    }
}

void action_e0_hybrid_threshold_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.e0_hybrid_threshold) {
        lv_label_set_text_fmt(objects.e0_hybrid_threshold, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M913 E%d", value);
        send_gcode(buf);
    }
}

void action_e0_stealthchop_toggle(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    send_gcode(on ? "M569 S1 E" : "M569 S0 E");
}

// ========== Z1 Driver Controls ==========

void action_z1_rms_current_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.z1_rms_current_label) {
        lv_label_set_text_fmt(objects.z1_rms_current_label, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M906 Z%d", value);
        send_gcode(buf);
    }
}

void action_z1_stallguard_threshold_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.z1_stallguard_threshold_label) {
        lv_label_set_text_fmt(objects.z1_stallguard_threshold_label, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M914 Z%d", value);
        send_gcode(buf);
    }
}

void action_z1_hybrid_threshold_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.z1_hybrid_threshold_label) {
        lv_label_set_text_fmt(objects.z1_hybrid_threshold_label, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M913 Z%d", value);
        send_gcode(buf);
    }
}

void action_z1_stealthchop_toggle(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    send_gcode(on ? "M569 S1 Z" : "M569 S0 Z");
}

// ========== Z2 Driver Controls ==========

void action_z2_rms_current_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.z2_rms_current_label) {
        lv_label_set_text_fmt(objects.z2_rms_current_label, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M906 Z%d I1", value);
        send_gcode(buf);
    }
}

void action_z2_stallguard_threshold_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.z2_stallguard_threshold_label) {
        lv_label_set_text_fmt(objects.z2_stallguard_threshold_label, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M914 Z%d I1", value);
        send_gcode(buf);
    }
}

void action_z2_hybrid_threshold_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.z2_hybrid_threshold_label) {
        lv_label_set_text_fmt(objects.z2_hybrid_threshold_label, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M913 Z%d I1", value);
        send_gcode(buf);
    }
}

void action_z2_stealthchop_toggle(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    send_gcode(on ? "M569 S1 Z I1" : "M569 S0 Z I1");
}

// ========== Z3 Driver Controls ==========

void action_z3_rms_current_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.z3_rms_current_label) {
        lv_label_set_text_fmt(objects.z3_rms_current_label, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M906 Z%d I2", value);
        send_gcode(buf);
    }
}

void action_z3_stallguard_threshold_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.z3_stallguard_threshold_label) {
        lv_label_set_text_fmt(objects.z3_stallguard_threshold_label, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M914 Z%d I2", value);
        send_gcode(buf);
    }
}

void action_z3_hybrid_threshold_slider(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    int value = (int)lv_slider_get_value(slider);
    if (objects.z3_hybrid_threshold_label) {
        lv_label_set_text_fmt(objects.z3_hybrid_threshold_label, "%d", value);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char buf[32];
        snprintf(buf, sizeof(buf), "M913 Z%d I2", value);
        send_gcode(buf);
    }
}

void action_z3_stealthchop_toggle(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    send_gcode(on ? "M569 S1 Z I2" : "M569 S0 Z I2");
}

void action_save_settings_button_stepper_driver_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M500");
}

void action_z_auto_align_button_stepper_driver_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("G34");
    send_gcode("M114");
}

void action_bed_level_button_stepper_driver_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("G29");
    send_gcode("M114");
}

void action_disable_steppers_button_stepper_driver_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M18");          // or "M84" — both disable all steppers
    ui_report_marlin_status("Steppers disabled");
}

void action_save_button_z_stepper_driver_screen(lv_event_t *e)
{
    (void)e;
    send_gcode("M500");
}

void pid_indicator_done(void)
{
    pid_indicator_stop();   // stop blinking
    if (pid_indicator) {
        lv_obj_set_style_bg_color(pid_indicator, lv_color_hex(0x00CC66), 0);  // green
        lv_obj_clear_flag(pid_indicator, LV_OBJ_FLAG_HIDDEN);
    }
}

void action_settings_screen_loaded(lv_event_t *e)
{
    (void)e;
    // Start polling every 500 ms
    if (!sensor_poll_timer) {
        sensor_poll_timer = lv_timer_create(sensor_poll_cb, 1000, NULL);
    }
}

void action_settings_screen_unloaded(lv_event_t *e)
{
    (void)e;
    // Stop polling when leaving the screen
    if (sensor_poll_timer) {
        lv_timer_del(sensor_poll_timer);
        sensor_poll_timer = NULL;
    }
}

void action_refresh_all_button_z_stepper_driver_screen(lv_event_t *e)
 {    
    (void)e;
    // Request the values Marlin can actually report
    send_gcode("M906");
    send_gcode("M569");
    // Optional – only useful if the firmware has the features compiled in
    //send_gcode("M913");
    //send_gcode("M914");
}

void action_refresh_all_button_stepper_driver_screen(lv_event_t *e)
{
    (void)e;
    // Request the values Marlin can actually report
    send_gcode("M906");
    send_gcode("M569");
    // Optional – only useful if the firmware has the features compiled in
    //send_gcode("M913");
    //send_gcode("M914");
}

