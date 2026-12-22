#define LOG_TAG "net"
#include <string.h>
#include <finsh.h>
#include <bts2_app_inc.h>
#include <bf0_sibles.h>
#include <bf0_ble_common.h>
#include <bt_connection_manager.h>
#include "pb_net.h"
#include "pb_net_internal.h"
#include "pb_event.h"
#include "pb_log.h"

static rt_mailbox_t s_mailbox;
static rt_timer_t s_pan_timer;
static bt_notify_device_mac_t s_peer,s_missing_key_peer;
static bool s_peer_valid,s_acl_up,s_pan_up,s_ip_up,s_stack_ready;
static unsigned int s_retry,s_mailbox_dropped;
static uint8_t s_pan_disconnect_reason;
static uint32_t s_last_ip;
static char s_name[40],s_mac[18]="unavailable";

const char *pb_net_mac_str(void) { return s_mac; }
bool pb_net_is_up(void) { return s_ip_up && s_acl_up && s_pan_up; }
void pb_net_request_pan(void)
{
    if (s_acl_up && s_peer_valid && !s_pan_up)
        pb_net_post_msg(PB_NET_MSG_CONNECT_PAN);
}
void pb_net_post_msg(pb_net_msg_t message)
{
    if (!s_mailbox || rt_mb_send(s_mailbox,(rt_uint32_t)message)!=RT_EOK)
    {
        rt_enter_critical(); s_mailbox_dropped++; rt_exit_critical();
    }
}
static void remember_peer(const bt_notify_device_mac_t *peer)
{
    rt_enter_critical(); s_peer=*peer; s_peer_valid=true; rt_exit_critical();
}
static void on_pan_timeout(void *argument)
{
    (void)argument;
    pb_net_post_msg(PB_NET_MSG_CONNECT_PAN);
}
static void start_pan_timer(unsigned int milliseconds)
{
    rt_timer_stop(s_pan_timer);
    rt_tick_t ticks=rt_tick_from_millisecond(milliseconds);
    rt_timer_control(s_pan_timer,RT_TIMER_CTRL_SET_TIME,&ticks);
    rt_timer_start(s_pan_timer);
}
static void connect_pan(void)
{
    bt_notify_device_mac_t peer;
    rt_enter_critical(); peer=s_peer; bool valid=s_peer_valid; rt_exit_critical();
    if (!s_acl_up || !valid || s_pan_up) return;
    PB_LOGI("connect PAN to %02X:%02X:%02X:%02X:%02X:%02X",
        peer.addr[5],peer.addr[4],peer.addr[3],peer.addr[2],peer.addr[1],peer.addr[0]);
    bt_interface_conn_ext((char *)peer.addr,BT_PROFILE_PAN);
}
static void update_ip_state(void)
{
    uint32_t address=0;
    bool up=pb_net_ip_get(&address) && s_acl_up && s_pan_up;
    if (up && (!s_ip_up || address!=s_last_ip))
    {
        s_ip_up=true; s_last_ip=address; s_retry=0;
        PB_LOGI("network up, ip=%u.%u.%u.%u",(unsigned)(address&255),(unsigned)((address>>8)&255),
            (unsigned)((address>>16)&255),(unsigned)(address>>24));
        pb_event_post(PB_EVT_NET_UP,address,RT_NULL);
    }
    else if (!up && s_ip_up)
    {
        s_ip_up=false; s_last_ip=0;
        PB_LOGW("network down");
        pb_event_post(PB_EVT_NET_DOWN,0,RT_NULL);
    }
}
static int on_bt_event(uint16_t type,uint16_t event_id,uint8_t *data,uint16_t data_length)
{
    if (type==BT_NOTIFY_COMMON)
    {
        switch(event_id)
        {
        case BT_NOTIFY_COMMON_BT_STACK_READY: pb_net_post_msg(PB_NET_MSG_STACK_READY); break;
        case BT_NOTIFY_COMMON_ENCRYPTION:
            if (data && data_length>=sizeof(bt_notify_device_mac_t))
            { remember_peer((const bt_notify_device_mac_t *)data); pb_net_post_msg(PB_NET_MSG_LINK_READY); }
            break;
        case BT_NOTIFY_COMMON_PAIR_IND:
            if (data && data_length>=sizeof(bt_notify_device_base_info_t))
            {
                const bt_notify_device_base_info_t *information=(const bt_notify_device_base_info_t *)data;
                if (information->res==BTS2_SUCC)
                { remember_peer(&information->mac); pb_net_post_msg(PB_NET_MSG_LINK_READY); }
            }
            break;
        case BT_NOTIFY_COMMON_KEY_MISSING:
            if (data && data_length>=sizeof(bt_notify_device_base_info_t))
            {
                const bt_notify_device_base_info_t *information=(const bt_notify_device_base_info_t *)data;
                rt_enter_critical(); s_missing_key_peer=information->mac; rt_exit_critical();
                pb_net_post_msg(PB_NET_MSG_KEY_MISSING);
            }
            break;
        case BT_NOTIFY_COMMON_ACL_DISCONNECTED: pb_net_post_msg(PB_NET_MSG_ACL_DOWN); break;
        default: break;
        }
    }
    else if (type==BT_NOTIFY_PAN)
    {
        if (event_id==BT_NOTIFY_PAN_PROFILE_CONNECTED) pb_net_post_msg(PB_NET_MSG_PAN_UP);
        else if (event_id==BT_NOTIFY_PAN_PROFILE_DISCONNECTED)
        {
            if (data && data_length>=sizeof(bt_notify_profile_state_info_t))
                s_pan_disconnect_reason=((const bt_notify_profile_state_info_t *)data)->res;
            pb_net_post_msg(PB_NET_MSG_PAN_DOWN);
        }
    }
    else if (type==BT_NOTIFY_HID && event_id==BT_NOTIFY_HID_PROFILE_CONNECTED)
        pb_net_post_msg(PB_NET_MSG_HID_UP);
    return 0;
}
uint32_t bt_get_class_of_device(void)
{
    return (uint32_t)BT_SRVCLS_NETWORK|BT_DEVCLS_LAP|BT_LAP_FULLY;
}
static void print_state(void)
{
    /* Keep each call below RT_CONSOLEBUF_SIZE, including the terminator. */
    rt_kprintf("bt name     : %s\n",s_name);
    rt_kprintf("mac         : %s\n",s_mac);
    rt_kprintf("stack ready : %u\n",s_stack_ready);
    rt_kprintf("phone link  : %s\n",s_acl_up ? "connected" : "disconnected");
    rt_kprintf("pan         : %s\n",s_pan_up ? "connected" : "disconnected");
    rt_kprintf("network     : %s\n",s_ip_up ? "UP" : "DOWN");
    rt_kprintf("net mb drop : %u\n",s_mailbox_dropped);
    rt_kprintf("PAN retries : %u/%u reason=%u\n",s_retry,PAIBOT_PAN_RETRY_MAX,s_pan_disconnect_reason);
    pb_net_ip_print();
}
static void handle_message(pb_net_msg_t message)
{
    switch(message)
    {
    case PB_NET_MSG_STACK_READY:
    {
        bd_addr_t address;
        if (ble_get_public_address(&address)==0)
        {
            rt_snprintf(s_mac,sizeof(s_mac),"%02X:%02X:%02X:%02X:%02X:%02X",
                address.addr[5],address.addr[4],address.addr[3],address.addr[2],address.addr[1],address.addr[0]);
            rt_snprintf(s_name,sizeof(s_name),"%s-%02X%02X",PAIBOT_BT_NAME_PREFIX,address.addr[1],address.addr[0]);
        }
        else rt_snprintf(s_name,sizeof(s_name),"%s-UNKNOWN",PAIBOT_BT_NAME_PREFIX);
        bt_interface_set_local_name(strlen(s_name),s_name);
        s_stack_ready=true;
        PB_LOGI("bt ready, name=%s mac=%s",s_name,s_mac);
        break;
    }
    case PB_NET_MSG_LINK_READY:
        if (!s_acl_up) s_retry=0;
        s_acl_up=true;
        PB_LOGI("phone link ready, PAN in %d ms",PAIBOT_PAN_CONNECT_DELAY_MS);
        start_pan_timer(PAIBOT_PAN_CONNECT_DELAY_MS);
        break;
    case PB_NET_MSG_HID_UP:
        s_acl_up=true; rt_timer_stop(s_pan_timer); connect_pan(); break;
    case PB_NET_MSG_CONNECT_PAN: connect_pan(); break;
    case PB_NET_MSG_PAN_UP:
        s_pan_up=true; rt_timer_stop(s_pan_timer);
        PB_LOGI("PAN connected, waiting for DHCP..."); update_ip_state(); break;
    case PB_NET_MSG_PAN_DOWN:
        s_pan_up=false; PB_LOGW("PAN disconnected, reason=%u",s_pan_disconnect_reason); update_ip_state();
        if (s_acl_up && s_retry<PAIBOT_PAN_RETRY_MAX)
        { s_retry++; PB_LOGI("retry PAN in 5000 ms (%u/%u)",s_retry,PAIBOT_PAN_RETRY_MAX); start_pan_timer(5000); }
        else if (s_acl_up) PB_LOGW("PAN retry limit reached; check phone tethering and use pb_net pan");
        break;
    case PB_NET_MSG_ACL_DOWN:
        s_acl_up=false; s_pan_up=false; rt_timer_stop(s_pan_timer);
        PB_LOGW("phone link disconnected"); update_ip_state(); break;
    case PB_NET_MSG_NETIF_CHANGED: update_ip_state(); break;
    case PB_NET_MSG_INFO: update_ip_state(); print_state(); break;
    case PB_NET_MSG_KEY_MISSING:
    {
        bt_notify_device_mac_t peer;
        rt_enter_critical(); peer=s_missing_key_peer; rt_exit_critical();
        bt_cm_delete_bonded_devs_and_linkkey(peer.addr);
        PB_LOGW("peer key missing, removed obsolete local bond"); break;
    }
    default: break;
    }
}
static void network_thread(void *argument)
{
    (void)argument;
    rt_uint32_t message;
    while (1)
    {
        if (rt_mb_recv(s_mailbox,&message,rt_tick_from_millisecond(1000))==RT_EOK)
            handle_message((pb_net_msg_t)message);
        else update_ip_state();
    }
}
rt_err_t pb_net_init(void)
{
    s_mailbox=rt_mb_create("pb_netmb",32,RT_IPC_FLAG_FIFO);
    s_pan_timer=rt_timer_create("pb_pan",on_pan_timeout,RT_NULL,rt_tick_from_millisecond(3000),RT_TIMER_FLAG_SOFT_TIMER);
    if (!s_mailbox || !s_pan_timer) return -RT_ENOMEM;
    pb_net_ip_init();
    bt_cm_set_profile_target(BT_CM_HID,BT_LINK_PHONE,1);
    bt_interface_register_bt_event_notify_callback(on_bt_event);
    rt_thread_t thread=rt_thread_create("pb_net",network_thread,RT_NULL,4096,17,10);
    if (!thread) return -RT_ENOMEM;
    rt_thread_startup(thread);
    PB_LOGI("bluetooth starting...");
    sifli_ble_enable();
    return RT_EOK;
}
static int pb_net(int argc,char **argv)
{
    if (argc==1) pb_net_post_msg(PB_NET_MSG_INFO);
    else if (argc==2 && !strcmp(argv[1],"pan")) pb_net_post_msg(PB_NET_MSG_CONNECT_PAN);
    else { rt_kprintf("pb_net [pan]\n"); return -RT_EINVAL; }
    return 0;
}
MSH_CMD_EXPORT(pb_net, show Bluetooth PAN state or request PAN connection);

