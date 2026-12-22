/**
 * @file music_ctrl.h
 * @brief PaiTune 可移植音乐控制状态机与 HTTP JSON 协议编解码（REQ-003~006, REQ-101, REQ-103）
 *
 * 特点：
 *  - 标准 C99，无动态内存分配，无平台头文件依赖，PC 单元测试与黄山派固件共用同一份实现。
 *  - 维护连接与请求状态机（OFFLINE / SYNCING / READY / SENDING / ERROR）。
 *  - 构造 /api/control 与 /api/ai JSON 请求体（带转义与越界保护）。
 *  - 解析 Android 配套端返回的 /api/status / /api/control JSON 快照（含多听歌软件列表）。
 */
#ifndef MUSIC_CTRL_H
#define MUSIC_CTRL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MUSIC_MAX_APPS      6U
#define MUSIC_MAX_QUEUE     12U
#define MUSIC_PKG_MAX       64U
#define MUSIC_NAME_MAX      48U
#define MUSIC_TITLE_MAX     96U
#define MUSIC_ARTIST_MAX    64U
#define MUSIC_Q_TITLE_MAX   64U
#define MUSIC_Q_ARTIST_MAX  48U
#define MUSIC_LYRIC_MAX     96U
#define MUSIC_ERR_MAX       64U
#define MUSIC_OFFLINE_LIMIT 3U

typedef enum {
    MUSIC_STATE_OFFLINE = 0,
    MUSIC_STATE_SYNCING = 1,
    MUSIC_STATE_READY   = 2,
    MUSIC_STATE_SENDING = 3,
    MUSIC_STATE_ERROR   = 4
} music_state_t;

typedef struct {
    char package[MUSIC_PKG_MAX];
    char name[MUSIC_NAME_MAX];
    bool playing;
} music_app_info_t;

typedef struct {
    char selected_app[MUSIC_PKG_MAX];
    char selected_name[MUSIC_NAME_MAX];
    char title[MUSIC_TITLE_MAX];
    char artist[MUSIC_ARTIST_MAX];
    bool playing;
    uint8_t volume;
    uint8_t app_count;
    music_app_info_t apps[MUSIC_MAX_APPS];
} music_status_t;

typedef struct {
    music_state_t state;
    bool net_up;
    uint8_t consecutive_errors;
    uint8_t selected_idx;
    music_status_t status;
    char last_error[MUSIC_ERR_MAX];
} music_fsm_t;

/** 初始化音乐控制状态机（默认 OFFLINE）。 */
void music_fsm_init(music_fsm_t *m);

/** 通知 BT PAN 网络上下线状态变化。 */
void music_fsm_on_net(music_fsm_t *m, bool net_up);

/** 开始发起状态同步（GET /api/status）；网络未就绪返回 -1。 */
int music_fsm_begin_sync(music_fsm_t *m);

/** 开始发起控制/AI 指令；仅在 READY/ERROR 且网络在线时允许，返回 0 表示允许，否则 -1。 */
int music_fsm_begin_send(music_fsm_t *m);

/**
 * 处理 HTTP 响应：
 *  - http_code == 200 且 JSON 中 ok:true：更新状态快照并进入 READY，错误计数清零；
 *  - 其余情况（超时 http_code<=0 或 4xx/5xx 或 ok:false）：记录错误，连续失败 >= 3 次进入 OFFLINE，否则 ERROR。
 * 返回 0 表示成功更新快照，-1 表示失败。
 */
int music_fsm_on_response(music_fsm_t *m, int http_code, const char *json_body);

/** 错误提示结束或手动复位：从 ERROR 恢复到 READY（若网络在线）。 */
void music_fsm_clear_error(music_fsm_t *m);

/** 在已枚举的 apps[] 列表中循环切换到下一个听歌软件，返回新包名（无列表返回 NULL）。 */
const char *music_fsm_cycle_app(music_fsm_t *m);

/** 解析配套端 JSON 响应到 music_status_t；成功且 ok:true 返回 0，否则返回 -1。 */
int music_parse_status_json(const char *json, music_status_t *out);

/** 构造 POST /api/control 的 JSON 请求体，返回写入长度，失败或缓冲不足返回 -1。 */
int music_build_control_json(const char *app, const char *action, int value,
                             char *out_buf, size_t out_size);

/** 构造 POST /api/ai 的 JSON 请求体，返回写入长度，失败或缓冲不足返回 -1。 */
int music_build_ai_json(const char *text, char *out_buf, size_t out_size);

typedef struct {
    int64_t id;
    char title[MUSIC_Q_TITLE_MAX];
    char artist[MUSIC_Q_ARTIST_MAX];
} music_queue_item_t;

typedef struct {
    bool is_real_queue;
    bool playing;
    char app_name[MUSIC_NAME_MAX];
    char title[MUSIC_TITLE_MAX];
    char artist[MUSIC_ARTIST_MAX];
    uint8_t count;
    music_queue_item_t items[MUSIC_MAX_QUEUE];
} music_queue_t;

/** 解析配套端 GET /api/queue JSON 响应到 music_queue_t；成功且 ok:true 返回 0，否则返回 -1。 */
int music_parse_queue_json(const char *json, music_queue_t *out);

/** 构造播放指定队列项的 POST /api/control JSON 请求体，返回写入长度，失败返回 -1。 */
int music_build_queue_play_json(const char *app, int64_t queue_id, char *out_buf, size_t out_size);

/** 构造按历史歌名后台回跳选歌的 POST /api/control JSON 请求体，返回写入长度，失败返回 -1。 */
int music_build_history_play_json(const char *app, const char *title, int index,
                                  char *out_buf, size_t out_size);

typedef struct {
    bool found;
    bool playing;
    char app_name[MUSIC_NAME_MAX];
    char title[MUSIC_TITLE_MAX];
    char artist[MUSIC_ARTIST_MAX];
    char prev[MUSIC_LYRIC_MAX];
    char line[MUSIC_LYRIC_MAX];
    char next[MUSIC_LYRIC_MAX];
} music_lyric_t;

/** 解析配套端 GET /api/lyric JSON 响应到 music_lyric_t（原地写入省栈空间）；成功返回 0。 */
int music_parse_lyric_json(const char *json, music_lyric_t *out);

/** 获取状态名字符串（用于日志与 UI 展示）。 */
const char *music_state_str(music_state_t st);

#endif /* MUSIC_CTRL_H */
