/**
 * @file music_ctrl.c
 * @brief PaiTune 可移植音乐控制状态机与 JSON 编解码实现
 */
#include "music_ctrl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int append_escaped_str(char *dst, size_t dst_size, size_t *pos, const char *src)
{
    if (dst == NULL || pos == NULL || src == NULL) {
        return -1;
    }
    for (const unsigned char *p = (const unsigned char *)src; *p != '\0'; p++) {
        if (*p == '"' || *p == '\\') {
            if (*pos + 2U >= dst_size) return -1;
            dst[(*pos)++] = '\\';
            dst[(*pos)++] = (char)*p;
        } else if (*p == '\n') {
            if (*pos + 2U >= dst_size) return -1;
            dst[(*pos)++] = '\\';
            dst[(*pos)++] = 'n';
        } else if (*p == '\r' || *p == '\t') {
            if (*pos + 1U >= dst_size) return -1;
            dst[(*pos)++] = ' ';
        } else if (*p >= 0x20U) {
            if (*pos + 1U >= dst_size) return -1;
            dst[(*pos)++] = (char)*p;
        }
    }
    dst[*pos] = '\0';
    return 0;
}

static int append_raw(char *dst, size_t dst_size, size_t *pos, const char *lit)
{
    size_t len = strlen(lit);
    if (*pos + len >= dst_size) {
        return -1;
    }
    memcpy(dst + *pos, lit, len);
    *pos += len;
    dst[*pos] = '\0';
    return 0;
}

/* 在 [start, end) 范围内仅在当前对象层级查找 "key": 值起始位置（跳过嵌套的 {} 与 []） */
static const char *find_key_val(const char *start, const char *end, const char *key)
{
    if (start == NULL || key == NULL || end <= start) {
        return NULL;
    }
    size_t klen = strlen(key);
    int depth = 0;
    bool in_str = false;
    const char *p = start;
    while (p < end) {
        char ch = *p;
        if (in_str) {
            if (ch == '\\' && p + 1 < end) {
                p += 2;
                continue;
            }
            if (ch == '"') in_str = false;
            p++;
            continue;
        }
        if (ch == '{' || ch == '[') {
            depth++;
            p++;
            continue;
        }
        if (ch == '}' || ch == ']') {
            if (depth > 0) depth--;
            p++;
            continue;
        }
        if (ch == '"') {
            if (depth <= 1 && p + 1U + klen < end
                && memcmp(p + 1U, key, klen) == 0 && p[1U + klen] == '"') {
                const char *c = p + 2U + klen;
                while (c < end && (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n')) c++;
                if (c < end && *c == ':') {
                    c++;
                    while (c < end && (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n')) c++;
                    return c;
                }
            }
            in_str = true;
            p++;
            continue;
        }
        p++;
    }
    return NULL;
}

static int extract_json_string(const char *start, const char *end, const char *key,
                               char *out, size_t out_size)
{
    if (out == NULL || out_size == 0U) return -1;
    out[0] = '\0';
    const char *v = find_key_val(start, end, key);
    if (v == NULL || v >= end || *v != '"') {
        return -1;
    }
    v++;
    size_t n = 0U;
    while (v < end && *v != '"') {
        char ch = *v++;
        if (ch == '\\' && v < end) {
            char esc = *v++;
            if (esc == '"' || esc == '\\' || esc == '/') ch = esc;
            else if (esc == 'n') ch = ' ';
            else ch = esc;
        }
        if (n + 1U < out_size) {
            out[n++] = ch;
        }
    }
    out[n] = '\0';
    return 0;
}

static int extract_json_bool(const char *start, const char *end, const char *key, bool *out)
{
    const char *v = find_key_val(start, end, key);
    if (v == NULL || out == NULL) return -1;
    if ((size_t)(end - v) >= 4U && memcmp(v, "true", 4U) == 0) {
        *out = true;
        return 0;
    }
    if ((size_t)(end - v) >= 5U && memcmp(v, "false", 5U) == 0) {
        *out = false;
        return 0;
    }
    return -1;
}

static int extract_json_i64(const char *start, const char *end, const char *key, int64_t *out)
{
    const char *v = find_key_val(start, end, key);
    if (v == NULL || out == NULL || v >= end) return -1;
    if ((*v < '0' || *v > '9') && *v != '-') return -1;
    char *ep = NULL;
    long long val = strtoll(v, &ep, 10);
    if (ep == v) return -1;
    *out = (int64_t)val;
    return 0;
}

static int extract_json_int(const char *start, const char *end, const char *key, int *out)
{
    const char *v = find_key_val(start, end, key);
    if (v == NULL || out == NULL || v >= end) return -1;
    if ((*v < '0' || *v > '9') && *v != '-') return -1;
    char *ep = NULL;
    long val = strtol(v, &ep, 10);
    if (ep == v) return -1;
    *out = (int)val;
    return 0;
}

int music_parse_status_json(const char *json, music_status_t *out)
{
    if (json == NULL || out == NULL) {
        return -1;
    }
    size_t len = strlen(json);
    const char *end = json + len;

    bool ok = false;
    if (extract_json_bool(json, end, "ok", &ok) != 0 || !ok) {
        return -1;
    }

    /* 兼容 POST /api/ai 返回的嵌套 {"ok":true,"reply":"...","status":{...}} 结构 */
    const char *obj_start = json;
    const char *obj_end = end;
    const char *st_v = find_key_val(json, end, "status");
    if (st_v != NULL && st_v < end && *st_v == '{') {
        obj_start = st_v;
        int d = 0;
        bool in_s = false;
        const char *q = st_v;
        while (q < end) {
            char c = *q;
            if (in_s) {
                if (c == '\\' && q + 1 < end) { q += 2; continue; }
                if (c == '"') in_s = false;
            } else {
                if (c == '"') in_s = true;
                else if (c == '{') d++;
                else if (c == '}') {
                    d--;
                    if (d == 0) {
                        obj_end = q + 1;
                        break;
                    }
                }
            }
            q++;
        }
    }

    music_status_t tmp;
    memset(&tmp, 0, sizeof(tmp));

    (void)extract_json_string(obj_start, obj_end, "selected_app", tmp.selected_app, sizeof(tmp.selected_app));
    (void)extract_json_string(obj_start, obj_end, "selected_name", tmp.selected_name, sizeof(tmp.selected_name));
    (void)extract_json_string(obj_start, obj_end, "title", tmp.title, sizeof(tmp.title));
    (void)extract_json_string(obj_start, obj_end, "artist", tmp.artist, sizeof(tmp.artist));
    (void)extract_json_bool(obj_start, obj_end, "playing", &tmp.playing);

    int vol = 0;
    if (extract_json_int(obj_start, obj_end, "volume", &vol) == 0) {
        if (vol < 0) vol = 0;
        if (vol > 100) vol = 100;
        tmp.volume = (uint8_t)vol;
    }

    /* 解析 apps 数组 */
    const char *apps_v = find_key_val(obj_start, obj_end, "apps");
    if (apps_v != NULL && apps_v < obj_end && *apps_v == '[') {
        const char *p = apps_v + 1;
        while (p < obj_end && *p != ']' && tmp.app_count < MUSIC_MAX_APPS) {
            const char *obj_s = (const char *)memchr(p, '{', (size_t)(obj_end - p));
            const char *arr_e = (const char *)memchr(p, ']', (size_t)(obj_end - p));
            if (obj_s == NULL || (arr_e != NULL && arr_e < obj_s)) {
                break;
            }
            const char *item_e = (const char *)memchr(obj_s, '}', (size_t)(obj_end - obj_s));
            if (item_e == NULL) {
                break;
            }
            music_app_info_t *ai = &tmp.apps[tmp.app_count];
            if (extract_json_string(obj_s, item_e, "package", ai->package, sizeof(ai->package)) == 0
                && ai->package[0] != '\0') {
                (void)extract_json_string(obj_s, item_e, "name", ai->name, sizeof(ai->name));
                (void)extract_json_bool(obj_s, item_e, "playing", &ai->playing);
                tmp.app_count++;
            }
            p = item_e + 1;
        }
    }

    *out = tmp;
    return 0;
}

int music_parse_queue_json(const char *json, music_queue_t *out)
{
    if (json == NULL || out == NULL) {
        return -1;
    }
    size_t len = strlen(json);
    const char *end = json + len;

    bool ok = false;
    if (extract_json_bool(json, end, "ok", &ok) != 0 || !ok) {
        return -1;
    }

    /* 直接写入调用方缓冲区（避免在 MCU 线程栈上分配 ~1.7KB 临时结构体导致栈溢出） */
    memset(out, 0, sizeof(*out));

    char src_buf[16];
    src_buf[0] = '\0';
    if (extract_json_string(json, end, "source", src_buf, sizeof(src_buf)) == 0
        && strcmp(src_buf, "queue") == 0) {
        out->is_real_queue = true;
    }
    (void)extract_json_string(json, end, "selected_name", out->app_name, sizeof(out->app_name));
    (void)extract_json_string(json, end, "title", out->title, sizeof(out->title));
    (void)extract_json_string(json, end, "artist", out->artist, sizeof(out->artist));
    (void)extract_json_bool(json, end, "playing", &out->playing);

    const char *items_v = find_key_val(json, end, "items");
    if (items_v != NULL && items_v < end && *items_v == '[') {
        const char *p = items_v + 1;
        while (p < end && *p != ']' && out->count < MUSIC_MAX_QUEUE) {
            const char *obj_s = (const char *)memchr(p, '{', (size_t)(end - p));
            const char *arr_e = (const char *)memchr(p, ']', (size_t)(end - p));
            if (obj_s == NULL || (arr_e != NULL && arr_e < obj_s)) {
                break;
            }
            const char *obj_e = (const char *)memchr(obj_s, '}', (size_t)(end - obj_s));
            if (obj_e == NULL) {
                break;
            }
            music_queue_item_t *qi = &out->items[out->count];
            qi->id = -1;
            if (extract_json_string(obj_s, obj_e, "title", qi->title, sizeof(qi->title)) == 0
                && qi->title[0] != '\0') {
                (void)extract_json_string(obj_s, obj_e, "artist", qi->artist, sizeof(qi->artist));
                (void)extract_json_i64(obj_s, obj_e, "id", &qi->id);
                out->count++;
            }
            p = obj_e + 1;
        }
    }

    return 0;
}

int music_parse_lyric_json(const char *json, music_lyric_t *out)
{
    if (json == NULL || out == NULL) {
        return -1;
    }
    size_t len = strlen(json);
    const char *end = json + len;

    bool ok = false;
    if (extract_json_bool(json, end, "ok", &ok) != 0 || !ok) {
        return -1;
    }

    memset(out, 0, sizeof(*out));
    (void)extract_json_bool(json, end, "found", &out->found);
    (void)extract_json_bool(json, end, "playing", &out->playing);
    (void)extract_json_string(json, end, "app", out->app_name, sizeof(out->app_name));
    (void)extract_json_string(json, end, "title", out->title, sizeof(out->title));
    (void)extract_json_string(json, end, "artist", out->artist, sizeof(out->artist));
    (void)extract_json_string(json, end, "prev", out->prev, sizeof(out->prev));
    (void)extract_json_string(json, end, "line", out->line, sizeof(out->line));
    (void)extract_json_string(json, end, "next", out->next, sizeof(out->next));
    return 0;
}

int music_build_queue_play_json(const char *app, int64_t queue_id, char *out_buf, size_t out_size)
{
    if (queue_id < 0 || out_buf == NULL || out_size < 48U) {
        return -1;
    }
    size_t pos = 0U;
    out_buf[0] = '\0';
    if (append_raw(out_buf, out_size, &pos, "{\"app\":\"") != 0) return -1;
    if (app != NULL && app[0] != '\0') {
        if (append_escaped_str(out_buf, out_size, &pos, app) != 0) return -1;
    }
    char tail[64];
    int n = snprintf(tail, sizeof(tail), "\",\"action\":\"play_queue_item\",\"queue_id\":%ld}",
                     (long)queue_id);
    if (n <= 0 || (size_t)n >= sizeof(tail)) return -1;
    if (append_raw(out_buf, out_size, &pos, tail) != 0) return -1;
    return (int)pos;
}

int music_build_history_play_json(const char *app, const char *title, int index,
                                  char *out_buf, size_t out_size)
{
    if (title == NULL || title[0] == '\0' || out_buf == NULL || out_size < 64U) {
        return -1;
    }
    if (index < 0) index = 0;
    if (index > 20) index = 20;
    size_t pos = 0U;
    out_buf[0] = '\0';
    if (append_raw(out_buf, out_size, &pos, "{\"app\":\"") != 0) return -1;
    if (app != NULL && app[0] != '\0') {
        if (append_escaped_str(out_buf, out_size, &pos, app) != 0) return -1;
    }
    if (append_raw(out_buf, out_size, &pos, "\",\"action\":\"play_history_title\",\"title\":\"") != 0) return -1;
    if (append_escaped_str(out_buf, out_size, &pos, title) != 0) return -1;
    char tail[32];
    int n = snprintf(tail, sizeof(tail), "\",\"value\":%d}", index);
    if (n <= 0 || (size_t)n >= sizeof(tail)) return -1;
    if (append_raw(out_buf, out_size, &pos, tail) != 0) return -1;
    return (int)pos;
}

int music_build_control_json(const char *app, const char *action, int value,
                             char *out_buf, size_t out_size)
{
    if (action == NULL || action[0] == '\0' || out_buf == NULL || out_size < 32U) {
        return -1;
    }
    if (value < 0) value = 0;
    if (value > 100) value = 100;

    size_t pos = 0U;
    out_buf[0] = '\0';
    if (append_raw(out_buf, out_size, &pos, "{\"app\":\"") != 0) return -1;
    if (app != NULL && app[0] != '\0') {
        if (append_escaped_str(out_buf, out_size, &pos, app) != 0) return -1;
    }
    if (append_raw(out_buf, out_size, &pos, "\",\"action\":\"") != 0) return -1;
    if (append_escaped_str(out_buf, out_size, &pos, action) != 0) return -1;

    char num_tail[32];
    int n = snprintf(num_tail, sizeof(num_tail), "\",\"value\":%d}", value);
    if (n <= 0 || (size_t)n >= sizeof(num_tail)) return -1;
    if (append_raw(out_buf, out_size, &pos, num_tail) != 0) return -1;
    return (int)pos;
}

int music_build_ai_json(const char *text, char *out_buf, size_t out_size)
{
    if (text == NULL || text[0] == '\0' || out_buf == NULL || out_size < 16U) {
        return -1;
    }
    size_t pos = 0U;
    out_buf[0] = '\0';
    if (append_raw(out_buf, out_size, &pos, "{\"text\":\"") != 0) return -1;
    if (append_escaped_str(out_buf, out_size, &pos, text) != 0) return -1;
    if (append_raw(out_buf, out_size, &pos, "\"}") != 0) return -1;
    return (int)pos;
}

void music_fsm_init(music_fsm_t *m)
{
    if (m == NULL) return;
    memset(m, 0, sizeof(*m));
    m->state = MUSIC_STATE_OFFLINE;
}

void music_fsm_on_net(music_fsm_t *m, bool net_up)
{
    if (m == NULL) return;
    m->net_up = net_up;
    if (!net_up) {
        m->state = MUSIC_STATE_OFFLINE;
        snprintf(m->last_error, sizeof(m->last_error), "%s", "BT PAN offline");
    } else if (m->state == MUSIC_STATE_OFFLINE) {
        m->state = MUSIC_STATE_SYNCING;
        m->consecutive_errors = 0U;
        m->last_error[0] = '\0';
    }
}

int music_fsm_begin_sync(music_fsm_t *m)
{
    if (m == NULL || !m->net_up) {
        return -1;
    }
    m->state = MUSIC_STATE_SYNCING;
    return 0;
}

int music_fsm_begin_send(music_fsm_t *m)
{
    if (m == NULL || !m->net_up) {
        return -1;
    }
    if (m->state == MUSIC_STATE_SENDING) {
        return -1; /* 防止重复并发提交 */
    }
    m->state = MUSIC_STATE_SENDING;
    return 0;
}

int music_fsm_on_response(music_fsm_t *m, int http_code, const char *json_body)
{
    if (m == NULL) return -1;

    if (http_code == 200 && json_body != NULL) {
        music_status_t parsed;
        if (music_parse_status_json(json_body, &parsed) == 0) {
            m->status = parsed;
            m->consecutive_errors = 0U;
            m->last_error[0] = '\0';
            m->state = m->net_up ? MUSIC_STATE_READY : MUSIC_STATE_OFFLINE;

            /* 同步 selected_idx */
            m->selected_idx = 0U;
            for (uint8_t i = 0U; i < m->status.app_count; i++) {
                if (strcmp(m->status.apps[i].package, m->status.selected_app) == 0) {
                    m->selected_idx = i;
                    break;
                }
            }
            return 0;
        }
    }

    if (m->consecutive_errors < 255U) {
        m->consecutive_errors++;
    }
    if (json_body != NULL && extract_json_string(json_body, json_body + strlen(json_body),
                                                 "error", m->last_error, sizeof(m->last_error)) == 0
        && m->last_error[0] != '\0') {
        /* 保留服务端错误描述 */
    } else if (http_code <= 0) {
        snprintf(m->last_error, sizeof(m->last_error), "timeout/net err (%d)", http_code);
    } else {
        snprintf(m->last_error, sizeof(m->last_error), "http %d", http_code);
    }

    if (!m->net_up || m->consecutive_errors >= MUSIC_OFFLINE_LIMIT) {
        m->state = MUSIC_STATE_OFFLINE;
    } else {
        m->state = MUSIC_STATE_ERROR;
    }
    return -1;
}

void music_fsm_clear_error(music_fsm_t *m)
{
    if (m == NULL) return;
    if (m->state == MUSIC_STATE_ERROR && m->net_up) {
        m->state = MUSIC_STATE_READY;
        m->last_error[0] = '\0';
    }
}

const char *music_fsm_cycle_app(music_fsm_t *m)
{
    if (m == NULL || m->status.app_count == 0U) {
        return NULL;
    }
    m->selected_idx = (uint8_t)((m->selected_idx + 1U) % m->status.app_count);
    snprintf(m->status.selected_app, sizeof(m->status.selected_app), "%s",
             m->status.apps[m->selected_idx].package);
    snprintf(m->status.selected_name, sizeof(m->status.selected_name), "%s",
             m->status.apps[m->selected_idx].name);
    return m->status.selected_app;
}

const char *music_state_str(music_state_t st)
{
    switch (st) {
        case MUSIC_STATE_OFFLINE: return "OFFLINE";
        case MUSIC_STATE_SYNCING: return "SYNCING";
        case MUSIC_STATE_READY:   return "READY";
        case MUSIC_STATE_SENDING: return "SENDING";
        case MUSIC_STATE_ERROR:   return "ERROR";
        default:                  return "UNKNOWN";
    }
}
