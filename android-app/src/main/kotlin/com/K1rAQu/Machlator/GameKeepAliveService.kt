package com.K1rAQu.Machlator

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.graphics.BitmapFactory
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.util.Log

/**
 * Foreground service of the ":game" process. While it runs, Android treats the process as user-visible work, so
 * switching to another app (a call, a messenger) does not put a multi-gigabyte game into the "cached" class that
 * the low-memory killer empties first.
 *
 * Started with plain startService() from GameActivity (the activity is in the foreground at that point), never
 * with startForegroundService(): if startForeground() is refused, the service simply stops and the game runs as it
 * did before 0.1.96, instead of the system killing the process for a missing foreground notification.
 *
 * The notification names the running game (its library name, RunningGameNotice) and shows its icon when the library
 * has one; no game is named in this code. After the game ends it also carries the Steam Cloud upload's progress when
 * the player chose to sync in the background (GameActivity.syncInBackground).
 */
class GameKeepAliveService : Service() {
    companion object {
        private const val TAG = "MLR_KEEPALIVE"
        private const val CHANNEL_ID = "machlator_game"
        private const val NOTIFICATION_ID = 2077
        private const val EXTRA_NAME = "game_name"
        private const val EXTRA_ID = "game_id"

        @Volatile private var instance: GameKeepAliveService? = null
        @Volatile private var appContext: Context? = null
        @Volatile private var gameName = ""
        @Volatile private var gameId = ""
        @Volatile private var uploadText: String? = null
        @Volatile private var uploadIndex = 0
        @Volatile private var uploadFiles = 0
        private val main = Handler(Looper.getMainLooper())

        /** [game] = the library entry being run (its name and icon go into the notification); null = unknown. */
        fun start(ctx: Context, game: GameEntry?) {
            appContext = ctx.applicationContext
            gameName = game?.name ?: ""
            gameId = game?.id ?: ""
            uploadText = null
            uploadIndex = 0
            uploadFiles = 0
            try {
                ctx.startService(Intent(ctx, GameKeepAliveService::class.java)
                    .putExtra(EXTRA_NAME, game?.name ?: "")
                    .putExtra(EXTRA_ID, game?.id ?: ""))
            } catch (e: Exception) {
                Log.w(TAG, "startService failed: $e")
            }
        }

        fun stop(ctx: Context) {
            uploadText = null
            uploadIndex = 0
            uploadFiles = 0
            try {
                ctx.stopService(Intent(ctx, GameKeepAliveService::class.java))
            } catch (e: Exception) {
                Log.w(TAG, "stopService failed: $e")
            }
        }

        /**
         * The game has ended and the player chose to sync its saves in the background: the ongoing notification shows
         * how far the upload is ([index] of [files], [index] <= 0 while Steam is being asked). Safe from any thread.
         */
        fun uploadProgress(text: String, index: Int, files: Int) {
            uploadText = text
            uploadIndex = index
            uploadFiles = files
            main.post { publishNotice(closing = false) }
        }

        /** The upload was stopped or the game is closing: the notification forgets the progress. */
        fun clearUploadProgress() {
            uploadText = null
            uploadIndex = 0
            uploadFiles = 0
            main.post { publishNotice(closing = true) }
        }

        private fun publishNotice(closing: Boolean) {
            val ctx = instance ?: appContext ?: return
            val nm = ctx.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager ?: return
            runCatching { nm.notify(NOTIFICATION_ID, buildNotice(ctx, gameName, gameId, closing)) }
                .onFailure { Log.w(TAG, "upload notice: $it") }
        }

        /** The notification: the running game, a tap goes back to it; or, [closing], that it is on its way out. */
        private fun buildNotice(ctx: Context, name: String, id: String, closing: Boolean): Notification {
            val up = uploadText
            val builder = Notification.Builder(ctx, CHANNEL_ID)
                .setContentTitle(RunningGameNotice.title(name))
                .setContentText(when {
                    up != null -> up
                    closing -> str(R.string.notice_closing)
                    else -> RunningGameNotice.text(name)
                })
                .setSmallIcon(android.R.drawable.ic_media_play)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
            if (up != null) {
                builder.setProgress(uploadFiles, uploadIndex.coerceIn(0, uploadFiles), uploadFiles <= 0)
                builder.setContentIntent(PendingIntent.getActivity(
                    ctx,
                    0,
                    Intent(ctx, LibraryActivity::class.java).addFlags(
                        Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_SINGLE_TOP),
                    PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
                ))
            } else if (!closing) {
                builder.setContentIntent(PendingIntent.getActivity(
                    ctx,
                    0,
                    Intent(ctx, GameActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT),
                    PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
                ))
            }
            // The game's own icon (the library keeps it as a PNG), when there is one.
            if (id.isNotEmpty()) {
                runCatching {
                    val f = GameLibrary.iconFile(ctx, id)
                    if (f.isFile) BitmapFactory.decodeFile(f.absolutePath)?.let { builder.setLargeIcon(it) }
                }.onFailure { Log.w(TAG, "game icon: $it") }
            }
            return builder.build()
        }
    }

    override fun onBind(intent: Intent?): IBinder? = null

    // The game this run is for: its name and its library entry.
    private var name = ""
    private var id = ""

    override fun onCreate() {
        super.onCreate()
        instance = this
    }

    override fun onDestroy() {
        if (instance === this) instance = null
        super.onDestroy()
    }

    /** The player swiped the app away in the recent apps: the game ends with it, and this service with the game. */
    override fun onTaskRemoved(rootIntent: Intent?) {
        GameActivity.swipedAway(applicationContext) {
            runCatching {
                (getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager).notify(
                    NOTIFICATION_ID, buildNotice(this, name, id, closing = true))
            }.onFailure { Log.w(TAG, "closing notice: $it") }
        }
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        try {
            L10n.load(this)
            // The game this run is for: from the start intent, else the library's current game (same process).
            name = intent?.getStringExtra(EXTRA_NAME)?.takeIf { it.isNotBlank() } ?: GameLibrary.current?.name ?: ""
            id = intent?.getStringExtra(EXTRA_ID)?.takeIf { it.isNotBlank() } ?: GameLibrary.current?.id ?: ""
            gameName = name
            gameId = id
            val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
            nm.createNotificationChannel(
                NotificationChannel(CHANNEL_ID, str(R.string.game_running), NotificationManager.IMPORTANCE_LOW).apply {
                    setShowBadge(false)
                },
            )
            startForeground(NOTIFICATION_ID, buildNotice(this, name, id, closing = false),
                ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK)
        } catch (e: Exception) {
            // Not allowed on this device / Android version: the game keeps running without the service.
            Log.w(TAG, "startForeground refused: $e")
            stopSelf()
        }
        // Not restarted after the process was killed: there is no game to keep alive then.
        return START_NOT_STICKY
    }
}
