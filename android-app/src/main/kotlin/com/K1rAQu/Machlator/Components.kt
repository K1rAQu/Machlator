package com.K1rAQu.Machlator

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import android.widget.Toast
import java.io.File

/**
 * Components shared by every game, kept in the app's own storage: Vulkan driver packages ([DriverStore]) and the
 * player's Lossless.dll for LSFG frame generation. The launcher's Components tab installs and removes them; a game's
 * screen only chooses among what is installed.
 */
object Components {
    /** The player's own Lossless.dll, copied into the app's data (never part of the APK). */
    fun lsfgDll(ctx: Context): File = File(GameLibrary.sharedLsfgDir(ctx), "Lossless.dll")

    fun displayName(ctx: Context, uri: Uri): String {
        ctx.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
            if (c.moveToFirst()) c.getString(0)?.let { return it }
        }
        return uri.lastPathSegment?.substringAfterLast('/') ?: "file"
    }

    /** Unpacks an adrenotools driver package picked by the player; [then] runs on the UI thread after either outcome. */
    fun installDriver(activity: Activity, uri: Uri, then: (DriverStore.Driver?) -> Unit) {
        val name = displayName(activity, uri)
        val progress = AlertDialog.Builder(activity)
            .setTitle(tr("Installing the driver", "Установка драйвера"))
            .setMessage(tr("Unpacking $name…", "Распаковка $name…"))
            .setCancelable(false)
            .show()
        Thread {
            val result = runCatching { DriverStore.install(activity, uri, name) }
            activity.runOnUiThread {
                if (activity.isFinishing || activity.isDestroyed) return@runOnUiThread
                progress.dismiss()
                result.onSuccess { d ->
                    Toast.makeText(activity, tr("Installed: ${d.name}", "Установлен: ${d.name}"), Toast.LENGTH_LONG).show()
                    then(d)
                }.onFailure { e ->
                    AlertDialog.Builder(activity)
                        .setTitle(tr("Could not install", "Не удалось установить"))
                        .setMessage("$name\n\n${e.message ?: e.javaClass.simpleName}")
                        .setPositiveButton("OK", null)
                        .show()
                    then(null)
                }
            }
        }.start()
    }

    fun confirmDeleteDriver(activity: Activity, d: DriverStore.Driver, then: () -> Unit) {
        AlertDialog.Builder(activity)
            .setTitle(tr("Delete the driver?", "Удалить драйвер?"))
            .setMessage(tr("${d.name}\n\nThe driver's files will be deleted from the app's storage. Games that use it " +
                "go back to the system driver.",
                "${d.name}\n\nФайлы драйвера будут удалены из памяти приложения. Игры, которые его используют, " +
                    "вернутся на системный драйвер."))
            .setPositiveButton(tr("Delete", "Удалить")) { _, _ ->
                if (!DriverStore.delete(activity, d.id)) {
                    Toast.makeText(activity, tr("Could not delete", "Не удалось удалить"), Toast.LENGTH_SHORT).show()
                }
                then()
            }
            .setNegativeButton(tr("Cancel", "Отмена"), null)
            .show()
    }

    /** Copies the picked file into the app's data after checking that it is a Windows DLL; [then] on the UI thread. */
    fun installLsfgDll(activity: Activity, uri: Uri, then: () -> Unit) {
        val name = displayName(activity, uri)
        Thread {
            val result = runCatching {
                val dir = GameLibrary.sharedLsfgDir(activity).apply { mkdirs() }
                val tmp = File(dir, "Lossless.dll.tmp")
                activity.contentResolver.openInputStream(uri)?.use { input -> tmp.outputStream().use { input.copyTo(it) } }
                    ?: error(tr("the file cannot be opened", "файл не открывается"))
                val head = ByteArray(2)
                tmp.inputStream().use { it.read(head) }
                if (tmp.length() < 64 * 1024 || head[0] != 'M'.code.toByte() || head[1] != 'Z'.code.toByte()) {
                    tmp.delete()
                    error(tr("this is not Lossless.dll (no MZ header, or the file is too small)",
                        "это не Lossless.dll (нет заголовка MZ или файл слишком мал)"))
                }
                val target = lsfgDll(activity)
                target.delete()
                // The translated shaders belong to the previous file.
                File(dir, "shaders.cache").delete()
                if (!tmp.renameTo(target)) error(tr("could not save the file", "не удалось сохранить файл"))
                target.length()
            }
            activity.runOnUiThread {
                if (activity.isFinishing || activity.isDestroyed) return@runOnUiThread
                result.onSuccess { size ->
                    Toast.makeText(activity, tr("$name installed (${size / 1024} KiB)", "$name установлен (${size / 1024} KiB)"),
                        Toast.LENGTH_LONG).show()
                }.onFailure { e ->
                    AlertDialog.Builder(activity).setTitle("Lossless.dll").setMessage("$name: ${e.message}")
                        .setPositiveButton("OK", null).show()
                }
                then()
            }
        }.start()
    }

    fun deleteLsfg(ctx: Context) {
        GameLibrary.sharedLsfgDir(ctx).deleteRecursively()
    }
}
