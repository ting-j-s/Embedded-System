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
            String sysPrompt = "你是 PaiTune 音乐控制助手。根据用户的自然语言指令，调用 control_music 工具控制手机听歌软件。"
                    + "可以连续调用多次工具（例如先选软件再切歌并调音量）。"
                    + "当前手机状态 JSON：" + statusBefore.toString();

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
                            .put("next").put("prev").put("vol_up").put("vol_down").put("vol_set"))
                    .put("description", "要执行的音乐控制动作"));
            props.put("value", new JSONObject()
                    .put("type", "integer")
                    .put("description", "当 action 为 vol_set 时的目标音量百分比 0-100"));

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
                        MediaControlHub.executeControl(ctx, app, act, val);
                        executed.put(args);
                    }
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
