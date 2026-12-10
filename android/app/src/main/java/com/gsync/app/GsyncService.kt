package com.gsync.app

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.net.wifi.WifiManager
import android.os.Build
import android.os.IBinder
import android.provider.Settings
import android.util.Log
import java.io.File
import uniffi.gsync_mobile.start
import uniffi.gsync_mobile.stop

/**
 * 前台服务：持有 Rust 核心的生命周期。
 * 核心启动后会监听 TCP 47110、UDP 47111，并在 127.0.0.1:47120 提供配置页。
 */
class GsyncService : Service() {
    private var multicast: WifiManager.MulticastLock? = null

    override fun onCreate() {
        super.onCreate()
        createChannel()
        startForeground(NOTIFY_ID, buildNotification())
        startCore()
        acquireMulticast()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int = START_STICKY

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onDestroy() {
        try {
            stop()
        } catch (e: Exception) {
            Log.w(TAG, "停止核心失败", e)
        }
        multicast?.let {
            if (it.isHeld) it.release()
        }
        multicast = null
        super.onDestroy()
    }

    private fun startCore() {
        val dir = File(filesDir, "gsync")
        try {
            start(dir.absolutePath, deviceLabel())
            Log.i(TAG, "核心已启动: ${dir.absolutePath}")
        } catch (e: Exception) {
            Log.e(TAG, "核心启动失败", e)
        }
    }

    /** 优先读系统设置里的设备名称（设置 → 我的设备），缺失时退回厂商 + 型号。 */
    private fun deviceLabel(): String {
        val sys = try {
            Settings.Global.getString(contentResolver, Settings.Global.DEVICE_NAME)?.trim()
        } catch (_: Exception) {
            null
        }
        if (!sys.isNullOrEmpty()) return sys
        val maker = Build.MANUFACTURER.replaceFirstChar { it.uppercase() }
        val model = Build.MODEL ?: return "Android"
        return if (model.startsWith(maker, ignoreCase = true)) model else "$maker $model"
    }

    private fun acquireMulticast() {
        try {
            val wifi = applicationContext.getSystemService(Context.WIFI_SERVICE) as WifiManager
            multicast = wifi.createMulticastLock("gsync-discovery").apply {
                setReferenceCounted(true)
                acquire()
            }
        } catch (e: Exception) {
            Log.w(TAG, "获取 MulticastLock 失败（可能不在 Wi-Fi 上）", e)
        }
    }

    private fun createChannel() {
        val nm = getSystemService(NotificationManager::class.java)
        if (nm.getNotificationChannel(CHANNEL_ID) == null) {
            nm.createNotificationChannel(
                NotificationChannel(CHANNEL_ID, "Gsync 同步", NotificationManager.IMPORTANCE_LOW)
            )
        }
    }

    private fun buildNotification(): Notification =
        Notification.Builder(this, CHANNEL_ID)
            .setContentTitle("Gsync 正在运行")
            .setContentText("局域网设备自动发现与存档同步已开启")
            .setSmallIcon(android.R.drawable.stat_notify_sync)
            .setOngoing(true)
            .build()

    companion object {
        private const val TAG = "GsyncService"
        private const val CHANNEL_ID = "gsync"
        private const val NOTIFY_ID = 1

        fun ensureRunning(ctx: Context) {
            val intent = Intent(ctx, GsyncService::class.java)
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                ctx.startForegroundService(intent)
            } else {
                ctx.startService(intent)
            }
        }
    }
}
