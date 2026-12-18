#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "lvgl.h"
#include "display/esp32_s3.h"
#include "ui/ui.h"
#include "ui/screens.h"
#include "stc8h1k28.h"
#include "driver/uart.h"
#include <math.h>
#include "driver/gpio.h"
#include "nvs_flash.h"
#include "nvs.h"

extern "C" {
#include "hmi_ui_sync.h"
}

#define MARLIN_UART_NUM      UART_NUM_1
#define MARLIN_TX_PIN        GPIO_NUM_20
#define MARLIN_RX_PIN        GPIO_NUM_19
#define SERIAL_BUF_SIZE      1024
#define MAX_GCODE_LEN        64
#define COMMAND_QUEUE_LEN    20

#define LOG_QUEUE_LEN        64
#define LOG_LINE_MAX         512
#define MAX_FILES            50
#define FILE_NAME_LEN        64
#define SFM27_CTRL_GPIO      GPIO_NUM_8
#define SFM27_BOOT_BEEP_MS   300
#define SFM27_M500_BEEP_MS   600

#define LOG_TEXTAREA_MAX_CHARS    2400
#define LOG_TEXTAREA_TRIM_TARGET  1800

// ─── Forward declarations ────────────────────────────────────────────────────
extern "C" {
    extern float s_fade_height;
    extern float s_home_x;
    extern float s_home_y;
    extern float s_home_z;
    extern int file_count;

    void update_clock_labels_timer(lv_timer_t *timer);
    void show_pause_popup(bool show);
    bool ui_is_pause_popup_visible(void);
    void show_filament_popup(bool show);
    bool ui_is_filament_popup_visible(void);
    void show_insert_filament_popup(bool show);
    bool ui_is_insert_filament_popup_visible(void);
    void create_pause_popup(void);
    void create_insert_filament_popup(void);
    void create_filament_popup(void);
    void pid_indicator_done(void);
    void parse_m503_line(const char *line);
    void jog_reset_z_homed(const char *reason);
    void ui_show_save_eeprom_prompt(const char *reason);
    void jog_screen_set_status(const char *msg);
    void filament_screen_update_temps(float current_t, float target_t);
    void ui_report_marlin_status(const char *msg);
    void settings_load_from_nvs(void);
    void send_gcode(const char *command);
    bool ui_is_print_active(void);
	void action_hide_gcode_popup(lv_event_t *e);
	
}
extern "C" void marlin_set_pausing_in_progress(bool active);
extern "C" bool marlin_consume_resume_pending(void);

static bool s_resume_pending = false;

// Printing Lock
extern "C" void ui_set_file_browser_locked(bool locked);

extern "C" void marlin_set_resume_pending(bool pending)
{
    s_resume_pending = pending;
}

extern "C" bool marlin_consume_resume_pending(void)
{
    if (s_resume_pending) {
        s_resume_pending = false;
        return true;
    }

    return false;
}

static const char *TAG = "MARLIN_HMI";

static bool s_marlin_busy = false;
static bool s_g34_running = false;
static bool s_g29_running = false;
static bool s_homing_active = false;
static TickType_t s_homing_started_tick = 0;
static stc8h1k28_handle_t stc8 = NULL;
static bool s_m500_pending = false;
static bool s_is_filament_change = false;
static bool s_pause_only_visible = false;

static void show_print_confirmation(const char *filename);
static void file_browser_click_cb(lv_event_t *e);
static void update_file_browser_ui(void);
static float pos_x = 0.0f, pos_y = 0.0f, pos_z = 0.0f;

static bool s_printing = false;
static int64_t s_start_us = 0;

// Temperature & heating state tracking for M105 polling during heat-up
static float s_nozzle_current = 0.0f;
static float s_nozzle_target  = 0.0f;
static float s_bed_current    = 0.0f;
static float s_bed_target     = 0.0f;
static float s_chamber_current = 0.0f;
static bool s_heating_active  = false;
static uint8_t s_m27_busy_backoff = 0;
static bool s_boot_usb_synced = false;

static void show_pause_only_popup(bool show)
{
    s_pause_only_visible = show;
    show_pause_popup(show);
}

static bool is_heating(void)
{
    if (s_heating_active) {
        return true;
    }

    const float margin = 3.0f;
    bool nozzle_heating = (s_nozzle_target > 30.0f) && (s_nozzle_current < s_nozzle_target - margin);
    bool bed_heating    = (s_bed_target    > 30.0f) && (s_bed_current    < s_bed_target    - margin);
    return nozzle_heating || bed_heating || s_heating_active;
}

static void sfm27_pulse_ms(uint32_t duration_ms)
{
    if (SFM27_CTRL_GPIO == GPIO_NUM_NC) {
        return;
    }

    gpio_set_level(SFM27_CTRL_GPIO, 1);
    vTaskDelay(pdMS_TO_TICKS(duration_ms));
    gpio_set_level(SFM27_CTRL_GPIO, 0);
}

static volatile bool s_filament_alert_running = false;

static void filament_alert_beep_task(void *arg)
{
    (void)arg;

    for (int i = 0; i < 10; i++) {
        sfm27_pulse_ms(100);
        vTaskDelay(pdMS_TO_TICKS(150));
    }

    s_filament_alert_running = false;
    vTaskDelete(NULL);
}

static void start_filament_alert_beep_once(void)
{
    if (s_filament_alert_running) {
        return;
    }

    s_filament_alert_running = true;

    if (xTaskCreate(filament_alert_beep_task, "beep", 2048, NULL, 1, NULL) != pdPASS) {
        s_filament_alert_running = false;
    }
}

static void record_outbound_temp_cmd(const char *command)
{
    if (!command) {
        return;
    }

    const char *s_param = strstr(command, "S");
    float val = s_param ? strtof(s_param + 1, NULL) : 0.0f;

    if (strncmp(command, "M104", 4) == 0) {
        s_nozzle_target = val;

        if (val <= 1.0f) {
            s_heating_active = false;
        }
    } else if (strncmp(command, "M109", 4) == 0) {
        s_nozzle_target = val;

        if (val > 30.0f) {
            s_heating_active = true;
        }
    } else if (strncmp(command, "M140", 4) == 0) {
        s_bed_target = val;

        if (val <= 1.0f) {
            s_heating_active = false;
        }
    } else if (strncmp(command, "M190", 4) == 0) {
        s_bed_target = val;

        if (val > 30.0f) {
            s_heating_active = true;
        }
    }
}

// ─── Types ───────────────────────────────────────────────────────────────────

typedef struct {
    char line[LOG_LINE_MAX];
} log_item_t;

// ─── Globals ─────────────────────────────────────────────────────────────────

QueueHandle_t log_queue = NULL;
QueueHandle_t marlin_cmd_queue = NULL;

bool marlin_connected = false;
bool isPrinting = false;
uint32_t last_marlin_reply_ms = 0;

// M20 file list state
static char file_list[MAX_FILES][FILE_NAME_LEN];
int file_count = 0;
static bool capturing_files = false;

// Print progress state
static uint32_t print_bytes_current = 0;
static uint32_t print_bytes_total = 0;
static char current_job[FILE_NAME_LEN] = {0};
static char pending_filename[FILE_NAME_LEN] = {0};
static lv_obj_t *modal_overlay = NULL;

void ui_set_print_active(bool active)
{
    if (active && !s_printing) {
        s_printing = true;
        s_start_us = esp_timer_get_time();
    } else if (!active) {
        s_printing = false;
    }
}

// Printing Lock helper

static void set_printing_state(bool active)
{
    isPrinting = active;
    ui_set_print_active(active);
    ui_set_file_browser_locked(active);
}

static void load_main_screen_async(void *param)
{
    (void)param;
    loadScreen(SCREEN_ID_MAIN_SCREEN);
}

static void finish_or_abort_print_state(void)
{
    isPrinting = false;
    print_bytes_current = 0;
    print_bytes_total = 0;
    print_state_set_paused(false);
    print_state_set_insert(false);
    marlin_set_pausing_in_progress(false);
    marlin_set_resume_pending(false);
    ui_set_print_active(false);
    ui_set_file_browser_locked(false);
    show_pause_popup(false);
    show_filament_popup(false);
    show_insert_filament_popup(false);
	// Hide the G-code pad if it was left open
    action_hide_gcode_popup(NULL);
    // Kick temperature reports again after print end
    send_gcode("M105");
    // Optional: re-arm auto-report in case Marlin dropped it
    send_gcode("M155 S2");
    // Always switch on the LVGL task (no lock needed)
    lv_async_call(load_main_screen_async, NULL);
}

extern "C" void ui_notify_print_stopped(void)
{
    finish_or_abort_print_state();
}

// Queue Drops and Lock Timeouts

static uint32_t s_gcode_queue_drops = 0;
static uint32_t s_log_queue_drops = 0;
static uint32_t s_lvgl_lock_timeouts = 0;

static void log_runtime_health(void)
{
    size_t free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    UBaseType_t rx_hwm = uxTaskGetStackHighWaterMark(NULL);
    UBaseType_t cmd_q_waiting = marlin_cmd_queue ? uxQueueMessagesWaiting(marlin_cmd_queue) : 0;
    UBaseType_t log_q_waiting = log_queue ? uxQueueMessagesWaiting(log_queue) : 0;

    ESP_LOGI("HEALTH",
             "heap_int=%uB psram=%uB cur_stack_hwm=%uB cmd_q=%u log_q=%u lock_to=%lu gcode_drop=%lu log_drop=%lu",
             (unsigned)free_internal,
             (unsigned)free_psram,
             (unsigned)(rx_hwm * sizeof(StackType_t)),
             (unsigned)cmd_q_waiting,
             (unsigned)log_q_waiting,
             (unsigned long)s_lvgl_lock_timeouts,
             (unsigned long)s_gcode_queue_drops,
             (unsigned long)s_log_queue_drops);
}
// ─── Log queue ───────────────────────────────────────────────────────────────
void log_queue_init(void)
{
    log_queue = xQueueCreate(LOG_QUEUE_LEN, sizeof(log_item_t));
}

#define LOG_TEXTAREA_MAX_CHARS    2400
#define LOG_TEXTAREA_TRIM_TARGET  1800

static void append_and_trim_textarea(lv_obj_t *ta, const char *line)
{
    if (!ta || !line || line[0] == '\0') {
        return;
    }

    const char *cur = lv_textarea_get_text(ta);
    size_t cur_len = cur ? strlen(cur) : 0;
    size_t line_len = strlen(line);
    /* +1 for '\n' and +1 for '\0' */
    size_t needed = line_len + 2;

    /* Trim oldest lines in a chunk when adding `line` would exceed the cap */
    if (cur && cur_len > 0 && (cur_len + needed) > LOG_TEXTAREA_MAX_CHARS) {
        size_t target_keep = (LOG_TEXTAREA_TRIM_TARGET > needed)
        ? (LOG_TEXTAREA_TRIM_TARGET - needed)
        : 0;
        const char *cut_ptr = cur;

        if (target_keep == 0 || cur_len <= target_keep) {
            cut_ptr = cur + cur_len;
        } else {
            const char *min_start = cur + (cur_len - target_keep);
            const char *nl = strchr(min_start, '\n');
            cut_ptr = nl ? (nl + 1) : min_start;
        }

        size_t keep_len = (size_t)((cur + cur_len) - cut_ptr);
        char *trimmed = (char *)malloc(keep_len + line_len + 2);

        if (trimmed) {
            size_t pos = 0;

            if (keep_len > 0) {
                memcpy(trimmed + pos, cut_ptr, keep_len);
                pos += keep_len;
            }

            memcpy(trimmed + pos, line, line_len);
            pos += line_len;
            trimmed[pos++] = '\n';
            trimmed[pos] = '\0';

            lv_textarea_set_text(ta, trimmed);
            free(trimmed);
            lv_textarea_set_cursor_pos(ta, LV_TEXTAREA_CURSOR_LAST);
            return;
        }
    }

    lv_textarea_add_text(ta, line);
    lv_textarea_add_text(ta, "\n");
    lv_textarea_set_cursor_pos(ta, LV_TEXTAREA_CURSOR_LAST);
}

static void add_file_browser_entry(lv_obj_t *list, const char *filename)
{
    if (!list || !filename || filename[0] == '\0') {
        return;
    }

    lv_obj_t *btn = lv_btn_create(list);

    if (!btn) {
        return;
    }

    lv_obj_set_width(btn, lv_pct(100));
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x1F1E1E), LV_PART_MAIN);
    lv_obj_add_event_cb(btn, file_browser_click_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_border_width(btn, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(btn, lv_color_hex(0xb9b7b5), LV_PART_MAIN);
    lv_obj_set_style_border_opa(btn, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(btn, 6, LV_PART_MAIN);

    lv_obj_t *lbl = lv_label_create(btn);

    if (lbl) {
        lv_label_set_text(lbl, filename);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xFEFDFD), LV_PART_MAIN);
        lv_obj_add_flag(lbl, LV_OBJ_FLAG_EVENT_BUBBLE);
    }
}

// ─── File browser ────────────────────────────────────────────────────────────

static char s_current_dir[32] = ""; // "" = SD root, "SUBFOLDER"

static void update_dir_header_label(void)
{
    if (!objects.files_dir_main_screen) {
        return;
    }

    char dir_buf[160];
    if (s_current_dir[0] == '\0') {
        snprintf(dir_buf, sizeof(dir_buf), "/SD_CARD/");
    } else {
        snprintf(dir_buf, sizeof(dir_buf), "/SD_CARD/%s/", s_current_dir);
    }

    if (lvgl_port_lock(50)) {
        lv_label_set_text(objects.files_dir_main_screen, dir_buf);
        lvgl_port_unlock();
    }
}

static void request_current_dir_list(void)
{
    update_dir_header_label();

    if (s_current_dir[0] == '\0') {
        send_gcode("M20 L");
    } else {
        char cmd[MAX_GCODE_LEN];
        snprintf(cmd, sizeof(cmd), "M20 L /%.31s", s_current_dir);
        send_gcode(cmd);
    }
}

static void update_file_browser_ui(void)
{
    update_dir_header_label();

    if (log_queue == NULL) {
        return;
    }

    log_item_t item;
    snprintf(item.line, LOG_LINE_MAX, "LIST_CLEAR");
    xQueueSend(log_queue, &item, 0);

    for (int i = 0; i < file_count; i++) {
        snprintf(item.line, LOG_LINE_MAX, "LIST_ADD:%.63s", file_list[i]);
        xQueueSend(log_queue, &item, 0);
    }
}

static int cmp_files_asc(const void *a, const void *b)
{
    return strcasecmp((const char *)a, (const char *)b);
}

static int cmp_files_desc(const void *a, const void *b)
{
    return strcasecmp((const char *)b, (const char *)a);
}

extern "C" void hmi_sort_and_refresh_files(int mode)
{
    if (file_count > 1) {
        qsort(file_list, file_count, FILE_NAME_LEN,
        (mode == 1) ? cmp_files_desc : cmp_files_asc);
    }
    update_file_browser_ui();
}

extern "C" void hmi_file_browser_reset_root(void)
{
    s_current_dir[0] = '\0';
    update_dir_header_label();
}

extern "C" void hmi_file_browser_go_back(void)
{
    if (s_current_dir[0] == '\0') {
        // Already at root; just refresh root
        request_current_dir_list();
        return;
    }

    char *last_slash = strrchr(s_current_dir, '/');
    if (last_slash != NULL) {
        *last_slash = '\0';
    } else {
        s_current_dir[0] = '\0';
    }

    request_current_dir_list();
}

static void confirm_print_cb(lv_event_t *e)
{
    lv_obj_t *mbox = lv_event_get_current_target(e);

    if (!mbox) {
        return;
    }

    uint16_t btn_idx = lv_msgbox_get_active_btn(mbox);

    if (btn_idx == 0) {  // "Print"
        if (ui_is_print_active() || isPrinting) {
            ESP_LOGW(TAG, "Print already active; ignoring file selection '%s'", pending_filename);
            ui_report_marlin_status("Print already in progress - file start blocked");
        } else {
            print_bytes_current = 0;
            print_bytes_total = 0;

            // Build full path if inside a subfolder (fits cleanly inside MAX_GCODE_LEN = 64)
            char full_path[58];
            if (s_current_dir[0] == '\0') {
                snprintf(full_path, sizeof(full_path), "%.57s", pending_filename);
            } else {
                snprintf(full_path, sizeof(full_path), "/%.24s/%.31s", s_current_dir, pending_filename);
            }

            snprintf(current_job, sizeof(current_job), "%s", pending_filename);
            set_printing_state(true);
            print_state_set_paused(false);
            ui_set_print_active(true);

            ESP_LOGI(TAG, "Start print selected: '%s'", full_path);

            char cmd[MAX_GCODE_LEN];
            snprintf(cmd, sizeof(cmd), "M23 %.57s", full_path);
            send_gcode(cmd);
            send_gcode("M24");

            if (objects.print_screen) {
                lv_scr_load(objects.print_screen);
            }

            if (objects.print_status_log_print_screen) {
                lv_textarea_set_text(objects.print_status_log_print_screen, "");
            }
        }
    }

    if (modal_overlay) {
        lv_obj_del_async(modal_overlay);
        modal_overlay = NULL;
    }
}

static void show_print_confirmation(const char *filename)
{
    if (ui_is_print_active() || isPrinting) {
        ESP_LOGW(TAG, "Ignoring show_print_confirmation for '%s': print already active",
        filename ? filename : "");
        ui_report_marlin_status("Print already in progress");
        return;
    }

    if (filename == NULL || filename[0] == '\0') {
        return;
    }

    if (modal_overlay != NULL) {
        lv_obj_del_async(modal_overlay);
        modal_overlay = NULL;
    }

    snprintf(pending_filename, sizeof(pending_filename), "%s", filename);

    lv_obj_t *scr = lv_scr_act();
    modal_overlay = lv_obj_create(scr);
    lv_obj_set_size(modal_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_pos(modal_overlay, 0, 0);
    lv_obj_set_style_bg_opa(modal_overlay, LV_OPA_50, 0);
    lv_obj_set_style_bg_color(modal_overlay, lv_color_black(), 0);
    lv_obj_add_flag(modal_overlay, LV_OBJ_FLAG_CLICKABLE);

    static const char *btn_labels[] = {"Print", "Cancel", NULL};
    lv_obj_t *mbox = lv_msgbox_create(modal_overlay, "Confirm Print", filename, btn_labels, false);
    lv_obj_center(mbox);
    lv_obj_add_event_cb(mbox, confirm_print_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

static void file_browser_click_cb(lv_event_t *e)
{
    if (ui_is_print_active() || isPrinting) {
        return;
    }

    lv_obj_t *target = lv_event_get_target(e);
    if (!target) {
        return;
    }

    lv_obj_t *btn = lv_obj_check_type(target, &lv_btn_class) ? target : lv_obj_get_parent(target);
    if (!btn) {
        return;
    }

    lv_obj_t *label = lv_obj_get_child(btn, 0);
    if (!label) {
        return;
    }

    const char *entry = lv_label_get_text(label);
    if (!entry || entry[0] == '\0') {
        return;
    }

    size_t len = strlen(entry);

    // Check if entry is a folder (Marlin M20 L ends directory names with '/')
    if (entry[len - 1] == '/') {
        char folder_name[32];
        snprintf(folder_name, sizeof(folder_name), "%s", entry);
        size_t f_len = strlen(folder_name);
        if (f_len > 0 && folder_name[f_len - 1] == '/') {
            folder_name[f_len - 1] = '\0'; // Strip trailing '/'
        }

        if (s_current_dir[0] == '\0') {
            snprintf(s_current_dir, sizeof(s_current_dir), "%.31s", folder_name);
        } else {
            size_t cur_len = strlen(s_current_dir);
            if (cur_len + 2 < sizeof(s_current_dir)) {
                s_current_dir[cur_len] = '/';
                snprintf(s_current_dir + cur_len + 1, sizeof(s_current_dir) - cur_len - 1,
                "%.30s", folder_name);
            }
        }

        ESP_LOGI(TAG, "Entering SD folder: /SD_CARD/%s/", s_current_dir);
        request_current_dir_list();
        return;
    }

    show_print_confirmation(entry);
}

// Consumer Task
static void log_consumer_task(void *arg)
{
    (void)arg;
    static log_item_t batch[8];

    while (1) {
        log_item_t first;

        if (xQueueReceive(log_queue, &first, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        int count = 0;
        batch[count++] = first;

        while (count < 8 && xQueueReceive(log_queue, &batch[count], 0) == pdTRUE) {
            count++;
        }

        if (lvgl_port_lock(pdMS_TO_TICKS(250))) {
            lv_obj_t *active_scr = lv_scr_act();
            bool print_scr_active = (objects.print_screen && active_scr == objects.print_screen);

            for (int i = 0; i < count; i++) {
                const char *msg = batch[i].line;

                if (msg[0] == '\0' ||
					strstr(msg, "BD:") != NULL ||
					strstr(msg, "M105") != NULL ||
					strncmp(msg, "ok T:", 5) == 0 ||
					strncmp(msg, "T:", 2) == 0) {
                    continue;
                }

                if (strcmp(msg, "LIST_CLEAR") == 0) {
                    if (objects.file_browser_list) {
                        lv_obj_clean(objects.file_browser_list);
                    }
                    update_dir_header_label();
                } else if (strncmp(msg, "LIST_ADD:", 9) == 0) {
                    add_file_browser_entry(objects.file_browser_list, msg + 9);
                } else {
                    if (objects.print_status_log) {
                        append_and_trim_textarea(objects.print_status_log, msg);
                    }

                    if (print_scr_active && objects.print_status_log_print_screen) {
                        append_and_trim_textarea(objects.print_status_log_print_screen, msg);
                    }
                }
            }

            lvgl_port_unlock();
        } else {
            ESP_LOGW(TAG, "Log consumer LVGL lock timeout (%d lines pending)", count);
        }
    }
}

// ─── print_log ─────────────

// ─── print_log ───────────────────────────────────────────────────────────────

void append_print_log(const char *line)
{
    if (log_queue == NULL || line == NULL) {
        return;
    }

    if (strstr(line, "echo:busy: processing") != NULL) {
        return;
    }

    if (strncmp(line, "echo:  ", 7) == 0 || strncmp(line, "echo:;", 6) == 0) {
        return;
    }

    if (strstr(line, "BD:") != NULL) {
        return;
    }

    log_item_t item;
    snprintf(item.line, LOG_LINE_MAX, "%s", line);
    if (xQueueSend(log_queue, &item, 0) != pdTRUE) {
        s_log_queue_drops++;
        ESP_LOGW(TAG, "Log queue drop (#%lu)", (unsigned long)s_log_queue_drops);
    }
}

extern "C" bool ui_is_print_active(void)
{
    return s_printing;
}

void ui_update_print_times(uint32_t cur_bytes, uint32_t total_bytes)
{
    if (!s_printing || total_bytes == 0) {
        if (objects.time_elapsed) {
            lv_label_set_text(objects.time_elapsed, "0h 00m");
        }

        if (objects.time_remaining) {
            lv_label_set_text(objects.time_remaining, "--");
        }

        return;
    }

    uint32_t elapsed_s = (uint32_t)((esp_timer_get_time() - s_start_us) / 1000000ULL);

    if (objects.time_elapsed) {
        lv_label_set_text_fmt(objects.time_elapsed, "%luh %02lum", elapsed_s / 3600U, (elapsed_s % 3600U) / 60U);
    }

    if (objects.time_remaining) {
        if (cur_bytes > 0 && cur_bytes < total_bytes && elapsed_s >= 30 && (cur_bytes * 50ULL) >= total_bytes) {
            uint64_t rem_s = ((uint64_t)elapsed_s * (total_bytes - cur_bytes)) / cur_bytes;
            lv_label_set_text_fmt(objects.time_remaining, "%luh %02lum", (uint32_t)(rem_s / 3600U), (uint32_t)((rem_s % 3600U) / 60U));
        } else if (cur_bytes >= total_bytes) {
            lv_label_set_text(objects.time_remaining, "0h 00m");
        } else {
            lv_label_set_text(objects.time_remaining, "--");
        }
    }
}

void ui_set_fan_pwm(uint8_t pwm)
{
    int pct = ((int)pwm * 100 + 127) / 255;

    if (objects.fan_speed_slider_print_screen) {
        lv_slider_set_value(objects.fan_speed_slider_print_screen, pct, LV_ANIM_OFF);
    }

    if (objects.fan_speed_percentage) {
        lv_label_set_text_fmt(objects.fan_speed_percentage, "%d%%", pct);
    }
}

static void parse_fan_telemetry(const char *line)
{
    if (!line) {
        return;
    }

    const char *m106 = strstr(line, "M106");

    if (m106) {
        const char *s_pos = strstr(m106, "S");

        if (s_pos) {
            int pwm = atoi(s_pos + 1);

            if (pwm < 0) {
                pwm = 0;
            }

            if (pwm > 255) {
                pwm = 255;
            }

            ui_set_fan_pwm((uint8_t)pwm);
            return;
        }
    }

    if (strstr(line, "fan") != NULL || strstr(line, "Fan") != NULL) {
        const char *pct_pos = strchr(line, '%');

        if (pct_pos && pct_pos > line) {
            const char *p = pct_pos - 1;

            while (p > line && ((*p >= '0' && *p <= '9') || *p == ' ')) {
                p--;
            }

            int pct = atoi(p);

            if (pct >= 0 && pct <= 100) {
                uint8_t pwm = (uint8_t)((pct * 255 + 50) / 100);
                ui_set_fan_pwm(pwm);
            }
        }
    }
}

// Buzzer SFM-27 DC: 3-24 V (driven at 3.3 V on GPIO_NUM_8)
typedef enum {
    SFM27_PAT_NONE         = 0,
    SFM27_PAT_M500_OK      = 1,
    SFM27_PAT_HOTEND_READY = 2,
    SFM27_PAT_BED_READY    = 3,
} sfm27_pattern_t;

typedef struct {
    float last_target;
    bool fired;
    bool armed_from_below;
} sfm27_heater_latch_t;

static volatile bool s_sfm27_beep_running = false;
static sfm27_heater_latch_t s_hotend_latch = {0.0f, false, true};
static sfm27_heater_latch_t s_bed_latch    = {0.0f, false, true};

static void sfm27_play_pattern_now(sfm27_pattern_t pat)
{
    switch (pat) {
        case SFM27_PAT_M500_OK:
        sfm27_pulse_ms(SFM27_M500_BEEP_MS);
        break;

        case SFM27_PAT_HOTEND_READY:
        // Quick double-chirp for hotend reached
        sfm27_pulse_ms(100);
        vTaskDelay(pdMS_TO_TICKS(100));
        sfm27_pulse_ms(100);
        break;

        case SFM27_PAT_BED_READY:
        // Distinct two-pulse cadence for bed reached
        sfm27_pulse_ms(200);
        vTaskDelay(pdMS_TO_TICKS(160));
        sfm27_pulse_ms(200);
        break;

        case SFM27_PAT_NONE:
        default:
        break;
    }
}

static void sfm27_pattern_task(void *arg)
{
    sfm27_pattern_t pat = (sfm27_pattern_t)(uintptr_t)arg;
    sfm27_play_pattern_now(pat);
    s_sfm27_beep_running = false;
    vTaskDelete(NULL);
}

static void trigger_sfm27_pattern(sfm27_pattern_t pat)
{
    if (SFM27_CTRL_GPIO == GPIO_NUM_NC || pat == SFM27_PAT_NONE || s_sfm27_beep_running) {
        return;
    }

    s_sfm27_beep_running = true;
    BaseType_t ok = xTaskCreate(sfm27_pattern_task, "sfm27_pat", 2048, (void *)(uintptr_t)pat, 2, NULL);

    if (ok != pdPASS) {
        s_sfm27_beep_running = false;
        ESP_LOGW(TAG, "Failed to create sfm27_pat task");
    }
}

static void sfm27_update_heater_one_shot(sfm27_heater_latch_t *latch,
float current_temp,
float target_temp,
sfm27_pattern_t pat)
{
    if (target_temp <= 1.0f) {
        latch->last_target = 0.0f;
        latch->fired = false;
        latch->armed_from_below = true;
        return;
    }

    if (fabsf(target_temp - latch->last_target) > 0.5f) {
        latch->last_target = target_temp;
        latch->fired = false;
        latch->armed_from_below = (current_temp < (target_temp - 1.0f));
    }

    if (current_temp < (target_temp - 1.0f)) {
        latch->armed_from_below = true;
    }

    if (!latch->fired && latch->armed_from_below && current_temp >= target_temp) {
        latch->fired = true;
        trigger_sfm27_pattern(pat);
    }
}

static void sfm27_gpio_init(void)
{
    if (SFM27_CTRL_GPIO == GPIO_NUM_NC) {
        ESP_LOGW(TAG, "SFM-27 GPIO not set; skipping init");
        return;
    }

    gpio_config_t io_cfg = {
        .pin_bit_mask = (1ULL << SFM27_CTRL_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    esp_err_t err = gpio_config(&io_cfg);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SFM-27 gpio_config failed: %s", esp_err_to_name(err));
        return;
    }

    gpio_set_level(SFM27_CTRL_GPIO, 0);
}

static void sfm27_m500_beep_task(void *arg)
{
    (void)arg;

    if (SFM27_CTRL_GPIO != GPIO_NUM_NC) {
        gpio_set_level(SFM27_CTRL_GPIO, 1);
        vTaskDelay(pdMS_TO_TICKS(SFM27_M500_BEEP_MS));
        gpio_set_level(SFM27_CTRL_GPIO, 0);
    }

    s_sfm27_beep_running = false;
    vTaskDelete(NULL);
}

static void trigger_m500_success_beep(void)
{
    if (SFM27_CTRL_GPIO == GPIO_NUM_NC || s_sfm27_beep_running) {
        return;
    }

    s_sfm27_beep_running = true;
    BaseType_t ok = xTaskCreate(sfm27_m500_beep_task, "sfm27_m500", 2048, NULL, 2, NULL);

    if (ok != pdPASS) {
        s_sfm27_beep_running = false;
        ESP_LOGW(TAG, "Failed to create sfm27_m500 task");
    }
}

// ─── G-code send ─────────────────────────────────────────────────────────────

extern "C" void send_gcode(const char *command)
{
    if (!command || command[0] == '\0') {
        return;
    }

    record_outbound_temp_cmd(command);

    if (strncmp(command, "M500", 4) == 0) {
        s_m500_pending = true;
    }

    if (strncmp(command, "G28", 3) == 0) {
        s_homing_active = true;
        s_homing_started_tick = xTaskGetTickCount();
    } else if (strncmp(command, "G34", 3) == 0) {
        s_g34_running = true;
        s_g29_running = false;
    } else if (strncmp(command, "G29", 3) == 0) {
        s_g29_running = true;
        s_g34_running = false;
    }

    if (marlin_cmd_queue != NULL) {
        if (xQueueSend(marlin_cmd_queue, command, pdMS_TO_TICKS(50)) != pdTRUE) {
            s_gcode_queue_drops++;
            ESP_LOGW(TAG, "G-code queue drop (#%lu): %s", (unsigned long)s_gcode_queue_drops, command);
        }
    }

    if (log_queue != NULL) {
        log_item_t item;
        snprintf(item.line, LOG_LINE_MAX, "> %s", command);
        if (xQueueSend(log_queue, &item, 0) != pdTRUE) {
            s_log_queue_drops++;
            ESP_LOGW(TAG, "Log queue drop (#%lu)", (unsigned long)s_log_queue_drops);
        }
    }
}

static void request_usb_file_list(void)
{
    send_gcode("M22 U");
    vTaskDelay(pdMS_TO_TICKS(150));
    send_gcode("M21 U");
    vTaskDelay(pdMS_TO_TICKS(150));
    send_gcode("M20 L");
}

// ─── UI callbacks ────────────────────────────────────────────────────────────

static void fan_slider_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if (code != LV_EVENT_VALUE_CHANGED && code != LV_EVENT_RELEASED) {
        return;
    }

    lv_obj_t *slider = lv_event_get_target(e);

    if (!slider) {
        return;
    }

    int pct = (int)lv_slider_get_value(slider);

    if (pct < 0) {
        pct = 0;
    }

    if (pct > 100) {
        pct = 100;
    }

    if (objects.fan_speed_percentage) {
        lv_label_set_text_fmt(objects.fan_speed_percentage, "%d%%", pct);
    }

    if (code == LV_EVENT_RELEASED) {
        int pwm = (pct * 255 + 50) / 100;
        char cmd[MAX_GCODE_LEN];
        snprintf(cmd, sizeof(cmd), "M106 S%d", pwm);
        send_gcode(cmd);
    }
}

// ─── Helper to set a switch from a bool ──────────────────────────────────────
static void set_toggle_state(lv_obj_t *sw, bool on)
{
    if (!sw) return;
    if (on)
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    else
        lv_obj_clear_state(sw, LV_STATE_CHECKED);
}

static void set_label_if_exists(lv_obj_t *label, const char *fmt, float value)
{
    if (label == NULL) {
        return;
    }

    char buf[32];
    snprintf(buf, sizeof(buf), fmt, value);
    lv_label_set_text(label, buf);
}

void parse_m503_line(const char *line)
{
    if (line == NULL) {
        return;
    }

    // Steps/mm  →  M92 X.. Y.. Z.. E..
    if (strstr(line, "M92 ")) {
        ESP_LOGI("M503", "Found M92 line: %s", line);
        float x, y, z, e;
        const char *m92 = strstr(line, "M92");

        if (m92 && sscanf(m92, "M92 X%f Y%f Z%f E%f", &x, &y, &z, &e) == 4) {
            ESP_LOGI("M503", "Parsed X=%.2f Y=%.2f Z=%.2f E=%.2f", x, y, z, e);
            set_label_if_exists(objects.x_steps_label_motion_screen, "%.2f", x);
            set_label_if_exists(objects.y_steps_label_motion_screen, "%.2f", y);
            set_label_if_exists(objects.z_steps_label_motion_screen, "%.2f", z);
            set_label_if_exists(objects.e_steps_label_motion_screen, "%.2f", e);
        } else {
            ESP_LOGW("M503", "M92 sscanf failed");
        }
    }
    // Max Acceleration  →  M201
    else if (strstr(line, "M201 ")) {
        float x, y, z, e;
        if (sscanf(line, "M201 X%f Y%f Z%f E%f", &x, &y, &z, &e) == 4 ||
            sscanf(line, "echo:  M201 X%f Y%f Z%f E%f", &x, &y, &z, &e) == 4) {
            set_label_if_exists(objects.x_max_acceleration_label_motion_screen, "%.0f", x);
            set_label_if_exists(objects.y_max_acceleration_label_motion_screen, "%.0f", y);
            set_label_if_exists(objects.z_max_acceleration_label_motion_screen, "%.0f", z);
            set_label_if_exists(objects.e_max_acceleration_label_motion_screen, "%.0f", e);
        }
    }
    // Max Feedrate  →  M203
    else if (strstr(line, "M203 ")) {
        float x, y, z, e;
        if (sscanf(line, "M203 X%f Y%f Z%f E%f", &x, &y, &z, &e) == 4 ||
            sscanf(line, "echo:  M203 X%f Y%f Z%f E%f", &x, &y, &z, &e) == 4) {
            set_label_if_exists(objects.x_max_feed_rate_label_motion_screen, "%.2f", x);
            set_label_if_exists(objects.y_max_feed_rate_label_motion_screen, "%.2f", y);
            set_label_if_exists(objects.z_max_feed_rate_label_motion_screen, "%.2f", z);
            set_label_if_exists(objects.e_max_feed_rate_label_motion_screen, "%.2f", e);
        }
    }
    // Junction Deviation  →  M205
    else if (strstr(line, "M205 ")) {
        float junc = 0.0f;
        const char *jpos = strstr(line, "J");
        if (jpos) {
            sscanf(jpos, "J%f", &junc);
            set_label_if_exists(objects.junction_deviation_label_motion_screen, "%.3f", junc);
        }
    }
    // Acceleration  →  M204
    else if (strstr(line, "M204 ")) {
        float p, r, t;
        if (sscanf(line, "M204 P%f R%f T%f", &p, &r, &t) == 3 ||
            sscanf(line, "echo:  M204 P%f R%f T%f", &p, &r, &t) == 3) {
            set_label_if_exists(objects.print_acceleration_label_more_settings_screen, "%.0f", p);
            set_label_if_exists(objects.e_retraction_acceleration_label_more_settings_screen, "%.0f", r);
            set_label_if_exists(objects.travel_acceleration_label_more_settings_screen, "%.0f", t);
        }
    }
    // Firmware Retract  →  M207
    else if (strstr(line, "M207 ")) {
        float s, f, w, z;
        if (sscanf(line, "M207 S%f F%f W%f Z%f", &s, &f, &w, &z) == 4 ||
            sscanf(line, "echo:  M207 S%f F%f W%f Z%f", &s, &f, &w, &z) == 4) {
            set_label_if_exists(objects.retract_length_label_more_settings_screen, "%.2f", s);
            set_label_if_exists(objects.retract_feed_rate_label_more_settings_screen, "%.0f", f);
            set_label_if_exists(objects.retract_swap_length_label_more_settings_screen, "%.2f", w);
            set_label_if_exists(objects.z_lift_on_retraction_label_more_settings_screen, "%.2f", z);
        }
    }
    // Firmware Recover  →  M208
    else if (strstr(line, "M208 ")) {
        float s, f, w;
        if (sscanf(line, "M208 S%f F%f W%f", &s, &f, &w) == 3 ||
            sscanf(line, "echo:  M208 S%f F%f W%f", &s, &f, &w) == 3) {
            set_label_if_exists(objects.xtra_length_label_more_settings_screen, "%.2f", s);
            set_label_if_exists(objects.recovery_feedrate_label_more_settings_screen, "%.0f", f);
            set_label_if_exists(objects.xtra_swap_length_label_more_settings_screen, "%.2f", w);
        }
    }
    // Hotend PID  →  M301
    else if (strstr(line, "M301 ")) {
        float p, i, d;
        if (sscanf(line, "M301 P%f I%f D%f", &p, &i, &d) == 3 ||
            sscanf(line, "echo:  M301 P%f I%f D%f", &p, &i, &d) == 3) {
            set_label_if_exists(objects.hotend_kp_label_xtra_settings_screen, "%.2f", p);
            set_label_if_exists(objects.hotend_ki_label_xtra_settings_screen, "%.2f", i);
            set_label_if_exists(objects.hotend_kd_label_xtra_settings_screen, "%.2f", d);
        }
    }
    // Bed PID  →  M304
    else if (strstr(line, "M304 ")) {
        float p, i, d;
        if (sscanf(line, "M304 P%f I%f D%f", &p, &i, &d) == 3 ||
            sscanf(line, "echo:  M304 P%f I%f D%f", &p, &i, &d) == 3) {
            set_label_if_exists(objects.bed_kp_label_xtra_settings_screen, "%.2f", p);
            set_label_if_exists(objects.bed_ki_label_xtra_settings_screen, "%.2f", i);
            set_label_if_exists(objects.bed_kd_label_xtra_settings_screen, "%.2f", d);
        }
    }
    // Probe Offset  →  M851
    else if (strstr(line, "M851 ")) {
        float x, y, z;
        if (sscanf(line, "M851 X%f Y%f Z%f", &x, &y, &z) == 3 ||
            sscanf(line, "echo:  M851 X%f Y%f Z%f", &x, &y, &z) == 3) {
            set_label_if_exists(objects.x_probe_offset_label_xtra_settings_screen, "%.2f", x);
            set_label_if_exists(objects.y_probe_offset_label_xtra_settings_screen, "%.2f", y);
            set_label_if_exists(objects.z_probe_offset_label_xtra_settings_screen, "%.2f", z);
        }
    }
    // Z Fade Height  →  M420 ... Zxx
    else if (strstr(line, "M420 ")) {
        const char *zpos = strstr(line, "Z");
        if (zpos) {
            float z;
            if (sscanf(zpos, "Z%f", &z) == 1) {
                s_fade_height = z;
                ESP_LOGI("M503", "Fade height = %.2f", z);
            }
        }
    }
    // Home Offset  →  M206
    else if (strstr(line, "M206 ")) {
        float x, y, z;
        if (sscanf(line, "M206 X%f Y%f Z%f", &x, &y, &z) == 3 ||
            sscanf(line, "echo:  M206 X%f Y%f Z%f", &x, &y, &z) == 3) {
            s_home_x = x;
            s_home_y = y;
            s_home_z = z;
            ESP_LOGI("M503", "Home offset X=%.2f Y=%.2f Z=%.2f", x, y, z);
        }
    }
	
// Stepper current → M906  (handles both M503 style and direct report)
else if (strstr(line, "M906 ") || strstr(line, "driver current:")) {
    int val = 0;
    const char *p;

    // M503 style: "echo:  M906 X1305 Y1240 Z1232"
    if (strstr(line, "M906 ")) {
        if ((p = strstr(line, "X")) && sscanf(p, "X%d", &val) == 1) {
            if (objects.x_rms_current)        lv_label_set_text_fmt(objects.x_rms_current, "%d", val);
            if (objects.x_rms_current_slider) lv_slider_set_value(objects.x_rms_current_slider, val, LV_ANIM_OFF);
        }
        if ((p = strstr(line, "Y")) && sscanf(p, "Y%d", &val) == 1) {
            if (objects.y_rms_current)        lv_label_set_text_fmt(objects.y_rms_current, "%d", val);
            if (objects.y_rms_current_slider) lv_slider_set_value(objects.y_rms_current_slider, val, LV_ANIM_OFF);
        }
        if ((p = strstr(line, "Z")) && !strstr(line, "I1") && !strstr(line, "I2") && sscanf(p, "Z%d", &val) == 1) {
            if (objects.z1_rms_current_label) lv_label_set_text_fmt(objects.z1_rms_current_label, "%d", val);
        }
        if (strstr(line, "I1") && ((p = strstr(line, "Z")) && sscanf(p, "Z%d", &val) == 1)) {
            if (objects.z2_rms_current_label) lv_label_set_text_fmt(objects.z2_rms_current_label, "%d", val);
        }
        if (strstr(line, "I2") && ((p = strstr(line, "Z")) && sscanf(p, "Z%d", &val) == 1)) {
            if (objects.z3_rms_current_label) lv_label_set_text_fmt(objects.z3_rms_current_label, "%d", val);
        }
        if ((p = strstr(line, "E")) && sscanf(p, "E%d", &val) == 1) {
            if (objects.e0_rms_current)        lv_label_set_text_fmt(objects.e0_rms_current, "%d", val);
            if (objects.e0_rms_current_slider) lv_slider_set_value(objects.e0_rms_current_slider, val, LV_ANIM_OFF);
        }
    }
    // Direct report style: "X driver current: 1305"
    else if (strstr(line, "driver current:")) {
        if (sscanf(line, "X driver current: %d", &val) == 1 ||
            sscanf(line, "Y driver current: %d", &val) == 1 ||
            sscanf(line, "Z driver current: %d", &val) == 1 ||
            sscanf(line, "Z2 driver current: %d", &val) == 1 ||
            sscanf(line, "Z3 driver current: %d", &val) == 1 ||
            sscanf(line, "E driver current: %d", &val) == 1) {

            if (strstr(line, "X driver")) {
                if (objects.x_rms_current)        lv_label_set_text_fmt(objects.x_rms_current, "%d", val);
                if (objects.x_rms_current_slider) lv_slider_set_value(objects.x_rms_current_slider, val, LV_ANIM_OFF);
            } else if (strstr(line, "Y driver")) {
                if (objects.y_rms_current)        lv_label_set_text_fmt(objects.y_rms_current, "%d", val);
                if (objects.y_rms_current_slider) lv_slider_set_value(objects.y_rms_current_slider, val, LV_ANIM_OFF);
            } else if (strstr(line, "Z driver") && !strstr(line, "Z2") && !strstr(line, "Z3")) {
                if (objects.z1_rms_current_label) lv_label_set_text_fmt(objects.z1_rms_current_label, "%d", val);
            } else if (strstr(line, "Z2 driver")) {
                if (objects.z2_rms_current_label) lv_label_set_text_fmt(objects.z2_rms_current_label, "%d", val);
            } else if (strstr(line, "Z3 driver")) {
                if (objects.z3_rms_current_label) lv_label_set_text_fmt(objects.z3_rms_current_label, "%d", val);
            } else if (strstr(line, "E driver")) {
                if (objects.e0_rms_current)        lv_label_set_text_fmt(objects.e0_rms_current, "%d", val);
                if (objects.e0_rms_current_slider) lv_slider_set_value(objects.e0_rms_current_slider, val, LV_ANIM_OFF);
            }
        }
    }
}

// StealthChop → M569  (handles both styles)
else if (strstr(line, "M569 ") || strstr(line, "driver mode:")) {
    // M503 style: "echo:  M569 S1 Y"
    if (strstr(line, "M569 ")) {
        int s = 0;
        if (sscanf(line, "M569 S%d", &s) == 1 || sscanf(line, "echo:  M569 S%d", &s) == 1) {
            bool on = (s != 0);
            if (strchr(line, 'X')) set_toggle_state(objects.x_stealthchop_toggle, on);
            if (strchr(line, 'Y')) set_toggle_state(objects.y_stealthchop_toggle, on);
            if (strchr(line, 'Z') && !strstr(line, "I1") && !strstr(line, "I2"))
                set_toggle_state(objects.z1_stealthchop_toggle, on);
            if (strstr(line, "I1")) set_toggle_state(objects.z2_stealthchop_toggle, on);
            if (strstr(line, "I2")) set_toggle_state(objects.z3_stealthchop_toggle, on);
            if (strchr(line, 'E')) set_toggle_state(objects.e0_stealthchop_toggle, on);
        }
    }
    // Direct report style: "X driver mode:	spreadCycle" or "stealthChop"
    else if (strstr(line, "driver mode:")) {
        bool stealth = (strstr(line, "stealthChop") != NULL || strstr(line, "StealthChop") != NULL);
        if (strstr(line, "X driver")) set_toggle_state(objects.x_stealthchop_toggle, stealth);
        else if (strstr(line, "Y driver")) set_toggle_state(objects.y_stealthchop_toggle, stealth);
        else if (strstr(line, "Z driver") && !strstr(line, "Z2") && !strstr(line, "Z3"))
            set_toggle_state(objects.z1_stealthchop_toggle, stealth);
        else if (strstr(line, "Z2 driver")) set_toggle_state(objects.z2_stealthchop_toggle, stealth);
        else if (strstr(line, "Z3 driver")) set_toggle_state(objects.z3_stealthchop_toggle, stealth);
        else if (strstr(line, "E driver")) set_toggle_state(objects.e0_stealthchop_toggle, stealth);
    }
}

// Hybrid threshold → M913
else if (strstr(line, "M913 ") || strstr(line, "hybrid threshold:")) {
    int val = 0;
    const char *p;

    // M503 style
    if (strstr(line, "M913 ")) {
        if ((p = strstr(line, "X")) && sscanf(p, "X%d", &val) == 1) {
            if (objects.x_hybrid_threshold)        lv_label_set_text_fmt(objects.x_hybrid_threshold, "%d", val);
            if (objects.x_hybrid_threshold_slider) lv_slider_set_value(objects.x_hybrid_threshold_slider, val, LV_ANIM_OFF);
        }
        if ((p = strstr(line, "Y")) && sscanf(p, "Y%d", &val) == 1) {
            if (objects.y_hybrid_threshold)        lv_label_set_text_fmt(objects.y_hybrid_threshold, "%d", val);
            if (objects.y_hybrid_threshold_slider) lv_slider_set_value(objects.y_hybrid_threshold_slider, val, LV_ANIM_OFF);
        }
        if ((p = strstr(line, "Z")) && !strstr(line, "I1") && !strstr(line, "I2") && sscanf(p, "Z%d", &val) == 1) {
            if (objects.z1_hybrid_threshold_label) lv_label_set_text_fmt(objects.z1_hybrid_threshold_label, "%d", val);
        }
        if (strstr(line, "I1") && ((p = strstr(line, "Z")) && sscanf(p, "Z%d", &val) == 1)) {
            if (objects.z2_hybrid_threshold_label) lv_label_set_text_fmt(objects.z2_hybrid_threshold_label, "%d", val);
        }
        if (strstr(line, "I2") && ((p = strstr(line, "Z")) && sscanf(p, "Z%d", &val) == 1)) {
            if (objects.z3_hybrid_threshold_label) lv_label_set_text_fmt(objects.z3_hybrid_threshold_label, "%d", val);
        }
        if ((p = strstr(line, "E")) && sscanf(p, "E%d", &val) == 1) {
            if (objects.e0_hybrid_threshold)        lv_label_set_text_fmt(objects.e0_hybrid_threshold, "%d", val);
            if (objects.e0_hybrid_threshold_slider) lv_slider_set_value(objects.e0_hybrid_threshold_slider, val, LV_ANIM_OFF);
        }
    }
    // Direct report style
    else if (strstr(line, "hybrid threshold:")) {
        if (sscanf(line, "X hybrid threshold: %d", &val) == 1 ||
            sscanf(line, "Y hybrid threshold: %d", &val) == 1 ||
            sscanf(line, "Z hybrid threshold: %d", &val) == 1 ||
            sscanf(line, "Z2 hybrid threshold: %d", &val) == 1 ||
            sscanf(line, "Z3 hybrid threshold: %d", &val) == 1 ||
            sscanf(line, "E hybrid threshold: %d", &val) == 1) {

            if (strstr(line, "X hybrid")) {
                if (objects.x_hybrid_threshold)        lv_label_set_text_fmt(objects.x_hybrid_threshold, "%d", val);
                if (objects.x_hybrid_threshold_slider) lv_slider_set_value(objects.x_hybrid_threshold_slider, val, LV_ANIM_OFF);
            } else if (strstr(line, "Y hybrid")) {
                if (objects.y_hybrid_threshold)        lv_label_set_text_fmt(objects.y_hybrid_threshold, "%d", val);
                if (objects.y_hybrid_threshold_slider) lv_slider_set_value(objects.y_hybrid_threshold_slider, val, LV_ANIM_OFF);
            } else if (strstr(line, "Z hybrid") && !strstr(line, "Z2") && !strstr(line, "Z3")) {
                if (objects.z1_hybrid_threshold_label) lv_label_set_text_fmt(objects.z1_hybrid_threshold_label, "%d", val);
            } else if (strstr(line, "Z2 hybrid")) {
                if (objects.z2_hybrid_threshold_label) lv_label_set_text_fmt(objects.z2_hybrid_threshold_label, "%d", val);
            } else if (strstr(line, "Z3 hybrid")) {
                if (objects.z3_hybrid_threshold_label) lv_label_set_text_fmt(objects.z3_hybrid_threshold_label, "%d", val);
            } else if (strstr(line, "E hybrid")) {
                if (objects.e0_hybrid_threshold)        lv_label_set_text_fmt(objects.e0_hybrid_threshold, "%d", val);
                if (objects.e0_hybrid_threshold_slider) lv_slider_set_value(objects.e0_hybrid_threshold_slider, val, LV_ANIM_OFF);
            }
        }
    }
}

// StallGuard → M914
else if (strstr(line, "M914 ") || strstr(line, "StallGuard threshold:")) {
    int val = 0;
    const char *p;

    // M503 style
    if (strstr(line, "M914 ")) {
        if ((p = strstr(line, "X")) && sscanf(p, "X%d", &val) == 1) {
            if (objects.x_stallguard_threshold)        lv_label_set_text_fmt(objects.x_stallguard_threshold, "%d", val);
            if (objects.x_stallguard_threshold_slider) lv_slider_set_value(objects.x_stallguard_threshold_slider, val, LV_ANIM_OFF);
        }
        if ((p = strstr(line, "Y")) && sscanf(p, "Y%d", &val) == 1) {
            if (objects.y_stallguard_threshold)        lv_label_set_text_fmt(objects.y_stallguard_threshold, "%d", val);
            if (objects.y_stallguard_threshold_slider) lv_slider_set_value(objects.y_stallguard_threshold_slider, val, LV_ANIM_OFF);
        }
        if ((p = strstr(line, "Z")) && !strstr(line, "I1") && !strstr(line, "I2") && sscanf(p, "Z%d", &val) == 1) {
            if (objects.z1_stallguard_threshold_label) lv_label_set_text_fmt(objects.z1_stallguard_threshold_label, "%d", val);
        }
        if (strstr(line, "I1") && ((p = strstr(line, "Z")) && sscanf(p, "Z%d", &val) == 1)) {
            if (objects.z2_stallguard_threshold_label) lv_label_set_text_fmt(objects.z2_stallguard_threshold_label, "%d", val);
        }
        if (strstr(line, "I2") && ((p = strstr(line, "Z")) && sscanf(p, "Z%d", &val) == 1)) {
            if (objects.z3_stallguard_threshold_label) lv_label_set_text_fmt(objects.z3_stallguard_threshold_label, "%d", val);
        }
        if ((p = strstr(line, "E")) && sscanf(p, "E%d", &val) == 1) {
            if (objects.e0_stallguard_threshold)        lv_label_set_text_fmt(objects.e0_stallguard_threshold, "%d", val);
            if (objects.e0_stallguard_threshold_slider) lv_slider_set_value(objects.e0_stallguard_threshold_slider, val, LV_ANIM_OFF);
        }
    }
    // Direct report style
    else if (strstr(line, "StallGuard threshold:")) {
        if (sscanf(line, "X StallGuard threshold: %d", &val) == 1 ||
            sscanf(line, "Y StallGuard threshold: %d", &val) == 1 ||
            sscanf(line, "Z StallGuard threshold: %d", &val) == 1 ||
            sscanf(line, "Z2 StallGuard threshold: %d", &val) == 1 ||
            sscanf(line, "Z3 StallGuard threshold: %d", &val) == 1 ||
            sscanf(line, "E StallGuard threshold: %d", &val) == 1) {

            if (strstr(line, "X StallGuard")) {
                if (objects.x_stallguard_threshold)        lv_label_set_text_fmt(objects.x_stallguard_threshold, "%d", val);
                if (objects.x_stallguard_threshold_slider) lv_slider_set_value(objects.x_stallguard_threshold_slider, val, LV_ANIM_OFF);
            } else if (strstr(line, "Y StallGuard")) {
                if (objects.y_stallguard_threshold)        lv_label_set_text_fmt(objects.y_stallguard_threshold, "%d", val);
                if (objects.y_stallguard_threshold_slider) lv_slider_set_value(objects.y_stallguard_threshold_slider, val, LV_ANIM_OFF);
            } else if (strstr(line, "Z StallGuard") && !strstr(line, "Z2") && !strstr(line, "Z3")) {
                if (objects.z1_stallguard_threshold_label) lv_label_set_text_fmt(objects.z1_stallguard_threshold_label, "%d", val);
            } else if (strstr(line, "Z2 StallGuard")) {
                if (objects.z2_stallguard_threshold_label) lv_label_set_text_fmt(objects.z2_stallguard_threshold_label, "%d", val);
            } else if (strstr(line, "Z3 StallGuard")) {
                if (objects.z3_stallguard_threshold_label) lv_label_set_text_fmt(objects.z3_stallguard_threshold_label, "%d", val);
            } else if (strstr(line, "E StallGuard")) {
                if (objects.e0_stallguard_threshold)        lv_label_set_text_fmt(objects.e0_stallguard_threshold, "%d", val);
                if (objects.e0_stallguard_threshold_slider) lv_slider_set_value(objects.e0_stallguard_threshold_slider, val, LV_ANIM_OFF);
            }
        }
    }
}

}
// ─── Marlin line parser ──────────────────────────────────────────────────────

void parse_marlin_line(const char *line)
{
    ESP_LOGI("PARSER", "LINE: [%s]", line);

    if (line == NULL || line[0] == '\0') {
        return;
    }

    if (strstr(line, "Switch:")) {
        bool sw_high = (strstr(line, "Switch:HIGH") != NULL);
        bool motion_high = (strstr(line, "Motion:HIGH") != NULL);
        // Smart Filament Sensor 2.0: LOW = filament in
        bool filament_present = sw_high;

        ESP_LOGI("SENSOR", "Switch=%s (present=%d)",
        sw_high ? "HIGH" : "LOW", filament_present);

        if (lvgl_port_lock(20)) {
            if (objects.filament_sensor_led) {
                lv_led_set_brightness(objects.filament_sensor_led, filament_present ? 255 : 50);
                lv_led_set_color(objects.filament_sensor_led,
                filament_present ? lv_color_hex(0x00ff00) : lv_color_hex(0xff0000));
                lv_obj_invalidate(objects.filament_sensor_led);
            }

            if (objects.motion_sensor_led) {
                lv_led_set_brightness(objects.motion_sensor_led, motion_high ? 255 : 50);
                lv_led_set_color(objects.motion_sensor_led,
                motion_high ? lv_color_hex(0x00ff00) : lv_color_hex(0x444444));
                lv_obj_invalidate(objects.motion_sensor_led);
            }

            lvgl_port_unlock();
        }
    }

    // marlin firmware Print responses
    if (strstr(line, "Done printing file") != NULL ||
    strstr(line, "Print job completed") != NULL ||
    strstr(line, "File deleted:PLR") != NULL ||
    strstr(line, "3D Printer Ready.") != NULL ||
    strstr(line, "Error:") != NULL ||
    strstr(line, "Printer halted") != NULL ||
    strncmp(line, "//action:cancel", 15) == 0 ||
    strncmp(line, "//action:abort", 14) == 0) {
        finish_or_abort_print_state();
    }

    if (strncmp(line, "//action:prompt_begin ", 22) == 0) {
        char title_buf[64];
        snprintf(title_buf, sizeof(title_buf), "%s", line + 22);

        size_t len = strlen(title_buf);

        while (len > 0 && (title_buf[len - 1] == '\r' || title_buf[len - 1] == '\n' || title_buf[len - 1] == ' ')) {
            title_buf[--len] = '\0';
        }

        if (strncmp(title_buf, "FilamentRunout", 14) == 0) {
            s_is_filament_change = true;
            marlin_set_pausing_in_progress(false);
            print_state_set_paused(true);
            show_pause_popup(false);
            show_filament_popup(false);

            if (!ui_is_insert_filament_popup_visible()) {
                show_insert_filament_popup(true);
            }

            start_filament_alert_beep_once();
        } else if (strcmp(title_buf, "Nozzle Parked") == 0) {
			if (isPrinting) {
            marlin_set_pausing_in_progress(false);
            print_state_set_paused(true);

            if (!s_is_filament_change && !ui_is_insert_filament_popup_visible() && !ui_is_filament_popup_visible()) {
                show_pause_popup(true);
            }
			}
        } else if (strcmp(title_buf, "Paused") == 0) {
			if (isPrinting) {
            print_state_set_paused(true);
            show_insert_filament_popup(false);

            if (marlin_consume_resume_pending()) {
                ESP_LOGI("RESUME", "Paused prompt opened -> consuming pending resume and sending M876 S1");
                s_is_filament_change = false;
                show_filament_popup(false);
                show_pause_popup(false);
                print_state_set_paused(false);
                send_gcode("M876 S1");
            } else if (s_is_filament_change) {
                if (!ui_is_filament_popup_visible()) {
                    show_filament_popup(true);
                }
            } else {
                if (!ui_is_pause_popup_visible()) {
                    show_pause_popup(true);
                }
            }
			}
        }
    }
	
// Auto-acknowledge Print Done / cool-down prompts so Marlin does not stay paused
    if (strncmp(line, "//action:prompt_begin", 21) == 0) {
        if (strstr(line, "Print Done") != NULL ||
            strstr(line, "Wait for cool down!") != NULL) {
            ESP_LOGI(TAG, "Auto-continuing host prompt: %s", line);
            send_gcode("M876 S0");
        }
    }

    // Also clear a post-print "paused for user" so polling resumes
    if (strstr(line, "echo:busy: paused for user") != NULL && !isPrinting) {
        ESP_LOGI(TAG, "Post-print paused for user -> sending M876 S0");
        send_gcode("M876 S0");
    }
	
	
	
    if (strstr(line, "Insert filament and send M108") != NULL) {
        s_is_filament_change = true;
        print_state_set_paused(true);
        show_pause_popup(false);

        if (!ui_is_insert_filament_popup_visible()) {
            show_insert_filament_popup(true);
        }

        start_filament_alert_beep_once();
    } else if (strstr(line, "echo:busy: paused for user") != NULL) {
		if (isPrinting) {                           // only show if still printing
        print_state_set_paused(true);

        if (!s_is_filament_change && !ui_is_insert_filament_popup_visible() && !ui_is_filament_popup_visible()) {
            if (!ui_is_pause_popup_visible()) {
                show_pause_popup(true);
            }
        }
		}
    }

    if (strcmp(line, "//action:resumed") == 0 ||
    strcmp(line, "//action:resume") == 0 ||
    strncmp(line, "//action:prompt_begin Resuming", 30) == 0) {
        s_is_filament_change = false;
        marlin_set_pausing_in_progress(false);
        marlin_set_resume_pending(false);
        print_state_set_paused(false);
        show_pause_popup(false);
        show_filament_popup(false);
        show_insert_filament_popup(false);
    }

    // Busy flag & M27/M114 backoff when Marlin reports busy (e.g., M190/M109/G28)
    if (strstr(line, "echo:busy: processing") != NULL) {
        s_marlin_busy = true;

        if (s_m27_busy_backoff < 3) {
            s_m27_busy_backoff = 3;
        }

        return;
    }

    if (strcmp(line, "ok") == 0 || strncmp(line, "ok ", 3) == 0 || strstr(line, "T:") != NULL) {
        s_marlin_busy = false;
    }

    parse_m503_line(line);

    if (strstr(line, "Settings Stored") != NULL) {
        s_m500_pending = false;
        trigger_m500_success_beep();
    } else if (s_m500_pending) {
        if (strstr(line, "Error:") != NULL || strstr(line, "err:") != NULL) {
            s_m500_pending = false;
        } else if (strcmp(line, "ok") == 0 || strncmp(line, "ok ", 3) == 0) {
            s_m500_pending = false;
            trigger_m500_success_beep();
        }
    }

    // Show PID autotune results on the Settings screen
    if (strstr(line, "PID Autotune") != NULL ||
    strstr(line, "Kp:") != NULL ||
    strstr(line, "Ki:") != NULL ||
    strstr(line, "Kd:") != NULL ||
    strstr(line, "M301") != NULL ||
    strstr(line, "M304") != NULL) {
        ui_report_marlin_status(line);
    }

    // When you see the finished PID line (Kp/Ki/Kd or "PID Autotune finished")
    if (strstr(line, "Kp:") != NULL || strstr(line, "PID Autotune finished") != NULL) {
        pid_indicator_done();
    }

    if (strstr(line, "External Reset") != NULL) {
        s_boot_usb_synced = false;
        isPrinting = false;
        print_state_set_paused(false);
        s_heating_active = false;
        print_bytes_current = 0;
        print_bytes_total = 0;
        ui_set_print_active(false);
        ESP_LOGI(TAG, "Marlin External Reset detected -> will re-sync USB file list");
    }

    // Track heating & pause notifications from Marlin
    if (strstr(line, "//action:notification") != NULL) {
        if (strstr(line, "Heating") != NULL) {
            s_heating_active = true;
            print_state_set_paused(false);
        }

        if (strstr(line, "Print Paused") != NULL) {
            print_state_set_paused(true);
            show_insert_filament_popup(false);
        } else if (strstr(line, "Resuming") != NULL || strstr(line, "Resume") != NULL) {
            s_is_filament_change = false;
            print_state_set_paused(false);
            show_insert_filament_popup(false);
            show_pause_only_popup(false);
            show_pause_popup(false);
        }
    }

    // M27 progress: "SD printing byte 123456/7829494"
    if (strncmp(line, "SD printing byte ", 17) == 0) {
        unsigned long cur = 0, tot = 0;

        if (sscanf(line + 17, "%lu/%lu", &cur, &tot) == 2) {
            print_bytes_current = (uint32_t)cur;
            print_bytes_total = (uint32_t)tot;

            if (tot > 0) {
                isPrinting = true;
                print_state_set_paused(false);
                ui_set_print_active(true);
            }

            ESP_LOGI(TAG, "M27 progress: %lu / %lu", cur, tot);
        }

        return;
    }

    // Homing
    if (s_homing_active) {
        if (strstr(line, "Error:") != NULL || strstr(line, "Homing Failed") != NULL) {
            s_homing_active = false;
            jog_screen_set_status("Homing failed");
        } else if ((strcmp(line, "ok") == 0 || strncmp(line, "ok ", 3) == 0) &&
        (xTaskGetTickCount() - s_homing_started_tick) >= pdMS_TO_TICKS(1500)) {
            s_homing_active = false;
            s_marlin_busy = false;
            send_gcode("M114");

            if (objects.status_log_jog_screen) {
                const char *cur = lv_textarea_get_text(objects.status_log_jog_screen);

                if (cur && strncmp(cur, "Homing ", 7) == 0) {
                    if (strstr(cur, "(G28 Z)") != NULL) {
                        jog_screen_set_status("Homing Z complete");
                    } else if (strstr(cur, "(G28 X)") != NULL) {
                        jog_screen_set_status("Homing X complete");
                    } else if (strstr(cur, "(G28 Y)") != NULL) {
                        jog_screen_set_status("Homing Y complete");
                    } else {
                        jog_screen_set_status("Homing All complete");
                    }
                }
            }
        }
    }

    if (s_g34_running) {
        if (strstr(line, "Error:") != NULL || strstr(line, "Homing Failed") != NULL) {
            s_g34_running = false;
            jog_screen_set_status("Z Auto-Align (G34) failed");
        } else if (strstr(line, "Accuracy") != NULL ||
        strstr(line, "Done") != NULL ||
        strcmp(line, "ok") == 0 ||
        strncmp(line, "ok ", 3) == 0) {
            s_g34_running = false;
            // Show the actual line Marlin sent
            jog_screen_set_status(line);
            //ui_show_save_eeprom_prompt("Z Auto-Align complete"); // removed – G34 does not need M500
        } else if (strstr(line, "Z") != NULL && strstr(line, ".") != NULL) {
            jog_screen_set_status(line);
        }
    }

    if (s_g29_running) {
        if (strstr(line, "Error:") != NULL || strstr(line, "Homing Failed") != NULL) {
            s_g29_running = false;
            jog_screen_set_status("Auto Bed Level (G29) failed");
        } else if (strstr(line, "Accuracy") != NULL ||
        strstr(line, "Done") != NULL ||
        strcmp(line, "ok") == 0 ||
        strncmp(line, "ok ", 3) == 0) {
            s_g29_running = false;
            // Show the actual line Marlin sent
            jog_screen_set_status(line);
            ui_show_save_eeprom_prompt("Auto Bed Level (G29) complete");
        } else if (strstr(line, "Z") != NULL && strstr(line, ".") != NULL) {
            jog_screen_set_status(line);
        }
    }

    // M20 file list parsing
    if (strcmp(line, "Begin file list") == 0) {
        file_count = 0;
        capturing_files = true;
        return;
    }

    if (strcmp(line, "End file list") == 0) {
        capturing_files = false;
        update_file_browser_ui();
        return;
    }

    if (capturing_files && file_count < MAX_FILES) {
        char *target_name = (char *)line;
        char *first_space = strchr((char *)line, ' ');

        if (first_space) {
            char *second_space = strchr(first_space + 1, ' ');

            if (second_space) {
                target_name = second_space + 1;
            }
        }

        snprintf(file_list[file_count], FILE_NAME_LEN, "%.63s", target_name);
        file_count++;
        return;
    }

    // Print start / completion detection
    if (strstr(line, "Start SD print job:") != NULL) {
        isPrinting = true;
        print_state_set_paused(false);
        ui_set_print_active(true);
        ESP_LOGI(TAG, "Marlin confirmed SD print start");
    }

    if (strstr(line, "Done printing file") != NULL || strstr(line, "Not SD printing") != NULL) {
        isPrinting = false;
        print_state_set_paused(false);
        s_heating_active = false;
        print_bytes_current = 0;
        print_bytes_total = 0;
        ui_set_print_active(false);
        ESP_LOGI(TAG, "Marlin reported print ended/inactive");
    }

    parse_fan_telemetry(line);

    // Coordinate updates (main screen + print screen + jog screen)
    char coord_buf[16];
    const char *xPos = strstr(line, "X:");

    if (xPos && (xPos == line || xPos[-1] == ' ')) {
        if (sscanf(xPos, "X:%f", &pos_x) == 1) {
            snprintf(coord_buf, sizeof(coord_buf), "%.2f", pos_x);

            if (objects.x_location_main_screen) {
                lv_label_set_text(objects.x_location_main_screen, coord_buf);
            }

            if (objects.x_position_print_screen) {
                lv_label_set_text(objects.x_position_print_screen, coord_buf);
            }

            if (objects.x_position_label_jog_screen) {
                lv_label_set_text(objects.x_position_label_jog_screen, coord_buf);
            }
        }
    }

    const char *yPos = strstr(line, "Y:");

    if (yPos && (yPos == line || yPos[-1] == ' ')) {
        if (sscanf(yPos, "Y:%f", &pos_y) == 1) {
            snprintf(coord_buf, sizeof(coord_buf), "%.2f", pos_y);

            if (objects.y_location_main_screen) {
                lv_label_set_text(objects.y_location_main_screen, coord_buf);
            }

            if (objects.y_position_print_screen) {
                lv_label_set_text(objects.y_position_print_screen, coord_buf);
            }

            if (objects.y_position_label_jog_screen) {
                lv_label_set_text(objects.y_position_label_jog_screen, coord_buf);
            }
        }
    }

    const char *zPos = strstr(line, "Z:");

    if (zPos && (zPos == line || zPos[-1] == ' ')) {
        if (sscanf(zPos, "Z:%f", &pos_z) == 1) {
            snprintf(coord_buf, sizeof(coord_buf), "%.2f", pos_z);

            if (objects.z_location_main_screen) {
                lv_label_set_text(objects.z_location_main_screen, coord_buf);
            }

            if (objects.z_position_print_screen) {
                lv_label_set_text(objects.z_position_print_screen, coord_buf);
            }

            if (objects.z_position_label_jog_screen) {
                lv_label_set_text(objects.z_position_label_jog_screen, coord_buf);
            }
        }
    }

    // Temperature + target updates (main screen + print screen arcs/labels)
    float hcur = -1.0f, hset = -1.0f;
    float bcur = -1.0f, bset = -1.0f;
    float dcur = -1.0f;
    char buf[16];

    const char *tPos = strstr(line, "T:");

    if (tPos && (tPos == line || tPos[-1] == ' ')) {
        // Accept both "T:xx /yy" and "T:xx/yy"
        if (sscanf(tPos, "T:%f /%f", &hcur, &hset) >= 1 ||
        sscanf(tPos, "T:%f/%f",  &hcur, &hset) >= 1) {

            if (hcur >= 0.0f) {
                s_nozzle_current = hcur;

                if (objects.nozzle_temp_main_screen) {
                    snprintf(buf, sizeof(buf), "%.0f°", hcur);
                    lv_label_set_text(objects.nozzle_temp_main_screen, buf);
                }

                if (objects.nozzle_arc_temp_print_screen) {
                    snprintf(buf, sizeof(buf), "%.0f°", hcur);
                    lv_label_set_text(objects.nozzle_arc_temp_print_screen, buf);
                }
            }

            if (hset >= 0.0f) {
                s_nozzle_target = hset;

                if (!ui_should_ignore_nozzle_sync()) {
                    if (objects.nozzle_arc_print_screen) {
                        lv_arc_set_value(objects.nozzle_arc_print_screen, (int32_t)hset);
                    }

                    if (objects.nozzle_arc_target_print_screen) {
                        snprintf(buf, sizeof(buf), "%.0f°", hset);
                        lv_label_set_text(objects.nozzle_arc_target_print_screen, buf);
                    }
                }
            }

            //BEEP
            if (s_nozzle_current >= 0.0f && s_nozzle_target >= 0.0f) {
                sfm27_update_heater_one_shot(&s_hotend_latch,
                s_nozzle_current,
                s_nozzle_target,
                SFM27_PAT_HOTEND_READY);
            }

            // Keep Filament Change screen temp state & labels in sync with M105
            if (s_nozzle_current >= 0.0f) {
                float tgt_for_ui = (s_nozzle_target >= 0.0f) ? s_nozzle_target : 0.0f;
                filament_screen_update_temps(s_nozzle_current, tgt_for_ui);
            }
        }
    }

    const char *bPos = strstr(line, "B:");

    if (bPos && (bPos == line || bPos[-1] == ' ')) {
        if (sscanf(bPos, "B:%f /%f", &bcur, &bset) >= 1 ||
        sscanf(bPos, "B:%f/%f",  &bcur, &bset) >= 1) {

            if (bcur >= 0.0f) {
                s_bed_current = bcur;

                if (objects.bed_temp_main_screen) {
                    snprintf(buf, sizeof(buf), "%.0f°", bcur);
                    lv_label_set_text(objects.bed_temp_main_screen, buf);
                }

                if (objects.bed_arc_temp_print_screen) {
                    snprintf(buf, sizeof(buf), "%.0f°", bcur);
                    lv_label_set_text(objects.bed_arc_temp_print_screen, buf);
                }
            }

            if (bset >= 0.0f) {
                s_bed_target = bset;

                if (!ui_should_ignore_bed_sync()) {
                    if (objects.bed_arc_print_screen) {
                        lv_arc_set_value(objects.bed_arc_print_screen, (int32_t)bset);
                    }

                    if (objects.bed_arc_target_print_screen) {
                        snprintf(buf, sizeof(buf), "%.0f°", bset);
                        lv_label_set_text(objects.bed_arc_target_print_screen, buf);
                    }
                }
            }

            //BEEP
            if (s_bed_current >= 0.0f && s_bed_target >= 0.0f) {
                sfm27_update_heater_one_shot(&s_bed_latch,
                s_bed_current,
                s_bed_target,
                SFM27_PAT_BED_READY);
            }

        }
    }

    // Clear explicit heating latch once current temps are within 3C of active targets (or targets are 0)
    bool nozzle_done = (s_nozzle_target <= 30.0f) || (s_nozzle_current >= s_nozzle_target - 3.0f);
    bool bed_done    = (s_bed_target    <= 30.0f) || (s_bed_current    >= s_bed_target    - 3.0f);

    if ((tPos || bPos) && nozzle_done && bed_done) {
        s_heating_active = false;
    }

    // Chamber / drivers temp
    const char *cPos = strstr(line, "C:");

    if (cPos && (cPos == line || cPos[-1] == ' ') && sscanf(cPos, "C:%f", &dcur) == 1 && dcur >= 0.0f) {
        if (objects.drivers_temp_main_screen) {
            snprintf(buf, sizeof(buf), "%.0f°", dcur);
            lv_label_set_text(objects.drivers_temp_main_screen, buf);
        }
    }
}

// ─── Background tasks ────────────────────────────────────────────────────────

static void marlin_tx_task(void *arg)
{
    (void)arg;
    char cmd[MAX_GCODE_LEN];

    while (1) {
        if (xQueueReceive(marlin_cmd_queue, cmd, portMAX_DELAY)) {
            cmd[sizeof(cmd) - 1] = '\0';
            size_t len = strlen(cmd);

            if (len == 0) {
                continue;
            }

            bool is_m23 = (strncmp(cmd, "M23 ", 4) == 0);

            if (len < sizeof(cmd) - 1 && cmd[len - 1] != '\n') {
                cmd[len++] = '\n';
                cmd[len] = '\0';
            }

            ESP_LOGI(TAG, "UART1 TX: %.*s",
            (int)(len > 0 && cmd[len - 1] == '\n' ? len - 1 : len),
            cmd);
            uart_write_bytes(MARLIN_UART_NUM, cmd, len);
            uart_wait_tx_done(MARLIN_UART_NUM, pdMS_TO_TICKS(100));

            if (is_m23) {
                vTaskDelay(pdMS_TO_TICKS(150));
            }
        }
    }
}

static void marlin_rx_task(void *arg)
{
    (void)arg;
    uint8_t rx_buf[256];
    static char line_accumulator[512];
    static size_t line_pos = 0;

    while (1) {
        int len = uart_read_bytes(MARLIN_UART_NUM, rx_buf, sizeof(rx_buf) - 1, pdMS_TO_TICKS(20));

        if (len > 0) {
            last_marlin_reply_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
            marlin_connected = true;

            for (int i = 0; i < len; i++) {
                char c = (char)rx_buf[i];

                if (c == '\n') {
                    line_accumulator[line_pos] = '\0';

                    if (line_pos > 0) {
                        ESP_LOGI(TAG, "UART1 RX: %s", line_accumulator);

                        // Longer timeout so Switch: lines are not dropped
                        if (lvgl_port_lock(pdMS_TO_TICKS(250))) {
                            parse_marlin_line(line_accumulator);

                            // Marlin boot / reset / halt / homing failure detection
                            if (strstr(line_accumulator, "start") == line_accumulator ||
                            strstr(line_accumulator, "Marlin ") != NULL ||
                            strncmp(line_accumulator, "!!", 2) == 0 ||
                            strstr(line_accumulator, "Error:") != NULL ||
                            strstr(line_accumulator, "Homing Failed") != NULL ||
                            strstr(line_accumulator, "Printer halted") != NULL) {
                                jog_reset_z_homed("Z homed cleared (reset/error) - Home Z before Z-");
                            }

                            if (strstr(line_accumulator, "T:") == NULL &&
                            strcmp(line_accumulator, "ok") != 0 &&
                            strncmp(line_accumulator, "ok ", 3) != 0 &&
                            !capturing_files &&
                            strcmp(line_accumulator, "Begin file list") != 0 &&
                            strcmp(line_accumulator, "End file list") != 0) {
                                append_print_log(line_accumulator);
                            }

                            lvgl_port_unlock();
                        } else {
                            ESP_LOGW(TAG, "LVGL lock timeout, dropped: %s", line_accumulator);
                        }
                    }

                    line_pos = 0;
                } else if (c != '\r' && line_pos < sizeof(line_accumulator) - 1) {
                    line_accumulator[line_pos++] = c;
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void watchdog_task(void *arg)
{
    (void)arg;
    uint8_t poll_counter = 0;

    while (1) {
        uint32_t now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
		
		//Periodic Health Log Call every ~15 seconds
		static uint8_t health_counter = 0;
			health_counter++;
		if (health_counter >= 15) {
			health_counter = 0;
			log_runtime_health();
		}

        if (marlin_connected && !s_boot_usb_synced) {
            s_boot_usb_synced = true;
            request_usb_file_list();
        }

        // Connection watchdog (no response from Marlin for > 10s)
        if (marlin_connected && ((now_ms - last_marlin_reply_ms) > 10000)) {
            marlin_connected = false;
            ESP_LOGI(TAG, "Watchdog timeout -> polling M105");
            send_gcode("M105");
        }

        // Fallback temperature poll every 4s (M155 S2 handles regular 2s auto-reports)
        poll_counter++;

        if (poll_counter >= 4) {
            poll_counter = 0;

            if (!s_marlin_busy) {
                send_gcode("M105");
                ESP_LOGI(TAG, "Targets: nozzle=%.0f bed=%.0f heating=%d",
                s_nozzle_target, s_bed_target, is_heating());
            }
        }

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

// ─── LVGL timer ──────────────────────────────────────────────────────────────

static void update_print_screen_timer(lv_timer_t *timer)
{
    (void)timer;

    const char *status_text = isPrinting ? (print_state_is_paused() ? "PAUSED" : "PRINTING") : "READY";
    lv_color_t status_color = isPrinting
    ? (print_state_is_paused() ? lv_color_hex(0xFFB300) : lv_color_hex(0x00D2FF))
    : lv_color_hex(0x00FF88);

    if (objects.print_ready_label_main_screen) {
        lv_label_set_text(objects.print_ready_label_main_screen, status_text);
        lv_obj_set_style_text_color(objects.print_ready_label_main_screen, status_color, 0);
    }

    if (objects.print_ready_label_print_screen) {
        lv_label_set_text(objects.print_ready_label_print_screen, status_text);
        lv_obj_set_style_text_color(objects.print_ready_label_print_screen, status_color, 0);
    }

    if (objects.job_label_print_screen) {
        lv_label_set_text(objects.job_label_print_screen, isPrinting ? current_job : "No Job Active");
    }

    if (!isPrinting) {
        ui_update_print_times(0, 0);
        return;
    }

    // Poll M27 and M114 while printing, backing off when Marlin is busy, homing, or probing
    static uint8_t poll_tick = 0;
    bool busy_or_moving = s_marlin_busy || s_homing_active || s_g34_running || s_g29_running;

    poll_tick++;

    if (s_m27_busy_backoff > 0) {
        s_m27_busy_backoff--;
    } else if (!print_state_is_paused() && !busy_or_moving) {
        if ((poll_tick % 6) == 3) {
            send_gcode("M27");
        } else if ((poll_tick % 6) == 0) {
            send_gcode("M114");
        }
    }

    int pct = 0;

    if (print_bytes_total > 0) {
        pct = (int)(((uint64_t)print_bytes_current * 100ULL) / (uint64_t)print_bytes_total);

        if (pct < 0) {
            pct = 0;
        }

        if (pct > 100) {
            pct = 100;
        }
    }

    if (objects.printing_progress_print_screen) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%d%%", pct);
        lv_label_set_text(objects.printing_progress_print_screen, buf);
    }

    if (objects.printing_progress_slider_print_screen) {
        lv_slider_set_value(objects.printing_progress_slider_print_screen, pct, LV_ANIM_OFF);
    }

    ui_update_print_times(print_bytes_current, print_bytes_total);
}

static void ui_sync_all_coordinates(void)
{
    char buf[16];

    snprintf(buf, sizeof(buf), "%.2f", pos_x);

    if (objects.x_location_main_screen) {
        lv_label_set_text(objects.x_location_main_screen, buf);
    }

    if (objects.x_position_print_screen) {
        lv_label_set_text(objects.x_position_print_screen, buf);
    }

    if (objects.x_position_label_jog_screen) {
        lv_label_set_text(objects.x_position_label_jog_screen, buf);
    }

    snprintf(buf, sizeof(buf), "%.2f", pos_y);

    if (objects.y_location_main_screen) {
        lv_label_set_text(objects.y_location_main_screen, buf);
    }

    if (objects.y_position_print_screen) {
        lv_label_set_text(objects.y_position_print_screen, buf);
    }

    if (objects.y_position_label_jog_screen) {
        lv_label_set_text(objects.y_position_label_jog_screen, buf);
    }

    snprintf(buf, sizeof(buf), "%.2f", pos_z);

    if (objects.z_location_main_screen) {
        lv_label_set_text(objects.z_location_main_screen, buf);
    }

    if (objects.z_position_print_screen) {
        lv_label_set_text(objects.z_position_print_screen, buf);
    }

    if (objects.z_position_label_jog_screen) {
        lv_label_set_text(objects.z_position_label_jog_screen, buf);
    }
}

// ─── App main ────────────────────────────────────────────────────────────────

extern "C" void app_main(void)
{
    esp_err_t ret = nvs_flash_init();

    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    init_display();
    ESP_LOGI(TAG, "Start LVGL");

    //  Initialize SFM-27 control pin low before display/LVGL/Marlin startup
    sfm27_gpio_init();
    struct tm rtc_time = {};

    if (bm8563_get_time(rtc_handle, &rtc_time) == ESP_OK) {
        ESP_LOGI(TAG, "RTC: %04d-%02d-%02d %02d:%02d:%02d",
        rtc_time.tm_year + 1900, rtc_time.tm_mon + 1, rtc_time.tm_mday,
        rtc_time.tm_hour, rtc_time.tm_min, rtc_time.tm_sec);
        time_t t = mktime(&rtc_time);
        struct timeval tv = { .tv_sec = t, .tv_usec = 0 };
        settimeofday(&tv, NULL);
    }

    stc8 = stc8h1k28_get_handle();
    stc8h1k28_buzzer_on(stc8);
    vTaskDelay(pdMS_TO_TICKS(500));
    stc8h1k28_buzzer_off(stc8);

    uart_config_t uart_config = {};
    uart_config.baud_rate    = 115200;
    uart_config.data_bits  = UART_DATA_8_BITS;
    uart_config.parity     = UART_PARITY_DISABLE;
    uart_config.stop_bits  = UART_STOP_BITS_1;
    uart_config.flow_ctrl  = UART_HW_FLOWCTRL_DISABLE;
    uart_config.source_clk = UART_SCLK_DEFAULT;

    uart_param_config(MARLIN_UART_NUM, &uart_config);
    uart_set_pin(MARLIN_UART_NUM, MARLIN_TX_PIN, MARLIN_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    uart_driver_install(MARLIN_UART_NUM, SERIAL_BUF_SIZE * 2, 0, 0, NULL, 0);
    uart_flush_input(MARLIN_UART_NUM);
    log_queue_init();
    marlin_cmd_queue = xQueueCreate(COMMAND_QUEUE_LEN, MAX_GCODE_LEN);
    xTaskCreate(log_consumer_task, "log_ui", 8192, NULL, 2, NULL);
    // UI Init Display Screens

    if (lvgl_port_lock(portMAX_DELAY)) {
        ui_init();
        create_pause_popup();
        create_insert_filament_popup();
        create_filament_popup();
        lvgl_port_unlock();
    }

    // Load saved settings into the HMI labels
    vTaskDelay(pdMS_TO_TICKS(500));

    if (lvgl_port_lock(portMAX_DELAY)) {
        settings_load_from_nvs();

        if (objects.print_status_log) {
            lv_textarea_set_text(objects.print_status_log, "");
        }

        if (objects.file_browser_list) {
            lv_obj_add_event_cb(objects.file_browser_list, file_browser_click_cb, LV_EVENT_CLICKED, NULL);
        }

        if (objects.fan_speed_slider_print_screen) {
            lv_obj_add_event_cb(objects.fan_speed_slider_print_screen, fan_slider_event_cb, LV_EVENT_ALL, NULL);
        }

        lv_timer_create(update_clock_labels_timer, 1000, NULL);
        lv_timer_create(update_print_screen_timer, 1000, NULL);
        lvgl_port_unlock();
    }

    //  Short boot confirmation chirp on the 5V SFM-27
    sfm27_pulse_ms(SFM27_BOOT_BEEP_MS);
    xTaskCreate(marlin_rx_task, "rx", 4096, NULL, 5, NULL);
    xTaskCreate(marlin_tx_task, "tx", 3072, NULL, 3, NULL);
    xTaskCreate(watchdog_task,  "wd", 3072, NULL, 1, NULL);

    vTaskDelay(pdMS_TO_TICKS(1500));

    // Initialize position labels right after creating screens
    pos_x = 0.0f;
    pos_y = 0.0f;
    pos_z = 0.0f;

    if (lvgl_port_lock(portMAX_DELAY)) {
        ui_sync_all_coordinates();
        lvgl_port_unlock();
    }

    // Enable auto-report (primary method)
    send_gcode("M155 S2");
    vTaskDelay(pdMS_TO_TICKS(300));
    send_gcode("M114");
    vTaskDelay(pdMS_TO_TICKS(300));
    send_gcode("M503");
}
