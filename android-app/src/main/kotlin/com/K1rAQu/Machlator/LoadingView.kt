package com.K1rAQu.Machlator

import android.content.Context
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Outline
import android.graphics.Paint
import android.graphics.RectF
import android.os.SystemClock
import android.view.Gravity
import android.view.View
import android.view.ViewOutlineProvider
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView

/**
 * The screen between "Start" and the game's first frame: the game's icon and name, what is being done now and for how
 * long, in the order of the start (user, 2026-12-10): the store's sign-in when the game has one ("Steam sign-in", with
 * its choices when it fails), the shader and pipeline warm-up with a real progress bar, loading the game. One line says
 * which, no row of steps. In the launcher's look; it covers the black surface until the game presents, then fades away.
 *
 * The launcher shows the same view the moment "Start" or "Play" is pressed ([starting]), so the way into the game is
 * one still picture: the icon and the name stay where they are while the launcher's screen, the game's page and the
 * game's own process take over from one another (user, 2026-12-10: a grey screen for a couple of seconds came first).
 * For the same reason nothing here moves once it is shown: the icon, the name and the stage lines stand as one block in
 * the middle of the screen, each line with its room kept whether it has text or not, and until the game's own start
 * begins the bar is an empty track ([still]).
 *
 * [store]: the name of the store signed in to first ("Steam", "Epic Games"), "" = none.
 */
class LoadingView(ctx: Context, gameName: String, iconFile: java.io.File?, store: String = "") : LinearLayout(ctx) {
    companion object {
        /** The stage line of a store's sign-in: "Steam sign-in". */
        fun signInTitle(store: String) = tr("$store sign-in", "Авторизация $store", "Авторизація $store")
    }

    /** A rounded progress bar: a fraction, or a block sliding back and forth while there is no number to show. */
    private class Bar(ctx: Context) : View(ctx) {
        private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val rect = RectF()
        var fraction = -1f  // < 0 = indeterminate
            set(v) {
                field = v
                invalidate()
            }

        /** The empty track, nothing sliding: a picture that does not move cannot be seen to stall ([LoadingView.still]). */
        var still = false
            set(v) {
                if (field == v) return
                field = v
                invalidate()
            }

        override fun onDraw(canvas: Canvas) {
            val w = width.toFloat()
            val h = height.toFloat()
            val r = h / 2f
            paint.color = Ui.SURFACE_HI
            rect.set(0f, 0f, w, h)
            canvas.drawRoundRect(rect, r, r, paint)
            paint.color = Ui.ACCENT
            if (still && fraction < 0f) return
            if (fraction >= 0f) {
                rect.set(0f, 0f, (w * fraction.coerceIn(0f, 1f)).coerceAtLeast(h), h)
                canvas.drawRoundRect(rect, r, r, paint)
            } else {
                // A block a quarter of the bar wide, there and back in 1.6 s.
                val t = (SystemClock.uptimeMillis() % 1600L) / 1600f
                val p = if (t < 0.5f) t * 2f else 2f - t * 2f
                val bw = w * 0.25f
                val x = (w - bw) * (p * p * (3f - 2f * p))
                rect.set(x, 0f, x + bw, h)
                canvas.drawRoundRect(rect, r, r, paint)
                postInvalidateOnAnimation()
            }
        }
    }

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    private val stageText = TextView(ctx).apply {
        setTextColor(Ui.TEXT)
        textSize = 16f
        typeface = Ui.MEDIUM
        gravity = Gravity.CENTER
        setLines(1)
        ellipsize = android.text.TextUtils.TruncateAt.END
    }
    private val detailText = TextView(ctx).apply {
        setTextColor(Ui.MUTED)
        textSize = 13f
        gravity = Gravity.CENTER
        setLines(1)  // its room is kept while it is empty: the lines under it do not jump when the seconds appear
        ellipsize = android.text.TextUtils.TruncateAt.END
        setPadding(dp(24), dp(8), dp(24), 0)
    }
    private val hintText = TextView(ctx).apply {
        setTextColor(Ui.DIM)
        textSize = 12.5f
        gravity = Gravity.CENTER
        setLineSpacing(0f, 1.15f)
        minLines = 2  // room for a hint from the start: the buttons under it stay where they are
        setPadding(dp(24), dp(18), dp(24), 0)
    }
    private val bar = Bar(ctx)

    /** The buttons of a choice (a sign-in that failed); hidden otherwise. */
    private val actions = LinearLayout(ctx).apply {
        orientation = HORIZONTAL
        gravity = Gravity.CENTER
        setPadding(0, dp(18), 0, 0)
        visibility = GONE
    }

    /** Empty room above [core]: its height is what puts the block in the middle of the screen ([onMeasure]). */
    private val spacer = View(ctx)

    /** What is always there, and what the eye takes for the picture: icon, name, stage, bar, the line under it. */
    private val core = LinearLayout(ctx).apply {
        orientation = VERTICAL
        gravity = Gravity.CENTER_HORIZONTAL
    }

    /** What comes and goes (a hint, the buttons of a choice): it hangs under [core] and moves nothing above it. */
    private val tail = LinearLayout(ctx).apply {
        orientation = VERTICAL
        gravity = Gravity.CENTER_HORIZONTAL
    }

    init {
        orientation = VERTICAL
        setBackgroundColor(Ui.BG)
        isClickable = true  // touches do not reach the controls while the game is not on screen
        // The block of icon, name and stage lines stands in the middle of the screen, upright or on its side (user,
        // 2026-12-10: on a screen lying on its side it sat above the middle). The hint and the buttons hang under it.
        val bmp = iconFile?.takeIf { it.isFile }?.let { runCatching { BitmapFactory.decodeFile(it.absolutePath) }.getOrNull() }
        val radius = dp(22).toFloat()
        if (bmp != null) {
            core.addView(ImageView(ctx).apply {
                setImageBitmap(bmp)
                scaleType = ImageView.ScaleType.FIT_CENTER
                outlineProvider = object : ViewOutlineProvider() {
                    override fun getOutline(view: View, outline: Outline) = outline.setRoundRect(0, 0, view.width, view.height, radius)
                }
                clipToOutline = true
            }, LayoutParams(dp(84), dp(84)))
        } else {
            core.addView(TextView(ctx).apply {
                text = gameName.trim().take(1).uppercase()
                setTextColor(Ui.ACCENT)
                textSize = 38f
                typeface = Ui.BOLD
                gravity = Gravity.CENTER
                background = RoundDrawable(Ui.SURFACE_HI, 0, 0f, radius)
            }, LayoutParams(dp(84), dp(84)))
        }
        core.addView(TextView(ctx).apply {
            text = gameName
            setTextColor(Ui.TEXT)
            textSize = 22f
            typeface = Ui.BOLD
            gravity = Gravity.CENTER
            maxLines = 1
            ellipsize = android.text.TextUtils.TruncateAt.END
            setPadding(dp(24), dp(14), dp(24), dp(14))
        })
        core.addView(stageText)
        core.addView(bar, LayoutParams(dp(300), dp(6)).apply { topMargin = dp(12) })
        core.addView(detailText)
        tail.addView(hintText)
        tail.addView(actions)
        addView(spacer, LayoutParams(LayoutParams.MATCH_PARENT, 0))
        addView(core, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
        addView(tail, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
        set(0, 0, 0, 0)
        if (store.isNotEmpty()) signIn(signInTitle(store), "")
    }

    /**
     * [core] in the middle of the height. It stands higher only when what hangs under it would not fit otherwise: the
     * buttons of a choice on a low screen (a sign-in that failed), by as much as they need.
     */
    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        // First with no room above: what hangs under is then measured at its full height, not at what an earlier
        // pass left it.
        val lp = spacer.layoutParams
        lp.height = 0
        super.onMeasure(widthMeasureSpec, heightMeasureSpec)
        val room = measuredHeight - core.measuredHeight
        val above = minOf(room / 2, room - tail.measuredHeight).coerceAtLeast(0)
        if (above != 0) {
            lp.height = above
            super.onMeasure(widthMeasureSpec, heightMeasureSpec)
        }
    }

    /**
     * True: nothing on the screen moves (the bar is an empty track). For the stretch of a start when this process or
     * the system is busy with something else and a moving bar would only show it stalling: the launcher building the
     * game's page, the game's process coming up, the screen turning on its side.
     */
    var still: Boolean
        get() = bar.still
        set(v) {
            bar.still = v
        }

    /**
     * The store's sign-in, before the runtime starts: [stage] the line in large type, [detail] under it, [hint] the
     * quiet line. [choices]: none = waiting (the bar runs); one = waiting with a way out (e.g. "start without Steam")
     * under the running bar; more = a choice to make, the first one the main choice (the bar goes).
     */
    fun signIn(stage: String, detail: String, hint: String = "", choices: List<Pair<String, () -> Unit>> = emptyList()) {
        stageText.text = stage
        detailText.text = detail
        hintText.text = hint
        bar.visibility = if (choices.isEmpty() || choices.size == 1) VISIBLE else GONE
        bar.fraction = -1f
        showChoices(choices)
    }

    /** The line under the sign-in's title while it waits (the host's stage and the seconds); the buttons stay. */
    fun signInDetail(detail: String) {
        detailText.text = detail
    }

    /** The store's step is done: the buttons go, the runtime's stages follow on the same lines. */
    fun signedIn() {
        showChoices(emptyList())
        bar.visibility = VISIBLE
    }

    private fun showChoices(choices: List<Pair<String, () -> Unit>>) {
        actions.removeAllViews()
        actions.visibility = if (choices.isEmpty()) GONE else VISIBLE
        choices.forEachIndexed { i, (label, act) ->
            val main = i == 0 && choices.size > 1
            actions.addView(TextView(context).apply {
                text = label
                textSize = 14f
                typeface = Ui.MEDIUM
                gravity = Gravity.CENTER
                minWidth = dp(150)
                minimumHeight = dp(46)
                setPadding(dp(20), dp(12), dp(20), dp(12))
                setTextColor(if (main) Ui.ON_ACCENT else Ui.TEXT)
                background = RoundDrawable(if (main) Ui.ACCENT else Ui.SURFACE_HI, 0, 0f, dp(14).toFloat())
                isClickable = true
                setOnClickListener {
                    // One answer: the buttons go at once (a second tap must not answer again).
                    showChoices(emptyList())
                    act()
                }
            }, LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT).apply {
                if (i > 0) leftMargin = dp(12)
            })
        }
    }

    /**
     * [stage]: what MachlatorJni.nativeGetStartupProgress reports (1 warm-up shaders, 2 warm-up pipelines, 3 loading
     * the game, 4 the game starts, else starting); [done] of [total] for the stages that count; [secs] since start.
     */
    fun set(stage: Int, done: Int, total: Int, secs: Long, heat: Int = 0) {
        val counted = (stage == 1 || stage == 2) && total > 0
        stageText.text = when (stage) {
            1 -> tr("Preparing shaders", "Подготовка шейдеров", "Підготовка шейдерів")
            2 -> tr("Compiling pipelines", "Компиляция пайплайнов", "Компіляція пайплайнів")
            3 -> tr("Loading the game", "Загрузка игры", "Завантаження гри")
            4 -> tr("The game is starting", "Игра запускается", "Гра запускається")
            else -> tr("Starting", "Запуск", "Запуск")
        }
        bar.fraction = if (counted) done.toFloat() / total else -1f
        val time = if (secs >= 60) tr("${secs / 60} min ${secs % 60} s", "${secs / 60} мин ${secs % 60} с", "${secs / 60} хв ${secs % 60} с") else tr("$secs s", "$secs с", "$secs с")
        // No "0 s": the first second looks exactly like the launcher's own picture of the start ([starting]).
        detailText.text = if (counted) "${done * 100L / total} % · $done / $total · $time" else if (secs > 0) time else ""
        hintText.text = when (stage) {
            // heat: the compile governor's level (compile_gov): 2+ = fewer compile threads and rests between jobs.
            1, 2 -> if (heat >= 2) tr("The phone is hot: compiling slower so it can cool down (setting: Game → Shaders).",
                "Телефон нагрелся: компиляция замедлена, чтобы он остыл (настройка: Игра → Шейдеры).",
                "Телефон нагрівся: компіляцію сповільнено, щоб він охолов (налаштування: Гра → Шейдери).")
            else tr("Done once for what the game has shown so far: afterwards it runs without these stutters.",
                "Делается один раз для того, что игра уже показывала: дальше она идёт без этих рывков.",
                "Робиться один раз для того, що гра вже показувала: далі вона йде без цих ривків.")
            3, 4 -> if (secs >= 20) tr("A large game takes a minute or two to start.", "Большая игра запускается минуту-две.",
                "Велика гра запускається хвилину-дві.") else ""
            else -> ""
        }
    }

    /** The launcher's picture of a start that has just been asked for: the stage line and the empty bar, nothing moving. */
    fun starting() {
        set(0, 0, 0, 0)
        still = true
    }

    /** The game has presented its first frame: fade out and stay gone. */
    fun finish() {
        if (visibility != VISIBLE) return
        isClickable = false
        animate().alpha(0f).setDuration(350L).withEndAction { visibility = GONE }.start()
    }
}
