package com.K1rAQu.Machlator

import android.app.Activity
import android.app.AlertDialog
import android.app.Dialog
import android.content.res.ColorStateList
import android.graphics.drawable.ColorDrawable
import android.view.KeyEvent
import android.widget.ProgressBar
import android.graphics.Bitmap
import android.graphics.Color
import android.text.Editable
import android.text.InputType
import android.text.TextWatcher
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * EXPERIMENTAL (branch experimental/steam): the launcher's Store tab. One page for a store at a time (Steam, GOG):
 * signing in, the account's games that have a Mac build (kept on disk, with a search and a rescan), and installing
 * one. Everything happens on this page; the state itself lives in [SteamStore], so the page can be rebuilt at any
 * moment (a rotation, a return to the launcher) and shows the same thing.
 */
class StoreTab(
    private val activity: Activity,
    private val ui: UiKit,
    private val body: LinearLayout,
    /** Opens the system's folder picker and hands the chosen folder (as a path) to the callback. */
    private val pickFolder: (onPicked: (File) -> Unit) -> Unit,
    /** Opens the window of downloads (the floating button's). */
    private val openDownloads: () -> Unit,
) {
    private var store = 0  // 0 Steam, 1 GOG, 2 Epic

    private var query = ""
    /** All the account's games are listed, those that cannot run here greyed out; else only those that may run. */
    private var showAll = false

    /** Listed: arm64, still being checked, or checked without a readable executable; with [showAll], every game. */
    private fun listed(l: SteamStore.Listing) = showAll || l == SteamStore.Listing.ARM || l == SteamStore.Listing.PENDING || l == SteamStore.Listing.UNKNOWN

    /** Greyed out in the list: cannot run here. */
    private fun greyed(l: SteamStore.Listing) = l == SteamStore.Listing.HIDDEN || l == SteamStore.Listing.NO_MAC
    private var listHost: LinearLayout? = null
    private var preparing = ""  // the game (store and id) whose file lists are being read for the install dialog
    private var gogWeb: android.webkit.WebView? = null  // GOG's sign-in page, kept while the tab is redrawn
    private var epicWeb: android.webkit.WebView? = null  // Epic's sign-in page, the same way

    private fun dp(v: Int): Int = (v * activity.resources.displayMetrics.density).toInt()
    private fun gb(bytes: Long): String = String.format(Locale.US, "%.1f", bytes / (1024.0 * 1024 * 1024)) + tr(" GB", " ГБ")
    private fun mb(bytes: Long): String = String.format(Locale.US, "%.1f", bytes / (1024.0 * 1024)) + tr(" MB", " МБ")
    private fun full(top: Int = 8) = ui.full(View(activity), top)

    /** Called when the tab is shown and whenever the screen comes back. */
    fun attach() {
        SteamStore.load(activity)
        GogStore.load(activity)
        EpicStore.load(activity)
        val redraw = { activity.runOnUiThread { if (!activity.isFinishing && !activity.isDestroyed) render() } }
        SteamStore.onChange = redraw
        val archRedraw = { activity.runOnUiThread { if (!activity.isFinishing && !activity.isDestroyed) { renderRows(); renderGogRows(); renderEpicRows(); renderCheckLine() } } }
        SteamStore.onArch = archRedraw
        GogStore.onArch = archRedraw
        GogStore.onChange = redraw
        EpicStore.onArch = archRedraw
        EpicStore.onChange = redraw
        render()
        // Which games run here is read from their files in the background, once a run of the app and after each
        // reading of the list (what was read is kept by file list, so this is quick when nothing changed).
        if (!checkStarted) {
            checkStarted = true
            if (SteamStore.updatedAt != 0L) SteamStore.checkProcessors(activity)
            if (GogStore.updatedAt != 0L) GogStore.checkProcessors(activity)
            if (EpicStore.updatedAt != 0L) EpicStore.checkProcessors(activity)
        }
    }

    fun detach() {
        SteamStore.onChange = null
        SteamStore.onArch = null
        GogStore.onChange = null
        GogStore.onArch = null
        EpicStore.onChange = null
        EpicStore.onArch = null
        // A preparation does not outlive its window: it is cancelled (its thread ends at the next step).
        prepCancel?.invoke()
    }

    /** The window is gone: the sign-in pages go with it (a WebView holds its Activity and a Chromium renderer). */
    fun destroy() {
        gogWeb?.let { w -> (w.parent as? android.view.ViewGroup)?.removeView(w); runCatching { w.destroy() } }
        gogWeb = null
        epicWeb?.let { w -> (w.parent as? android.view.ViewGroup)?.removeView(w); runCatching { w.destroy() } }
        epicWeb = null
    }

    fun render() {
        body.removeAllViews()
        body.addView(header())
        body.addView(ui.segmented(listOf("Steam", "GOG", "Epic"), store) { i -> store = i; render() }.first,
            LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = dp(if (ui.landscape) 8 else 14); bottomMargin = dp(12)
            })
        if (store == 1) { renderGog(); return }
        if (store == 2) { renderEpic(); return }
        SteamStore.error?.let { body.addView(errorCard(it, "Steam") { SteamStore.recentLog() }, ui.panelLp()) }
        when (SteamStore.auth) {
            SteamStore.Auth.SIGNED_IN -> renderLibrary()
            SteamStore.Auth.SIGNED_OUT -> renderSignIn()
            SteamStore.Auth.BUSY -> renderWait(SteamStore.busyText, null)
            SteamStore.Auth.WAIT_APP -> renderWait(tr("Approve the sign-in in the Steam app on your phone, then come back here.",
                "Подтвердите вход в приложении Steam на телефоне и вернитесь сюда."), tr("Steam is waiting", "Steam ждёт подтверждения"))
            SteamStore.Auth.NEED_CODE -> renderCode()
            SteamStore.Auth.QR -> renderQr()
        }
    }

    /**
     * The top of the tab: the title with the account's name under it, and at the right the account's actions as
     * icons (read the list again, sign out). Signed out: a short description instead, and no icons.
     */
    private fun header(): View {
        val steam = store == 0
        val epic = store == 2
        val signedIn = when (store) { 0 -> SteamStore.auth == SteamStore.Auth.SIGNED_IN; 1 -> GogStore.auth == GogStore.Auth.SIGNED_IN; else -> EpicStore.auth == EpicStore.Auth.SIGNED_IN }
        val refreshing = when (store) { 0 -> SteamStore.refreshing; 1 -> GogStore.refreshing; else -> EpicStore.refreshing }
        val shop = when (store) { 0 -> "Steam"; 1 -> "GOG"; else -> "Epic Games" }
        val name = when (store) { 0 -> SteamStore.account; 1 -> GogStore.account; else -> EpicStore.account } ?: shop
        val sub = when {
            !signedIn -> tr("Your games that have a Mac build", "Ваши игры, у которых есть сборка для Mac")
            refreshing -> name + tr(" · reading the list…", " · читаю список…")
            else -> name
        }
        val row = LinearLayout(activity).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        row.addView(ui.screenTitle(tr("Store", "Магазины"), sub, compact = ui.landscape), LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        if (signedIn) {
            val refresh = ui.iconButton(Icon.REFRESH, if (refreshing) Ui.DIM else Ui.TEXT) {
                when (store) { 0 -> SteamStore.refresh(activity); 1 -> GogStore.refresh(activity); else -> EpicStore.refresh(activity) }
            }.apply {
                contentDescription = tr("Read the list again", "Обновить список")
                isEnabled = !refreshing
                // While the list is being read the icon turns.
                if (refreshing) {
                    val spin = android.animation.ObjectAnimator.ofFloat(this, "rotation", 0f, 360f).apply {
                        duration = 1100
                        repeatCount = android.animation.ValueAnimator.INFINITE
                        interpolator = android.view.animation.LinearInterpolator()
                        start()
                    }
                    // The tab is rebuilt at every change of the store's state: the animation ends with its icon
                    // instead of ticking on a removed view until the collector finds it.
                    addOnAttachStateChangeListener(object : View.OnAttachStateChangeListener {
                        override fun onViewAttachedToWindow(v: View) {}
                        override fun onViewDetachedFromWindow(v: View) { spin.cancel() }
                    })
                }
            }
            row.addView(refresh, LinearLayout.LayoutParams(dp(44), dp(44)).apply { leftMargin = dp(8) })
            if (steam) row.addView(ui.iconButton(Icon.SETTINGS, Ui.TEXT) { steamSettings() }.apply {
                contentDescription = tr("Steam settings", "Настройки Steam")
            }, LinearLayout.LayoutParams(dp(44), dp(44)).apply { leftMargin = dp(8) })
            row.addView(ui.iconButton(Icon.LOGOUT, Ui.DANGER) {
                AlertDialog.Builder(activity)
                    .setTitle(tr("Sign out of $shop?", "Выйти из $shop?"))
                    .setMessage(tr("The key of this device and the cached list are deleted. Installed games stay.",
                        "Ключ этого устройства и сохранённый список удаляются. Установленные игры остаются."))
                    .setPositiveButton(tr("Sign out", "Выйти")) { _, _ ->
                        if (steam) SteamStore.signOut(activity) else {
                            if (epic) EpicStore.signOut(activity) else GogStore.signOut(activity)
                            // The store's page remembers who signed in: forgotten too, so that another account can sign in.
                            runCatching { android.webkit.CookieManager.getInstance().removeAllCookies(null) }
                        }
                    }
                    .setNegativeButton(tr("Cancel", "Отмена"), null).show()
            }.apply { contentDescription = tr("Sign out", "Выйти") }, LinearLayout.LayoutParams(dp(44), dp(44)).apply { leftMargin = dp(8) })
        }
        return row
    }

    private fun errorCard(text: String, shop: String, details: () -> String): View {
        val p = ui.panel()
        p.addView(ui.header("", tr("That did not work", "Не получилось")))
        p.addView(ui.body(text, Ui.DANGER, 13f).apply { setTextIsSelectable(true) })
        p.addView(ui.ghost(tr("Details", "Подробности"), Ui.MUTED) {
            AlertDialog.Builder(activity).setTitle(shop).setMessage(details().ifEmpty { "-" }).setPositiveButton("OK", null).show()
        }, full(10))
        return p
    }

    // ---------------------------------------------------------------- signing in

    private fun renderSignIn() {
        val p = ui.panel()
        p.addView(ui.header("", tr("Sign in to Steam", "Вход в Steam")))
        p.addView(ui.label(tr("Account name", "Имя аккаунта"), top = 0))
        val name = ui.input(SteamStore.account ?: "", mono = false).apply {
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
        }
        p.addView(name)
        p.addView(ui.label(tr("Password", "Пароль")))
        val password = ui.input("", mono = false).apply { inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD }
        p.addView(password)
        p.addView(ui.primary(tr("Sign in", "Войти")) {
            val n = name.text.toString().trim()
            val pass = password.text.toString()
            if (n.isNotEmpty() && pass.isNotEmpty()) SteamStore.signInWithPassword(activity, n, pass)
        }, full(14))
        p.addView(ui.body(tr("The password goes to Steam over an encrypted connection and is not saved; the launcher keeps only " +
            "the key Steam issues for this device, until you sign out. Steam's agreement does not provide for third-party " +
            "clients: using one is at your own risk.",
            "Пароль уходит в Steam по шифрованному соединению и не сохраняется; лаунчер хранит только ключ, который Steam " +
                "выдаёт этому устройству, пока вы не выйдете. Соглашение Steam сторонние клиенты не предусматривает: " +
                "пользоваться таким — на ваш риск."), Ui.DIM, 12f))
        p.addView(ui.ghost(tr("With a QR code from another device", "По QR-коду с другого устройства"), Ui.MUTED) {
            SteamStore.signInWithQr(activity)
        }, full(12))
        body.addView(p, ui.panelLp())
    }

    private fun renderWait(text: String, title: String?) {
        val p = ui.panel()
        p.addView(ui.header("", title ?: tr("Sign in to Steam", "Вход в Steam")))
        p.addView(ui.body(text, Ui.TEXT, 14f))
        p.addView(ui.ghost(tr("Cancel", "Отмена"), Ui.MUTED) { SteamStore.cancelSignIn() }, full(14))
        body.addView(p, ui.panelLp())
    }

    private fun renderCode() {
        val p = ui.panel()
        p.addView(ui.header("", if (SteamStore.codeWasWrong) tr("That code did not fit, once more", "Код не подошёл, ещё раз") else tr("Steam Guard code", "Код Steam Guard")))
        p.addView(ui.body(if (SteamStore.codeMailedTo.isEmpty()) tr("The code the Steam app shows (Steam Guard).", "Код из приложения Steam (Steam Guard).")
            else tr("The code Steam mailed to ", "Код, который Steam отправил на ") + SteamStore.codeMailedTo))
        val field = ui.input("", mono = true).apply {
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
        }
        p.addView(field, full(10))
        p.addView(ui.row(
            ui.ghost(tr("Cancel", "Отмена"), Ui.MUTED) { SteamStore.cancelSignIn() },
            ui.primary(tr("Continue", "Продолжить")) { if (field.text.toString().isNotBlank()) SteamStore.submitCode(field.text.toString()) },
        ))
        body.addView(p, ui.panelLp())
    }

    private fun renderQr() {
        val p = ui.panel()
        p.addView(ui.header("", tr("Sign in with a QR code", "Вход по QR-коду")))
        // The address is not opened on this phone: the Steam app refuses a sign-in opened that way (tried, 0.1.34).
        p.addView(ui.body(tr("Scan the code with the Steam app on another device (Steam Guard → scan a QR code). The code is " +
            "replaced about every half minute; the page follows it.",
            "Отсканируйте код приложением Steam на другом устройстве (Steam Guard → сканировать QR-код). Код меняется " +
                "примерно раз в полминуты; страница обновляется сама.")))
        SteamStore.qrUrl?.let { QrCode.encode(it) }?.let { code ->
            val quiet = 4
            val side = code.size + 2 * quiet
            val bmp = Bitmap.createBitmap(side, side, Bitmap.Config.ARGB_8888)
            bmp.eraseColor(Color.WHITE)
            for (y in code.indices) for (x in code.indices) if (code[y][x]) bmp.setPixel(x + quiet, y + quiet, Color.BLACK)
            val px = dp(210)
            p.addView(ImageView(activity).apply { setImageBitmap(Bitmap.createScaledBitmap(bmp, px, px, false)) },
                LinearLayout.LayoutParams(px, px).apply { topMargin = dp(14); gravity = Gravity.CENTER_HORIZONTAL })
        }
        p.addView(ui.ghost(tr("Back to the name and password", "Назад к логину и паролю"), Ui.MUTED) { SteamStore.cancelSignIn() }, full(14))
        body.addView(p, ui.panelLp())
    }

    // ---------------------------------------------------------------- the library of the store

    private fun renderLibrary() {
        val games = SteamStore.games
        val arm = games.count { SteamStore.processorOf(it) == SteamSession.MAC_ARM }
        if (SteamStore.updatedAt == 0L) {
            if (!SteamStore.refreshing && SteamStore.error == null) SteamStore.refresh(activity)
            val wait = ui.panel()
            wait.addView(ui.body(if (SteamStore.refreshing) tr("Reading the list of your games from Steam…", "Читаю список ваших игр из Steam…")
                else tr("The list has not been read yet.", "Список ещё не читался."), Ui.TEXT, 14f))
            body.addView(wait, ui.panelLp())
            return
        }
        val list = ui.panel()
        val search = ui.input(query, mono = false).apply {
            hint = tr("Search by name", "Поиск по названию")
            setHintTextColor(Ui.DIM)
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
            addTextChangedListener(object : TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
                override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {}
                override fun afterTextChanged(s: Editable?) {
                    val q = s?.toString() ?: ""
                    if (q != query) { query = q; renderRows() }
                }
            })
        }
        list.addView(search)
        list.addView(ui.body(tr("With a Mac build: ${games.size} of ${SteamStore.gamesOnAccount} games · marked for Apple silicon: $arm · updated ",
            "Со сборкой для Mac: ${games.size} из ${SteamStore.gamesOnAccount} игр · помечены под Apple silicon: $arm · обновлено ") +
            SimpleDateFormat("d MMM, HH:mm", Locale.getDefault()).format(Date(SteamStore.updatedAt)), Ui.DIM, 12f).apply { setPadding(0, dp(10), 0, 0) })
        checkHost = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        list.addView(checkHost)
        listHost = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        list.addView(listHost)
        body.addView(list, ui.panelLp())
        renderCheckLine()
        renderRows()
    }

    private var checkHost: LinearLayout? = null

    /**
     * Only games that can run here are listed: those marked for Apple silicon and those whose executable was found to
     * hold arm64; games not checked yet are listed with "checking…" until the background check (which reads each
     * game's file list and the start of its executable) says; Intel-only ones are hidden. This line says how many of
     * each, and how far the check is.
     */
    private fun renderCheckLine() {
        val host = checkHost ?: return
        host.removeAllViews()
        val steam = store == 0
        val listings = when (store) {
            0 -> SteamStore.games.map { SteamStore.listingOf(it) }
            1 -> GogStore.games.map { GogStore.listingOf(it) }
            else -> EpicStore.games.map { EpicStore.listingOf(it) }
        }
        val shown = listings.count { it == SteamStore.Listing.ARM }
        val pending = listings.count { it == SteamStore.Listing.PENDING }
        val unknown = listings.count { it == SteamStore.Listing.UNKNOWN }
        val intel = listings.count { it == SteamStore.Listing.HIDDEN }
        // Steam and GOG keep only games marked for Mac: the others are the rest of the account.
        val noMac = when (store) {
            0 -> (SteamStore.gamesOnAccount - SteamStore.games.size).coerceAtLeast(0)
            1 -> (GogStore.gamesOnAccount - GogStore.games.size).coerceAtLeast(0)
            else -> listings.count { it == SteamStore.Listing.NO_MAC }
        }
        val mac = listings.size - listings.count { it == SteamStore.Listing.NO_MAC }
        host.addView(ui.body(tr("Mac: $mac · no Mac: $noMac · Intel-only: $intel", "Mac: $mac · без Mac: $noMac · только Intel: $intel"), Ui.TEXT, 12.5f)
            .apply { setPadding(0, dp(6), 0, 0) })
        host.addView(ui.body(tr("arm64: $shown · being checked: $pending · processor not known: $unknown",
            "arm64: $shown · проверяются: $pending · архитектура неизвестна: $unknown"), Ui.DIM, 12f)
            .apply { setPadding(0, dp(2), 0, 0) })
        // Everything the account has, the games that cannot run here greyed out with why.
        host.addView(ui.ghost(if (showAll) tr("Only games that can run", "Только подходящие игры") else tr("Show all games", "Показать все игры"), Ui.MUTED) {
            showAll = !showAll
            renderCheckLine()
            when (store) { 0 -> renderRows(); 1 -> renderGogRows(); else -> renderEpicRows() }
        }, full(8))
        val running = when (store) { 0 -> SteamStore.archRunning; 1 -> GogStore.archRunning; else -> EpicStore.archRunning }
        when {
            running -> {
                val done = when (store) { 0 -> SteamStore.archDone; 1 -> GogStore.archDone; else -> EpicStore.archDone }
                val total = when (store) { 0 -> SteamStore.archTotal; 1 -> GogStore.archTotal; else -> EpicStore.archTotal }
                host.addView(ui.body(tr("Checking which games have an arm64 build: $done of $total…",
                    "Проверяю, у каких игр есть версия для arm64: $done из $total…"), Ui.TEXT, 12.5f).apply { setPadding(0, dp(8), 0, 0) })
                host.addView(ui.ghost(tr("Stop", "Остановить"), Ui.MUTED) { when (store) { 0 -> SteamStore.stopProcessorCheck(); 1 -> GogStore.stopProcessorCheck(); else -> EpicStore.stopProcessorCheck() } }, full(8))
            }
            pending > 0 -> host.addView(ui.ghost(tr("Check $pending games now", "Проверить $pending игр сейчас"), Ui.MUTED) {
                when (store) { 0 -> SteamStore.checkProcessors(activity); 1 -> GogStore.checkProcessors(activity); else -> EpicStore.checkProcessors(activity) }
            }, full(8))
        }
    }

    /**
     * The library's installations as the store tabs see them, after giving the [store]'s earlier ones (from before
     * 0.2.17) their store id ([GameLibrary.migrateStoreAppIds]; [candidates]: the store's games, id and folder).
     */
    private fun installedRecs(store: String, candidates: List<Pair<String, String>>): List<StoreInstalls.Rec> = runCatching {
        GameLibrary.storeRecs(GameLibrary.migrateStoreAppIds(activity, store, candidates))
    }.getOrDefault(emptyList())

    private fun renderRows() {
        val host = listHost ?: return
        host.removeAllViews()
        val q = query.trim().lowercase()
        val all = SteamStore.games.filter { listed(SteamStore.listingOf(it)) && (q.isEmpty() || it.name.lowercase().contains(q)) }
        if (all.isEmpty()) {
            host.addView(ui.body(if (q.isEmpty()) tr("No such games on the account.", "Таких игр на аккаунте нет.")
                else tr("Nothing found for “$query”.", "По запросу «$query» ничего не найдено."), Ui.MUTED, 13f).apply { setPadding(0, dp(14), 0, dp(4)) })
            return
        }
        val installDir = DmgInstallUi.defaultInstallDir(activity)
        val installed = installedRecs("steam", SteamStore.games.map { it.appId.toString() to StoreJob.folderFor(installDir, it.name, "Steam ${it.appId}").absolutePath })
        for (g in all.take(MAX_ROWS)) {
            // What the game's own executable says wins over the publisher's declaration, and is marked as checked.
            val checked = SteamStore.verifiedProcessor(g)
            val wrapper = SteamStore.wrapperOf(g)
            val listing = SteamStore.listingOf(g)
            val processor = when {
                wrapper != null -> wrapperMark(wrapper)
                checked == SteamSession.MAC_ARM -> tr("arm64 · checked", "arm64 · проверено")
                listing == SteamStore.Listing.HIDDEN -> tr("Intel only", "только Intel")
                listing == SteamStore.Listing.UNKNOWN -> tr("Mac (processor not known)", "Mac (архитектура неизвестна)")
                g.macProcessor == SteamSession.MAC_ARM -> "Apple silicon"
                SteamStore.archRunning -> tr("Mac, checking…", "Mac, проверка…")
                else -> tr("processor not checked yet", "процессор ещё не проверен")
            }
            host.addView(ui.divider(), LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)).apply { topMargin = dp(10) })
            host.addView(row("steam", g.appId.toString(), g.name, "$processor · " + (if (g.macBytes > 0) gb(g.macBytes) else tr("size not known", "размер неизвестен")),
                wrapper == null && listing == SteamStore.Listing.ARM, listOfNotNull(g.pictureUrl),
                StoreJob.folderFor(installDir, g.name, "Steam ${g.appId}"), installed, greyed = greyed(listing),
                manage = if (SteamStore.addOnsOf(g).any { it.second > 0 } || SteamStore.languagesOf(g).isNotEmpty()) ({ chooseParts(g, null) }) else null) { chooseParts(g, null) })
        }
        if (all.size > MAX_ROWS) host.addView(ui.body(tr("${all.size - MAX_ROWS} more: narrow the search to see them.",
            "Ещё ${all.size - MAX_ROWS}: уточните поиск, чтобы увидеть."), Ui.DIM, 12f).apply { setPadding(0, dp(12), 0, 0) })
    }

    /** A game of a store's list: its picture, name, a quiet line, and one icon for what can be done with it. */
    private fun row(shop: String, id: String, name: String, sub: String, bright: Boolean, pictures: List<String>, folder: File,
                    installed: List<StoreInstalls.Rec>, greyed: Boolean = false, manage: (() -> Unit)? = null, install: () -> Unit): View {
        val texts = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        texts.addView(TextView(activity).apply {
            text = name
            setTextColor(Ui.TEXT)
            textSize = 15f
            typeface = Ui.MEDIUM
        })
        texts.addView(ui.body(sub, if (bright) Ui.MUTED else Ui.DIM, 12.5f).apply { setPadding(0, dp(2), 0, 0) })
        val key = "${shop}_$id"
        // Installed by this store only: the same game installed from another store is not this tab's (StoreInstalls).
        val here = StoreInstalls.isInstalled(installed, shop, id, folder.absolutePath)
        val mine = StoreJob.find(shop, id) != null
        // One icon, 44 dp to hit: install; in the downloads (opens their window); installed.
        val action: View = when {
            mine -> ui.iconButton(Icon.DOWNLOAD, Ui.ACCENT) { openDownloads() }.apply {
                background = RoundDrawable(Ui.ACCENT_SOFT, Ui.ACCENT, dp(1).toFloat(), dp(22).toFloat())
                contentDescription = tr("In downloads", "В загрузках")
            }
            // Installed. Where the game has add-ons or language packs, a touch opens their choice (what is missing is downloaded).
            here -> ui.iconButton(Icon.CHECK, Ui.OK, filled = manage != null) { manage?.invoke() }.apply {
                isClickable = manage != null
                contentDescription = if (manage != null) tr("Installed; add-ons and language", "Установлена; дополнения и язык") else tr("Installed", "Установлена")
            }
            else -> ui.iconButton(Icon.DOWNLOAD, if (preparing == key) Ui.DIM else Ui.TEXT) { install() }.apply {
                // A game that cannot run here is not offered for installing.
                isEnabled = preparing.isEmpty() && !greyed
                alpha = if (isEnabled || preparing == key) 1f else 0.4f
                contentDescription = tr("Install", "Установить")
            }
        }
        return LinearLayout(activity).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, dp(10), 0, 0)
            if (greyed) alpha = 0.45f
            addView(StoreArt.view(activity, key, pictures, dp(ART_W), dp(ART_H), dp(8).toFloat()),
                LinearLayout.LayoutParams(dp(ART_W), dp(ART_H)).apply { rightMargin = dp(12) })
            addView(texts, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            addView(action, LinearLayout.LayoutParams(dp(44), dp(44)).apply { leftMargin = dp(10) })
        }
    }

    // ---------------------------------------------------------------- installing

    /** The reasons an installation cannot be prepared, in words for the player; what is not known is shown as it is. */
    private fun plain(why: String?): String = when {
        why == null -> "?"
        why.contains("no macOS depot") || why.contains("no files to download") && why.contains("no public manifest") ->
            tr("The store has no files of this game for Mac.", "В магазине нет файлов этой игры под Mac.")
        why.contains("not owned") -> tr("The account has no licence for the Mac files of this game.", "У аккаунта нет лицензии на файлы этой игры под Mac.")
        why.contains("GOG has no Mac build") || why.contains("no public Mac build") ->
            tr("GOG has no Mac build of this game that can be installed file by file (only an installer package, or none).",
                "У GOG нет сборки этой игры под Mac, которую можно поставить по файлам (только пакет-установщик или ничего).")
        why.contains("Epic has no Mac build") -> tr("Epic has no Mac build of this game.", "У Epic нет сборки этой игры под Mac.")
        why.contains("old JSON form") -> tr("This game's Mac build is described in an old form this version cannot read yet.",
            "Сборка этой игры под Mac описана в старом формате, который эта версия пока не читает.") + "\n\n$why"
        why.contains("two files differ only in case") -> tr("The game has files whose names differ only in the case of letters; the phone's storage cannot hold both.",
            "В игре есть файлы, чьи имена различаются только регистром букв; память телефона не может хранить оба.") + "\n\n$why"
        else -> why
    }

    private fun folderUsable(parent: File): Boolean {
        val why = DmgInstallUi.folderProblem(parent) ?: return true
        AlertDialog.Builder(activity).setTitle(tr("This folder cannot be used", "Эту папку использовать нельзя"))
            .setMessage("${parent.absolutePath}: $why").setPositiveButton("OK", null).show()
        return false
    }

    // ---------------------------------------------------------------- the preparation window

    /** Cancels the preparation whose window is open (also when the tab goes away); null when none is. */
    private var prepCancel: (() -> Unit)? = null

    private fun stageText(p: StorePrep): String = when (p.stage) {
        StorePrep.Stage.CONNECT -> tr("Connecting to the store…", "Соединяюсь с магазином…")
        StorePrep.Stage.FILE_LISTS -> tr("Getting the list of files…", "Получаю список файлов…") +
            if (p.total > 1) tr(" ${p.done} of ${p.total} parts", " частей: ${p.done} из ${p.total}") else ""
        StorePrep.Stage.PROCESSOR -> tr("Checking whether there is an arm64 build…", "Проверяю, есть ли версия для arm64…")
        StorePrep.Stage.EXISTING -> if (p.total > 0) tr("Checking already downloaded files: ${p.done} of ${p.total}…",
            "Проверяю уже скачанные файлы: ${p.done} из ${p.total}…") else tr("Checking already downloaded files…", "Проверяю уже скачанные файлы…")
        StorePrep.Stage.ROOM -> tr("Calculating the space needed…", "Считаю место…")
    }

    /**
     * The window over the screen while a download is prepared: a spinner, the game, the stage in words with its
     * numbers, and Cancel. Nothing behind it can be touched; a touch outside does nothing; Back is Cancel. Cancel
     * stops the preparation at its next step (the journal keeps whatever was found of the files already there).
     */
    private fun prepWindow(name: String, prep: StorePrep, onCancel: () -> Unit): Dialog {
        val body = ui.panel()
        body.addView(ui.header("", name))
        val text = ui.body("", Ui.TEXT, 14f)
        val line = LinearLayout(activity).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(ProgressBar(activity).apply {
                isIndeterminate = true
                indeterminateTintList = ColorStateList.valueOf(Ui.ACCENT)
            }, LinearLayout.LayoutParams(dp(28), dp(28)))
            addView(text, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply { leftMargin = dp(14) })
        }
        body.addView(line, full(4))
        body.addView(ui.ghost(tr("Cancel", "Отмена"), Ui.MUTED) { onCancel() }, full(16))
        val dialog = Dialog(activity).apply {
            requestWindowFeature(android.view.Window.FEATURE_NO_TITLE)
            setContentView(FrameLayout(activity).apply {
                setPadding(dp(16), dp(16), dp(16), dp(16))
                addView(body, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
            })
            window?.apply {
                setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
                setLayout(minOf(activity.resources.displayMetrics.widthPixels, dp(480)), ViewGroup.LayoutParams.WRAP_CONTENT)
                setGravity(Gravity.CENTER)
            }
            setCancelable(false)
            setCanceledOnTouchOutside(false)
            setOnKeyListener { _, code, e ->
                if (code == KeyEvent.KEYCODE_BACK) { if (e.action == KeyEvent.ACTION_UP) onCancel(); true } else false
            }
        }
        val posted = java.util.concurrent.atomic.AtomicBoolean(false)
        fun update() { text.text = stageText(prep) }
        // The stages report from worker threads, the check of files once a file: one redraw waits at a time.
        prep.onChange = {
            if (posted.compareAndSet(false, true)) activity.runOnUiThread { posted.set(false); if (dialog.isShowing) update() }
        }
        update()
        dialog.show()
        return dialog
    }

    /**
     * Prepares a download behind the preparation window: [run] starts the store's preparation with the [StorePrep]
     * and a callback; the window closes when it ends (then [prepared] shows the install dialog or why there is none),
     * or at once on Cancel. A second preparation is not started while one runs.
     */
    private fun withPrepWindow(key: String, name: String, logTag: String, run: (StorePrep, (Boolean, String?, () -> Unit) -> Unit) -> Unit) {
        if (preparing.isNotEmpty()) return
        preparing = key
        renderRows(); renderGogRows(); renderEpicRows()
        val prep = StorePrep { StoreLog.i(logTag, it) }
        var dialog: Dialog? = null
        val cancel = {
            if (!prep.cancelled) {
                StoreLog.i(logTag, "prepare: $name: Cancel pressed")
                prep.cancel()
            }
            prepCancel = null
            dialog?.dismiss()
            preparing = ""
            if (!activity.isFinishing && !activity.isDestroyed) { renderRows(); renderGogRows(); renderEpicRows() }
        }
        prepCancel = cancel
        dialog = prepWindow(name, prep) { cancel() }
        run(prep) { ok, why, show ->
            activity.runOnUiThread {
                if (prep.cancelled) return@runOnUiThread
                prepCancel = null
                runCatching { dialog.dismiss() }
                prepared(ok, why, show)
            }
        }
    }

    /** What a store's "prepare" gives back, on the main thread: the install dialog, or why there is none. */
    private fun prepared(ok: Boolean, why: String?, show: () -> Unit) {
        activity.runOnUiThread {
            preparing = ""
            if (activity.isFinishing || activity.isDestroyed) return@runOnUiThread
            renderRows()
            renderGogRows()
            renderEpicRows()
            if (!ok) AlertDialog.Builder(activity).setTitle(tr("Cannot be installed", "Установить не получится"))
                .setMessage(plain(why)).setPositiveButton("OK", null).show()
            else show()
        }
    }

    /** Steam's names of languages for the phone's language; the game itself is English. */
    private fun systemLanguage(): String = when (Locale.getDefault().language) {
        "ru" -> "russian"; "uk" -> "ukrainian"; "de" -> "german"; "fr" -> "french"; "it" -> "italian"; "pl" -> "polish"; "ja" -> "japanese"
        "ko" -> "koreana"; "tr" -> "turkish"; "cs" -> "czech"; "hu" -> "hungarian"; "nl" -> "dutch"; "sv" -> "swedish"; "th" -> "thai"
        "es" -> if (Locale.getDefault().country in setOf("ES", "")) "spanish" else "latam"
        "pt" -> if (Locale.getDefault().country == "BR") "brazilian" else "portuguese"
        "zh" -> if (Locale.getDefault().country in setOf("TW", "HK")) "tchinese" else "schinese"
        else -> ""
    }

    /**
     * Before a game with add-ons or language packs is installed: which of them to take. The choice is kept for the
     * game; the same window, opened for an installed game, downloads what was added to it.
     */
    private fun chooseParts(game: SteamSession.Game, into: File?) {
        val addOns = SteamStore.addOnsOf(game)
        val languages = SteamStore.languagesOf(game)
        if (addOns.none { it.second > 0 } && languages.isEmpty()) { askInstall(game, into); return }
        val saved = activity.getSharedPreferences("machlator_steam", android.content.Context.MODE_PRIVATE).contains("choice_${game.appId}")
        val before = SteamStore.choiceFor(activity, game)
        val picked = HashSet<Int>(if (saved) before.addOns.map { it.appId } else addOns.filter { it.second > 0 }.map { it.first.appId })
        var language = if (saved) before.language else systemLanguage().takeIf { it in languages } ?: ""
        val content = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(22), dp(6), dp(22), 0)
        }
        val withFiles = addOns.filter { it.second > 0 }
        if (withFiles.isNotEmpty()) {
            content.addView(ui.label(tr("Add-ons you own", "Ваши дополнения"), top = 4))
            for ((a, bytes) in withFiles) content.addView(ui.check(a.name, gb(bytes), a.appId in picked) { on -> if (on) picked += a.appId else picked -= a.appId })
        }
        val inside = addOns.filter { it.second == 0L }
        if (inside.isNotEmpty()) content.addView(ui.body(tr("Part of the game itself (no files of their own for Mac): ", "Входят в саму игру (своих файлов под Mac нет): ") +
            inside.joinToString(", ") { it.first.name }, Ui.DIM, 12f))
        if (languages.isNotEmpty()) {
            content.addView(ui.label(tr("Language pack", "Языковой пакет")))
            val options = listOf(tr("English only", "Только английский")) + languages
            content.addView(ui.select(options, (languages.indexOf(language) + 1).coerceAtLeast(0)) { i -> language = if (i == 0) "" else languages[i - 1] }.first)
        }
        content.addView(ui.body(tr("What you add later is downloaded on top of the installed game. Files of an add-on you untick are not deleted.",
            "То, что добавите позже, докачается поверх установленной игры. Файлы дополнения, с которого сняли галочку, не удаляются."), Ui.DIM, 12f))
        AlertDialog.Builder(activity)
            .setTitle(game.name)
            .setView(android.widget.ScrollView(activity).apply { addView(content) })
            .setNegativeButton(tr("Cancel", "Отмена"), null)
            .setPositiveButton(tr("Next", "Далее")) { _, _ ->
                SteamStore.saveChoice(activity, game, SteamDownload.Choice(addOns.map { it.first }.filter { it.appId in picked }, language))
                askInstall(game, into)
            }
            .show()
    }

    /** Reads the game's file lists, looks at its executable, then asks before anything is downloaded. */
    private fun askInstall(game: SteamSession.Game, into: File?) {
        val parent = into ?: DmgInstallUi.defaultInstallDir(activity)
        if (preparing.isNotEmpty() || !folderUsable(parent)) return
        // The network first (its question, if any), then the preparation window: never two windows at once.
        StoreNet.gate(activity, game.name, go = {
            withPrepWindow("steam_${game.appId}", game.name, "MLR_STEAM") { prep, done ->
                SteamStore.prepare(activity, game, parent, prep) { p, why ->
                    done(p != null, why) {
                        confirmInstall(game.name, p!!.plan, p.exe, p.wrapper, p.room, p.free, p.remaining,
                            tr("A game protected by Steam's DRM wrapper will download but not start; the wrapper is not removed.",
                                "Игра, защищённая обёрткой Steam DRM, загрузится, но не запустится; обёртка не снимается."),
                            start = { SteamStore.start(activity, p) }, another = { askInstall(game, it) })
                    }
                }
            }
        }, waitForWifi = {
            StoreJob.enqueueWaiting(activity, "steam", game.appId.toString(), game.name, StoreJob.folderFor(parent, game.name, "Steam ${game.appId}"))
            renderRows()
        })
    }

    private fun askInstallGog(game: GogSession.Game, into: File?) {
        val parent = into ?: DmgInstallUi.defaultInstallDir(activity)
        if (preparing.isNotEmpty() || !folderUsable(parent)) return
        StoreNet.gate(activity, game.title, go = {
            withPrepWindow("gog_${game.id}", game.title, "MLR_GOG") { prep, done ->
                GogStore.prepare(activity, game, parent, prep) { p, why ->
                    done(p != null, why) {
                        confirmInstall(game.title, p!!.plan, p.exe, p.wrapper, p.room, p.free, p.remaining, "",
                            start = { GogStore.start(activity, p) }, another = { askInstallGog(game, it) })
                    }
                }
            }
        }, waitForWifi = {
            StoreJob.enqueueWaiting(activity, "gog", game.id, game.title, StoreJob.folderFor(parent, game.title, "GOG ${game.id}"))
            renderGogRows()
        })
    }

    /** How a Windows game in a wrapper is marked in the lists. */
    private fun wrapperMark(kind: String): String =
        tr("Windows game in a $kind wrapper: will not run", "Windows-игра в обёртке $kind: не запустится")

    private fun confirmInstall(title: String, plan: StoreDownload.Plan, exe: StoreDownload.Executable?, wrapper: WrapperCheck.Found?,
                               room: Long, free: Long, remaining: Long,
                               storeNote: String, start: () -> Unit, another: (File) -> Unit) {
        val content = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(22), dp(6), dp(22), 0)
        }
        fun line(text: String, color: Int = Ui.MUTED) = content.addView(TextView(activity).apply {
            this.text = text
            setTextColor(color)
            textSize = 13.5f
            setLineSpacing(0f, 1.15f)
            setPadding(0, dp(6), 0, 0)
        })
        val arm = exe?.info?.hasArm64 == true && wrapper == null
        when {
            // A second check beside the executable's: an arm64 executable may be the wrapper itself.
            wrapper != null -> line(tr("A Windows game in an ${wrapper.kind} wrapper (or Cider / Wine): Machlator will not run it. " +
                "Found: ${wrapper.evidence.joinToString("; ")}",
                "Windows-игра в обёртке ${wrapper.kind} (или Cider / Wine): Machlator её не запустит. Найдено: ${wrapper.evidence.joinToString("; ")}"), Ui.DANGER)
            exe == null -> line(tr("The game's executable was not found among its files, so its processor could not be checked.",
                "Исполняемый файл игры среди её файлов не найден: проверить процессор не удалось."), Ui.WARN)
            !exe.info.isMachO -> line(tr("The main executable is not a Mac program (${exe.path}).", "Главный исполняемый файл — не программа для Mac (${exe.path})."), Ui.WARN)
            // Only arm64 matters here: what else the file holds is in the log, not on the screen (the player's remark).
            arm -> line(tr("Processor: arm64 — fits.", "Процессор: arm64 — подходит."), Ui.TEXT)
            else -> line(tr("This build is for ${exe.info.describe()} only: it will NOT run here. Downloading it makes no sense.",
                "Эта сборка только под ${exe.info.describe()}: здесь она НЕ запустится. Загружать её нет смысла."), Ui.DANGER)
        }
        line(tr("Size: ", "Размер: ") + gb(plan.bytes) + tr(", ${plan.files.size} files", ", файлов: ${plan.files.size}"))
        if (remaining < plan.bytes) line(tr("Already downloaded: ", "Уже загружено: ") + gb(plan.bytes - remaining))
        line(tr("Into: ", "Куда: ") + plan.dest.absolutePath)
        val enough = remaining == 0L || free >= room
        line(tr("Room needed: ", "Нужно места: ") + gb(room) + tr(", free: ", ", свободно: ") + gb(free), if (enough) Ui.MUTED else Ui.DANGER)
        if (!enough) line(tr("Not enough room: free ${gb(room - free)} more, or choose another folder.",
            "Места не хватает: освободите ещё ${gb(room - free)} или выберите другую папку."), Ui.DANGER)
        if (plan.leftOut.isNotEmpty()) line(tr("Not downloaded (language packs, add-ons, parts not owned): ",
            "Не загружается (языковые пакеты, дополнения, части без лицензии): ") + plan.leftOut.joinToString("; "), Ui.DIM)
        if (plan.links.isNotEmpty()) line(tr("Links inside the game made as copies: ${plan.links.size} (${mb(plan.linkBytes)}).",
            "Ссылок внутри игры, которые станут копиями: ${plan.links.size} (${mb(plan.linkBytes)})."), Ui.DIM)
        if (plan.skippedLinks.isNotEmpty()) line(tr("Links that cannot be followed and are left out: ", "Ссылки, которые пройти нельзя, пропускаются: ") +
            plan.skippedLinks.take(4).joinToString("; "), Ui.WARN)
        line(tr("Keep the launcher open while it downloads: the download is paused when the app is closed and continues from " +
            "where it stopped.", "Загрузка идёт и при свёрнутом лаунчере (уведомление показывает ход); если приложение закрыть совсем, " +
            "она встаёт на паузу и продолжается с того же места.") + (if (storeNote.isEmpty()) "" else " $storeNote"), Ui.DIM)
        val b = AlertDialog.Builder(activity)
            .setTitle(title)
            .setView(android.widget.ScrollView(activity).apply { addView(content) })
            .setNegativeButton(tr("Cancel", "Отмена"), null)
            .setNeutralButton(tr("Another folder…", "Другая папка…")) { _, _ -> pickFolder { chosen -> another(chosen) } }
        if (enough) b.setPositiveButton(if (arm || (exe == null && wrapper == null)) tr("Download", "Загрузить") else tr("Download anyway", "Всё равно скачать")) { _, _ ->
            // The download's notification needs the player's leave on Android 13 and later; the download works without it.
            if (activity.checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS) != android.content.pm.PackageManager.PERMISSION_GRANTED)
                runCatching { activity.requestPermissions(arrayOf(android.Manifest.permission.POST_NOTIFICATIONS), 0) }
            start()
        }
        b.show()
    }

    // ---------------------------------------------------------------- Steam's settings

    /**
     * The Steam settings window, in the style of the downloads window: for now the download region. A region is the
     * cell id asked for with the list of content servers. The regions and their names are Steam's own list (the one its
     * desktop client offers, read from app 7's description: [SteamRegions]); until it was read once, the regions Steam's
     * server lists named so far are shown by number.
     */
    private fun steamSettings() {
        val body = ui.panel()
        body.addView(ui.header("", tr("Steam settings", "Настройки Steam")))
        body.addView(ui.label(tr("Download region", "Регион загрузки"), top = 0))
        val logon = SteamStore.logonRegion(activity)
        val named = SteamRegions.sorted(SteamStore.namedRegions(activity), L10n.russian)
        val nameOf = named.associate { it.cell to it.name(L10n.russian) }
        fun label(cell: Int) = nameOf[cell] ?: tr("Region $cell", "Регион $cell")
        val chosen = SteamStore.region(activity)
        val options = ArrayList<String>()
        val cells = ArrayList<Int>()
        options += tr("Automatic", "Автоматически") + if (logon != 0) " (${label(logon)})" else ""
        cells += 0
        if (named.isNotEmpty()) {
            for (r in named) {
                options += r.name(L10n.russian) + if (r.cell == logon) tr(" · Steam's choice", " · выбор Steam") else ""
                cells += r.cell
            }
        } else {
            for (r in SteamStore.regions(activity)) {
                options += label(r.cell) + (if (r.cell == logon) tr(" · Steam's choice", " · выбор Steam") else "")
                cells += r.cell
            }
        }
        // A region chosen earlier keeps showing as chosen, also when Steam's list no longer has it.
        if (chosen != 0 && chosen !in cells) { options += label(chosen); cells += chosen }
        body.addView(ui.select(options, cells.indexOf(chosen).coerceAtLeast(0)) { i -> SteamStore.setRegion(activity, cells[i]) }.first)
        body.addView(ui.body(tr("Steam serves files from servers in many regions. “Automatic” is the region Steam gives this phone " +
            "when it signs in. The list is Steam's own, as in its desktop client. The choice applies to new downloads and to " +
            "continued ones. When the chosen region keeps failing, servers of any region are used.",
            "Steam раздаёт файлы с серверов во многих регионах. «Автоматически» — регион, который Steam назначает телефону " +
                "при входе. Список — тот же, что в настольном клиенте Steam. Выбор действует для новых и продолжаемых загрузок. " +
                "Если выбранный регион раз за разом не отвечает, используются серверы любых регионов."), Ui.DIM, 12f))

        // The account's online status (user, 2026-12-08: here, not in the store's header): what friends see while Steam
        // for games (the host) is signed in; a change applies at once when it is.
        body.addView(ui.label(tr("Online status", "Статус в сети"), top = 18))
        val personas = SteamHost.PERSONAS
        val personaNow = personas.indexOfFirst { it.state == SteamHost.personaState(activity) }.coerceAtLeast(0)
        body.addView(ui.select(personas.map { it.label }, personaNow) { i ->
            SteamHost.setPersonaState(activity, personas[i].state)
        }.first)
        body.addView(ui.body(tr("Friends see it while Steam for games is running (a game started with Steam).",
            "Друзья видят его, пока работает Steam для игр (игра запущена со Steam)."), Ui.DIM, 12f))

        // Steam for games (Steamworks): Valve's client for Android, downloaded from Valve, and the host signed in with it.
        body.addView(ui.label(tr("Steam for games", "Steam для игр"), top = 18))
        val runtimeLine = ui.body("", Ui.TEXT, 13f)
        val hostLine = ui.body("", Ui.MUTED, 12.5f)
        val actions = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        body.addView(runtimeLine)
        body.addView(hostLine)
        body.addView(actions)
        // The host signs in when the app starts (SteamHost.startWithApp), unless switched off here (user, 2026-12-10).
        body.addView(ui.toggle(tr("Sign in to Steam when the app starts", "Входить в Steam при запуске приложения"),
            tr("With the Steam client downloaded, a game started with Steam finds Steam ready. Off: Steam signs in when such a game starts.",
                "Если клиент Steam скачан, игра со Steam сразу найдёт его готовым. Выкл.: вход происходит при запуске такой игры."),
            SteamHost.autoSignIn(activity)) { on ->
            SteamHost.setAutoSignIn(activity, on)
            if (on) SteamHost.startWithApp(activity)
        }.first, full(10))
        body.addView(ui.body(tr("Games that use Steamworks (achievements, friends, multiplayer through Steam) can start in “Steam” " +
            "mode, chosen on the game's screen. The client is Valve's own for Android, about 18 MB, downloaded from Valve's server " +
            "on this phone and signed in with your Steam session here; no password is asked again. Games stay offline when it is not used.",
            "Игры со Steamworks (достижения, друзья, сетевая игра через Steam) можно запускать в режиме «Steam» — выбирается на " +
                "экране игры. Клиент — собственный Android-клиент Valve, около 18 МБ, скачивается с сервера Valve на этот телефон " +
                "и входит с вашей сессией Steam отсюда; пароль заново не спрашивается. Без него игры работают офлайн."), Ui.DIM, 12f))
        fun fillSteamRuntime() {
            val installed = SteamRuntime.installedVersion(activity)
            val avail = SteamRuntime.available
            runtimeLine.text = when {
                SteamRuntime.busy != null -> SteamRuntime.busy + if (SteamRuntime.progress > 0f) " ${(SteamRuntime.progress * 100).toInt()}%" else ""
                installed != null -> tr("Steam client $installed installed", "Клиент Steam $installed установлен") +
                    (if (avail != null && avail.version != installed) tr(" · update ${avail.version} available", " · есть обновление ${avail.version}") else "")
                else -> tr("Steam client not downloaded", "Клиент Steam не скачан")
            } + (SteamRuntime.lastError?.let { "\n" + tr("Error: ", "Ошибка: ") + it } ?: "")
            hostLine.text = tr("Steam host: ", "Хост Steam: ") + SteamHost.describe(activity)
            actions.removeAllViews()
            if (SteamRuntime.busy != null) return
            if (!SteamHost.signedIn(activity)) {
                actions.addView(ui.body(tr("Sign in to Steam first.", "Сначала войдите в Steam."), Ui.MUTED, 12f))
                return
            }
            if (installed == null || (avail != null && avail.version != installed)) {
                actions.addView(ui.ghost(if (installed == null) tr("Download the Steam client from Valve (~18 MB)", "Скачать клиент Steam с сервера Valve (~18 МБ)")
                    else tr("Update the Steam client", "Обновить клиент Steam"), Ui.ACCENT) { SteamRuntime.download(activity) }, full(8))
            } else {
                actions.addView(ui.ghost(tr("Check for an update", "Проверить обновление"), Ui.MUTED) { SteamRuntime.check(activity) }, full(8))
            }
            if (installed != null) {
                if (SteamHost.alive(activity)) actions.addView(ui.ghost(tr("Stop the Steam host", "Остановить хост Steam"), Ui.MUTED) { SteamHost.stop(activity) }, full(8))
                else actions.addView(ui.ghost(tr("Start the Steam host (sign in)", "Запустить хост Steam (войти)"), Ui.MUTED) {
                    SteamHost.start(activity, 0, null)?.let { android.widget.Toast.makeText(activity, it, android.widget.Toast.LENGTH_LONG).show() }
                }, full(8))
                actions.addView(ui.ghost(tr("Remove the Steam client", "Удалить клиент Steam"), Ui.DANGER) { SteamRuntime.remove(activity) }, full(8))
            }
        }
        fillSteamRuntime()
        val ticker = android.os.Handler(android.os.Looper.getMainLooper())
        val tick = object : Runnable { override fun run() { fillSteamRuntime(); ticker.postDelayed(this, 1000) } }
        SteamRuntime.onChange = { activity.runOnUiThread { fillSteamRuntime() } }
        ticker.postDelayed(tick, 1000)
        if (SteamHost.signedIn(activity) && SteamRuntime.available == null && SteamRuntime.busy == null) SteamRuntime.check(activity)

        var dialog: Dialog? = null
        body.addView(ui.ghost(tr("Close", "Закрыть"), Ui.MUTED) { dialog?.dismiss() }, full(14))
        dialog = Dialog(activity).apply {
            requestWindowFeature(android.view.Window.FEATURE_NO_TITLE)
            setContentView(FrameLayout(activity).apply {
                setPadding(dp(16), dp(16), dp(16), dp(16))
                addView(android.widget.ScrollView(activity).apply { addView(body) },
                    FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
            })
            window?.apply {
                setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
                setLayout(minOf(activity.resources.displayMetrics.widthPixels, dp(480)), ViewGroup.LayoutParams.WRAP_CONTENT)
                setGravity(Gravity.CENTER)
            }
            setOnDismissListener { ticker.removeCallbacks(tick); SteamRuntime.onChange = null }
            show()
        }
    }

    // ---------------------------------------------------------------- GOG

    private var gogListHost: LinearLayout? = null

    private fun renderGog() {
        GogStore.error?.let { body.addView(errorCard(it, "GOG") { GogStore.recentLog() }, ui.panelLp()) }
        if (GogStore.auth != GogStore.Auth.WEB) gogWeb?.let { runCatching { it.destroy() }; gogWeb = null }
        when (GogStore.auth) {
            GogStore.Auth.SIGNED_OUT -> {
                val p = ui.panel()
                p.addView(ui.header("", tr("Sign in to GOG", "Вход в GOG")))
                p.addView(ui.body(tr("GOG's own sign-in page opens right here. The password is typed on that page and does not reach " +
                    "the launcher, which keeps only the key GOG issues, until you sign out. Experimental: this part has not been " +
                    "tried with an account yet.",
                    "Страница входа GOG откроется прямо здесь. Пароль вводится на ней и в лаунчер не попадает: он хранит только " +
                        "ключ, который выдаёт GOG, пока вы не выйдете. Эксперимент: эта часть ещё не проверялась с аккаунтом.")))
                p.addView(ui.primary(tr("Sign in", "Войти")) { GogStore.beginWeb() }, full(14))
                body.addView(p, ui.panelLp())
            }
            GogStore.Auth.WEB -> renderGogWeb()
            GogStore.Auth.BUSY -> {
                val p = ui.panel()
                p.addView(ui.header("", tr("Sign in to GOG", "Вход в GOG")))
                p.addView(ui.body(tr("Finishing the sign-in…", "Завершаю вход…"), Ui.TEXT, 14f))
                body.addView(p, ui.panelLp())
            }
            GogStore.Auth.SIGNED_IN -> renderGogLibrary()
        }
    }

    /** GOG's sign-in page inside the tab. When it ends on GOG's "signed in" address, the code in it is taken. */
    @android.annotation.SuppressLint("SetJavaScriptEnabled")
    private fun renderGogWeb() {
        val p = ui.panel()
        p.addView(ui.header("", tr("Sign in to GOG", "Вход в GOG")))
        val web = gogWeb ?: android.webkit.WebView(activity).apply {
            settings.javaScriptEnabled = true  // GOG's page does not work without it
            settings.domStorageEnabled = true
            fun seen(url: String?): Boolean {
                val code = GogSession.codeFrom(url ?: return false) ?: return false
                GogStore.finishSignIn(activity, code)
                return true
            }
            webViewClient = object : android.webkit.WebViewClient() {
                override fun shouldOverrideUrlLoading(view: android.webkit.WebView, request: android.webkit.WebResourceRequest): Boolean = seen(request.url.toString())
                override fun onPageStarted(view: android.webkit.WebView, url: String?, favicon: Bitmap?) { seen(url) }
            }
            // Inside the tab's own scrolling: a touch on the page scrolls the page.
            setOnTouchListener { v, _ -> v.parent?.requestDisallowInterceptTouchEvent(true); false }
            loadUrl(GogSession.AUTH_URL)
            gogWeb = this
        }
        (web.parent as? ViewGroup)?.removeView(web)
        p.addView(web, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(if (ui.landscape) 300 else 540)))
        p.addView(ui.ghost(tr("Cancel", "Отмена"), Ui.MUTED) { GogStore.cancelSignIn() }, full(12))
        body.addView(p, ui.panelLp())
    }

    private fun renderGogLibrary() {
        if (GogStore.updatedAt == 0L) {
            if (!GogStore.refreshing && GogStore.error == null) GogStore.refresh(activity)
            val wait = ui.panel()
            wait.addView(ui.body(if (GogStore.refreshing) tr("Reading the list of your games from GOG…", "Читаю список ваших игр из GOG…")
                else tr("The list has not been read yet.", "Список ещё не читался."), Ui.TEXT, 14f))
            body.addView(wait, ui.panelLp())
            return
        }
        val list = ui.panel()
        list.addView(ui.input(query, mono = false).apply {
            hint = tr("Search by name", "Поиск по названию")
            setHintTextColor(Ui.DIM)
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
            addTextChangedListener(object : TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
                override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {}
                override fun afterTextChanged(s: Editable?) {
                    val q = s?.toString() ?: ""
                    if (q != query) { query = q; renderGogRows() }
                }
            })
        })
        list.addView(ui.body(tr("Marked for Mac: ${GogStore.games.size} of ${GogStore.gamesOnAccount} games · updated ",
            "Помечены для Mac: ${GogStore.games.size} из ${GogStore.gamesOnAccount} игр · обновлено ") +
            SimpleDateFormat("d MMM, HH:mm", Locale.getDefault()).format(Date(GogStore.updatedAt)) +
            tr(". GOG does not say which processor a build is for: it is read from each game's executable in the background.",
                ". GOG не сообщает, под какой процессор сборка: это читается из исполняемого файла каждой игры в фоне."), Ui.DIM, 12f)
            .apply { setPadding(0, dp(10), 0, 0) })
        checkHost = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        list.addView(checkHost)
        gogListHost = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        list.addView(gogListHost)
        body.addView(list, ui.panelLp())
        renderCheckLine()
        renderGogRows()
    }

    private fun renderGogRows() {
        val host = gogListHost ?: return
        if (store != 1) return
        host.removeAllViews()
        val q = query.trim().lowercase()
        val all = GogStore.games.filter { listed(GogStore.listingOf(it)) && (q.isEmpty() || it.title.lowercase().contains(q)) }
        if (all.isEmpty()) {
            host.addView(ui.body(if (q.isEmpty()) tr("No games marked for Mac on the account.", "Игр с пометкой Mac на аккаунте нет.")
                else tr("Nothing found for “$query”.", "По запросу «$query» ничего не найдено."), Ui.MUTED, 13f).apply { setPadding(0, dp(14), 0, dp(4)) })
            return
        }
        val installDir = DmgInstallUi.defaultInstallDir(activity)
        val installed = installedRecs("gog", GogStore.games.map { it.id to StoreJob.folderFor(installDir, it.title, "GOG ${it.id}").absolutePath })
        for (g in all.take(MAX_ROWS)) {
            host.addView(ui.divider(), LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)).apply { topMargin = dp(10) })
            val wrapper = GogStore.wrapperOf(g)
            val listing = GogStore.listingOf(g)
            val sub = when {
                wrapper != null -> wrapperMark(wrapper)
                listing == SteamStore.Listing.ARM -> tr("Mac · arm64 · checked", "Mac · arm64 · проверено")
                listing == SteamStore.Listing.HIDDEN -> tr("Mac · Intel only", "Mac · только Intel")
                listing == SteamStore.Listing.UNKNOWN -> tr("Mac (processor not known)", "Mac (архитектура неизвестна)")
                GogStore.archRunning -> tr("Mac, checking…", "Mac, проверка…")
                else -> tr("Mac · processor not checked yet", "Mac · процессор ещё не проверен")
            }
            host.addView(row("gog", g.id, g.title, sub, wrapper == null && listing == SteamStore.Listing.ARM, listOfNotNull(g.pictureUrl),
                StoreJob.folderFor(installDir, g.title, "GOG ${g.id}"), installed, greyed = greyed(listing)) { askInstallGog(g, null) })
        }
        if (all.size > MAX_ROWS) host.addView(ui.body(tr("${all.size - MAX_ROWS} more: narrow the search to see them.",
            "Ещё ${all.size - MAX_ROWS}: уточните поиск, чтобы увидеть."), Ui.DIM, 12f).apply { setPadding(0, dp(12), 0, 0) })
    }

    // ---------------------------------------------------------------- Epic Games

    private var epicListHost: LinearLayout? = null

    private fun renderEpic() {
        EpicStore.error?.let { body.addView(errorCard(it, "Epic Games") { EpicStore.recentLog() }, ui.panelLp()) }
        if (EpicStore.auth != EpicStore.Auth.WEB) epicWeb?.let { runCatching { it.destroy() }; epicWeb = null }
        when (EpicStore.auth) {
            EpicStore.Auth.SIGNED_OUT -> {
                val p = ui.panel()
                p.addView(ui.header("", tr("Sign in to Epic Games", "Вход в Epic Games")))
                p.addView(ui.body(tr("Epic's own sign-in page opens right here. The password is typed on that page and does not reach " +
                    "the launcher, which keeps only the key Epic issues, until you sign out. Experimental: this part has not been " +
                    "tried with an account yet.",
                    "Страница входа Epic откроется прямо здесь. Пароль вводится на ней и в лаунчер не попадает: он хранит только " +
                        "ключ, который выдаёт Epic, пока вы не выйдете. Эксперимент: эта часть ещё не проверялась с аккаунтом.")))
                p.addView(ui.primary(tr("Sign in", "Войти")) { EpicStore.beginWeb() }, full(14))
                body.addView(p, ui.panelLp())
            }
            EpicStore.Auth.WEB -> renderEpicWeb()
            EpicStore.Auth.BUSY -> {
                val p = ui.panel()
                p.addView(ui.header("", tr("Sign in to Epic Games", "Вход в Epic Games")))
                p.addView(ui.body(tr("Finishing the sign-in…", "Завершаю вход…"), Ui.TEXT, 14f))
                body.addView(p, ui.panelLp())
            }
            EpicStore.Auth.SIGNED_IN -> renderEpicLibrary()
        }
    }

    /**
     * Epic's sign-in page inside the tab. After the sign-in it goes to an address whose text is a small JSON object with
     * a one-time code: the text is read there (the code is in no address).
     */
    @android.annotation.SuppressLint("SetJavaScriptEnabled")
    private fun renderEpicWeb() {
        val p = ui.panel()
        p.addView(ui.header("", tr("Sign in to Epic Games", "Вход в Epic Games")))
        val web = epicWeb ?: android.webkit.WebView(activity).apply {
            settings.javaScriptEnabled = true  // Epic's page does not work without it
            settings.domStorageEnabled = true
            var taken = false
            var empty = 0
            webViewClient = object : android.webkit.WebViewClient() {
                override fun onPageFinished(view: android.webkit.WebView, url: String?) {
                    if (taken || !EpicSession.isRedirect(url)) return
                    view.evaluateJavascript("document.body ? document.body.innerText : ''") { text ->
                        val code = EpicSession.codeFromPage(text ?: "")
                        if (code != null && !taken) {
                            taken = true
                            EpicStore.finishSignIn(activity, code)
                        } else if (code == null && ++empty <= 3) {
                            // Not signed in yet (the redirect without a session): back to the sign-in page.
                            StoreLog.i("MLR_EPIC", "sign-in: the redirect page holds no code yet; showing the sign-in page again")
                            view.loadUrl(EpicSession.AUTH_URL)
                        }
                    }
                }
            }
            setOnTouchListener { v, _ -> v.parent?.requestDisallowInterceptTouchEvent(true); false }
            loadUrl(EpicSession.AUTH_URL)
            epicWeb = this
        }
        (web.parent as? ViewGroup)?.removeView(web)
        p.addView(web, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(if (ui.landscape) 300 else 540)))
        p.addView(ui.ghost(tr("Cancel", "Отмена"), Ui.MUTED) { EpicStore.cancelSignIn() }, full(12))
        body.addView(p, ui.panelLp())
    }

    private fun renderEpicLibrary() {
        if (EpicStore.updatedAt == 0L) {
            if (!EpicStore.refreshing && EpicStore.error == null) EpicStore.refresh(activity)
            val wait = ui.panel()
            wait.addView(ui.body(if (EpicStore.refreshing) tr("Reading the list of your games from Epic…", "Читаю список ваших игр из Epic…")
                else tr("The list has not been read yet.", "Список ещё не читался."), Ui.TEXT, 14f))
            body.addView(wait, ui.panelLp())
            return
        }
        val list = ui.panel()
        list.addView(ui.input(query, mono = false).apply {
            hint = tr("Search by name", "Поиск по названию")
            setHintTextColor(Ui.DIM)
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
            addTextChangedListener(object : TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
                override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {}
                override fun afterTextChanged(s: Editable?) {
                    val q = s?.toString() ?: ""
                    if (q != query) { query = q; renderEpicRows() }
                }
            })
        })
        list.addView(ui.body(tr("Games on the account: ${EpicStore.games.size} · updated ",
            "Игр на аккаунте: ${EpicStore.games.size} · обновлено ") +
            SimpleDateFormat("d MMM, HH:mm", Locale.getDefault()).format(Date(EpicStore.updatedAt)) +
            tr(". Epic does not say which processor a build is for: it is read from each game's executable in the background.",
                ". Epic не сообщает, под какой процессор сборка: это читается из исполняемого файла каждой игры в фоне."), Ui.DIM, 12f)
            .apply { setPadding(0, dp(10), 0, 0) })
        checkHost = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        list.addView(checkHost)
        epicListHost = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        list.addView(epicListHost)
        body.addView(list, ui.panelLp())
        renderCheckLine()
        renderEpicRows()
    }

    private fun renderEpicRows() {
        val host = epicListHost ?: return
        if (store != 2) return
        host.removeAllViews()
        val q = query.trim().lowercase()
        // Games that may run first (arm64, then those still being checked or not known), the rest after them.
        val all = EpicStore.games.filter { listed(EpicStore.listingOf(it)) && (q.isEmpty() || it.title.lowercase().contains(q)) }
            .sortedBy { EpicStore.listingOf(it).ordinal }
        if (all.isEmpty()) {
            host.addView(ui.body(if (q.isEmpty()) tr("No games with a Mac build on the account.", "Игр со сборкой для Mac на аккаунте нет.")
                else tr("Nothing found for “$query”.", "По запросу «$query» ничего не найдено."), Ui.MUTED, 13f).apply { setPadding(0, dp(14), 0, dp(4)) })
            return
        }
        val installDir = DmgInstallUi.defaultInstallDir(activity)
        val installed = installedRecs("epic", EpicStore.games.map { it.appName to StoreJob.folderFor(installDir, it.title, "Epic ${it.appName}").absolutePath })
        for (g in all.take(MAX_ROWS)) {
            host.addView(ui.divider(), LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)).apply { topMargin = dp(10) })
            val wrapper = EpicStore.wrapperOf(g)
            val listing = EpicStore.listingOf(g)
            val unsure = g.mac == EpicSession.MAC_UNKNOWN
            val sub = when {
                wrapper != null -> wrapperMark(wrapper)
                listing == SteamStore.Listing.ARM -> tr("Mac · arm64 · checked", "Mac · arm64 · проверено")
                listing == SteamStore.Listing.HIDDEN -> tr("Mac · Intel only", "Mac · только Intel")
                listing == SteamStore.Listing.NO_MAC -> tr("No Mac version", "Нет версии для Mac")
                listing == SteamStore.Listing.UNKNOWN -> tr("Mac (processor not known)", "Mac (архитектура неизвестна)")
                EpicStore.archRunning -> if (unsure) tr("Mac? checking…", "Mac? проверка…") else tr("Mac, checking…", "Mac, проверка…")
                else -> if (unsure) tr("Mac build not checked yet", "Сборка для Mac ещё не проверена") else tr("Mac · processor not checked yet", "Mac · процессор ещё не проверен")
            }
            host.addView(row("epic", g.appName, g.title, sub, wrapper == null && listing == SteamStore.Listing.ARM, g.pictureUrls,
                StoreJob.folderFor(installDir, g.title, "Epic ${g.appName}"), installed, greyed = greyed(listing)) { askInstallEpic(g, null) })
        }
        if (all.size > MAX_ROWS) host.addView(ui.body(tr("${all.size - MAX_ROWS} more: narrow the search to see them.",
            "Ещё ${all.size - MAX_ROWS}: уточните поиск, чтобы увидеть."), Ui.DIM, 12f).apply { setPadding(0, dp(12), 0, 0) })
    }

    private fun askInstallEpic(game: EpicSession.Game, into: File?) {
        val parent = into ?: DmgInstallUi.defaultInstallDir(activity)
        if (preparing.isNotEmpty() || !folderUsable(parent)) return
        StoreNet.gate(activity, game.title, go = {
            withPrepWindow("epic_${game.appName}", game.title, "MLR_EPIC") { prep, done ->
                EpicStore.prepare(activity, game, parent, prep) { p, why ->
                    done(p != null, why) {
                        confirmInstall(game.title, p!!.plan, p.exe, p.wrapper, p.room, p.free, p.remaining,
                            tr("The game signs in to Epic when it starts (the network is needed then).",
                                "При запуске игра входит в Epic (тогда нужна сеть)."),
                            start = { EpicStore.start(activity, p) }, another = { askInstallEpic(game, it) })
                    }
                }
            }
        }, waitForWifi = {
            StoreJob.enqueueWaiting(activity, "epic", game.appName, game.title, StoreJob.folderFor(parent, game.title, "Epic ${game.appName}"))
            renderEpicRows()
        })
    }

    companion object {
        /** The background check of the games' processors was started in this run of the app. */
        private var checkStarted = false
        const val MAX_ROWS = 150
        // The stores' small pictures are 231x87.
        const val ART_W = 85
        const val ART_H = 32
    }
}
