#ifndef PB_PAITUNE_H
#define PB_PAITUNE_H

#include <rtthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "music_ctrl.h"

rt_err_t pb_paitune_init(void);
void pb_paitune_on_net(bool up, uint32_t ipv4_addr);
void pb_paitune_sync(void);
void pb_paitune_control(const char *action, const char *app, int value);
void pb_paitune_control_silent(const char *action, const char *app, int value);
void pb_paitune_cycle_app(void);
void pb_paitune_ai(const char *text);
bool pb_paitune_try_voice_text(const char *stt_text);
void pb_paitune_get_snapshot(music_fsm_t *out);
bool pb_paitune_is_ready(void);
void pb_paitune_fetch_queue(void);
void pb_paitune_play_queue_item(int64_t queue_id);
void pb_paitune_play_history_item(const char *title, int index);
void pb_paitune_get_queue_snapshot(music_queue_t *out);
void pb_paitune_fetch_lyric(void);
void pb_paitune_get_lyric_snapshot(music_lyric_t *out);

#endif /* PB_PAITUNE_H */
