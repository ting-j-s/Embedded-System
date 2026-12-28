package com.paitune.companion;

import android.app.NotificationManager;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.media.MediaDescription;
import android.media.MediaMetadata;
import android.media.session.MediaController;
import android.media.session.MediaSession;
import android.media.session.MediaSessionManager;
import android.media.session.PlaybackState;
import android.os.Build;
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
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * 统一封装手机端多听歌软件 MediaSession 枚举、目标切换、播控与音量调节。
 * 手动操控链与 DeepSeek AI 操控链共享本执行器。
 */
public final class MediaControlHub {

    private static volatile String sSelectedPackage = "";
    private static final Deque<String> sLogs = new ArrayDeque<>();
    private static final int MAX_LOGS = 40;
    private static final int MAX_QUEUE_ITEMS = 12;
    private static final java.util.concurrent.ExecutorService sSeekExec =
            java.util.concurrent.Executors.newSingleThreadExecutor();
    private static final java.util.concurrent.atomic.AtomicInteger sSeekGen =
            new java.util.concurrent.atomic.AtomicInteger(0);
    private static volatile boolean sSeeking = false;

    private static final class TrackEntry {
        final String title;
        final String artist;
        TrackEntry(String t, String a) { this.title = t; this.artist = a; }
    }

    private static final Map<String, Deque<TrackEntry>> sHistory = new LinkedHashMap<>();

    private static synchronized void recordTrack(String pkg, String title, String artist) {
        if (sSeeking) return;
        if (pkg == null || pkg.isEmpty() || title == null || title.trim().isEmpty()) return;
        String t = title.trim();
        String a = artist != null ? artist.trim() : "";
        Deque<TrackEntry> q = sHistory.get(pkg);
        if (q == null) {
            q = new ArrayDeque<>();
            sHistory.put(pkg, q);
        }
        TrackEntry head = q.peekFirst();
        if (head != null && head.title.equals(t) && head.artist.equals(a)) return;
        java.util.Iterator<TrackEntry> it = q.iterator();
        while (it.hasNext()) {
            TrackEntry e = it.next();
            if (e.title.equals(t) && e.artist.equals(a)) {
                it.remove();
                break;
            }
        }
        q.addFirst(new TrackEntry(t, a));
        while (q.size() > MAX_QUEUE_ITEMS) {
            q.removeLast();
        }
    }

    private static synchronized List<TrackEntry> snapshotHistory(String pkg) {
        List<TrackEntry> out = new ArrayList<>();
        if (pkg == null || pkg.isEmpty()) return out;
        Deque<TrackEntry> q = sHistory.get(pkg);
        if (q != null) out.addAll(q);
        return out;
    }

    private static String clipStr(String s, int maxChars) {
        if (s == null) return "";
        String trimmed = s.trim();
        if (trimmed.length() <= maxChars) return trimmed;
        return trimmed.substring(0, maxChars);
    }

    private static final String[][] KNOWN_MUSIC_APPS = new String[][] {
            {"com.netease.cloudmusic", "网易云音乐"},
            {"com.kugou.android", "酷狗音乐"},
            {"com.tencent.qqmusic", "QQ音乐"},
            {"com.luna.music", "汽水音乐"},
            {"cn.kuwo.player", "酷我音乐"},
            {"cmccwm.mobilemusic", "咪咕音乐"},
            {"com.spotify.music", "Spotify"},
            {"com.apple.android.music", "Apple Music"},
            {"com.miui.player", "小米音乐"},
            {"com.heytap.music", "OPPO音乐"},
            {"com.android.bbkmusic", "vivo音乐"},
            {"com.huawei.music", "华为音乐"},
    };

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
        if (PaiTuneNotificationListener.isConnected()) {
            return true;
        }
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O_MR1) {
                NotificationManager nm = (NotificationManager) ctx.getSystemService(Context.NOTIFICATION_SERVICE);
                ComponentName cn = new ComponentName(ctx, PaiTuneNotificationListener.class);
                if (nm != null && nm.isNotificationListenerAccessGranted(cn)) {
                    return true;
                }
            }
        } catch (Exception ignored) {}
        String enabled = Settings.Secure.getString(ctx.getContentResolver(), "enabled_notification_listeners");
        return enabled != null && enabled.contains(ctx.getPackageName());
    }

    public static Map<String, String> getInstalledMusicApps(Context ctx) {
        Map<String, String> found = new LinkedHashMap<>();
        PackageManager pm = ctx.getPackageManager();
        for (String[] pair : KNOWN_MUSIC_APPS) {
            try {
                ApplicationInfo ai = pm.getApplicationInfo(pair[0], 0);
                CharSequence lbl = pm.getApplicationLabel(ai);
                found.put(pair[0], lbl != null ? lbl.toString() : pair[1]);
            } catch (Exception ignored) {}
        }
        return found;
    }

    public static boolean launchApp(Context ctx, String pkg) {
        try {
            Intent launch = ctx.getPackageManager().getLaunchIntentForPackage(pkg);
            if (launch != null) {
                launch.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                ctx.startActivity(launch);
                return true;
            }
        } catch (Exception e) {
            log("拉起软件失败(" + pkg + "): " + e.getMessage());
        }
        return false;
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

    /**
     * 仅按明确指定的 appQuery 或 sSelectedPackage 精确匹配活跃 MediaController。
     * 绝不在用户已明确指定目标软件时静默回退到其他正在播放的软件（避免选网易云却控酷狗）。
     */
    private static MediaController resolveController(Context ctx, List<MediaController> list, String appQuery, boolean allowAutoPick) {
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
            // 用户明确指定了目标软件，但该软件当前没有活跃 MediaSession：不回退到别的软件！
            return null;
        }

        if (!allowAutoPick) return null;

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

    /**
     * Android 8+ 限制隐式广播：通过 PackageManager 解析目标听歌软件显式 MediaButtonReceiver ComponentName，
     * 精准投递 ACTION_MEDIA_BUTTON（解决酷狗等软件未激活 MediaSession 时忽略 setPackage 广播的问题）。
     */
    private static void sendTargetedMediaKey(Context ctx, String pkg, int keyCode) {
        long now = SystemClock.uptimeMillis();
        ComponentName receiver = null;
        try {
            Intent query = new Intent(Intent.ACTION_MEDIA_BUTTON);
            query.setPackage(pkg);
            List<ResolveInfo> ris = ctx.getPackageManager().queryBroadcastReceivers(query, 0);
            if (ris != null && !ris.isEmpty() && ris.get(0).activityInfo != null) {
                receiver = new ComponentName(ris.get(0).activityInfo.packageName, ris.get(0).activityInfo.name);
            }
        } catch (Exception ignored) {}

        Intent down = new Intent(Intent.ACTION_MEDIA_BUTTON);
        Intent up = new Intent(Intent.ACTION_MEDIA_BUTTON);
        if (receiver != null) {
            down.setComponent(receiver);
            up.setComponent(receiver);
        } else {
            down.setPackage(pkg);
            up.setPackage(pkg);
        }
        down.putExtra(Intent.EXTRA_KEY_EVENT, new KeyEvent(now, now, KeyEvent.ACTION_DOWN, keyCode, 0));
        up.putExtra(Intent.EXTRA_KEY_EVENT, new KeyEvent(now, now, KeyEvent.ACTION_UP, keyCode, 0));
        ctx.sendBroadcast(down);
        ctx.sendBroadcast(up);
    }

    /**
     * 强制停止其他正在播放的音乐进程（三通道保险）：
     * 1) 对除 keepPkg 外的所有活跃 MediaController 发送 TransportControls.pause() + 定向 KEYCODE_MEDIA_PAUSE；
     * 2) 对除 keepPkg 外的所有已安装常见听歌软件补发定向 KEYCODE_MEDIA_PAUSE（即使系统未上报其 MediaSession）；
     * 3) 短暂抢占 AUDIOFOCUS_GAIN 触发系统 AUDIOFOCUS_LOSS 再释放。
     */
    private static void forceStopOtherPlayers(Context ctx, List<MediaController> list, String keepPkg) {
        int sessionPaused = 0;
        java.util.Set<String> alreadySignaled = new java.util.HashSet<>();
        for (MediaController mc : list) {
            String otherPkg = mc.getPackageName();
            if (otherPkg.equals(keepPkg)) continue;
            alreadySignaled.add(otherPkg);
            try {
                mc.getTransportControls().pause();
            } catch (Exception ignored) {}
            try {
                sendTargetedMediaKey(ctx, otherPkg, KeyEvent.KEYCODE_MEDIA_PAUSE);
            } catch (Exception ignored) {}
            sessionPaused++;
            log("强制停播活跃会话: [" + getAppLabel(ctx, otherPkg) + "]");
        }

        // 对其余已安装听歌软件也补发定向 PAUSE，防止系统未返回其会话导致漏停
        for (Map.Entry<String, String> e : getInstalledMusicApps(ctx).entrySet()) {
            String otherPkg = e.getKey();
            if (otherPkg.equals(keepPkg) || alreadySignaled.contains(otherPkg)) continue;
            try {
                sendTargetedMediaKey(ctx, otherPkg, KeyEvent.KEYCODE_MEDIA_PAUSE);
            } catch (Exception ignored) {}
        }
        if (sessionPaused == 0) {
            log("活跃会话数=" + list.size() + "，已向其他已安装听歌软件广播定向 PAUSE");
        }

        // 系统级 AudioFocus 抢占：强制让所有非目标播放器收到 AUDIOFOCUS_LOSS 并立即停播
        AudioManager am = (AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);
        if (am != null) {
            try {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                    AudioAttributes attrs = new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                            .build();
                    AudioFocusRequest req = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                            .setAudioAttributes(attrs)
                            .setOnAudioFocusChangeListener(focusChange -> {})
                            .build();
                    am.requestAudioFocus(req);
                    Thread.sleep(220);
                    am.abandonAudioFocusRequest(req);
                } else {
                    AudioManager.OnAudioFocusChangeListener l = focusChange -> {};
                    am.requestAudioFocus(l, AudioManager.STREAM_MUSIC, AudioManager.AUDIOFOCUS_GAIN);
                    Thread.sleep(220);
                    am.abandonAudioFocus(l);
                }
            } catch (Exception ignored) {}
        }
    }

    public static JSONObject buildStatusJson(Context ctx) {
        JSONObject root = new JSONObject();
        try {
            boolean hasPerm = hasNotificationAccess(ctx);
            List<MediaController> list = getActiveControllers(ctx);
            MediaController active = resolveController(ctx, list, null, true);

            JSONArray appsArr = new JSONArray();
            Map<String, JSONObject> merged = new LinkedHashMap<>();
            for (MediaController mc : list) {
                MediaMetadata md = mc.getMetadata();
                String t = safeMeta(md, MediaMetadata.METADATA_KEY_TITLE);
                String a = safeMeta(md, MediaMetadata.METADATA_KEY_ARTIST);
                recordTrack(mc.getPackageName(), t, a);
                JSONObject item = new JSONObject();
                item.put("package", mc.getPackageName());
                item.put("name", getAppLabel(ctx, mc.getPackageName()));
                item.put("title", t);
                item.put("artist", a);
                item.put("playing", isPlaying(mc));
                item.put("session_active", true);
                merged.put(mc.getPackageName(), item);
            }
            for (Map.Entry<String, String> entry : getInstalledMusicApps(ctx).entrySet()) {
                if (!merged.containsKey(entry.getKey())) {
                    JSONObject item = new JSONObject();
                    item.put("package", entry.getKey());
                    item.put("name", entry.getValue());
                    item.put("title", "");
                    item.put("artist", "");
                    item.put("playing", false);
                    item.put("session_active", false);
                    merged.put(entry.getKey(), item);
                }
            }
            for (JSONObject item : merged.values()) {
                appsArr.put(item);
            }

            if ((sSelectedPackage == null || sSelectedPackage.isEmpty()) && active == null && !merged.isEmpty()) {
                sSelectedPackage = merged.keySet().iterator().next();
            }

            root.put("ok", true);
            root.put("notification_access", hasPerm);
            root.put("listener_connected", PaiTuneNotificationListener.isConnected());
            root.put("volume", getVolumePercent(ctx));
            root.put("apps", appsArr);

            AudioManager am = (AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);
            boolean sysMusicActive = (am != null && am.isMusicActive());

            if (active != null) {
                MediaMetadata md = active.getMetadata();
                root.put("selected_app", active.getPackageName());
                root.put("selected_name", getAppLabel(ctx, active.getPackageName()));
                root.put("title", safeMeta(md, MediaMetadata.METADATA_KEY_TITLE));
                root.put("artist", safeMeta(md, MediaMetadata.METADATA_KEY_ARTIST));
                root.put("playing", isPlaying(active));
            } else if (sSelectedPackage != null && !sSelectedPackage.isEmpty() && merged.containsKey(sSelectedPackage)) {
                root.put("selected_app", sSelectedPackage);
                root.put("selected_name", merged.get(sSelectedPackage).optString("name", sSelectedPackage));
                root.put("title", "");
                root.put("artist", "");
                root.put("playing", sysMusicActive);
            } else {
                root.put("selected_app", "");
                root.put("selected_name", "");
                root.put("title", "");
                root.put("artist", "");
                root.put("playing", sysMusicActive);
            }
        } catch (Exception e) {
            try {
                root.put("ok", false);
                root.put("error", e.getMessage());
            } catch (Exception ignored) {}
        }
        return root;
    }

    private static boolean titleMatches(String cur, String target) {
        if (cur == null || target == null) return false;
        String c = cur.trim();
        String t = target.trim();
        if (c.isEmpty() || t.isEmpty()) return false;
        return c.equalsIgnoreCase(t) || c.startsWith(t) || t.startsWith(c);
    }

    private static String waitForTitleChange(MediaController target, String prevTitle, int timeoutMs) {
        int waited = 0;
        String cur = prevTitle;
        while (waited < timeoutMs) {
            try {
                Thread.sleep(75);
            } catch (InterruptedException ignored) {
                Thread.currentThread().interrupt();
                break;
            }
            waited += 75;
            cur = safeMeta(target.getMetadata(), MediaMetadata.METADATA_KEY_TITLE);
            if (cur != null && !cur.isEmpty() && !cur.equals(prevTitle)) {
                return cur;
            }
        }
        return cur != null ? cur : "";
    }

    private static void sleepQuiet(int ms) {
        try {
            Thread.sleep(ms);
        } catch (InterruptedException ignored) {
            Thread.currentThread().interrupt();
        }
    }

    private static void launchAsyncSeek(Context ctx, MediaController target, String targetTitle) {
        final Context appCtx = ctx.getApplicationContext();
        final int gen = sSeekGen.incrementAndGet();
        final String appLabel = getAppLabel(appCtx, target.getPackageName());
        final String pkg = target.getPackageName();
        log("[" + appLabel + "] 开始后台找歌: " + targetTitle);
        sSeekExec.execute(() -> {
            sSeeking = true;
            try {
                seekHistoryTitle(appCtx, target, pkg, targetTitle, gen);
            } finally {
                if (sSeekGen.get() == gen) {
                    sSeeking = false;
                }
            }
        });
    }

    private static boolean seekHistoryTitle(Context ctx, MediaController target, String pkg, String targetTitle, int gen) {
        MediaController.TransportControls tc = target.getTransportControls();
        String appLabel = getAppLabel(ctx, pkg);
        String cur = safeMeta(target.getMetadata(), MediaMetadata.METADATA_KEY_TITLE);
        if (titleMatches(cur, targetTitle)) {
            if (!isPlaying(target)) tc.play();
            return true;
        }

        // 1) 向回查找：按“实际切歌成功次数”计满 11 首（最多尝试 18 次）；
        //    异步执行不阻塞板端 HTTP（彻底杜绝 6s 超时误报“手机未连接”），单步放宽至 1500ms 适配酷狗缓冲
        final int targetBackMoves = 11;
        final int maxBackAttempts = 18;
        int movedBack = 0;
        int staleBack = 0;
        for (int attempt = 0; attempt < maxBackAttempts && movedBack < targetBackMoves; attempt++) {
            if (sSeekGen.get() != gen) {
                log("[" + appLabel + "] 找歌已被新指令取消");
                return false;
            }
            String prev = cur;
            tc.skipToPrevious();
            cur = waitForTitleChange(target, prev, 1500);
            if (titleMatches(cur, targetTitle)) {
                if (!isPlaying(target)) tc.play();
                sSeeking = false;
                recordTrack(pkg, cur, safeMeta(target.getMetadata(), MediaMetadata.METADATA_KEY_ARTIST));
                log("[" + appLabel + "] 后台回跳 " + (movedBack + 1) + " 首命中: " + cur);
                return true;
            }
            if (cur != null && !cur.isEmpty() && !cur.equals(prev)) {
                movedBack++;
                staleBack = 0;
                sleepQuiet(200);
            } else {
                staleBack++;
                if (staleBack >= 3) {
                    log("[" + appLabel + "] 回退 " + movedBack + " 首后连续无变化，转为向前查找");
                    break;
                }
                sleepQuiet(300);
            }
        }

        // 2) 向前查找：越过起点再向前探 11 首（movedBack + 11 次实际切歌）
        final int targetFwdMoves = movedBack + 11;
        final int maxFwdAttempts = targetFwdMoves + 8;
        int movedFwd = 0;
        int staleFwd = 0;
        for (int attempt = 0; attempt < maxFwdAttempts && movedFwd < targetFwdMoves; attempt++) {
            if (sSeekGen.get() != gen) {
                log("[" + appLabel + "] 找歌已被新指令取消");
                return false;
            }
            String prev = cur;
            tc.skipToNext();
            cur = waitForTitleChange(target, prev, 1500);
            if (titleMatches(cur, targetTitle)) {
                if (!isPlaying(target)) tc.play();
                sSeeking = false;
                recordTrack(pkg, cur, safeMeta(target.getMetadata(), MediaMetadata.METADATA_KEY_ARTIST));
                log("[" + appLabel + "] 后台前跳 " + (movedFwd + 1) + " 首命中: " + cur);
                return true;
            }
            if (cur != null && !cur.isEmpty() && !cur.equals(prev)) {
                movedFwd++;
                staleFwd = 0;
                sleepQuiet(200);
            } else {
                staleFwd++;
                if (staleFwd >= 3) {
                    log("[" + appLabel + "] 前跳 " + movedFwd + " 首后连续无变化，停止查找");
                    break;
                }
                sleepQuiet(300);
            }
        }
        log("[" + appLabel + "] 未在前后切歌范围内定位到: " + targetTitle + " (回" + movedBack + "/前" + movedFwd + ")");
        return false;
    }

    private static void dispatchGlobalMediaKey(Context ctx, int keyCode) {
        AudioManager am = (AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);
        if (am == null) return;
        long now = SystemClock.uptimeMillis();
        am.dispatchMediaKeyEvent(new KeyEvent(now, now, KeyEvent.ACTION_DOWN, keyCode, 0));
        am.dispatchMediaKeyEvent(new KeyEvent(now, now, KeyEvent.ACTION_UP, keyCode, 0));
    }

    public static JSONObject buildQueueJson(Context ctx) {
        JSONObject root = new JSONObject();
        try {
            List<MediaController> list = getActiveControllers(ctx);
            MediaController active = resolveController(ctx, list, null, true);

            String pkg = "";
            String appName = "";
            String nowTitle = "";
            String nowArtist = "";
            boolean playing = false;
            String source = "history";
            JSONArray items = new JSONArray();

            if (active != null) {
                pkg = active.getPackageName();
                appName = getAppLabel(ctx, pkg);
                MediaMetadata md = active.getMetadata();
                nowTitle = clipStr(safeMeta(md, MediaMetadata.METADATA_KEY_TITLE), 48);
                nowArtist = clipStr(safeMeta(md, MediaMetadata.METADATA_KEY_ARTIST), 32);
                playing = isPlaying(active);
                recordTrack(pkg, nowTitle, nowArtist);

                List<MediaSession.QueueItem> q = null;
                try {
                    q = active.getQueue();
                } catch (Exception ignored) {}

                if (q != null && !q.isEmpty()) {
                    source = "queue";
                    int count = Math.min(q.size(), MAX_QUEUE_ITEMS);
                    for (int i = 0; i < count; i++) {
                        MediaSession.QueueItem qi = q.get(i);
                        MediaDescription desc = qi != null ? qi.getDescription() : null;
                        String qt = (desc != null && desc.getTitle() != null) ? clipStr(desc.getTitle().toString(), 48) : "";
                        String qa = (desc != null && desc.getSubtitle() != null) ? clipStr(desc.getSubtitle().toString(), 32) : "";
                        if (qt.isEmpty()) continue;
                        JSONObject row = new JSONObject();
                        row.put("id", qi.getQueueId());
                        row.put("title", qt);
                        row.put("artist", qa);
                        items.put(row);
                    }
                }
            } else if (sSelectedPackage != null && !sSelectedPackage.isEmpty()) {
                pkg = sSelectedPackage;
                appName = getAppLabel(ctx, pkg);
            }

            if (items.length() == 0 && !pkg.isEmpty()) {
                source = "history";
                List<TrackEntry> hist = snapshotHistory(pkg);
                for (TrackEntry e : hist) {
                    JSONObject row = new JSONObject();
                    row.put("id", -1);
                    row.put("title", clipStr(e.title, 48));
                    row.put("artist", clipStr(e.artist, 32));
                    items.put(row);
                }
            }

            root.put("ok", true);
            root.put("selected_app", pkg);
            root.put("selected_name", appName);
            root.put("title", nowTitle);
            root.put("artist", nowArtist);
            root.put("playing", playing);
            root.put("source", source);
            root.put("items", items);
            log("查询歌曲列表 [" + (appName.isEmpty() ? "无" : appName) + "] source=" + source + " count=" + items.length());
        } catch (Exception e) {
            try {
                root.put("ok", false);
                root.put("error", e.getMessage());
            } catch (Exception ignored) {}
        }
        return root;
    }

    public static JSONObject buildLyricJson(Context ctx) {
        List<MediaController> list = getActiveControllers(ctx);
        MediaController active = resolveController(ctx, list, null, true);
        String appName = active != null ? getAppLabel(ctx, active.getPackageName()) : getAppLabel(ctx, sSelectedPackage);
        return LyricFetcher.buildLyricJson(active, appName);
    }

    public static JSONObject executeControl(Context ctx, String appQuery, String action, int value) {
        return executeControl(ctx, appQuery, action, value, -1L, "");
    }

    public static JSONObject executeControl(Context ctx, String appQuery, String action, int value, long queueId, String targetTitle) {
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
            String requestedApp = (appQuery != null && !appQuery.trim().isEmpty()) ? appQuery.trim() : sSelectedPackage;
            MediaController target = resolveController(ctx, list, appQuery, requestedApp == null || requestedApp.isEmpty());

            if ("select_app".equals(act)) {
                sSeekGen.incrementAndGet();
                if (target != null) {
                    log("静默切换活跃目标软件: " + getAppLabel(ctx, target.getPackageName()));
                    JSONObject st = buildStatusJson(ctx);
                    st.put("executed", act);
                    return st;
                }
                // 仅静默更新选中目标，不弹出/跳转音乐软件页面
                String q = appQuery != null ? appQuery.trim().toLowerCase(Locale.ROOT) : "";
                for (Map.Entry<String, String> e : getInstalledMusicApps(ctx).entrySet()) {
                    if (!q.isEmpty() && (e.getKey().toLowerCase(Locale.ROOT).contains(q)
                            || e.getValue().toLowerCase(Locale.ROOT).contains(q))) {
                        sSelectedPackage = e.getKey();
                        log("已静默切换目标软件: " + e.getValue());
                        JSONObject st = buildStatusJson(ctx);
                        st.put("executed", act);
                        return st;
                    }
                }
                resp.put("ok", false);
                resp.put("error", "未找到匹配的听歌软件");
                return resp;
            }

            Boolean expectedPlaying = null;
            if (target != null) {
                MediaController.TransportControls tc = target.getTransportControls();
                String appName = getAppLabel(ctx, target.getPackageName());
                boolean wasPlaying = isPlaying(target);
                // 任何播放/暂停/上下首/点歌指令都先强制停掉其他音乐进程，确保单源互斥
                if ("play".equals(act) || "pause".equals(act) || "play_pause".equals(act)
                        || "next".equals(act) || "prev".equals(act) || "previous".equals(act)
                        || "play_queue_item".equals(act) || "play_history_title".equals(act)) {
                    if (!"play_history_title".equals(act)) {
                        sSeekGen.incrementAndGet();
                    }
                    forceStopOtherPlayers(ctx, list, target.getPackageName());
                }
                switch (act) {
                    case "play":
                        tc.play();
                        expectedPlaying = Boolean.TRUE;
                        break;
                    case "pause":
                        tc.pause();
                        expectedPlaying = Boolean.FALSE;
                        break;
                    case "play_pause":
                        if (wasPlaying) {
                            tc.pause();
                            expectedPlaying = Boolean.FALSE;
                        } else {
                            tc.play();
                            expectedPlaying = Boolean.TRUE;
                        }
                        break;
                    case "next":
                        tc.skipToNext();
                        if (!wasPlaying) tc.play();
                        expectedPlaying = Boolean.TRUE;
                        break;
                    case "prev":
                    case "previous":
                        tc.skipToPrevious();
                        if (!wasPlaying) tc.play();
                        expectedPlaying = Boolean.TRUE;
                        break;
                    case "play_queue_item":
                        if (queueId >= 0) {
                            tc.skipToQueueItem(queueId);
                            tc.play();
                            expectedPlaying = Boolean.TRUE;
                        } else {
                            resp.put("ok", false);
                            resp.put("error", "invalid queue_id");
                            return resp;
                        }
                        break;
                    case "play_history_title":
                        if (targetTitle != null && !targetTitle.trim().isEmpty()) {
                            String want = targetTitle.trim();
                            String curTitle = safeMeta(target.getMetadata(), MediaMetadata.METADATA_KEY_TITLE);
                            if (titleMatches(curTitle, want)) {
                                if (!wasPlaying) tc.play();
                                expectedPlaying = Boolean.TRUE;
                            } else {
                                // 异步在后台线程找歌并立刻返回 HTTP 200，避免超过板端 6 秒 HTTP 超时而误报“手机未连接”
                                launchAsyncSeek(ctx, target, want);
                                expectedPlaying = null;
                            }
                        } else {
                            resp.put("ok", false);
                            resp.put("error", "missing title");
                            return resp;
                        }
                        break;
                    default:
                        resp.put("ok", false);
                        resp.put("error", "unsupported action: " + act);
                        return resp;
                }
                log("[" + appName + "] 精确执行: " + act);
            } else if (requestedApp != null && !requestedApp.isEmpty()) {
                // 用户明确选了某个软件但尚未建立活跃 MediaSession：仅定向发给该包，绝不误控其他软件
                String targetPkg = requestedApp;
                String targetName = getAppLabel(ctx, targetPkg);
                for (Map.Entry<String, String> e : getInstalledMusicApps(ctx).entrySet()) {
                    String ql = requestedApp.toLowerCase(Locale.ROOT);
                    if (e.getKey().equalsIgnoreCase(requestedApp)
                            || e.getValue().toLowerCase(Locale.ROOT).contains(ql)) {
                        targetPkg = e.getKey();
                        targetName = e.getValue();
                        break;
                    }
                }
                int keyCode;
                switch (act) {
                    case "play": keyCode = KeyEvent.KEYCODE_MEDIA_PLAY; break;
                    case "pause": keyCode = KeyEvent.KEYCODE_MEDIA_PAUSE; break;
                    case "play_pause": keyCode = KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE; break;
                    case "next": keyCode = KeyEvent.KEYCODE_MEDIA_NEXT; break;
                    case "prev":
                    case "previous": keyCode = KeyEvent.KEYCODE_MEDIA_PREVIOUS; break;
                    default:
                        resp.put("ok", false);
                        resp.put("error", "unsupported action: " + act);
                        return resp;
                }
                forceStopOtherPlayers(ctx, list, targetPkg);
                sendTargetedMediaKey(ctx, targetPkg, keyCode);
                log("[" + targetName + "] 无活跃会话，已强制停播旧进程并发送定向媒体键(" + act + ")");
            } else {
                // 未指定任何软件时的全局兜底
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

            JSONObject st = null;
            int maxWaitMs = (expectedPlaying != null) ? 1000 : 220;
            int waited = 0;
            while (waited < maxWaitMs) {
                try {
                    Thread.sleep(80);
                } catch (InterruptedException ignored) {
                    Thread.currentThread().interrupt();
                    break;
                }
                waited += 80;
                st = buildStatusJson(ctx);
                if (expectedPlaying == null) {
                    if (waited >= 220) break;
                } else if (st.optBoolean("playing", false) == expectedPlaying.booleanValue()) {
                    break;
                }
            }
            if (st == null) st = buildStatusJson(ctx);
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
