#ifndef PB_NET_H
#define PB_NET_H
#include <stdbool.h>
#include <stdint.h>
#include <rtthread.h>
rt_err_t pb_net_init(void);
bool pb_net_is_up(void);
void pb_net_request_pan(void);
const char *pb_net_mac_str(void);
#endif
