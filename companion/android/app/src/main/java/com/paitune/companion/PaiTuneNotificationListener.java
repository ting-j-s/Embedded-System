package com.paitune.companion;

import android.service.notification.NotificationListenerService;

/**
 * 声明通知监听服务以使 MediaSessionManager.getActiveSessions() 能够获取所有活跃听歌软件。
 */
public class PaiTuneNotificationListener extends NotificationListenerService {
    @Override
    public void onListenerConnected() {
        super.onListenerConnected();
        MediaControlHub.log("通知监听服务已连接，可枚举多听歌软件会话");
    }
}
