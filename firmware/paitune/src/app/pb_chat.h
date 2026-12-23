#ifndef PB_CHAT_H
#define PB_CHAT_H

#include <stdbool.h>
#include "pb_event.h"
#include "pb_protocol.h"
#include "pb_chat_fsm.h"

/* All functions below run exclusively on the pb_app thread. */
void pb_chat_init(void);
void pb_chat_link_up(const char *session_id);
void pb_chat_link_down(void);
void pb_chat_on_server_msg(const pb_server_msg_t *msg);
bool pb_chat_on_event(const pb_event_t *evt);
pb_chat_state_t pb_chat_state(void);
bool pb_chat_is_wake_verifying(void);

#endif
