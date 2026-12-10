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
 * [store]: the name of the store signed in to first ("Steam", "Epic Games"), "" = none.
 */
class LoadingView(ctx: Context, gameName: String, iconFile: java.io.File?, store: String = "") : LinearLayout(ctx) {
    companion object {
        /** The stage line of a store's sign-in: "Steam sign-in". */
        fun signInTitle(store: String) = tr("$store sign-in", "Авторизация $store")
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

        override fun onDraw(canvas: Canvas) {
            val w = width.toFloat()
            val h = height.toFloat()
            val r = h / 2f
            paint.color = Ui.SURFACE_HI
            rect.set(0f, 0f, w, h)
            canvas.drawRoundRect(rect, r, r, paint)
            paint.color = Ui.ACCENT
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
    }
    private val detailText = TextView(ctx).apply {
        setTextColor(Ui.MUTED)
        textSize = 13f
        gravity = Gravity.CENTER
        setPadding(0, dp(8), 0, 0)
    }
    private val hintText = TextView(ctx).apply {
        setTextColor(Ui.DIM)
        textSize = 12.5f
        gravity = Gravity.CENTER
        setLineSpacing(0f, 1.15f)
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

    init {
        orientation = VERTICAL
        gravity = Gravity.CENTER
        setBackgroundColor(Ui.BG)
        isClickable = true  // touches do not reach the controls while the game is not on screen
        val bmp = iconFile?.takeIf { it.isFile }?.let { runCatching { BitmapFactory.decodeFile(it.absolutePath) }.getOrNull() }
        val radius = dp(22).toFloat()
        if (bmp != null) {
            addView(ImageView(ctx).apply {
                setImageBitmap(bmp)
                scaleType = ImageView.ScaleType.FIT_CENTER
                outlineProvider = object : ViewOutlineProvider() {
                    override fun getOutline(view: View, outline: Outline) = outline.setRoundRect(0, 0, view.width, view.height, radius)
                }
                clipToOutline = true
            }, LayoutParams(dp(84), dp(84)))
        } else {
            addView(TextView(ctx).apply {
                text = gameName.trim().take(1).uppercase()
                setTextColor(Ui.ACCENT)
                textSize = 38f
                typeface = Ui.BOLD
                gravity = Gravity.CENTER
                background = RoundDrawable(Ui.SURFACE_HI, 0, 0f, radius)
            }, LayoutParams(dp(84), dp(84)))
        }
        addView(TextView(ctx).apply {
            text = gameName
            setTextColor(Ui.TEXT)
            textSize = 22f
            typeface = Ui.BOLD
            gravity = Gravity.CENTER
            maxLines = 1
            ellipsize = android.text.TextUtils.TruncateAt.END
            setPadding(dp(24), dp(14), dp(24), dp(14))
        })
        addView(stageText)
        addView(bar, LayoutParams(dp(300), dp(6)).apply { topMargin = dp(12) })
        addView(detailText)
        addView(hintText)
        addView(actions)
        set(0, 0, 0, 0)
        if (store.isNotEmpty()) signIn(signInTitle(store), "")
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
            1 -> tr("Preparing shaders", "Подготовка шейдеров")
            2 -> tr("Compiling pipelines", "Компиляция пайплайнов")
            3 -> tr("Loading the game", "Загрузка игры")
            4 -> tr("The game is starting", "Игра запускается")
            else -> tr("Starting", "Запуск")
        }
        bar.fraction = if (counted) done.toFloat() / total else -1f
        val time = if (secs >= 60) tr("${secs / 60} min ${secs % 60} s", "${secs / 60} мин ${secs % 60} с") else tr("$secs s", "$secs с")
        detailText.text = if (counted) "${done * 100L / total} % · $done / $total · $time" else time
        hintText.text = when (stage) {
            // heat: the compile governor's level (compile_gov): 2+ = fewer compile threads and rests between jobs.
            1, 2 -> if (heat >= 2) tr("The phone is hot: compiling slower so it can cool down (setting: Game → Shaders).",
                "Телефон нагрелся: компиляция замедлена, чтобы он остыл (настройка: Игра → Шейдеры).")
            else tr("Done once for what the game has shown so far: afterwards it runs without these stutters.",
                "Делается один раз для того, что игра уже показывала: дальше она идёт без этих рывков.")
            3, 4 -> if (secs >= 20) tr("A large game takes a minute or two to start.", "Большая игра запускается минуту-две.") else ""
            else -> ""
        }
    }

    /** The game has presented its first frame: fade out and stay gone. */
    fun finish() {
        if (visibility != VISIBLE) return
        isClickable = false
        animate().alpha(0f).setDuration(350L).withEndAction { visibility = GONE }.start()
    }
}
