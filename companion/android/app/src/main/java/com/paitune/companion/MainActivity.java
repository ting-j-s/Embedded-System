package com.paitune.companion;

import android.app.Activity;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.text.InputType;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.NetworkInterface;
import java.util.Enumeration;

/**
 * PaiTune Android 配套端主界面：
 * 1) 查看本机局域网/BT PAN 地址与服务状态；
 * 2) 授予通知使用权并枚举/切换多个听歌软件；
 * 3) 本地自测播控与音量；
 * 4) 配置 DeepSeek API Key（仅存本机）并测试自然语言控歌。
 */
public class MainActivity extends Activity {

    private TextView tvInfo;
    private TextView tvNowPlaying;
    private TextView tvLog;
    private LinearLayout appsContainer;
    private EditText etApiKey;
    private EditText etAiInput;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable refresher = new Runnable() {
        @Override
        public void run() {
            refreshUi();
            handler.postDelayed(this, 1500);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setTitle("PaiTune 音乐伴侣 (M2)");

        ScrollView scroll = new ScrollView(this);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(14);
        root.setPadding(pad, pad, pad, pad);
        scroll.addView(root);

        tvInfo = makeText(14, true);
        root.addView(tvInfo);

        LinearLayout rowSvc = makeRow();
        Button btnStart = makeBtn("启动本地服务", v -> startHttpService());
        Button btnStop = makeBtn("停止服务", v -> stopService(new Intent(this, PaiTuneHttpService.class)));
        Button btnPerm = makeBtn("通知使用权设置", v ->
                startActivity(new Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS)));
        rowSvc.addView(btnStart);
        rowSvc.addView(btnStop);
        rowSvc.addView(btnPerm);
        root.addView(rowSvc);

        tvNowPlaying = makeText(14, false);
        tvNowPlaying.setPadding(0, dp(10), 0, dp(6));
        root.addView(tvNowPlaying);

        TextView tvAppsTitle = makeText(13, true);
        tvAppsTitle.setText("活跃听歌软件（点击切换控制目标）：");
        root.addView(tvAppsTitle);

        appsContainer = new LinearLayout(this);
        appsContainer.setOrientation(LinearLayout.VERTICAL);
        root.addView(appsContainer);

        LinearLayout rowCtrl = makeRow();
        rowCtrl.addView(makeBtn("上一首", v -> runControl("prev", 0)));
        rowCtrl.addView(makeBtn("播放/暂停", v -> runControl("play_pause", 0)));
        rowCtrl.addView(makeBtn("下一首", v -> runControl("next", 0)));
        root.addView(rowCtrl);

        LinearLayout rowVol = makeRow();
        rowVol.addView(makeBtn("音量 -", v -> runControl("vol_down", 0)));
        rowVol.addView(makeBtn("音量 +", v -> runControl("vol_up", 0)));
        rowVol.addView(makeBtn("音量 50%", v -> runControl("vol_set", 50)));
        root.addView(rowVol);

        TextView tvAiTitle = makeText(13, true);
        tvAiTitle.setPadding(0, dp(12), 0, dp(4));
        tvAiTitle.setText("DeepSeek API（密钥仅存本机）：");
        root.addView(tvAiTitle);

        etApiKey = new EditText(this);
        etApiKey.setHint("粘贴 sk-... DeepSeek API Key");
        etApiKey.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        etApiKey.setText(DeepSeekClient.getApiKey(this));
        root.addView(etApiKey);

        Button btnSaveKey = makeBtn("保存 API Key", v -> {
            DeepSeekClient.saveApiKey(this, etApiKey.getText().toString());
            Toast.makeText(this, "已保存到本机", Toast.LENGTH_SHORT).show();
        });
        root.addView(btnSaveKey);

        etAiInput = new EditText(this);
        etAiInput.setHint("测试指令，如：切到网易云下一首，音量调到60%");
        root.addView(etAiInput);

        Button btnTestAi = makeBtn("测试 DeepSeek 语音/文本控歌", v -> {
            String text = etAiInput.getText().toString().trim();
            if (text.isEmpty()) return;
            Toast.makeText(this, "正在请求 DeepSeek...", Toast.LENGTH_SHORT).show();
            new Thread(() -> {
                JSONObject res = DeepSeekClient.processUserText(this, text);
                runOnUiThread(() -> {
                    String msg = res.optBoolean("ok")
                            ? res.optString("reply", "执行完成")
                            : ("失败: " + res.optString("error"));
                    Toast.makeText(this, msg, Toast.LENGTH_LONG).show();
                    refreshUi();
                });
            }).start();
        });
        root.addView(btnTestAi);

        TextView tvLogTitle = makeText(13, true);
        tvLogTitle.setPadding(0, dp(12), 0, dp(4));
        tvLogTitle.setText("实时交互日志：");
        root.addView(tvLogTitle);

        tvLog = makeText(12, false);
        root.addView(tvLog);

        setContentView(scroll);
        startHttpService();
    }

    @Override
    protected void onResume() {
        super.onResume();
        handler.post(refresher);
    }

    @Override
    protected void onPause() {
        super.onPause();
        handler.removeCallbacks(refresher);
    }

    private void startHttpService() {
        Intent i = new Intent(this, PaiTuneHttpService.class);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            startForegroundService(i);
        } else {
            startService(i);
        }
        refreshUi();
    }

    private void runControl(String action, int val) {
        new Thread(() -> {
            MediaControlHub.executeControl(this, null, action, val);
            runOnUiThread(this::refreshUi);
        }).start();
    }

    private void refreshUi() {
        boolean perm = MediaControlHub.hasNotificationAccess(this);
        tvInfo.setText("服务状态: " + (PaiTuneHttpService.isRunning() ? "运行中 (:" + PaiTuneHttpService.PORT + ")" : "未运行")
                + "\n通知使用权: " + (perm ? "已授予 ✓" : "未授予（请点击上方按钮开启）")
                + "\n本机 IP: " + getLocalIps());

        JSONObject st = MediaControlHub.buildStatusJson(this);
        String selName = st.optString("selected_name", "");
        String selPkg = st.optString("selected_app", "");
        String title = st.optString("title", "");
        String artist = st.optString("artist", "");
        boolean playing = st.optBoolean("playing", false);
        int vol = st.optInt("volume", 0);

        tvNowPlaying.setText("当前控制目标: " + (selName.isEmpty() ? "（无活跃听歌软件）" : selName)
                + "\n曲目: " + (title.isEmpty() ? "-" : title) + (artist.isEmpty() ? "" : " - " + artist)
                + "\n状态: " + (playing ? "播放中" : "已暂停") + "   音量: " + vol + "%");

        appsContainer.removeAllViews();
        JSONArray apps = st.optJSONArray("apps");
        if (apps != null && apps.length() > 0) {
            for (int i = 0; i < apps.length(); i++) {
                JSONObject a = apps.optJSONObject(i);
                if (a == null) continue;
                String pkg = a.optString("package");
                String name = a.optString("name");
                boolean isSel = pkg.equals(selPkg);
                boolean playingApp = a.optBoolean("playing", false);
                boolean sessActive = a.optBoolean("session_active", false);
                String tag = playingApp ? " [播放中]" : (sessActive ? " [会话活跃]" : " [已安装]");
                Button b = makeBtn((isSel ? "★ " : "") + name + tag,
                        v -> {
                            MediaControlHub.setSelectedPackage(pkg);
                            if (!sessActive) {
                                MediaControlHub.launchApp(this, pkg);
                                MediaControlHub.log("切换并拉起目标软件: " + name);
                            } else {
                                MediaControlHub.log("手动切换目标软件: " + name);
                            }
                            refreshUi();
                        });
                appsContainer.addView(b);
            }
        } else {
            TextView empty = makeText(12, false);
            empty.setText("暂无活跃媒体会话（请先打开网易云/QQ音乐等并播放或暂停一首歌）");
            appsContainer.addView(empty);
        }

        tvLog.setText(MediaControlHub.getLogsText());
    }

    private String getLocalIps() {
        StringBuilder sb = new StringBuilder();
        try {
            Enumeration<NetworkInterface> ifs = NetworkInterface.getNetworkInterfaces();
            while (ifs != null && ifs.hasMoreElements()) {
                NetworkInterface nif = ifs.nextElement();
                if (!nif.isUp() || nif.isLoopback()) continue;
                Enumeration<InetAddress> addrs = nif.getInetAddresses();
                while (addrs.hasMoreElements()) {
                    InetAddress addr = addrs.nextElement();
                    if (addr instanceof Inet4Address) {
                        if (sb.length() > 0) sb.append(", ");
                        sb.append(nif.getName()).append("=").append(addr.getHostAddress());
                    }
                }
            }
        } catch (Exception ignored) {}
        return sb.length() == 0 ? "无" : sb.toString();
    }

    private LinearLayout makeRow() {
        LinearLayout ll = new LinearLayout(this);
        ll.setOrientation(LinearLayout.HORIZONTAL);
        return ll;
    }

    private TextView makeText(int sp, boolean bold) {
        TextView tv = new TextView(this);
        tv.setTextSize(sp);
        if (bold) tv.setTypeface(null, android.graphics.Typeface.BOLD);
        return tv;
    }

    private Button makeBtn(String text, android.view.View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        b.setOnClickListener(l);
        return b;
    }

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density);
    }
}
