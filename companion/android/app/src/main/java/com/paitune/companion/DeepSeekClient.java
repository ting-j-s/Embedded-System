package com.paitune.companion;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;

/**
 * 调用 DeepSeek Chat Completions API (Function Calling)，将自然语言音乐需求解析为结构化播控指令。
 * API Key 仅存放在手机端 SharedPreferences，不写入代码库。
 */
public final class DeepSeekClient {

    private static final String PREFS = "paitune_prefs";
    private static final String KEY_API = "deepseek_api_key";
    private static final String ENDPOINT = "https://api.deepseek.com/chat/completions";

    private DeepSeekClient() {}

    public static void saveApiKey(Context ctx, String key) {
        SharedPreferences sp = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        sp.edit().putString(KEY_API, key == null ? "" : key.trim()).apply();
    }

    public static String getApiKey(Context ctx) {
        SharedPreferences sp = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        return sp.getString(KEY_API, "");
    }

    public static JSONObject processUserText(Context ctx, String userText) {
        JSONObject result = new JSONObject();
        try {
            String apiKey = getApiKey(ctx);
            if (apiKey.isEmpty()) {
                result.put("ok", false);
                result.put("error", "未配置 DeepSeek API Key，请先在手机 PaiTune App 中填入");
                return result;
            }
            if (userText == null || userText.trim().isEmpty()) {
                result.put("ok", false);
                result.put("error", "输入指令为空");
                return result;
            }

            JSONObject statusBefore = MediaControlHub.buildStatusJson(ctx);
            JSONObject queueBefore = MediaControlHub.buildQueueJson(ctx);
            String sysPrompt = "你是 PaiTune 音乐控制助手。根据用户的自然语言指令，调用 control_music 工具控制手机听歌软件。"
                    + "重要规则：\n"
                    + "1. 系统只会执行你本轮返回的 tool_calls，不会进行第二轮对话，因此必须在本轮一次性发出所有需要的工具调用。\n"
                    + "2. play/pause/next/prev 动作本身就支持传入 app 参数，并会自动切换目标软件、停播其他音乐软件并执行动作；"
                    + "当用户说“切换到酷狗并播放”、“用网易云下一首”等组合需求时，请直接调用 control_music(app=\"目标包名\", action=\"play\"/\"next\"/\"prev\")，"
                    + "不要只调用 select_app！仅当用户明确只切换软件不播放时才使用 select_app。\n"
                    + "3. 优先使用当前手机状态 JSON 中 apps 列表里的准确 package 包名作为 app 参数（例如 com.kugou.android、com.netease.cloudmusic），"
                    + "如果语音识别有谐音错别字（如“苦狗/库狗”指酷狗、“网抑云”指网易云），请自动纠正为对应包名。\n"
                    + "4. 当用户按歌名、歌手或“列表第N首”（从 1 开始计数，第1首对应 items[0]，第3首对应 items[2]）点歌时，"
                    + "请在下方当前歌曲列表 JSON 的 items 中查找最匹配的曲目（支持容忍语音谐音错字）："
                    + "若该条目 id >= 0，调用 control_music(action=\"play_queue_item\", queue_id=该id)；"
                    + "若该条目 id < 0（历史列表），调用 control_music(action=\"play_history_title\", title=items中的准确title, value=该条目0基索引)。\n"
                    + "当前手机状态 JSON：" + statusBefore.toString() + "\n"
                    + "当前歌曲列表 JSON：" + queueBefore.toString();

            JSONObject body = new JSONObject();
            body.put("model", "deepseek-chat");
            body.put("temperature", 0);

            JSONArray messages = new JSONArray();
            messages.put(new JSONObject().put("role", "system").put("content", sysPrompt));
            messages.put(new JSONObject().put("role", "user").put("content", userText.trim()));
            body.put("messages", messages);

            JSONObject props = new JSONObject();
            props.put("app", new JSONObject()
                    .put("type", "string")
                    .put("description", "目标听歌软件名称或包名，留空则沿用当前选中软件"));
            props.put("action", new JSONObject()
                    .put("type", "string")
                    .put("enum", new JSONArray()
                            .put("select_app").put("play").put("pause").put("play_pause")
                            .put("next").put("prev").put("vol_up").put("vol_down").put("vol_set")
                            .put("play_queue_item").put("play_history_title"))
                    .put("description", "要执行的音乐控制动作"));
            props.put("value", new JSONObject()
                    .put("type", "integer")
                    .put("description", "vol_set 时的目标音量 0-100，或 play_history_title 时的列表 0 基索引"));
            props.put("queue_id", new JSONObject()
                    .put("type", "integer")
                    .put("description", "play_queue_item 时的队列项 id"));
            props.put("title", new JSONObject()
                    .put("type", "string")
                    .put("description", "play_history_title 时要选播的列表准确歌名"));

            JSONObject fn = new JSONObject();
            fn.put("name", "control_music");
            fn.put("description", "选择听歌软件并执行播放、暂停、切歌或调节音量");
            fn.put("parameters", new JSONObject()
                    .put("type", "object")
                    .put("properties", props)
                    .put("required", new JSONArray().put("action")));

            body.put("tools", new JSONArray().put(new JSONObject().put("type", "function").put("function", fn)));
            body.put("tool_choice", "auto");

            HttpURLConnection conn = (HttpURLConnection) new URL(ENDPOINT).openConnection();
            conn.setRequestMethod("POST");
            conn.setConnectTimeout(8000);
            conn.setReadTimeout(15000);
            conn.setDoOutput(true);
            conn.setRequestProperty("Content-Type", "application/json; charset=utf-8");
            conn.setRequestProperty("Authorization", "Bearer " + apiKey);

            byte[] payload = body.toString().getBytes(StandardCharsets.UTF_8);
            try (OutputStream os = conn.getOutputStream()) {
                os.write(payload);
            }

            int code = conn.getResponseCode();
            InputStream is = (code >= 200 && code < 300) ? conn.getInputStream() : conn.getErrorStream();
            StringBuilder raw = new StringBuilder();
            if (is != null) {
                try (BufferedReader br = new BufferedReader(new InputStreamReader(is, StandardCharsets.UTF_8))) {
                    String line;
                    while ((line = br.readLine()) != null) {
                        raw.append(line);
                    }
                }
            }

            if (code < 200 || code >= 300) {
                MediaControlHub.log("DeepSeek HTTP " + code);
                result.put("ok", false);
                result.put("error", "DeepSeek API 返回 HTTP " + code + ": " + raw);
                return result;
            }

            JSONObject apiJson = new JSONObject(raw.toString());
            JSONObject msg = apiJson.getJSONArray("choices").getJSONObject(0).getJSONObject("message");
            JSONArray executed = new JSONArray();

            String lastSelectedApp = "";
            boolean hasPlaybackAction = false;
            if (msg.has("tool_calls")) {
                JSONArray calls = msg.getJSONArray("tool_calls");
                for (int i = 0; i < calls.length(); i++) {
                    JSONObject call = calls.getJSONObject(i);
                    JSONObject func = call.getJSONObject("function");
                    if ("control_music".equals(func.optString("name"))) {
                        JSONObject args = new JSONObject(func.optString("arguments", "{}"));
                        String app = args.optString("app", "");
                        String act = args.optString("action", "");
                        int val = args.optInt("value", 50);
                        long qid = args.optLong("queue_id", -1L);
                        String title = args.optString("title", "");
                        if (!app.isEmpty()) lastSelectedApp = app;
                        if ("play".equals(act) || "pause".equals(act) || "play_pause".equals(act)
                                || "next".equals(act) || "prev".equals(act) || "previous".equals(act)
                                || "play_queue_item".equals(act) || "play_history_title".equals(act)) {
                            hasPlaybackAction = true;
                        }
                        MediaControlHub.executeControl(ctx, app, act, val, qid, title);
                        executed.put(args);
                    }
                }
            }

            // 兜底：若模型仅返回了 select_app，但用户原话明确带有播放/切歌/暂停意图，自动补执行对应播控动作
            if (!hasPlaybackAction && executed.length() > 0) {
                String t = userText.trim().toLowerCase(java.util.Locale.ROOT);
                String inferred = null;
                if (t.contains("下一首") || t.contains("下一曲") || t.contains("切歌") || t.contains("换一首") || t.contains("next")) {
                    inferred = "next";
                } else if (t.contains("上一首") || t.contains("上一曲") || t.contains("prev")) {
                    inferred = "prev";
                } else if (t.contains("暂停") || t.contains("停止") || t.contains("停播") || t.contains("pause")) {
                    inferred = "pause";
                } else if (t.contains("播放") || t.contains("放歌") || t.contains("放音乐") || t.contains("听歌") || t.contains("play")) {
                    inferred = "play";
                }
                if (inferred != null) {
                    MediaControlHub.executeControl(ctx, lastSelectedApp, inferred, 50);
                    executed.put(new JSONObject().put("app", lastSelectedApp).put("action", inferred).put("inferred", true));
                }
            }

            String reply = msg.optString("content", "");
            if (reply.isEmpty() && executed.length() > 0) {
                reply = "已按指令执行 " + executed.length() + " 项音乐操作";
            }
            MediaControlHub.log("DeepSeek 指令「" + userText + "」-> 执行 " + executed.length() + " 步");

            result.put("ok", true);
            result.put("reply", reply);
            result.put("executed", executed);
            result.put("status", MediaControlHub.buildStatusJson(ctx));
            return result;
        } catch (Exception e) {
            MediaControlHub.log("DeepSeek 异常: " + e.getMessage());
            try {
                result.put("ok", false);
                result.put("error", e.getMessage());
            } catch (Exception ignored) {}
            return result;
        }
    }
}
