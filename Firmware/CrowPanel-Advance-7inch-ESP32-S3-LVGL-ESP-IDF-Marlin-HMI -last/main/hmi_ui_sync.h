#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

    // Temperature arc drag protection
    bool ui_should_ignore_nozzle_sync(void);
    bool ui_should_ignore_bed_sync(void);

    // Single shared pause state
    void print_state_set_paused(bool paused);
    bool print_state_is_paused(void);

    // Shared insert-filament prompt state
    void print_state_set_insert(bool active);
    bool print_state_is_insert(void);

    // Popup visibility & control (defined in actions.c)
    void show_pause_popup(bool show);
    bool ui_is_pause_popup_visible(void);

    void show_filament_popup(bool show);
    bool ui_is_filament_popup_visible(void);

    void show_insert_filament_popup(bool show);
    bool ui_is_insert_filament_popup_visible(void);

    // Optional convenience aliases
    static inline void ui_set_paused_state(bool paused) {
        print_state_set_paused(paused);
    }

#ifdef __cplusplus
}
#endif
