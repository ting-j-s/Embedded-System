package com.paitune.companion;

import android.content.ComponentName;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.media.AudioManager;
import android.media.MediaMetadata;
import android.media.session.MediaController;
import android.media.session.MediaSessionManager;
import android.media.session.PlaybackState;
import android.os.SystemClock;
import android.provider.Settings;
import android.view.KeyEvent;

import org.json.JSONArray;
import org.json.JSONObject;

import java.text.SimpleDateFormat;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Date;
import java.util.Deque;
import java.util.List;
import java.util.Locale;

/**
 * 统一封装手机端多听歌软件 MediaSession 枚举、目标切换、播控与音量调节。
 * 手动操控链与 DeepSeek AI 操控链共享本执行器。
 */
public final class MediaControlHub {

    private static volatile String sSelectedPackage = "";
    private static final Deque<String> sLogs = new ArrayDeque<>();
    private static final int MAX_LOGS = 40;

    private MediaControlHub() {}

    public static synchronized void log(String msg) {
        String ts = new SimpleDateFormat("HH:mm:ss", Locale.US).format(new Date());
        sLogs.addFirst("[" + ts + "] " + msg);
        while (sLogs.size() > MAX_LOGS) {
            sLogs.removeLast();
        }
    }

    public static synchronized String getLogsText() {
        StringBuilder sb = new StringBuilder();
        for (String line : sLogs) {
            sb.append(line).append('\n');
        }
        return sb.toString();
    }

    public static boolean hasNotificationAccess(Context ctx) {
        String enabled = Settings.Secure.getString(ctx.getContentResolver(), "enabled_notification_listeners");
        return enabled != null && enabled.contains(ctx.getPackageName());
    }

    public static String getSelectedPackage() {
        return sSelectedPackage;
    }

    public static void setSelectedPackage(String pkg) {
        sSelectedPackage = (pkg == null) ? "" : pkg.trim();
    }

    public static List<MediaController> getActiveControllers(Context ctx) {
        List<MediaController> result = new ArrayList<>();
        if (!hasNotificationAccess(ctx)) {
            return result;
        }
        try {
            MediaSessionManager msm = (MediaSessionManager) ctx.getSystemService(Context.MEDIA_SESSION_SERVICE);
            if (msm == null) return result;
            ComponentName cn = new ComponentName(ctx, PaiTuneNotificationListener.class);
            List<MediaController> list = msm.getActiveSessions(cn);
            if (list != null) {
                result.addAll(list);
            }
        } catch (SecurityException e) {
            log("无通知使用权: " + e.getMessage());
        } catch (Exception e) {
            log("获取媒体会话异常: " + e.getMessage());
        }
        return result;
    }

    public static String getAppLabel(Context ctx, String pkg) {
        if (pkg == null || pkg.isEmpty()) return "";
        try {
            PackageManager pm = ctx.getPackageManager();
            ApplicationInfo ai = pm.getApplicationInfo(pkg, 0);
            CharSequence label = pm.getApplicationLabel(ai);
            return label != null ? label.toString() : pkg;
        } catch (Exception e) {
            return pkg;
        }
    }

    private static boolean isPlaying(MediaController mc) {
        PlaybackState st = mc.getPlaybackState();
        return st != null && st.getState() == PlaybackState.STATE_PLAYING;
    }

    private static String safeMeta(MediaMetadata md, String key) {
        if (md == null) return "";
        CharSequence cs = md.getText(key);
        return cs != null ? cs.toString() : "";
    }

    public static int getVolumePercent(Context ctx) {
        AudioManager am = (AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);
        if (am == null) return 0;
        int cur = am.getStreamVolume(AudioManager.STREAM_MUSIC);
        int max = am.getStreamMaxVolume(AudioManager.STREAM_MUSIC);
        if (max <= 0) return 0;
        return (cur * 100 + max / 2) / max;
    }

    private static MediaController resolveController(Context ctx, List<MediaController> list, String appQuery) {
        if (list.isEmpty()) return null;

        String q = (appQuery != null && !appQuery.trim().isEmpty()) ? appQuery.trim() : sSelectedPackage;
        if (q != null && !q.isEmpty()) {
            String ql = q.toLowerCase(Locale.ROOT);
            for (MediaController mc : list) {
                String pkg = mc.getPackageName();
                String label = getAppLabel(ctx, pkg);
                if (pkg.equalsIgnoreCase(q) || label.equalsIgnoreCase(q)
                        || pkg.toLowerCase(Locale.ROOT).contains(ql)
                        || label.toLowerCase(Locale.ROOT).contains(ql)) {
                    sSelectedPackage = pkg;
                    return mc;
                }
            }
        }

        for (MediaController mc : list) {
            if (isPlaying(mc)) {
                sSelectedPackage = mc.getPackageName();
                return mc;
            }
        }
        MediaController first = list.get(0);
        sSelectedPackage = first.getPackageName();
        return first;
    }

    public static JSONObject buildStatusJson(Context ctx) {
        JSONObject root = new JSONObject();
        try {
            boolean hasPerm = hasNotificationAccess(ctx);
            List<MediaController> list = getActiveControllers(ctx);
            MediaController active = resolveController(ctx, list, null);

            JSONArray appsArr = new JSONArray();
            for (MediaController mc : list) {
                MediaMetadata md = mc.getMetadata();
                JSONObject item = new JSONObject();
                item.put("package", mc.getPackageName());
                item.put("name", getAppLabel(ctx, mc.getPackageName()));
                item.put("title", safeMeta(md, MediaMetadata.METADATA_KEY_TITLE));
                item.put("artist", safeMeta(md, MediaMetadata.METADATA_KEY_ARTIST));
                item.put("playing", isPlaying(mc));
                appsArr.put(item);
            }

            root.put("ok", true);
            root.put("notification_access", hasPerm);
            root.put("volume", getVolumePercent(ctx));
            root.put("apps", appsArr);

            if (active != null) {
                MediaMetadata md = active.getMetadata();
                root.put("selected_app", active.getPackageName());
                root.put("selected_name", getAppLabel(ctx, active.getPackageName()));
                root.put("title", safeMeta(md, MediaMetadata.METADATA_KEY_TITLE));
                root.put("artist", safeMeta(md, MediaMetadata.METADATA_KEY_ARTIST));
                root.put("playing", isPlaying(active));
            } else {
                root.put("selected_app", "");
                root.put("selected_name", "");
                root.put("title", "");
                root.put("artist", "");
                root.put("playing", false);
            }
        } catch (Exception e) {
            try {
                root.put("ok", false);
                root.put("error", e.getMessage());
            } catch (Exception ignored) {}
        }
        return root;
    }

    private static void dispatchGlobalMediaKey(Context ctx, int keyCode) {
        AudioManager am = (AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);
        if (am == null) return;
        long now = SystemClock.uptimeMillis();
        am.dispatchMediaKeyEvent(new KeyEvent(now, now, KeyEvent.ACTION_DOWN, keyCode, 0));
        am.dispatchMediaKeyEvent(new KeyEvent(now, now, KeyEvent.ACTION_UP, keyCode, 0));
    }

    public static JSONObject executeControl(Context ctx, String appQuery, String action, int value) {
        JSONObject resp = new JSONObject();
        try {
            if (action == null || action.trim().isEmpty()) {
                resp.put("ok", false);
                resp.put("error", "missing action");
                return resp;
            }
            String act = action.trim().toLowerCase(Locale.ROOT);
            AudioManager am = (AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);

            if ("vol_up".equals(act)) {
                if (am != null) am.adjustStreamVolume(AudioManager.STREAM_MUSIC, AudioManager.ADJUST_RAISE, AudioManager.FLAG_SHOW_UI);
                log("音量+ -> " + getVolumePercent(ctx) + "%");
                JSONObject st = buildStatusJson(ctx);
                st.put("executed", act);
                return st;
            }
            if ("vol_down".equals(act)) {
                if (am != null) am.adjustStreamVolume(AudioManager.STREAM_MUSIC, AudioManager.ADJUST_LOWER, AudioManager.FLAG_SHOW_UI);
                log("音量- -> " + getVolumePercent(ctx) + "%");
                JSONObject st = buildStatusJson(ctx);
                st.put("executed", act);
                return st;
            }
            if ("vol_set".equals(act)) {
                int clamped = Math.max(0, Math.min(100, value));
                if (am != null) {
                    int max = am.getStreamMaxVolume(AudioManager.STREAM_MUSIC);
                    int idx = (clamped * max + 50) / 100;
                    am.setStreamVolume(AudioManager.STREAM_MUSIC, idx, AudioManager.FLAG_SHOW_UI);
                }
                log("音量设至 " + clamped + "% (实际 " + getVolumePercent(ctx) + "%)");
                JSONObject st = buildStatusJson(ctx);
                st.put("executed", act);
                return st;
            }

            List<MediaController> list = getActiveControllers(ctx);
            MediaController target = resolveController(ctx, list, appQuery);

            if ("select_app".equals(act)) {
                if (target == null) {
                    resp.put("ok", false);
                    resp.put("error", "未找到匹配的活跃听歌软件，请先在手机打开听歌软件并授予通知使用权");
                    return resp;
                }
                log("切换目标软件: " + getAppLabel(ctx, target.getPackageName()));
                JSONObject st = buildStatusJson(ctx);
                st.put("executed", act);
                return st;
            }

            if (target != null) {
                MediaController.TransportControls tc = target.getTransportControls();
                String appName = getAppLabel(ctx, target.getPackageName());
                switch (act) {
                    case "play":
                        tc.play();
                        break;
                    case "pause":
                        tc.pause();
                        break;
                    case "play_pause":
                        if (isPlaying(target)) tc.pause(); else tc.play();
                        break;
                    case "next":
                        tc.skipToNext();
                        break;
                    case "prev":
                    case "previous":
                        tc.skipToPrevious();
                        break;
                    default:
                        resp.put("ok", false);
                        resp.put("error", "unsupported action: " + act);
                        return resp;
                }
                log("[" + appName + "] 执行: " + act);
            } else {
                // Fallback to global Android media key
                switch (act) {
                    case "play":
                        dispatchGlobalMediaKey(ctx, KeyEvent.KEYCODE_MEDIA_PLAY);
                        break;
                    case "pause":
                        dispatchGlobalMediaKey(ctx, KeyEvent.KEYCODE_MEDIA_PAUSE);
                        break;
                    case "play_pause":
                        dispatchGlobalMediaKey(ctx, KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE);
                        break;
                    case "next":
                        dispatchGlobalMediaKey(ctx, KeyEvent.KEYCODE_MEDIA_NEXT);
                        break;
                    case "prev":
                    case "previous":
                        dispatchGlobalMediaKey(ctx, KeyEvent.KEYCODE_MEDIA_PREVIOUS);
                        break;
                    default:
                        resp.put("ok", false);
                        resp.put("error", "unsupported action: " + act);
                        return resp;
                }
                log("[系统媒体键兜底] 执行: " + act);
            }

            JSONObject st = buildStatusJson(ctx);
            st.put("executed", act);
            return st;
        } catch (Exception e) {
            try {
                resp.put("ok", false);
                resp.put("error", e.getMessage());
            } catch (Exception ignored) {}
            return resp;
        }
    }
}
