package com.K1rAQu.Machlator

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.graphics.BitmapFactory
import android.graphics.Outline
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Environment
import android.provider.DocumentsContract
import android.provider.Settings
import android.view.Gravity
import android.view.View
import android.view.ViewOutlineProvider
import android.view.WindowInsets
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import java.io.File

/**
 * The launcher's main window, three destinations on a bottom bar:
 *
 *  - Games: the library. "+" opens the system folder picker; the chosen folder is searched for macOS .app bundles
 *    ([MacBundles.scan]) and each one found becomes a card with the name, icon and version read from the bundle. A
 *    tap opens the game's own screen (MainActivity: start, and every setting of that game).
 *  - Components: what all games share and the player installs: Vulkan drivers, Lossless.dll.
 *  - Settings: the launcher's own settings (language, file access, about).
 *
 * The first start shows a welcome page that asks for all-files access (games are read through ordinary file paths:
 * the runtime opens them with open(2)). The picker returns a document tree URI, which is turned into a path; a
 * provider whose folders have no path (cloud storage) cannot hold a game.
 */
class LibraryActivity : Activity() {
    companion object {
        /** Which destination to show: [TAB_GAMES], [TAB_COMPONENTS] or [TAB_SETTINGS]. */
        const val EXTRA_TAB = "tab"
        const val TAB_GAMES = 0
        const val TAB_COMPONENTS = 1
        const val TAB_SETTINGS = 2

        private const val REQ_MANAGE_STORAGE = 2001
        private const val REQ_PICK_TREE = 2002
        private const val REQ_PICK_DRIVER = 2003
        private const val REQ_PICK_LSFG = 2004
        private const val KEY_LIBRARY_LIST = "library_list"
        private const val KEY_WELCOME_DONE = "welcome_done"
    }

    private lateinit var ui: UiKit
    private val pages = ArrayList<View>()
    private lateinit var markTab: (Int) -> Unit
    private var tab = TAB_GAMES

    private lateinit var gamesTitle: LinearLayout
    private lateinit var gamesBody: LinearLayout
    private lateinit var componentsBody: LinearLayout
    private lateinit var settingsBody: LinearLayout
    private lateinit var welcome: View
    private var games: List<GameEntry> = emptyList()
    private var refreshGen = 0

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()
    private fun prefs() = getSharedPreferences(LogStorage.PREFS_NAME, Context.MODE_PRIVATE)
    private fun hasAccess(): Boolean = Environment.isExternalStorageManager()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        L10n.load(this)
        ui = UiKit(this)
        window.statusBarColor = Ui.BG
        window.navigationBarColor = Ui.BG_DEEP

        // Portrait: pages over a bar of destinations. Landscape: a rail of destinations at the left, pages beside it.
        val wide = ui.landscape
        val root = LinearLayout(this).apply {
            orientation = if (wide) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
            setBackgroundColor(Ui.BG)
        }
        val pageHost = FrameLayout(this)
        gamesBody = pageColumn()
        componentsBody = pageColumn()
        settingsBody = pageColumn()
        for (body in listOf(gamesBody, componentsBody, settingsBody)) {
            val scroll = ScrollView(this).apply {
                isFillViewport = true
                isVerticalScrollBarEnabled = false
                addView(body)
            }
            pages += scroll
            pageHost.addView(scroll, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT))
        }
        val (nav, mark) = ui.bottomNav(listOf(
            Icon.GAMES to tr("Games", "Игры"),
            Icon.COMPONENTS to tr("Components", "Компоненты"),
            Icon.SETTINGS to tr("Settings", "Настройки"),
        ), vertical = wide) { selectTab(it) }
        markTab = mark
        if (wide) {
            nav.setPadding(0, dp(8), 0, 0)
            root.addView(nav, LinearLayout.LayoutParams(ui.railWidth, LinearLayout.LayoutParams.MATCH_PARENT))
            root.addView(pageHost, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1f))
        } else {
            root.addView(pageHost, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f))
            root.addView(nav)
        }

        welcome = buildWelcome()
        val frame = FrameLayout(this)
        frame.addView(root)
        frame.addView(welcome)
        frame.setOnApplyWindowInsetsListener { _, insets ->
            val bars = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
            sideInsets = bars.left + bars.right
            root.setPadding(bars.left, bars.top, bars.right, 0)
            if (wide) pageHost.setPadding(0, 0, 0, bars.bottom) else nav.setPadding(dp(8), 0, dp(8), bars.bottom)
            welcome.setPadding(bars.left + dp(28), bars.top + dp(24), bars.right + dp(28), bars.bottom + dp(24))
            insets
        }
        setContentView(frame)
        selectTab(intent.getIntExtra(EXTRA_TAB, savedInstanceState?.getInt(EXTRA_TAB) ?: TAB_GAMES))
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        if (intent.hasExtra(EXTRA_TAB)) selectTab(intent.getIntExtra(EXTRA_TAB, TAB_GAMES))
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putInt(EXTRA_TAB, tab)
    }

    override fun onResume() {
        super.onResume()
        welcome.visibility = if (!hasAccess() && !prefs().getBoolean(KEY_WELCOME_DONE, false)) View.VISIBLE else View.GONE
        games = GameLibrary.load(this)
        showGames()
        showComponents()
        showSettings()
        // Off the UI thread: the first start after an update carries the single-game installation over, and every
        // return looks at the games' folders again (a changed bundle is read again, which scans its executable).
        val gen = ++refreshGen
        Thread {
            GameLibrary.migrateLegacy(applicationContext)
            val fresh = GameLibrary.refresh(applicationContext)
            runOnUiThread {
                if (!isFinishing && !isDestroyed && gen == refreshGen) {
                    games = fresh
                    showGames()
                }
            }
        }.start()
    }

    private fun selectTab(index: Int) {
        tab = index.coerceIn(0, pages.size - 1)
        pages.forEachIndexed { i, v -> v.visibility = if (i == tab) View.VISIBLE else View.GONE }
        markTab(tab)
    }

    private fun pageColumn(): LinearLayout = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        if (ui.landscape) setPadding(dp(20), dp(12), dp(20), dp(16)) else setPadding(dp(20), dp(20), dp(20), dp(28))
    }

    /** Left and right system insets (a display cut-out in landscape), known after the first layout pass. */
    private var sideInsets = 0

    /** Width a page's content has, in pixels: the screen without the rail, the insets and the page's padding. */
    private fun contentWidth(): Int =
        resources.displayMetrics.widthPixels - sideInsets - (if (ui.landscape) ui.railWidth else 0) - dp(40)

    /** Lays [items] out in rows of [columns] equal cells with a gap between them. */
    private fun <T> addGrid(col: LinearLayout, items: List<T>, columns: Int, gap: Int, cell: (T) -> View) {
        for (rowItems in items.chunked(columns)) {
            val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
            for (i in 0 until columns) {
                val e = rowItems.getOrNull(i)
                // An empty cell keeps the column width; height 1 (a plain View asked to wrap takes all the room there is).
                val lp = LinearLayout.LayoutParams(0, if (e != null) LinearLayout.LayoutParams.WRAP_CONTENT else 1, 1f).apply {
                    if (i > 0) leftMargin = dp(gap)
                    bottomMargin = dp(gap)
                }
                row.addView(if (e != null) cell(e) else View(this), lp)
            }
            col.addView(row)
        }
    }

    private fun requestAccess() {
        startActivityForResult(
            Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:$packageName")),
            REQ_MANAGE_STORAGE,
        )
    }

    private fun spacer(height: Int): View = View(this).apply {
        layoutParams = LinearLayout.LayoutParams(1, dp(height))
    }

    // ---------------------------------------------------------------- welcome (first start)

    private fun buildWelcome(): View {
        val col = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(Ui.BG)
            isClickable = true  // nothing under the page reacts to touches
        }
        col.addView(View(this), LinearLayout.LayoutParams(1, 0, 1f))
        col.addView(TextView(this).apply {
            text = "M"
            setTextColor(Ui.ON_ACCENT)
            textSize = 34f
            typeface = Ui.BOLD
            gravity = Gravity.CENTER
            background = RoundDrawable(Ui.ACCENT, 0, 0f, dp(22).toFloat())
        }, LinearLayout.LayoutParams(dp(72), dp(72)))
        col.addView(TextView(this).apply {
            text = "Machlator"
            setTextColor(Ui.TEXT)
            textSize = 34f
            typeface = Ui.BOLD
            setPadding(0, dp(20), 0, 0)
        })
        col.addView(ui.body(tr("Mac games built for Apple Silicon, running on your phone without CPU emulation.",
            "Mac-игры для Apple Silicon на вашем телефоне, без эмуляции процессора."), Ui.MUTED, 15f))
        col.addView(spacer(22))
        for ((icon, text) in listOf(
            Icon.FOLDER to tr("Point at a folder: the game, its name and icon are found for you",
                "Укажите папку — игра, её название и иконка найдутся сами"),
            Icon.COMPONENTS to tr("Drivers and other components in one place, shared by all games",
                "Драйверы и другие компоненты в одном месте, общие для всех игр"),
            Icon.SETTINGS to tr("Every game keeps its own settings and shader cache",
                "У каждой игры свои настройки и свой кэш шейдеров"),
        )) {
            col.addView(LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(0, dp(9), 0, dp(9))
                addView(ImageView(this@LibraryActivity).apply {
                    setImageDrawable(IconDrawable(icon, Ui.ACCENT))
                    setPadding(dp(9), dp(9), dp(9), dp(9))
                    background = RoundDrawable(Ui.ACCENT_SOFT, 0, 0f, dp(14).toFloat())
                }, LinearLayout.LayoutParams(dp(42), dp(42)))
                addView(TextView(this@LibraryActivity).apply {
                    this.text = text
                    setTextColor(Ui.TEXT)
                    textSize = 14.5f
                    setLineSpacing(0f, 1.12f)
                    setPadding(dp(14), 0, 0, 0)
                }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            })
        }
        col.addView(View(this), LinearLayout.LayoutParams(1, 0, 1.4f))
        col.addView(ui.body(tr("Machlator needs access to all files to read the games you add and to write logs next " +
            "to them. Game files are only read.",
            "Machlator нужен доступ ко всем файлам, чтобы читать добавленные игры и писать логи рядом с ними. " +
                "Файлы игр только читаются."), Ui.MUTED, 13f))
        col.addView(ui.primary(tr("Grant file access", "Выдать доступ к файлам")) { requestAccess() }, ui.full(View(this), 16))
        col.addView(TextView(this).apply {
            text = tr("Not now", "Позже")
            setTextColor(Ui.MUTED)
            textSize = 14.5f
            typeface = Ui.MEDIUM
            gravity = Gravity.CENTER
            setPadding(0, dp(16), 0, dp(8))
            setOnClickListener {
                prefs().edit().putBoolean(KEY_WELCOME_DONE, true).apply()
                welcome.visibility = View.GONE
            }
        })
        return col
    }

    // ---------------------------------------------------------------- games

    private fun verdictText(e: GameEntry): Pair<String, Int> = when (e.verdict()) {
        GameEntry.Verdict.SUPPORTED -> tr("Supported", "Поддерживается") to Ui.OK
        GameEntry.Verdict.TRY -> tr("Experimental", "Экспериментально") to Ui.WARN
        GameEntry.Verdict.BROKEN -> tr("Will not run", "Не запустится") to Ui.DANGER
        GameEntry.Verdict.MISSING -> tr("Folder not found", "Папка не найдена") to Ui.DANGER
    }

    private fun verdictLong(e: GameEntry): String = when (e.verdict()) {
        GameEntry.Verdict.SUPPORTED -> tr("Supported: Machlator has a profile for this game", "Поддерживается: у Machlator есть профиль этой игры")
        GameEntry.Verdict.TRY -> tr("Experimental: no profile for this game yet, it may not start",
            "Экспериментально: профиля этой игры ещё нет, она может не запуститься")
        GameEntry.Verdict.BROKEN -> tr("Will not run", "Не запустится")
        GameEntry.Verdict.MISSING -> tr("The game's folder is not there", "Папки игры нет на месте")
    }

    private fun showGames() {
        val col = gamesBody
        col.removeAllViews()
        val count = games.size
        val head = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        val subtitle = when {
            count == 0 -> tr("Mac games for Apple Silicon", "Mac-игры для Apple Silicon")
            L10n.russian -> "$count ${ruPlural(count, "игра", "игры", "игр")}"
            else -> "$count ${if (count == 1) "game" else "games"}"
        }
        val wide = ui.landscape
        val asList = prefs().getBoolean(KEY_LIBRARY_LIST, false)
        head.addView(ui.screenTitle(tr("Library", "Библиотека"), subtitle, compact = wide),
            LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        if (count > 0) {
            // Cards or a list: the button shows the view a tap switches to.
            head.addView(ui.iconButton(if (asList) Icon.GAMES else Icon.LIST, Ui.TEXT) {
                prefs().edit().putBoolean(KEY_LIBRARY_LIST, !asList).apply()
                showGames()
            }.apply {
                contentDescription = if (asList) tr("Show as cards", "Показать карточками") else tr("Show as a list", "Показать списком")
                (layoutParams as LinearLayout.LayoutParams).rightMargin = dp(10)
            })
            head.addView(ImageView(this).apply {
                setImageDrawable(IconDrawable(Icon.PLUS, Ui.ON_ACCENT))
                setPadding(dp(11), dp(11), dp(11), dp(11))
                background = RoundDrawable(Ui.ACCENT, 0, 0f, dp(24).toFloat())
                contentDescription = tr("Add game", "Добавить игру")
                setOnClickListener { pickFolder() }
            }, if (wide) LinearLayout.LayoutParams(dp(44), dp(44)) else LinearLayout.LayoutParams(dp(48), dp(48)))
        }
        col.addView(head)
        col.addView(spacer(if (wide) 10 else 18))

        if (!hasAccess()) {
            col.addView(LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                background = RoundDrawable(Ui.DANGER_SOFT, 0, 0f, dp(22).toFloat())
                setPadding(dp(18), dp(16), dp(18), dp(18))
                addView(TextView(this@LibraryActivity).apply {
                    text = tr("No access to files", "Нет доступа к файлам")
                    setTextColor(Ui.TEXT)
                    textSize = 16f
                    typeface = Ui.BOLD
                })
                addView(ui.body(tr("Without it Machlator cannot find games, read them or write logs.",
                    "Без него Machlator не может находить игры, читать их и писать логи."), Ui.TEXT, 13f))
                addView(ui.primary(tr("Grant file access", "Выдать доступ к файлам"), Ui.DANGER) { requestAccess() },
                    ui.full(View(this@LibraryActivity), 14))
            }, ui.panelLp())
        }

        if (count == 0) {
            col.addView(LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                gravity = Gravity.CENTER_HORIZONTAL
                background = RoundDrawable(Ui.SURFACE, Ui.LINE, dp(1).toFloat(), dp(26).toFloat())
                setPadding(dp(24), dp(34), dp(24), dp(24))
                addView(ImageView(this@LibraryActivity).apply {
                    setImageDrawable(IconDrawable(Icon.GAMES, Ui.ACCENT))
                    setPadding(dp(18), dp(18), dp(18), dp(18))
                    background = RoundDrawable(Ui.ACCENT_SOFT, 0, 0f, dp(36).toFloat())
                }, LinearLayout.LayoutParams(dp(72), dp(72)))
                addView(TextView(this@LibraryActivity).apply {
                    text = tr("Add your first game", "Добавьте первую игру")
                    setTextColor(Ui.TEXT)
                    textSize = 20f
                    typeface = Ui.BOLD
                    gravity = Gravity.CENTER
                    setPadding(0, dp(18), 0, 0)
                })
                addView(ui.body(tr("Choose the folder where a Mac game lies: the .app itself, the folder above it, or a " +
                    "folder with several games. Game files are only read.",
                    "Выберите папку, где лежит Mac-игра: саму .app, папку над ней или папку с несколькими играми. " +
                        "Файлы игры только читаются."), Ui.MUTED, 13.5f).apply { gravity = Gravity.CENTER })
                addView(ui.primary(tr("Add game", "Добавить игру")) { pickFolder() }, ui.full(View(this@LibraryActivity), 22))
            })
            return
        }

        val sorted = games.sortedBy { it.name.lowercase() }
        val widthDp = (contentWidth() / resources.displayMetrics.density).toInt()
        if (asList) {
            addGrid(col, sorted, if (wide) 2 else 1, 8) { gameRow(it) }
        } else {
            // Two cards across on a phone held upright; on its side smaller ones (about 125 dp), as many as fit, so that
            // a whole row with its captions is in view.
            addGrid(col, sorted, if (wide) (widthDp / 125).coerceIn(3, 9) else (widthDp / 160).coerceIn(2, 4), 12) { gameCard(it) }
        }
        col.addView(ui.body(tr("Hold a game for details or to remove it from the library.",
            "Удерживайте игру, чтобы посмотреть сведения или убрать её из библиотеки."), Ui.DIM, 12f).apply {
            gravity = Gravity.CENTER
            setPadding(0, dp(10), 0, 0)
        })
    }

    private fun ruPlural(n: Int, one: String, few: String, many: String): String {
        val m10 = n % 10
        val m100 = n % 100
        return when {
            m10 == 1 && m100 != 11 -> one
            m10 in 2..4 && m100 !in 12..14 -> few
            else -> many
        }
    }

    /** A square whose height follows its width: the game's artwork. */
    private class SquareFrame(ctx: Context) : FrameLayout(ctx) {
        override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) = super.onMeasure(widthMeasureSpec, widthMeasureSpec)
    }

    private fun roundClip(v: View, radius: Float) {
        v.outlineProvider = object : ViewOutlineProvider() {
            override fun getOutline(view: View, outline: Outline) {
                outline.setRoundRect(0, 0, view.width, view.height, radius)
            }
        }
        v.clipToOutline = true
    }

    private fun gameCard(e: GameEntry): View {
        val (verdict, color) = verdictText(e)
        return LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = RoundDrawable(Ui.SURFACE, Ui.LINE, dp(1).toFloat(), dp(24).toFloat())
            if (ui.landscape) setPadding(dp(8), dp(8), dp(8), dp(10)) else setPadding(dp(10), dp(10), dp(10), dp(14))
            addView(artwork(e, dp(16).toFloat()), LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT))
            addView(TextView(this@LibraryActivity).apply {
                text = e.name
                setTextColor(Ui.TEXT)
                textSize = 15.5f
                typeface = Ui.MEDIUM
                maxLines = if (ui.landscape) 1 else 2
                minLines = if (ui.landscape) 1 else 2
                ellipsize = android.text.TextUtils.TruncateAt.END
                setLineSpacing(0f, 1.05f)
                setPadding(dp(4), if (ui.landscape) dp(8) else dp(12), dp(4), 0)
            })
            addView(TextView(this@LibraryActivity).apply {
                text = listOf(e.version, e.engine).filter { it.isNotEmpty() }.joinToString(" · ")
                setTextColor(Ui.MUTED)
                textSize = 12f
                maxLines = 1
                ellipsize = android.text.TextUtils.TruncateAt.END
                setPadding(dp(4), dp(3), dp(4), 0)
            })
            addView(LinearLayout(this@LibraryActivity).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dp(4), if (ui.landscape) dp(5) else dp(9), dp(4), 0)
                addView(View(this@LibraryActivity).apply { background = RoundDrawable(color, 0, 0f, dp(4).toFloat()) },
                    LinearLayout.LayoutParams(dp(8), dp(8)))
                addView(TextView(this@LibraryActivity).apply {
                    text = verdict + if (e.updated) tr(" · updated", " · обновлена") else ""
                    setTextColor(color)
                    textSize = 12f
                    typeface = Ui.MEDIUM
                    maxLines = 1
                    ellipsize = android.text.TextUtils.TruncateAt.END
                    setPadding(dp(7), 0, 0, 0)
                })
            })
            setOnClickListener { openGame(e) }
            setOnLongClickListener { cardMenu(e); true }
        }
    }

    /** A game as a row of the list view: a small icon, the name, what it is and whether it runs. */
    private fun gameRow(e: GameEntry): View {
        val (verdict, color) = verdictText(e)
        return LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            background = RoundDrawable(Ui.SURFACE, Ui.LINE, dp(1).toFloat(), dp(20).toFloat())
            setPadding(dp(10), dp(10), dp(14), dp(10))
            addView(artwork(e, dp(13).toFloat(), small = true), LinearLayout.LayoutParams(dp(54), LinearLayout.LayoutParams.WRAP_CONTENT))
            addView(LinearLayout(this@LibraryActivity).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(dp(14), 0, 0, 0)
                addView(TextView(this@LibraryActivity).apply {
                    text = e.name
                    setTextColor(Ui.TEXT)
                    textSize = 15.5f
                    typeface = Ui.MEDIUM
                    maxLines = 1
                    ellipsize = android.text.TextUtils.TruncateAt.END
                })
                addView(TextView(this@LibraryActivity).apply {
                    text = listOf(e.version, e.engine, e.store).filter { it.isNotEmpty() }.joinToString(" · ")
                    setTextColor(Ui.MUTED)
                    textSize = 12f
                    maxLines = 1
                    ellipsize = android.text.TextUtils.TruncateAt.END
                    setPadding(0, dp(2), 0, 0)
                })
                addView(LinearLayout(this@LibraryActivity).apply {
                    orientation = LinearLayout.HORIZONTAL
                    gravity = Gravity.CENTER_VERTICAL
                    setPadding(0, dp(4), 0, 0)
                    addView(View(this@LibraryActivity).apply { background = RoundDrawable(color, 0, 0f, dp(4).toFloat()) },
                        LinearLayout.LayoutParams(dp(8), dp(8)))
                    addView(TextView(this@LibraryActivity).apply {
                        text = verdict + if (e.updated) tr(" · updated", " · обновлена") else ""
                        setTextColor(color)
                        textSize = 12f
                        typeface = Ui.MEDIUM
                        maxLines = 1
                        ellipsize = android.text.TextUtils.TruncateAt.END
                        setPadding(dp(7), 0, 0, 0)
                    })
                })
            }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            setOnClickListener { openGame(e) }
            setOnLongClickListener { cardMenu(e); true }
        }
    }

    /** The icon taken from the game's .icns on a quiet square, or the first letter of its name when there is none. */
    private fun artwork(e: GameEntry, radius: Float, small: Boolean = false): View {
        val f = GameLibrary.iconFile(this, e.id)
        val bmp = if (f.isFile) runCatching { BitmapFactory.decodeFile(f.absolutePath) }.getOrNull() else null
        return SquareFrame(this).apply {
            background = RoundDrawable(Ui.SURFACE_HI, 0, 0f, radius)
            roundClip(this, radius)
            val lp = FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT)
            if (bmp != null) {
                addView(ImageView(this@LibraryActivity).apply {
                    setImageBitmap(bmp)
                    scaleType = ImageView.ScaleType.FIT_CENTER
                    val pad = if (small) dp(4) else dp(10)
                    setPadding(pad, pad, pad, pad)
                }, lp)
            } else {
                addView(TextView(this@LibraryActivity).apply {
                    text = e.name.trim().take(1).uppercase()
                    setTextColor(Ui.ACCENT)
                    textSize = if (small) 22f else 46f
                    typeface = Ui.BOLD
                    gravity = Gravity.CENTER
                }, lp)
            }
        }
    }

    private fun openGame(e: GameEntry) {
        startActivity(Intent(this, MainActivity::class.java).putExtra(MainActivity.EXTRA_GAME_ID, e.id))
    }

    private fun cardMenu(e: GameEntry) {
        val items = arrayOf(tr("Open", "Открыть"), tr("Details", "Сведения"), tr("Remove from the library", "Убрать из библиотеки"))
        AlertDialog.Builder(this)
            .setTitle(e.name)
            .setItems(items) { _, which ->
                when (which) {
                    0 -> openGame(e)
                    1 -> showDetails(e)
                    2 -> confirmRemove(e)
                }
            }
            .show()
    }

    private fun showDetails(e: GameEntry) {
        fun text(cache: String): String = listOf(
            tr("Status", "Статус") to (verdictLong(e) + if (e.problem.isNotEmpty()) "\n${e.problem}" else ""),
            tr("Profile", "Профиль") to e.profileId.ifEmpty { tr("none", "нет") },
            "Bundle id" to e.id,
            tr("Version", "Версия") to e.version.ifEmpty { "?" },
            tr("Engine", "Движок") to e.engine.ifEmpty { tr("not recognised", "не определён") },
            tr("Store", "Магазин") to e.store.ifEmpty { tr("not recognised", "не определён") },
            tr("Architecture", "Архитектура") to e.arch,
            tr("Executable", "Исполняемый файл") to "${File(e.exePath).name} (${e.exeSize / (1024 * 1024)} MiB)",
            ".app" to e.appDir,
            tr("Game folder", "Папка игры") to e.dataRoot,
            tr("Machlator's data for this game", "Данные Machlator для этой игры") to cache,
        ).joinToString("\n\n") { (k, v) -> "$k\n$v" }

        val body = TextView(this).apply {
            text = text(tr("counting…", "считаю…"))
            textSize = 13f
            setLineSpacing(0f, 1.1f)
            setTextIsSelectable(true)
            setPadding(dp(24), dp(12), dp(24), dp(12))
        }
        val dialog = AlertDialog.Builder(this)
            .setTitle(e.name)
            .setView(ScrollView(this).apply { addView(body) })
            .setPositiveButton("OK", null)
            .show()
        // Settings and caches of this game in the app's storage (thousands of shader files: summed off the UI thread).
        Thread {
            val dir = GameLibrary.gameDir(applicationContext, e.id)
            val bytes = dir.walkTopDown().filter { it.isFile }.sumOf { it.length() }
            runOnUiThread {
                if (dialog.isShowing) body.text = text("${bytes / (1024 * 1024)} MiB")
            }
        }.start()
    }

    private fun confirmRemove(e: GameEntry) {
        val withData = booleanArrayOf(false)
        AlertDialog.Builder(this)
            .setTitle(tr("Remove ${e.name} from the library?", "Убрать ${e.name} из библиотеки?"))
            .setMultiChoiceItems(arrayOf(tr("Also delete Machlator's settings and shader cache for this game",
                "Удалить и настройки с кэшем шейдеров Machlator для этой игры")), withData) { _, _, on -> withData[0] = on }
            .setPositiveButton(tr("Remove", "Убрать")) { _, _ ->
                GameLibrary.remove(this, e.id, withData[0])
                games = GameLibrary.load(this)
                showGames()
                Toast.makeText(this, tr("Removed. The game's own files are untouched.",
                    "Убрано. Файлы самой игры не тронуты."), Toast.LENGTH_SHORT).show()
            }
            .setNegativeButton(tr("Cancel", "Отмена"), null)
            .show()
    }

    // ---------------------------------------------------------------- adding games

    private fun pickFolder() {
        if (!hasAccess()) {
            Toast.makeText(this, tr("Grant file access first", "Сначала выдайте доступ к файлам"), Toast.LENGTH_LONG).show()
            requestAccess()
            return
        }
        startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQ_PICK_TREE)
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        val uri = data?.data
        if (resultCode != RESULT_OK || uri == null) return
        when (requestCode) {
            REQ_PICK_DRIVER -> Components.installDriver(this, uri) { showComponents() }
            REQ_PICK_LSFG -> Components.installLsfgDll(this, uri) { showComponents() }
            REQ_PICK_TREE -> {
                val path = treeUriToPath(uri)
                if (path == null) {
                    AlertDialog.Builder(this)
                        .setTitle(tr("This folder cannot be used", "Эту папку использовать нельзя"))
                        .setMessage(tr("The chosen place has no ordinary file path ($uri). Choose a folder in the " +
                            "phone's storage or on a memory card.",
                            "У выбранного места нет обычного пути к файлам ($uri). Выберите папку в памяти телефона " +
                                "или на карте памяти."))
                        .setPositiveButton("OK", null)
                        .show()
                } else {
                    scanFolder(File(path))
                }
            }
        }
    }

    /**
     * Document tree id -> path: "primary:Games/X" is /storage/emulated/0/Games/X, "<volume>:Games/X" (a memory card or
     * USB drive, e.g. "1A2B-3C4D") is /storage/<volume>/Games/X, "raw:/path" is the path itself.
     */
    private fun treeUriToPath(uri: Uri): String? {
        val docId = runCatching { DocumentsContract.getTreeDocumentId(uri) }.getOrNull() ?: return null
        val colon = docId.indexOf(':')
        if (colon <= 0) return null
        val volume = docId.substring(0, colon)
        val rest = docId.substring(colon + 1)
        return when {
            volume == "primary" -> "/storage/emulated/0/$rest".trimEnd('/')
            volume == "raw" -> rest
            volume.matches(Regex("[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}")) -> "/storage/$volume/$rest".trimEnd('/')
            else -> null
        }
    }

    private fun scanFolder(folder: File) {
        val cancelled = java.util.concurrent.atomic.AtomicBoolean(false)
        val progress = AlertDialog.Builder(this)
            .setTitle(tr("Looking for games", "Ищу игры"))
            .setMessage(tr("${folder.absolutePath}\n.app bundles, ${MacBundles.MAX_DEPTH} levels deep…",
                "${folder.absolutePath}\nБандлы .app, на ${MacBundles.MAX_DEPTH} уровня вглубь…"))
            .setNegativeButton(tr("Cancel", "Отмена")) { _, _ -> cancelled.set(true) }
            .setOnCancelListener { cancelled.set(true) }
            .show()
        Thread {
            // Every executable scan happens here, off the UI thread.
            val found = runCatching { MacBundles.scan(folder) { cancelled.get() } }.getOrDefault(emptyList())
            runOnUiThread {
                if (progress.isShowing) progress.dismiss()
                if (!cancelled.get() && !isFinishing && !isDestroyed) offerFound(folder, found)
            }
        }.start()
    }

    private fun offerFound(folder: File, found: List<MacBundle>) {
        if (found.isEmpty()) {
            AlertDialog.Builder(this)
                .setTitle(tr("No games found", "Игры не найдены"))
                .setMessage(tr("${folder.absolutePath} has no .app folder with Contents/Info.plist within " +
                    "${MacBundles.MAX_DEPTH} levels. Choose the folder that holds the game's .app.",
                    "В ${folder.absolutePath} нет папки .app с Contents/Info.plist на глубине до " +
                        "${MacBundles.MAX_DEPTH} уровней. Выберите папку, в которой лежит .app игры."))
                .setPositiveButton("OK", null)
                .show()
            return
        }
        // One bundle id once (the same game copied twice in the folder: the first copy found).
        val bundles = found.distinctBy { it.bundleId }
        if (bundles.size == 1) {
            addBundles(bundles)
            return
        }
        val checked = BooleanArray(bundles.size) { true }
        val labels = bundles.map { b ->
            "${b.name}${if (b.version.isNotEmpty()) " " + b.version else ""}\n${b.appDir.absolutePath}" +
                (b.problem?.let { "\n$it" } ?: "")
        }.toTypedArray()
        AlertDialog.Builder(this)
            .setTitle(tr("Found ${bundles.size} games", "Найдено игр: ${bundles.size}"))
            .setMultiChoiceItems(labels, checked) { _, i, on -> checked[i] = on }
            .setPositiveButton(tr("Add", "Добавить")) { _, _ -> addBundles(bundles.filterIndexed { i, _ -> checked[i] }) }
            .setNegativeButton(tr("Cancel", "Отмена"), null)
            .show()
    }

    private fun addBundles(bundles: List<MacBundle>) {
        if (bundles.isEmpty()) return
        Thread {
            val added = bundles.map { GameLibrary.add(applicationContext, it) }
            runOnUiThread {
                if (isFinishing || isDestroyed) return@runOnUiThread
                games = GameLibrary.load(this)
                showGames()
                val broken = added.filter { it.problem.isNotEmpty() }
                val text = if (added.size == 1) {
                    val e = added[0]
                    if (e.problem.isNotEmpty()) tr("${e.name} added, but it will not run: ${e.problem}",
                        "${e.name} добавлена, но не запустится: ${e.problem}")
                    else tr("${e.name} added", "${e.name} добавлена")
                } else {
                    tr("Added ${added.size} games", "Добавлено игр: ${added.size}") +
                        if (broken.isNotEmpty()) tr(" (${broken.size} will not run)", " (не запустятся: ${broken.size})") else ""
                }
                Toast.makeText(this, text, Toast.LENGTH_LONG).show()
            }
        }.start()
    }

    // ---------------------------------------------------------------- components

    private fun showComponents() {
        val col = componentsBody
        col.removeAllViews()
        col.addView(ui.screenTitle(tr("Components", "Компоненты"), tr("Shared by all games", "Общие для всех игр"), compact = ui.landscape))
        col.addView(spacer(if (ui.landscape) 10 else 18))

        val drv = ui.panel()
        drv.addView(ui.header("", tr("Vulkan drivers", "Драйверы Vulkan"), "adrenotools"))
        drv.addView(componentRow(tr("System driver", "Системный драйвер"),
            tr("Built into the phone · always available", "Встроен в телефон · доступен всегда"), null, null))
        val drivers = DriverStore.list(this)
        for (d in drivers) {
            val meta = listOf(d.vendor, d.driverVersion, "${d.sizeBytes / (1024 * 1024)} MiB").filter { it.isNotBlank() }
                .joinToString(" · ")
            val warn = if (d.minApi > Build.VERSION.SDK_INT) tr("Needs Android API ${d.minApi}+", "Требует Android API ${d.minApi}+") else null
            drv.addView(ui.divider())
            drv.addView(componentRow(d.name, meta, warn) {
                Components.confirmDeleteDriver(this, d) { showComponents() }
            })
        }
        drv.addView(ui.ghost(tr("Install from a .zip file", "Установить из файла .zip")) {
            startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
                addCategory(Intent.CATEGORY_OPENABLE)
                type = "*/*"
                putExtra(Intent.EXTRA_MIME_TYPES, arrayOf("application/zip", "application/x-zip-compressed", "application/octet-stream"))
            }, REQ_PICK_DRIVER)
        }, ui.full(View(this), 14))
        drv.addView(ui.body(tr("adrenotools packages (.zip with meta.json): Mesa Turnip, Qualcomm. Which driver a game " +
            "uses is chosen on that game's Graphics page. If a driver fails to load, the game starts on the system " +
            "driver and the log says why.",
            "Пакеты adrenotools (.zip с meta.json): Mesa Turnip, Qualcomm. Какой драйвер использует игра, выбирается " +
                "на странице «Графика» этой игры. Если драйвер не загрузится, игра запустится на системном — причина " +
                "будет в логе."), Ui.DIM, 12f))
        col.addView(drv, ui.panelLp())

        val fg = ui.panel()
        fg.addView(ui.header("", tr("Frame generation", "Генерация кадров"), "LSFG"))
        val dll = Components.lsfgDll(this)
        fg.addView(componentRow("Lossless.dll",
            if (dll.exists()) tr("Installed · ${dll.length() / 1024} KiB", "Установлен · ${dll.length() / 1024} KiB")
            else tr("Not installed: LSFG frame generation is unavailable", "Не установлен — генерация кадров LSFG недоступна"),
            null,
            if (dll.exists()) ({ Components.deleteLsfg(this); showComponents() }) else null))
        fg.addView(ui.ghost(tr("Choose Lossless.dll", "Выбрать Lossless.dll")) {
            startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
                addCategory(Intent.CATEGORY_OPENABLE)
                type = "*/*"
            }, REQ_PICK_LSFG)
        }, ui.full(View(this), 14))
        fg.addView(ui.body(tr("LSFG (Lossless Scaling 3.1) inserts frames between the game's frames. Its shaders come " +
            "from your own Lossless.dll, from the folder of the Lossless Scaling program installed through Steam; " +
            "the file is not part of the app.",
            "LSFG (Lossless Scaling 3.1) вставляет кадры между кадрами игры. Шейдеры берутся из вашего файла " +
                "Lossless.dll из папки программы Lossless Scaling, установленной в Steam; в приложение он не входит."),
            Ui.DIM, 12f))
        col.addView(fg, ui.panelLp())
        if (ui.landscape) ui.twoColumns(col, 2, contentWidth())
    }

    /** A component in a list: name, a quiet line, an optional warning, and a delete button when it can be removed. */
    private fun componentRow(name: String, meta: String, warning: String?, onDelete: (() -> Unit)?): View =
        LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, dp(6), 0, dp(6))
            addView(LinearLayout(this@LibraryActivity).apply {
                orientation = LinearLayout.VERTICAL
                addView(TextView(this@LibraryActivity).apply {
                    text = name
                    setTextColor(Ui.TEXT)
                    textSize = 15f
                    typeface = Ui.MEDIUM
                })
                if (meta.isNotEmpty()) addView(TextView(this@LibraryActivity).apply {
                    text = meta
                    setTextColor(Ui.MUTED)
                    textSize = 12.5f
                    setPadding(0, dp(2), 0, 0)
                })
                if (warning != null) addView(TextView(this@LibraryActivity).apply {
                    text = warning
                    setTextColor(Ui.WARN)
                    textSize = 12.5f
                    setPadding(0, dp(2), 0, 0)
                })
            }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            if (onDelete != null) addView(ui.iconButton(Icon.TRASH, Ui.DANGER) { onDelete() })
        }

    // ---------------------------------------------------------------- settings

    private fun showSettings() {
        val col = settingsBody
        col.removeAllViews()
        col.addView(ui.screenTitle(tr("Settings", "Настройки"),
            tr("The launcher's own; a game's settings are on its screen", "Самого лаунчера; настройки игры — на её экране"),
            compact = ui.landscape))
        col.addView(spacer(if (ui.landscape) 10 else 18))

        val lang = ui.panel()
        lang.addView(ui.header("", tr("Language", "Язык")))
        lang.addView(ui.segmented(listOf("English", "Русский"), if (L10n.russian) 1 else 0) { i ->
            val ru = i == 1
            if (L10n.russian != ru) {
                L10n.setRussian(this, ru)
                recreate()
            }
        }.first)
        col.addView(lang, ui.panelLp())

        val access = ui.panel()
        access.addView(ui.header("", tr("File access", "Доступ к файлам")))
        access.addView(ui.stat(tr("Access to all files", "Доступ ко всем файлам"),
            if (hasAccess()) tr("Granted", "Выдан") else tr("Not granted", "Не выдан"), if (hasAccess()) Ui.OK else Ui.DANGER))
        access.addView(ui.body(tr("Needed to read the games you add and to write logs into the game's folder. Game " +
            "files are only read.",
            "Нужен, чтобы читать добавленные игры и писать логи в папку игры. Файлы игр только читаются."), Ui.DIM, 12f))
        if (!hasAccess()) {
            access.addView(ui.ghost(tr("Grant file access", "Выдать доступ к файлам")) { requestAccess() }, ui.full(View(this), 12))
        }
        col.addView(access, ui.panelLp())

        val about = ui.panel()
        about.addView(ui.header("", tr("About", "О приложении")))
        about.addView(ui.stat("Machlator", runCatching { packageManager.getPackageInfo(packageName, 0).versionName }.getOrNull() ?: "?", Ui.TEXT))
        about.addView(ui.stat(tr("Phone", "Телефон"), "${Build.MANUFACTURER} ${Build.MODEL}", Ui.TEXT))
        about.addView(ui.stat(tr("Processor", "Процессор"), SocNames.brand(), Ui.TEXT))
        about.addView(ui.stat("Android", Build.VERSION.RELEASE ?: "?", Ui.TEXT))
        about.addView(ui.ghost(tr("Licences", "Лицензии")) { showLicences() }, ui.full(View(this), 12))
        col.addView(about, ui.panelLp())
        if (ui.landscape) ui.twoColumns(col, 2, contentWidth())
    }

    /** The licence texts that travel inside the APK (assets/licenses/, put there by tools/build_apk.py). */
    private fun showLicences() {
        val names = runCatching { assets.list("licenses")?.sorted() }.getOrNull().orEmpty()
        if (names.isEmpty()) {
            Toast.makeText(this, tr("No licence texts in this build", "В этой сборке нет текстов лицензий"), Toast.LENGTH_SHORT).show()
            return
        }
        AlertDialog.Builder(this)
            .setTitle(tr("Licences", "Лицензии"))
            .setItems(names.toTypedArray()) { _, which ->
                val text = runCatching { assets.open("licenses/${names[which]}").bufferedReader().use { it.readText() } }
                    .getOrElse { it.message ?: "?" }
                val body = TextView(this).apply {
                    this.text = text
                    textSize = 11.5f
                    typeface = Ui.MONO
                    setTextIsSelectable(true)
                    setPadding(dp(20), dp(12), dp(20), dp(12))
                }
                AlertDialog.Builder(this).setTitle(names[which]).setView(ScrollView(this).apply { addView(body) })
                    .setPositiveButton("OK", null).show()
            }
            .show()
    }
}
