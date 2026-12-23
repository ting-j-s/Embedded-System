#ifndef PB_UI_H
#define PB_UI_H
#include <rtthread.h>
#include <stdbool.h>

rt_err_t pb_ui_init(void);
void pb_ui_set_status(const char *text);
void pb_ui_set_emotion(const char *text);
void pb_ui_set_chat(const char *text, bool user);
/* Empty text hides the activation code and restores the face. */
void pb_ui_set_activation(const char *text);
void pb_ui_show_activation(const char *code);
void pb_ui_set_brightness(unsigned int percent);
unsigned int pb_ui_get_brightness(void);
void pb_ui_set_battery(unsigned int percent, bool charging);
void pb_ui_screen_off(void);
void pb_ui_screen_on(void);
void pb_ui_set_music(const char *app_name, const char *title, const char *artist,
                     bool playing, unsigned int volume, const char *state_str,
                     const char *error_text);
void pb_ui_notify_queue_updated(void);
void pb_ui_notify_lyric_updated(void);

#endif
