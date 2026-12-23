package com.paitune.companion;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.content.Intent;
import android.os.Build;
import android.os.IBinder;

import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * 轻量本地 HTTP 服务（0.0.0.0:18080），供黄山派经 BT PAN (192.168.44.1:18080) 直接访问。
 */
public class PaiTuneHttpService extends Service {

    public static final int PORT = 18080;
    private static final String CHANNEL_ID = "paitune_http_service";
    private static volatile boolean sRunning = false;

    private ServerSocket mServerSocket;
    private Thread mAcceptThread;
    private ExecutorService mPool;

    public static boolean isRunning() {
        return sRunning;
    }

    @Override
    public void onCreate() {
        super.onCreate();
        startForegroundNotification();
        startServer();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        return START_STICKY;
    }

    @Override
    public void onDestroy() {
        stopServer();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    private void startForegroundNotification() {
        NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && nm != null) {
            NotificationChannel ch = new NotificationChannel(
                    CHANNEL_ID, "PaiTune 本地控制服务", NotificationManager.IMPORTANCE_LOW);
            nm.createNotificationChannel(ch);
        }
        Notification.Builder nb = (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
                ? new Notification.Builder(this, CHANNEL_ID)
                : new Notification.Builder(this);
        Notification n = nb.setContentTitle("PaiTune 音乐控制服务运行中")
                .setContentText("监听端口 :" + PORT + "，等待黄山派指令")
                .setSmallIcon(android.R.drawable.ic_media_play)
                .build();
        startForeground(1001, n);
    }

    private void startServer() {
        if (sRunning) return;
        sRunning = true;
        mPool = Executors.newCachedThreadPool();
        mAcceptThread = new Thread(() -> {
            try {
                mServerSocket = new ServerSocket(PORT);
                MediaControlHub.log("HTTP 服务已启动，监听 0.0.0.0:" + PORT);
                while (sRunning) {
                    Socket sock = mServerSocket.accept();
                    mPool.execute(() -> handleClient(sock));
                }
            } catch (Exception e) {
                if (sRunning) {
                    MediaControlHub.log("HTTP 服务异常: " + e.getMessage());
                }
            } finally {
                sRunning = false;
            }
        }, "PaiTuneHttpAccept");
        mAcceptThread.start();
    }

    private void stopServer() {
        sRunning = false;
        try {
            if (mServerSocket != null) mServerSocket.close();
        } catch (Exception ignored) {}
        if (mPool != null) mPool.shutdownNow();
        MediaControlHub.log("HTTP 服务已停止");
    }

    private void handleClient(Socket sock) {
        try (Socket s = sock) {
            s.setSoTimeout(15000);
            InputStream in = new BufferedInputStream(s.getInputStream());
            String requestLine = readLine(in);
            if (requestLine == null || requestLine.isEmpty()) return;

            String[] parts = requestLine.split(" ");
            String method = parts.length > 0 ? parts[0] : "GET";
            String path = parts.length > 1 ? parts[1] : "/";

            int contentLength = 0;
            String header;
            while ((header = readLine(in)) != null && !header.isEmpty()) {
                int colon = header.indexOf(':');
                if (colon > 0) {
                    String k = header.substring(0, colon).trim().toLowerCase();
                    if ("content-length".equals(k)) {
                        try {
                            contentLength = Integer.parseInt(header.substring(colon + 1).trim());
                        } catch (NumberFormatException ignored) {}
                    }
                }
            }

            String bodyStr = "";
            if (contentLength > 0 && contentLength < 65536) {
                byte[] buf = new byte[contentLength];
                int read = 0;
                while (read < contentLength) {
                    int n = in.read(buf, read, contentLength - read);
                    if (n < 0) break;
                    read += n;
                }
                bodyStr = new String(buf, 0, read, StandardCharsets.UTF_8);
            }

            int statusCode = 200;
            JSONObject resp;
            if ("GET".equals(method) && "/health".equals(path)) {
                resp = new JSONObject().put("ok", true).put("service", "PaiTune").put("port", PORT);
            } else if ("GET".equals(method) && "/api/status".equals(path)) {
                resp = MediaControlHub.buildStatusJson(this);
            } else if ("GET".equals(method) && "/api/queue".equals(path)) {
                resp = MediaControlHub.buildQueueJson(this);
            } else if ("GET".equals(method) && "/api/lyric".equals(path)) {
                resp = MediaControlHub.buildLyricJson(this);
            } else if ("POST".equals(method) && "/api/control".equals(path)) {
                JSONObject req = bodyStr.isEmpty() ? new JSONObject() : new JSONObject(bodyStr);
                resp = MediaControlHub.executeControl(
                        this,
                        req.optString("app", ""),
                        req.optString("action", ""),
                        req.optInt("value", 50),
                        req.optLong("queue_id", req.optLong("value", -1L)),
                        req.optString("title", ""));
                if (!resp.optBoolean("ok", false)) statusCode = 400;
            } else if ("POST".equals(method) && "/api/ai".equals(path)) {
                JSONObject req = bodyStr.isEmpty() ? new JSONObject() : new JSONObject(bodyStr);
                resp = DeepSeekClient.processUserText(this, req.optString("text", ""));
                if (!resp.optBoolean("ok", false)) statusCode = 400;
            } else {
                statusCode = 404;
                resp = new JSONObject().put("ok", false).put("error", "not found: " + path);
            }

            sendJson(s.getOutputStream(), statusCode, resp.toString());
        } catch (Exception e) {
            MediaControlHub.log("请求处理错误: " + e.getMessage());
        }
    }

    private static String readLine(InputStream in) throws Exception {
        ByteArrayOutputStream baos = new ByteArrayOutputStream();
        int prev = -1, cur;
        while ((cur = in.read()) != -1) {
            if (cur == '\n') break;
            if (prev == '\r') baos.write('\r');
            if (cur != '\r') baos.write(cur);
            prev = cur;
        }
        if (cur == -1 && baos.size() == 0) return null;
        return new String(baos.toByteArray(), StandardCharsets.UTF_8);
    }

    private static void sendJson(OutputStream out, int code, String json) throws Exception {
        byte[] bytes = json.getBytes(StandardCharsets.UTF_8);
        String reason = (code == 200) ? "OK" : (code == 400 ? "Bad Request" : "Not Found");
        String head = "HTTP/1.1 " + code + " " + reason + "\r\n"
                + "Content-Type: application/json; charset=utf-8\r\n"
                + "Content-Length: " + bytes.length + "\r\n"
                + "Connection: close\r\n\r\n";
        out.write(head.getBytes(StandardCharsets.UTF_8));
        out.write(bytes);
        out.flush();
    }
}
