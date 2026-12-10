package com.K1rAQu.Machlator

import android.app.Activity
import android.app.ActivityManager
import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import java.io.File

/**
 * The "Saves" panel of a game's screen (2026-12-08): export the game's saves to a .zip anywhere the system's file
 * picker reaches, import one back (the saves it replaces are backed up first, without a button to restore them:
 * 2026-12-08, only export and import stay on the panel). The archive format and every check are in
 * [SaveArchive]; this file is the Android side: the pickers, the threads, the dialogs.
 */
class SavesUi(
    private val activity: Activity,
    private val ui: UiKit,
    private val game: GameEntry,
    private val tr: (String, String) -> String,
) {
    companion object {
        const val REQ_EXPORT_SAVES = 1010
        const val REQ_IMPORT_SAVES = 1011

        /** Where the automatic backups taken before an import live (kept when the game's data is cleared). */
        fun backupDir(ctx: Context, id: String): File = File(GameLibrary.dataDir(ctx, id), "save_backups")

        /** True while the game process (":game") of this app runs. */
        fun gameRunning(ctx: Context): Boolean {
            val am = ctx.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
            return am.runningAppProcesses.orEmpty().any { it.processName == ctx.packageName + ":game" }
        }
    }

    private val home get() = GameLibrary.savesDir(activity, game.id)
    private val staging get() = File(GameLibrary.dataDir(activity, game.id), "saves_import")
    private lateinit var info: TextView

    private fun archiveInfo(): SaveArchive.Info {
        val app = runCatching { activity.packageManager.getPackageInfo(activity.packageName, 0).versionName }.getOrNull() ?: "?"
        return SaveArchive.Info(game.id, game.name, game.version, app)
    }

    fun build(number: String): LinearLayout {
        val panel = ui.panel(Ui.ACCENT2)
        panel.addView(ui.header(number, tr("Saves", "Сохранения"), "SAVE"))
        info = ui.body(tr("Counting...", "Подсчёт..."), Ui.MUTED, 11.5f)
        panel.addView(info)
        panel.addView(ui.row(
            ui.ghost(tr("Export saves", "Экспорт сохранений"), Ui.ACCENT) { startExport() },
            ui.ghost(tr("Import saves", "Импорт сохранений"), Ui.ACCENT) { startImport() },
        ))
        panel.addView(ui.body(tr("The saves and the game's settings, without caches, logs or sign-in data. Before an " +
            "import the current saves are backed up (the last 3 are kept). The same folder is in the system's Files " +
            "app under \"Machlator\"; files there can be changed only while the game is closed.",
            "Сохранения и настройки игры, без кэшей, логов и данных входа. Перед импортом текущие сохранения " +
            "копируются в резерв (хранятся последние 3). Та же папка есть в системном приложении «Файлы» в разделе " +
            "«Machlator»; менять файлы там можно, только пока игра закрыта."), Ui.DIM, 11f))
        refresh()
        return panel
    }

    fun refresh() {
        if (!::info.isInitialized) return
        Thread({
            val items = SaveArchive.collect(home)
            val bytes = items.sumOf { it.size }
            activity.runOnUiThread {
                info.text = if (items.isEmpty()) tr("No saves yet.", "Сохранений пока нет.")
                else filesText(items.size) + ", " + sizeText(bytes)
            }
        }, "mlr-saves-count").start()
    }

    private fun toast(en: String, ru: String) = toast(tr(en, ru))

    private fun toast(text: String) = activity.runOnUiThread {
        Toast.makeText(activity.applicationContext, text, Toast.LENGTH_LONG).show()
    }

    private fun startExport() {
        if (SaveArchive.collect(home).isEmpty()) {
            toast("This game has no saves yet", "У этой игры пока нет сохранений")
            return
        }
        activity.startActivityForResult(Intent(Intent.ACTION_CREATE_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "application/zip"
            putExtra(Intent.EXTRA_TITLE, SaveArchive.defaultName(game.name))
        }, REQ_EXPORT_SAVES)
    }

    private fun startImport() {
        if (gameRunning(activity)) {
            toast("Close the game first: it is running", "Сначала закройте игру: она запущена")
            return
        }
        activity.startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
        }, REQ_IMPORT_SAVES)
    }

    /** MainActivity hands its picker results over; true when the request was one of ours. */
    fun onResult(requestCode: Int, uri: Uri): Boolean {
        when (requestCode) {
            REQ_EXPORT_SAVES -> Thread({ export(uri) }, "mlr-saves-export").start()
            REQ_IMPORT_SAVES -> Thread({ unpackThenAsk(uri) }, "mlr-saves-import").start()
            else -> return false
        }
        return true
    }

    private fun export(uri: Uri) {
        val r = runCatching {
            activity.contentResolver.openOutputStream(uri)?.use { SaveArchive.export(home, it, archiveInfo()) }
                ?: error("no output stream")
        }
        r.onSuccess { m -> toast(tr("Saves exported: ", "Сохранения выгружены: ") + filesText(m.files.size)) }
        r.onFailure { e -> toast("Export failed: ${e.message}", "Экспорт не удался: ${e.message}") }
    }

    private fun unpackThenAsk(uri: Uri) {
        val r = runCatching {
            activity.contentResolver.openInputStream(uri)?.use { SaveArchive.unpack(it, staging) } ?: error("cannot open the file")
        }
        val m = r.getOrElse { e ->
            SaveArchive.deleteTree(staging)
            toast("Not imported: ${e.message}", "Не импортировано: ${e.message}")
            return
        }
        activity.runOnUiThread {
            // The screen may be gone by now (a large archive takes a while): no window to ask in, nothing is imported.
            if (activity.isFinishing || activity.isDestroyed) {
                Thread({ SaveArchive.deleteTree(staging) }, "mlr-saves-drop").start()
                return@runOnUiThread
            }
            val other = m.bundleId != game.id
            val msg = StringBuilder()
            if (other) {
                msg.append(tr("These saves are from another game: ${m.gameTitle} (${m.bundleId}).\n\n",
                    "Эти сохранения от другой игры: ${m.gameTitle} (${m.bundleId}).\n\n"))
            }
            msg.append(filesText(m.files.size) + tr(", archive of ${m.created.replace('T', ' ')} (game ${m.gameVersion}). " +
                "They replace this game's current saves; those are backed up first.",
                ", архив от ${m.created.replace('T', ' ')} (игра ${m.gameVersion}). Они заменят " +
                "текущие сохранения этой игры; текущие сначала копируются в резерв."))
            AlertDialog.Builder(activity)
                .setTitle(tr("Import saves?", "Импортировать сохранения?"))
                .setMessage(msg.toString())
                .setPositiveButton(if (other) tr("Import anyway", "Всё равно импортировать") else tr("Import", "Импортировать")) { _, _ ->
                    Thread({ applyStaged() }, "mlr-saves-apply").start()
                }
                .setNegativeButton(tr("Cancel", "Отмена")) { _, _ -> SaveArchive.deleteTree(staging) }
                .setOnCancelListener { SaveArchive.deleteTree(staging) }
                .show()
        }
    }

    /** Backs the current saves up, then moves the staged files in. */
    private fun applyStaged() {
        if (gameRunning(activity)) {
            SaveArchive.deleteTree(staging)
            toast("Not imported: the game is running", "Не импортировано: игра запущена")
            return
        }
        val r = runCatching {
            SaveArchive.backup(home, backupDir(activity, game.id), archiveInfo())
            SaveArchive.replaceSaves(home, staging)
        }
        r.onSuccess { n -> toast(tr("Saves imported: ", "Сохранения импортированы: ") + filesText(n)) }
        r.onFailure { e -> toast("Import failed: ${e.message}", "Импорт не удался: ${e.message}") }
        SavesDocumentsProvider.notifyRoots(activity)  // the free space under "Machlator" in the Files app
        activity.runOnUiThread { if (!activity.isFinishing && !activity.isDestroyed) refresh() }
    }
}
