#include "minunit.h"
#include "music_ctrl.h"
#include <string.h>

static void test_build_control_and_ai_json(void)
{
    char buf[160];
    int n = music_build_control_json("com.netease.cloudmusic", "next", 150, buf, sizeof(buf));
    MU_CHECK(n > 0);
    MU_CHECK(strcmp(buf, "{\"app\":\"com.netease.cloudmusic\",\"action\":\"next\",\"value\":100}") == 0);

    n = music_build_control_json("", "vol_set", -5, buf, sizeof(buf));
    MU_CHECK(n > 0);
    MU_CHECK(strcmp(buf, "{\"app\":\"\",\"action\":\"vol_set\",\"value\":0}") == 0);

    n = music_build_ai_json("切到\"网易云\"下一首", buf, sizeof(buf));
    MU_CHECK(n > 0);
    MU_CHECK(strcmp(buf, "{\"text\":\"切到\\\"网易云\\\"下一首\"}") == 0);

    /* 缓冲过小与非法参数应拒绝 */
    MU_EQ_INT(-1, music_build_control_json("app", "", 50, buf, sizeof(buf)));
    MU_EQ_INT(-1, music_build_control_json("app", "next", 50, buf, 10));
    MU_EQ_INT(-1, music_build_ai_json("", buf, sizeof(buf)));
}

static void test_parse_status_json_multi_apps(void)
{
    const char *sample =
        "{\"ok\":true,\"volume\":65,\"selected_app\":\"com.kugou.android\","
        "\"selected_name\":\"酷狗音乐\",\"title\":\"晴天\",\"artist\":\"周杰伦\",\"playing\":true,"
        "\"apps\":["
        "{\"package\":\"com.kugou.android\",\"name\":\"酷狗音乐\",\"playing\":true},"
        "{\"package\":\"com.netease.cloudmusic\",\"name\":\"网易云音乐\",\"playing\":false}"
        "]}";
    music_status_t st;
    MU_EQ_INT(0, music_parse_status_json(sample, &st));
    MU_EQ_INT(65, st.volume);
    MU_CHECK(st.playing == true);
    MU_CHECK(strcmp(st.selected_app, "com.kugou.android") == 0);
    MU_CHECK(strcmp(st.title, "晴天") == 0);
    MU_CHECK(strcmp(st.artist, "周杰伦") == 0);
    MU_EQ_INT(2, st.app_count);
    MU_CHECK(strcmp(st.apps[1].package, "com.netease.cloudmusic") == 0);

    /* ok:false 应解析失败 */
    MU_EQ_INT(-1, music_parse_status_json("{\"ok\":false,\"error\":\"no app\"}", &st));

    /* 回归测试：当 apps[] 在顶层 playing 之前出现时，不应被 apps[0].playing:false 遮蔽 */
    const char *apps_first =
        "{\"ok\":true,\"apps\":["
        "{\"package\":\"com.netease.cloudmusic\",\"name\":\"网易云音乐\",\"playing\":false}"
        "],\"selected_app\":\"com.netease.cloudmusic\",\"selected_name\":\"网易云音乐\","
        "\"title\":\"七里香\",\"artist\":\"周杰伦\",\"playing\":true,\"volume\":50}";
    MU_EQ_INT(0, music_parse_status_json(apps_first, &st));
    MU_CHECK(st.playing == true);
    MU_EQ_INT(50, st.volume);
    MU_CHECK(strcmp(st.title, "七里香") == 0);
}

static void test_fsm_transitions_and_offline_recovery(void)
{
    music_fsm_t m;
    music_fsm_init(&m);
    MU_EQ_INT(MUSIC_STATE_OFFLINE, m.state);
    MU_EQ_INT(-1, music_fsm_begin_sync(&m));

    /* 网络上线 -> SYNCING -> 200 OK -> READY */
    music_fsm_on_net(&m, true);
    MU_EQ_INT(MUSIC_STATE_SYNCING, m.state);
    const char *ok_json =
        "{\"ok\":true,\"volume\":40,\"selected_app\":\"com.kugou.android\","
        "\"selected_name\":\"酷狗音乐\",\"title\":\"稻香\",\"artist\":\"周杰伦\",\"playing\":true,"
        "\"apps\":["
        "{\"package\":\"com.kugou.android\",\"name\":\"酷狗音乐\",\"playing\":true},"
        "{\"package\":\"com.netease.cloudmusic\",\"name\":\"网易云音乐\",\"playing\":false}"
        "]}";
    MU_EQ_INT(0, music_fsm_on_response(&m, 200, ok_json));
    MU_EQ_INT(MUSIC_STATE_READY, m.state);
    MU_EQ_INT(0, m.selected_idx);

    /* 切换目标软件循环 */
    const char *next_pkg = music_fsm_cycle_app(&m);
    MU_CHECK(next_pkg != NULL && strcmp(next_pkg, "com.netease.cloudmusic") == 0);
    next_pkg = music_fsm_cycle_app(&m);
    MU_CHECK(next_pkg != NULL && strcmp(next_pkg, "com.kugou.android") == 0);

    /* 防并发重复发送 */
    MU_EQ_INT(0, music_fsm_begin_send(&m));
    MU_EQ_INT(MUSIC_STATE_SENDING, m.state);
    MU_EQ_INT(-1, music_fsm_begin_send(&m));

    /* 连续 3 次失败后降级为 OFFLINE */
    MU_EQ_INT(-1, music_fsm_on_response(&m, -1, NULL));
    MU_EQ_INT(MUSIC_STATE_ERROR, m.state);
    music_fsm_clear_error(&m);
    MU_EQ_INT(MUSIC_STATE_READY, m.state);

    MU_EQ_INT(0, music_fsm_begin_send(&m));
    MU_EQ_INT(-1, music_fsm_on_response(&m, 500, "{\"ok\":false,\"error\":\"fail\"}"));
    MU_EQ_INT(MUSIC_STATE_ERROR, m.state);
    MU_EQ_INT(0, music_fsm_begin_send(&m));
    MU_EQ_INT(-1, music_fsm_on_response(&m, -1, NULL));
    MU_EQ_INT(MUSIC_STATE_OFFLINE, m.state);
}

static void test_parse_ai_nested_status_json(void)
{
    const char *ai_resp =
        "{\"ok\":true,\"reply\":\"已切换并播放\",\"executed\":[{\"app\":\"com.netease.cloudmusic\",\"action\":\"play\"}],"
        "\"status\":{\"ok\":true,\"volume\":62,"
        "\"apps\":[{\"package\":\"com.kugou.android\",\"name\":\"酷狗音乐\",\"playing\":false},"
        "{\"package\":\"com.netease.cloudmusic\",\"name\":\"网易云音乐\",\"playing\":true}],"
        "\"selected_app\":\"com.netease.cloudmusic\",\"selected_name\":\"网易云音乐\","
        "\"title\":\"由此去\",\"artist\":\"黄诗扶\",\"playing\":true}}";

    music_status_t st;
    MU_EQ_INT(0, music_parse_status_json(ai_resp, &st));
    MU_CHECK(strcmp(st.selected_app, "com.netease.cloudmusic") == 0);
    MU_CHECK(strcmp(st.selected_name, "网易云音乐") == 0);
    MU_CHECK(st.playing == true);
    MU_EQ_INT(62, (int)st.volume);
    MU_EQ_INT(2, (int)st.app_count);
}

static void test_parse_queue_json_and_build_play(void)
{
    const char *q_json =
        "{\"ok\":true,\"selected_name\":\"网易云音乐\",\"title\":\"一枕槐安\",\"artist\":\"陈默之\","
        "\"playing\":true,\"source\":\"queue\",\"items\":["
        "{\"id\":101,\"title\":\"一枕槐安\",\"artist\":\"陈默之\"},"
        "{\"id\":205,\"title\":\"晴天\",\"artist\":\"周杰伦\"}"
        "]}";

    music_queue_t q;
    MU_EQ_INT(0, music_parse_queue_json(q_json, &q));
    MU_CHECK(q.is_real_queue == true);
    MU_CHECK(q.playing == true);
    MU_CHECK(strcmp(q.app_name, "网易云音乐") == 0);
    MU_EQ_INT(2, (int)q.count);
    MU_CHECK(q.items[0].id == 101);
    MU_CHECK(strcmp(q.items[1].title, "晴天") == 0);
    MU_CHECK(q.items[1].id == 205);

    char req[160];
    MU_CHECK(music_build_queue_play_json("com.netease.cloudmusic", 205, req, sizeof(req)) > 0);
    MU_CHECK(strcmp(req, "{\"app\":\"com.netease.cloudmusic\",\"action\":\"play_queue_item\",\"queue_id\":205}") == 0);
    MU_EQ_INT(-1, music_build_queue_play_json("app", -1, req, sizeof(req)));

    MU_CHECK(music_build_history_play_json("com.kugou.android", "扶桑树", 2, req, sizeof(req)) > 0);
    MU_CHECK(strcmp(req, "{\"app\":\"com.kugou.android\",\"action\":\"play_history_title\",\"title\":\"扶桑树\",\"value\":2}") == 0);
    MU_EQ_INT(-1, music_build_history_play_json("com.kugou.android", "", 1, req, sizeof(req)));
}

static void test_parse_lyric_json(void)
{
    const char *lyr_json =
        "{\"ok\":true,\"found\":true,\"source\":\"netease\",\"app\":\"网易云音乐\","
        "\"title\":\"一枕槐安\",\"artist\":\"陈默之\",\"playing\":true,"
        "\"prev\":\"风吹过长安\",\"line\":\"一枕槐安梦未残\",\"next\":\"醒来又是秋\"}";
    music_lyric_t l;
    MU_EQ_INT(0, music_parse_lyric_json(lyr_json, &l));
    MU_CHECK(l.found == true);
    MU_CHECK(l.playing == true);
    MU_CHECK(strcmp(l.title, "一枕槐安") == 0);
    MU_CHECK(strcmp(l.prev, "风吹过长安") == 0);
    MU_CHECK(strcmp(l.line, "一枕槐安梦未残") == 0);
    MU_CHECK(strcmp(l.next, "醒来又是秋") == 0);
    MU_EQ_INT(-1, music_parse_lyric_json("{\"ok\":false}", &l));
}

int main(void)
{
    MU_RUN(test_build_control_and_ai_json);
    MU_RUN(test_parse_status_json_multi_apps);
    MU_RUN(test_fsm_transitions_and_offline_recovery);
    MU_RUN(test_parse_ai_nested_status_json);
    MU_RUN(test_parse_queue_json_and_build_play);
    MU_RUN(test_parse_lyric_json);
    return MU_SUMMARY();
}
