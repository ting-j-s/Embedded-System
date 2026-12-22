package com.paitune.companion;

import android.media.MediaMetadata;
import android.media.session.MediaController;
import android.media.session.PlaybackState;
import android.os.SystemClock;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * 手机端 LRC 歌词在线拉取、解析、缓存与按播放进度定位当前行工具。
 * 双源兜底：优先网易云公开歌词接口（华语/古风覆盖率高），备选 LRCLIB（英文/国际曲库）。
 * 仅向板端回传当前句与前后各一句，板端无需缓存整首歌词。
 */
public final class LyricFetcher {

    private static final int MAX_CACHE = 16;
    private static final long MISS_RETRY_MS = 60_000L;
    private static final Pattern LRC_LINE = Pattern.compile("\\[(\\d{1,2}):(\\d{2})(?:\\.(\\d{1,3}))?\\]");

    public static final class Line {
        public final long timeMs;
        public final String text;
        Line(long t, String s) { this.timeMs = t; this.text = s; }
    }

    private static final class CachedLyric {
        final String source;
        final List<Line> lines;
        final long fetchedAt;
        CachedLyric(String src, List<Line> l, long ts) {
            this.source = src;
            this.lines = l;
            this.fetchedAt = ts;
        }
    }

    private static final Map<String, CachedLyric> sCache = new LinkedHashMap<String, CachedLyric>(16, 0.75f, true) {
        @Override
        protected boolean removeEldestEntry(Map.Entry<String, CachedLyric> eldest) {
            return size() > MAX_CACHE;
        }
    };

    private LyricFetcher() {}

    public static JSONObject buildLyricJson(MediaController active, String appName) {
        JSONObject root = new JSONObject();
        try {
            if (active == null) {
                root.put("ok", true);
                root.put("found", false);
                root.put("source", "none");
                root.put("app", appName == null ? "" : appName);
                root.put("title", "");
                root.put("artist", "");
                root.put("playing", false);
                root.put("prev", "");
                root.put("line", "暂无正在播放的歌曲");
                root.put("next", "");
                return root;
            }

            MediaMetadata md = active.getMetadata();
            String title = safeMeta(md, MediaMetadata.METADATA_KEY_TITLE);
            String artist = safeMeta(md, MediaMetadata.METADATA_KEY_ARTIST);
            PlaybackState st = active.getPlaybackState();
            boolean playing = st != null && st.getState() == PlaybackState.STATE_PLAYING;
            long posMs = estimatePositionMs(st);

            root.put("ok", true);
            root.put("app", appName == null ? "" : appName);
            root.put("title", clip(title, 48));
            root.put("artist", clip(artist, 32));
            root.put("playing", playing);
            root.put("pos_ms", posMs);

            if (title.isEmpty()) {
                root.put("found", false);
                root.put("source", "none");
                root.put("prev", "");
                root.put("line", "等待同步曲目...");
                root.put("next", "");
                return root;
            }

            CachedLyric cached = getOrFetch(title, artist);
            if (cached == null || cached.lines.isEmpty()) {
                root.put("found", false);
                root.put("source", "miss");
                root.put("prev", "");
                root.put("line", "未找到同步歌词");
                root.put("next", clip(artist, 36));
                return root;
            }

            int idx = findCurrentIndex(cached.lines, posMs);
            String prev = (idx > 0) ? cached.lines.get(idx - 1).text : "";
            String cur = (idx >= 0 && idx < cached.lines.size()) ? cached.lines.get(idx).text : cached.lines.get(0).text;
            String next = (idx + 1 >= 0 && idx + 1 < cached.lines.size()) ? cached.lines.get(idx + 1).text : "";

            root.put("found", true);
            root.put("source", cached.source);
            root.put("prev", clip(prev, 48));
            root.put("line", clip(cur, 48));
            root.put("next", clip(next, 48));
            return root;
        } catch (Exception e) {
            try {
                root.put("ok", false);
                root.put("error", e.getMessage());
            } catch (Exception ignored) {}
            return root;
        }
    }

    private static long estimatePositionMs(PlaybackState st) {
        if (st == null) return 0L;
        long pos = st.getPosition();
        if (pos < 0L) pos = 0L;
        if (st.getState() == PlaybackState.STATE_PLAYING) {
            long delta = SystemClock.elapsedRealtime() - st.getLastPositionUpdateTime();
            if (delta > 0L) {
                float speed = st.getPlaybackSpeed();
                if (speed <= 0f) speed = 1.0f;
                pos += (long) (delta * speed);
            }
        }
        return pos;
    }

    private static int findCurrentIndex(List<Line> lines, long posMs) {
        int lo = 0, hi = lines.size() - 1, ans = 0;
        while (lo <= hi) {
            int mid = (lo + hi) >>> 1;
            if (lines.get(mid).timeMs <= posMs + 150L) {
                ans = mid;
                lo = mid + 1;
            } else {
                hi = mid - 1;
            }
        }
        return ans;
    }

    private static CachedLyric getOrFetch(String title, String artist) {
        String key = title.trim().toLowerCase() + "|" + artist.trim().toLowerCase();
        long now = SystemClock.elapsedRealtime();
        synchronized (sCache) {
            CachedLyric c = sCache.get(key);
            if (c != null) {
                if (!c.lines.isEmpty() || (now - c.fetchedAt) < MISS_RETRY_MS) {
                    return c;
                }
            }
        }

        CachedLyric fetched = fetchFromNetEase(title, artist, now);
        if (fetched == null || fetched.lines.isEmpty()) {
            fetched = fetchFromLrcLib(title, artist, now);
        }
        if (fetched == null) {
            fetched = new CachedLyric("miss", new ArrayList<>(), now);
        }
        synchronized (sCache) {
            sCache.put(key, fetched);
        }
        if (!fetched.lines.isEmpty()) {
            MediaControlHub.log("歌词已缓存 [" + title + "] source=" + fetched.source + " lines=" + fetched.lines.size());
        } else {
            MediaControlHub.log("未找到歌词 [" + title + "]");
        }
        return fetched;
    }

    private static CachedLyric fetchFromNetEase(String title, String artist, long now) {
        try {
            String cleanTitle = cleanQuery(title);
            String cleanArtist = cleanFirstArtist(artist);
            String q = URLEncoder.encode(cleanArtist.isEmpty() ? cleanTitle : (cleanTitle + " " + cleanArtist), "UTF-8");
            String searchUrl = "https://music.163.com/api/search/get?s=" + q + "&type=1&limit=1";
            String sRaw = httpGet(searchUrl, "https://music.163.com/");
            if (sRaw == null || sRaw.isEmpty()) return null;

            JSONObject sJson = new JSONObject(sRaw);
            JSONObject result = sJson.optJSONObject("result");
            if (result == null) return null;
            JSONArray songs = result.optJSONArray("songs");
            if (songs == null || songs.length() == 0) return null;
            long songId = songs.getJSONObject(0).optLong("id", -1L);
            if (songId <= 0L) return null;

            String lyrUrl = "https://music.163.com/api/song/lyric?id=" + songId + "&lv=1";
            String lRaw = httpGet(lyrUrl, "https://music.163.com/");
            if (lRaw == null || lRaw.isEmpty()) return null;

            JSONObject lJson = new JSONObject(lRaw);
            JSONObject lrc = lJson.optJSONObject("lrc");
            if (lrc == null) return null;
            String text = lrc.optString("lyric", "");
            List<Line> parsed = parseLrc(text);
            if (parsed.isEmpty()) return null;
            return new CachedLyric("netease", parsed, now);
        } catch (Exception ignored) {
            return null;
        }
    }

    private static CachedLyric fetchFromLrcLib(String title, String artist, long now) {
        try {
            String t = URLEncoder.encode(cleanQuery(title), "UTF-8");
            String a = URLEncoder.encode(cleanFirstArtist(artist), "UTF-8");
            String url = "https://lrclib.net/api/get?track_name=" + t + "&artist_name=" + a;
            String raw = httpGet(url, null);
            if (raw != null && !raw.isEmpty()) {
                JSONObject j = new JSONObject(raw);
                String synced = j.optString("syncedLyrics", "");
                List<Line> parsed = parseLrc(synced);
                if (!parsed.isEmpty()) return new CachedLyric("lrclib", parsed, now);
            }

            String q = URLEncoder.encode(cleanQuery(title), "UTF-8");
            String sRaw = httpGet("https://lrclib.net/api/search?q=" + q, null);
            if (sRaw != null && !sRaw.isEmpty()) {
                JSONArray arr = new JSONArray(sRaw);
                for (int i = 0; i < Math.min(arr.length(), 3); i++) {
                    String synced = arr.getJSONObject(i).optString("syncedLyrics", "");
                    List<Line> parsed = parseLrc(synced);
                    if (!parsed.isEmpty()) return new CachedLyric("lrclib", parsed, now);
                }
            }
        } catch (Exception ignored) {}
        return null;
    }

    private static List<Line> parseLrc(String lrc) {
        List<Line> out = new ArrayList<>();
        if (lrc == null || lrc.isEmpty()) return out;
        String[] rows = lrc.split("\\r?\\n");
        for (String row : rows) {
            Matcher m = LRC_LINE.matcher(row);
            int lastEnd = -1;
            List<Long> times = new ArrayList<>();
            while (m.find()) {
                long min = Long.parseLong(m.group(1));
                long sec = Long.parseLong(m.group(2));
                long ms = 0L;
                String frac = m.group(3);
                if (frac != null) {
                    if (frac.length() == 1) ms = Long.parseLong(frac) * 100L;
                    else if (frac.length() == 2) ms = Long.parseLong(frac) * 10L;
                    else ms = Long.parseLong(frac.substring(0, 3));
                }
                times.add(min * 60_000L + sec * 1000L + ms);
                lastEnd = m.end();
            }
            if (times.isEmpty() || lastEnd < 0 || lastEnd >= row.length()) continue;
            String text = row.substring(lastEnd).trim();
            if (text.isEmpty()) continue;
            for (long t : times) {
                out.add(new Line(t, text));
            }
        }
        out.sort((a, b) -> Long.compare(a.timeMs, b.timeMs));
        return out;
    }

    private static String httpGet(String urlStr, String referer) {
        HttpURLConnection conn = null;
        try {
            conn = (HttpURLConnection) new URL(urlStr).openConnection();
            conn.setRequestMethod("GET");
            conn.setConnectTimeout(3500);
            conn.setReadTimeout(4500);
            conn.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 14) PaiTune/1.0");
            if (referer != null) conn.setRequestProperty("Referer", referer);
            int code = conn.getResponseCode();
            if (code < 200 || code >= 300) return null;
            InputStream is = conn.getInputStream();
            StringBuilder sb = new StringBuilder();
            try (BufferedReader br = new BufferedReader(new InputStreamReader(is, StandardCharsets.UTF_8))) {
                String line;
                while ((line = br.readLine()) != null) sb.append(line).append('\n');
            }
            return sb.toString();
        } catch (Exception ignored) {
            return null;
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    private static String cleanQuery(String title) {
        if (title == null) return "";
        String s = title.trim();
        int idx = s.indexOf(" (");
        if (idx > 0) s = s.substring(0, idx);
        idx = s.indexOf("（");
        if (idx > 0) s = s.substring(0, idx);
        return s.trim();
    }

    private static String cleanFirstArtist(String artist) {
        if (artist == null) return "";
        String s = artist.trim();
        String[] seps = {"/", "、", ",", "&", "，"};
        for (String sep : seps) {
            int idx = s.indexOf(sep);
            if (idx > 0) s = s.substring(0, idx);
        }
        return s.trim();
    }

    private static String safeMeta(MediaMetadata md, String key) {
        if (md == null) return "";
        CharSequence cs = md.getText(key);
        return cs != null ? cs.toString().trim() : "";
    }

    private static String clip(String s, int max) {
        if (s == null) return "";
        String t = s.trim();
        return t.length() <= max ? t : t.substring(0, max);
    }
}
