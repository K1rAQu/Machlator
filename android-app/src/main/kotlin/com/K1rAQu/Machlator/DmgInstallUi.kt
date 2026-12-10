package com.K1rAQu.Machlator

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.net.Uri
import android.os.Environment
import android.os.StatFs
import android.provider.DocumentsContract
import android.view.View
import android.view.WindowManager
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.TextView
import android.widget.Toast
import java.io.File

/**
 * The one installation from a disk image that can run at a time, kept outside any screen: the library screen may be
 * left, rotated or rebuilt while the worker thread goes on, and shows the job again when it comes back. If the whole
 * process is ended, the journal (DmgInstaller) holds everything needed to continue: the library screen offers that.
 */
object DmgInstallJob {
    @Volatile var running = false
        private set
    @Volatile var done = 0L
        private set
    @Volatile var total = 0L
        private set
    @Volatile var name = ""
        private set
    /** DmgInstaller.PHASE_VERIFY while the image is being checked (nothing changed yet), then PHASE_UNPACK. */
    @Volatile var phase = DmgInstaller.PHASE_VERIFY
        private set
    /** What ended the last run, if it failed. Cleared when a new run starts or the message is shown. */
    @Volatile var error: String? = null
    /** Something the player should know about an installation that finished (links that could not be made). */
    @Volatile var notice: String? = null
    /** The game's folder of the last run that finished, until the library has taken it in. */
    @Volatile var finished: File? = null
    @Volatile private var stopRequested = false
    /** The .app the current (or last) run unpacks into. */
    @Volatile var dest: File? = null
        private set

    /** Folders an installation from a disk image works on now or will continue in (a paused one's journal). */
    fun busyFolders(ctx: Context): List<File> {
        val out = ArrayList<File>()
        if (running) dest?.let { out += it }
        if (!running) runCatching { DmgInstaller(journalDir(ctx)).pending() }.getOrNull()?.let { out += it.dest }
        return out
    }
    /** Called (on any thread) when anything above changes. */
    @Volatile var listener: (() -> Unit)? = null

    fun journalDir(ctx: Context): File = File(ctx.filesDir, "dmg_install")

    fun requestPause() {
        stopRequested = true
    }

    @Synchronized
    fun start(ctx: Context, plan: DmgInstaller.Plan) {
        if (running) return
        val app = ctx.applicationContext
        running = true
        stopRequested = false
        error = null
        notice = null
        name = plan.dest.name.removeSuffix(".app")
        dest = plan.dest
        done = 0
        total = 0
        Thread({
            try {
                val installer = DmgInstaller(journalDir(app))
                var last = 0L
                val outcome = installer.run(plan, { d, t ->
                    done = d
                    total = t
                    phase = installer.phase
                    val now = System.nanoTime()
                    if (now - last > 300_000_000L) {
                        last = now
                        listener?.invoke()
                    }
                }) { stopRequested }
                if (outcome == DmgInstaller.Outcome.DONE) {
                    if (installer.linksNotMade.isNotEmpty()) {
                        notice = tr("Installed, but ${installer.linksNotMade.size} link(s) inside the game could not be made as " +
                            "copies; the game may miss them:\n", "Установлено, но ссылок внутри игры, которые не удалось " +
                            "сделать копиями: ${installer.linksNotMade.size}. Игре их может не хватить:\n") +
                            installer.linksNotMade.take(5).joinToString("\n")
                    }
                    // The game goes into the library here, so that it is there even if no screen is open.
                    val bundle = runCatching { MacBundles.inspect(plan.dest) }.getOrNull()
                    if (bundle != null) GameLibrary.add(app, bundle, "dmg", plan.dest.absoluteFile.parentFile?.absolutePath ?: "")
                    finished = plan.dest
                }
            } catch (e: Throwable) {
                error = e.message ?: e.toString()
            } finally {
                running = false
                listener?.invoke()
            }
        }, "mlr-dmg-install").start()
        listener?.invoke()
    }
}

/** The library screen's part of installing from a disk image: choosing, confirming, the progress card. */
class DmgInstallUi(
    private val activity: Activity,
    private val ui: UiKit,
    /** Opens the system's folder picker and hands the chosen folder (as a path) to the callback. */
    private val pickFolder: (onPicked: (File) -> Unit) -> Unit,
    private val onLibraryChanged: () -> Unit,
) {
    companion object {
        private const val KEY_INSTALL_DIR = "install_dir"

        /** Where games are installed unless the player chose otherwise: <shared storage>/Games. */
        fun builtInInstallDir(): File = File(Environment.getExternalStorageDirectory(), "Games")

        /** The folder new games are installed into (launcher setting; each game gets a folder of its own inside). */
        fun defaultInstallDir(ctx: Context): File {
            val saved = ctx.getSharedPreferences(LogStorage.PREFS_NAME, Context.MODE_PRIVATE).getString(KEY_INSTALL_DIR, null)
            return if (saved.isNullOrBlank()) builtInInstallDir() else File(saved)
        }

        /** [dir] = null: back to the built-in folder. */
        fun setDefaultInstallDir(ctx: Context, dir: File?) {
            ctx.getSharedPreferences(LogStorage.PREFS_NAME, Context.MODE_PRIVATE).edit().apply {
                if (dir == null) remove(KEY_INSTALL_DIR) else putString(KEY_INSTALL_DIR, dir.absolutePath)
            }.apply()
        }

        /** Null when games can be installed into [dir] (it can be made and written to), else why not. */
        fun folderProblem(dir: File): String? {
            if (!dir.isDirectory && !dir.mkdirs()) return tr("the folder cannot be created", "папку не удаётся создать")
            val probe = File(dir, ".machlator_write_test")
            return try {
                probe.writeText("x")
                probe.delete()
                null
            } catch (e: Exception) {
                tr("the app cannot write there", "приложение не может туда писать")
            }
        }

        /**
         * The storage volume a path lies on ("/storage/emulated/0", "/storage/1A2B-3C4D"): an image is only used up
         * in place when the game is unpacked onto the same volume; onto another one the game needs its full size there.
         */
        fun volumeOf(f: File): String {
            val p = f.absolutePath.let { if (it == "/sdcard" || it.startsWith("/sdcard/")) "/storage/emulated/0" + it.removePrefix("/sdcard") else it }
            Regex("^/storage/emulated/\\d+").find(p)?.let { return it.value }
            Regex("^/storage/[^/]+").find(p)?.let { return it.value }
            return "/" + p.trimStart('/').substringBefore('/')
        }

        /** Free bytes on the volume of [dir] (asked of its nearest folder that exists). */
        fun freeBytes(dir: File): Long {
            var d: File? = dir
            while (d != null && !d.exists()) d = d.parentFile
            return runCatching { StatFs((d ?: Environment.getExternalStorageDirectory()).path).availableBytes }.getOrDefault(0L)
        }
    }

    private fun dp(v: Int): Int = (v * activity.resources.displayMetrics.density).toInt()
    private fun installer() = DmgInstaller(DmgInstallJob.journalDir(activity))
    private fun mib(bytes: Long): String =
        if (bytes >= 1024L * 1024 * 1024) String.format(java.util.Locale.US, tr("%.1f GB", "%.1f ГБ"), bytes / 1073741824.0)
        else tr("${bytes / (1024 * 1024)} MB", "${bytes / (1024 * 1024)} МБ")

    /**
     * A document picked in the system's file picker -> its path, when it lies in storage that has paths
     * ("primary:Download/Game.dmg"). The image must be a real file: it is cut while it is unpacked.
     */
    fun documentPath(uri: Uri): String? {
        if (uri.scheme == "file") return uri.path
        val id = runCatching { DocumentsContract.getDocumentId(uri) }.getOrNull()
        if (id != null) {
            val colon = id.indexOf(':')
            if (colon > 0) {
                val volume = id.substring(0, colon)
                val rest = id.substring(colon + 1)
                when {
                    volume == "primary" -> return "/storage/emulated/0/$rest"
                    volume == "raw" -> return rest
                    volume.matches(Regex("[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}")) -> return "/storage/$volume/$rest"
                    // "Downloads", "Recent" and the media categories (user report, 2026-12-09:
                    // com.android.providers.media.documents/document/document:352442, and the Downloads
                    // provider's "msf:<id>"): the id is the file's row in MediaStore, whose DATA column is its path
                    // (readable with all-files access).
                    rest.all { it.isDigit() } && rest.isNotEmpty() -> mediaStorePath(rest.toLong())?.let { return it }
                }
            } else if (id.isNotEmpty() && id.all { it.isDigit() }) {
                // An older Downloads provider: a plain number; the provider itself may answer _data.
                queryData(uri)?.let { return it }
            }
        }
        return queryData(uri)
    }

    private fun mediaStorePath(rowId: Long): String? = runCatching {
        val files = android.provider.MediaStore.Files.getContentUri("external")
        activity.contentResolver.query(files, arrayOf(android.provider.MediaStore.MediaColumns.DATA),
            "${android.provider.BaseColumns._ID}=?", arrayOf(rowId.toString()), null)?.use { c ->
            if (c.moveToFirst()) c.getString(0) else null
        }
    }.getOrNull()?.takeIf { it.isNotEmpty() && File(it).isFile }

    private fun queryData(uri: Uri): String? = runCatching {
        activity.contentResolver.query(uri, arrayOf("_data"), null, null, null)?.use { c ->
            if (c.moveToFirst() && c.columnCount > 0) c.getString(0) else null
        }
    }.getOrNull()?.takeIf { it.isNotEmpty() && File(it).isFile }

    /** Reads the image (off the UI thread) and asks how to install what it holds. */
    fun offer(image: File) {
        if (DmgInstallJob.running || installer().pending() != null) {
            Toast.makeText(activity, tr("Another installation is not finished yet", "Другая установка ещё не закончена"), Toast.LENGTH_LONG).show()
            return
        }
        val wait = AlertDialog.Builder(activity)
            .setTitle(tr("Reading the image", "Читаю образ"))
            .setMessage(image.name)
            .setCancelable(false)
            .show()
        Thread {
            val found = runCatching { installer().bundlesIn(image) }
            activity.runOnUiThread {
                if (wait.isShowing) wait.dismiss()
                if (activity.isFinishing || activity.isDestroyed) return@runOnUiThread
                val list = found.getOrNull()
                when {
                    list == null -> problem(tr("This image cannot be installed", "Этот образ установить нельзя"),
                        found.exceptionOrNull()?.message ?: "?")
                    list.isEmpty() -> problem(tr("No game in the image", "В образе нет игры"),
                        tr("${image.name} holds no .app folder with Contents/Info.plist.",
                            "В ${image.name} нет папки .app с Contents/Info.plist."))
                    list.size == 1 -> confirm(image, list[0])
                    else -> AlertDialog.Builder(activity)
                        .setTitle(tr("Which one to install?", "Что установить?"))
                        .setItems(list.map { "${it.name} · ${mib(it.bytes)}" }.toTypedArray()) { _, i -> confirm(image, list[i]) }
                        .setNegativeButton(tr("Cancel", "Отмена"), null)
                        .show()
                }
            }
        }.start()
    }

    private fun problem(title: String, text: String) {
        AlertDialog.Builder(activity).setTitle(title).setMessage(text).setPositiveButton("OK", null).show()
    }

    /**
     * Asks where and how to install. [into] = the folder games go into, chosen for this installation; null = the
     * launcher's default (Settings). The game gets a folder of its own inside: <folder>/<Name>/<Name>.app, so that its
     * logs, written beside the .app, do not mix with another game's.
     */
    private fun confirm(image: File, found: DmgInstaller.Found, into: File? = null) {
        val title = found.name.removeSuffix(".app")
        val base = into ?: defaultInstallDir(activity)
        val destParent = File(base, title)
        val dest = File(destParent, found.name)
        val elsewhere = { pickFolder { chosen -> confirm(image, found, chosen) } }
        if (dest.exists()) {
            AlertDialog.Builder(activity)
                .setTitle(tr("Already there", "Уже есть"))
                .setMessage(tr("${dest.absolutePath} exists. Remove it first, add it to the library with \"Folder with a game\", " +
                    "or install into another folder.", "${dest.absolutePath} уже существует. Удалите её, добавьте в библиотеку через " +
                    "«Папка с игрой» или установите в другую папку."))
                .setPositiveButton("OK", null)
                .setNeutralButton(tr("Another folder…", "Другая папка…")) { _, _ -> elsewhere() }
                .show()
            return
        }
        // An image is used up in place: that saves room only when the game lands on the image's own volume. Onto
        // another volume (a memory card) the game needs its full size there, whatever happens to the image.
        val sameVolume = volumeOf(image) == volumeOf(base)
        val free = freeBytes(base)
        val keepNeeds = found.bytes + 256L * 1024 * 1024
        // Using the image up frees the image's own size and no more: a compressed image holds a game larger than
        // itself, and the difference has to be free (DmgInstaller.consumingRoom works out the exact figure).
        val consumeNeeds = if (sameVolume && found.consumeRoom >= 0) found.consumeRoom else keepNeeds
        // An APFS image is not used up until reading APFS has been proven on a real image (DmgInstaller).
        val keepOnly = found.fileSystem == "APFS" && !DmgInstaller.APFS_CONSUMING_VERIFIED

        val pad = dp(24)
        val content = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(pad, dp(8), pad, 0)
        }
        content.addView(TextView(activity).apply {
            text = tr("Where: ${dest.absolutePath}\nFree there: ${mib(free)}", "Куда: ${dest.absolutePath}\nСвободно там: ${mib(free)}")
            textSize = 13.5f
            setLineSpacing(0f, 1.15f)
            setTextIsSelectable(true)
        })
        fun note(text: String, color: Int? = null) = content.addView(TextView(activity).apply {
            this.text = text
            textSize = 12.5f
            setLineSpacing(0f, 1.15f)
            setPadding(0, dp(8), 0, 0)
            if (color != null) setTextColor(color)
        })
        // Links inside the game: shared storage has none, so each becomes a copy of what it points at.
        if (found.links > 0) {
            note(tr("Links inside the game: ${found.links}. The phone's storage has no links, so each is installed as a copy of " +
                "what it points at (counted in the size above).",
                "Ссылок внутри игры: ${found.links}. В памяти телефона ссылок нет, поэтому каждая ставится копией того, на что " +
                    "указывает (это учтено в размере выше)."))
        }
        if (found.skipped.isNotEmpty()) {
            note(tr("${found.skipped.size} link(s) cannot be followed and will be left out; the game may miss them:\n",
                "Ссылок, по которым нельзя пройти: ${found.skipped.size}. Они будут пропущены, игре их может не хватить:\n") +
                found.skipped.take(5).joinToString("\n") + (if (found.skipped.size > 5) "\n…" else ""), Ui.WARN)
        }
        var mode = if (keepOnly || (free >= keepNeeds && free - keepNeeds > 8L * 1024 * 1024 * 1024)) 1 else 0
        if (keepOnly) {
            content.addView(TextView(activity).apply {
                text = tr("This image holds an APFS volume. Reading APFS is new, so the image is kept untouched: the game needs " +
                    "${mib(keepNeeds)} free. If the game does not start afterwards, the image is still there.",
                    "В этом образе том APFS. Чтение APFS новое, поэтому образ не трогается: игре нужно ${mib(keepNeeds)} " +
                        "свободного места. Если игра потом не запустится, образ останется цел.")
                textSize = 13f
                setLineSpacing(0f, 1.15f)
                setPadding(0, dp(12), 0, 0)
            })
        } else {
            val group = android.widget.RadioGroup(activity).apply { setPadding(0, dp(10), 0, 0) }
            val labels = listOf(
                tr("Use the image up while unpacking (needs ${mib(consumeNeeds)} free)", "Расходовать образ по мере распаковки (нужно ${mib(consumeNeeds)} свободно)"),
                tr("Keep the image (needs ${mib(keepNeeds)} free)", "Оставить образ (нужно ${mib(keepNeeds)} свободно)"),
            )
            labels.forEachIndexed { i, label ->
                group.addView(android.widget.RadioButton(activity).apply {
                    id = 1000 + i
                    text = label
                    textSize = 13.5f
                })
            }
            group.check(1000 + mode)
            group.setOnCheckedChangeListener { _, id -> mode = id - 1000 }
            content.addView(group)
            if (sameVolume && found.bytes > found.imageBytes + 512L * 1024 * 1024) {
                note(tr("The image is compressed: the game (${mib(found.bytes)}) is larger than the image (${mib(found.imageBytes)}). " +
                    "Using the image up frees only the image's size, so the difference must be free.",
                    "Образ сжат: игра (${mib(found.bytes)}) больше образа (${mib(found.imageBytes)}). Расходование освобождает " +
                        "только размер самого образа, поэтому разница должна быть свободна."))
            }
            // What stands between "use the image up" and a lost image: the check made before the first cut.
            if (found.sealed) {
                note(tr("Before an image is used up it is checked whole: against its own checksum, and every file against the " +
                    "hashes its publisher signed. If anything differs, nothing is changed.",
                    "Перед расходованием образ проверяется целиком: по своей контрольной сумме, а каждый файл — по хешам, " +
                        "подписанным издателем. Если что-то не сходится, ничего не меняется."))
            } else {
                note(tr("This game carries no publisher's signature. Before the image is used up it is checked against its own " +
                    "checksum only: that the files will be laid out right cannot be checked beforehand. If the image is hard " +
                    "to get again, keep it.",
                    "У этой игры нет подписи издателя. Перед расходованием образ проверяется только по своей контрольной " +
                        "сумме: правильность раскладки файлов заранее проверить нечем. Если образ трудно достать заново — " +
                        "оставьте его."), Ui.WARN)
            }
            if (!sameVolume) {
                content.addView(TextView(activity).apply {
                    text = tr("The image and the game's folder are on different storage: the game needs its full size where it is " +
                        "installed; using the image up only frees room where the image lies.",
                        "Образ и папка игры на разных накопителях: место под всю игру нужно там, куда она ставится; расходование " +
                            "образа освобождает место только там, где лежит образ.")
                    textSize = 12.5f
                    setLineSpacing(0f, 1.15f)
                    setPadding(0, dp(8), 0, 0)
                })
            }
        }
        AlertDialog.Builder(activity)
            .setTitle(tr("Install $title (${mib(found.bytes)})?", "Установить $title (${mib(found.bytes)})?"))
            .setView(content)
            .setNeutralButton(tr("Another folder…", "Другая папка…")) { _, _ -> elsewhere() }
            .setPositiveButton(tr("Install", "Установить")) { _, _ ->
                val need = if (mode == 0) consumeNeeds else keepNeeds
                val why = folderProblem(base)
                if (why != null) {
                    problem(tr("This folder cannot be used", "Эту папку использовать нельзя"), "${base.absolutePath}: $why")
                } else if (free < need) {
                    problem(tr("Not enough room", "Не хватает места"), tr("Free: ${mib(free)}, needed: ${mib(need)}. Choose " +
                        "another folder with \"Another folder…\", or free some room.", "Свободно: ${mib(free)}, нужно: ${mib(need)}. " +
                        "Выберите другую папку кнопкой «Другая папка…» или освободите место."))
                } else if (mode == 0) {
                    AlertDialog.Builder(activity)
                        .setTitle(tr("The image will be destroyed", "Образ будет уничтожен"))
                        .setMessage(tr("${image.name} is cut down while the game is unpacked and is gone at the end. It cannot " +
                            "be used for anything else from the first minute on. The installation can be paused, and it " +
                            "continues after the app or the phone restarts; but it cannot be undone: cancelling it later " +
                            "deletes both the unpacked part and what is left of the image.\n\nGame: ${dest.absolutePath}",
                            "${image.name} укорачивается по мере распаковки игры и в конце исчезает. Уже с первой минуты " +
                                "использовать его для чего-то ещё нельзя. Установку можно поставить на паузу, она продолжится и " +
                                "после перезапуска приложения или телефона; но отменить её нельзя: отмена позже удалит и " +
                                "распакованную часть, и остаток образа.\n\nИгра: ${dest.absolutePath}"))
                        .setPositiveButton(tr("Install", "Установить")) { _, _ -> begin(image, found, destParent, keep = false) }
                        .setNegativeButton(tr("Cancel", "Отмена"), null)
                        .show()
                } else {
                    begin(image, found, destParent, keep = true)
                }
            }
            .setNegativeButton(tr("Cancel", "Отмена"), null)
            .show()
    }

    private fun begin(image: File, found: DmgInstaller.Found, destParent: File, keep: Boolean) {
        Thread {
            val plan = runCatching {
                destParent.mkdirs()
                installer().plan(image, found.volumePath, destParent, keep)
            }
            activity.runOnUiThread {
                val p = plan.getOrNull()
                if (p == null) {
                    problem(tr("This image cannot be installed", "Этот образ установить нельзя"), plan.exceptionOrNull()?.message ?: "?")
                } else {
                    DmgInstallJob.start(activity, p)
                    onLibraryChanged()
                }
            }
        }.start()
    }

    /**
     * The card of the installation for the top of the library: its progress while it runs, "continue / cancel" for
     * one that was interrupted, the reason when it failed. Null when there is nothing to show.
     */
    fun card(): View? {
        val job = DmgInstallJob
        // Keep the screen on while unpacking: a sleeping phone may end the app's work.
        if (job.running) activity.window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        else activity.window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        job.finished?.let {
            job.finished = null
            Toast.makeText(activity, tr("${it.name.removeSuffix(".app")} installed", "${it.name.removeSuffix(".app")} установлена"), Toast.LENGTH_LONG).show()
            activity.window.decorView.post { onLibraryChanged() }
        }
        val pending = if (job.running) null else installer().pending()
        if (!job.running && pending == null && job.error == null && job.notice == null) return null

        val panel = ui.panel()
        val title = when {
            job.running -> tr("Installing ${job.name}", "Устанавливается ${job.name}")
            pending != null -> tr("Unfinished installation: ${pending.dest.name.removeSuffix(".app")}",
                "Незавершённая установка: ${pending.dest.name.removeSuffix(".app")}")
            job.error != null -> tr("Installation failed", "Установка не удалась")
            else -> tr("Installed with a remark", "Установлено с замечанием")
        }
        panel.addView(ui.header("", title))
        job.error?.let { panel.addView(ui.body(it, Ui.DANGER, 13f)) }
        if (job.error == null) job.notice?.let { panel.addView(ui.body(it, Ui.WARN, 13f)) }
        val (d, t) = when {
            job.running -> job.done to job.total
            pending != null -> runCatching { installer().imageProgress(pending) }.getOrDefault(0L to 0L)
            else -> 0L to 0L
        }
        if (t > 0) {
            panel.addView(ProgressBar(activity, null, android.R.attr.progressBarStyleHorizontal).apply {
                max = 1000
                progress = (d * 1000 / t).toInt()
                progressTintList = android.content.res.ColorStateList.valueOf(Ui.ACCENT)
                progressBackgroundTintList = android.content.res.ColorStateList.valueOf(Ui.LINE)
            }, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(6)).apply { topMargin = dp(6) })
            val what = if (job.running && job.phase == DmgInstaller.PHASE_VERIFY)
                tr("checking the image (nothing is changed yet)", "проверка образа (пока ничего не меняется)")
            else tr("unpacking", "распаковка")
            panel.addView(ui.body(tr("$what · ${d * 100 / t} % · ${mib(d)} of ${mib(t)}", "$what · ${d * 100 / t} % · ${mib(d)} из ${mib(t)}"), Ui.MUTED, 12.5f))
        }
        if (job.running) {
            panel.addView(ui.body(tr("Keep this screen open: the installation may stop if the app is closed. It then continues from here.",
                "Не закрывайте этот экран: при закрытии приложения установка может остановиться. Тогда она продолжится с этого места."), Ui.DIM, 12f))
            panel.addView(ui.ghost(tr("Pause", "Пауза"), Ui.TEXT) { DmgInstallJob.requestPause() }, ui.full(View(activity), 10))
        } else if (pending != null) {
            val cut = installer().readState().cutStarted && !pending.keepImage
            panel.addView(ui.row(
                ui.ghost(tr("Continue", "Продолжить"), Ui.ACCENT) {
                    job.error = null
                    DmgInstallJob.start(activity, pending)
                    onLibraryChanged()
                },
                ui.ghost(tr("Cancel it", "Отменить"), Ui.DANGER) {
                    AlertDialog.Builder(activity)
                        .setTitle(tr("Cancel the installation?", "Отменить установку?"))
                        .setMessage(if (cut) tr("The unpacked part of the game AND what is left of ${pending.image.name} will be deleted: " +
                            "the image is already cut and cannot be used again.",
                            "Будут удалены и распакованная часть игры, И остаток ${pending.image.name}: образ уже укорочен, использовать его снова нельзя.")
                        else tr("The unpacked part of the game will be deleted. ${pending.image.name} stays as it is.",
                            "Распакованная часть игры будет удалена. ${pending.image.name} останется как есть."))
                        .setPositiveButton(tr("Delete", "Удалить")) { _, _ ->
                            Thread {
                                installer().abandon()
                                job.error = null
                                activity.runOnUiThread { onLibraryChanged() }
                            }.start()
                        }
                        .setNegativeButton(tr("Keep", "Оставить"), null)
                        .show()
                },
            ))
        } else {
            panel.addView(ui.ghost("OK", Ui.TEXT) {
                job.error = null
                job.notice = null
                onLibraryChanged()
            }, ui.full(View(activity), 10))
        }
        return panel
    }
}
