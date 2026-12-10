package com.K1rAQu.Machlator

import android.view.View
import android.widget.LinearLayout
import android.widget.TextView

/** Puts the rows of one OverlayItem into OverlayHost.units (OverlayRows). */
typealias OverlayBuilder = (OverlayHost, OverlayItem) -> Unit

/**
 * The pages of the in-game overlay. What a page holds and in what order is OverlayModel.items; here every block's id
 * finds the function that makes its rows. A block the model names and no page draws is written to the log by its id: it
 * would otherwise be a setting that silently went missing.
 *
 * A page is one block (user, 2026-12-10): one card holding every row of the section, no titles of its own (the rail
 * says which section is open); on a sheet wide enough (a tablet) the rows stand in two columns inside it.
 */
object OverlayPages {
    private val builders: Map<String, OverlayBuilder> =
        GamePage.builders + PicturePage.builders + PerformancePage.builders + ControlsPage.builders +
            GameGraphicsPage.builders + DebugPage.builders

    /** Fills [into] with the block of [section] from the settings as they are now; [widthPx]: the page's width. */
    fun build(h: OverlayHost, section: OverlaySection, into: LinearLayout, widthPx: Int) {
        into.removeAllViews()
        h.ticks.clear()
        // Every item's rows make one group; the groups stand on the page itself (user, 2026-12-10: no box around them),
        // a thin line between one group and the next.
        val groups = ArrayList<View>()
        for (item in OverlayModel.items(section, h.facts)) {
            val b = builders[item.id]
            if (b == null) {
                MachlatorJni.nativeLogLine("Overlay: no view for the block '${item.id}' of section $section")
                continue
            }
            h.units.clear()
            b(h, item)
            if (h.units.isEmpty()) continue
            groups += LinearLayout(h.activity).apply {
                orientation = LinearLayout.VERTICAL
                for (u in h.units) addView(u, fullWidth())
            }
        }
        h.units.clear()
        val block = LinearLayout(h.activity).apply { orientation = LinearLayout.VERTICAL }
        val density = h.activity.resources.displayMetrics.density
        val inner = widthPx
        val units = groups
        if (widthPx / density >= OverlayModel.TWO_COLUMNS_DP && units.size >= 2) {
            // Two columns, the order kept: the first rows to the left, the rest to the right, split where the heights
            // come closest to even.
            val gap = h.dp(20)
            val colW = (inner - gap) / 2
            val heights = units.map {
                it.measure(View.MeasureSpec.makeMeasureSpec(colW, View.MeasureSpec.EXACTLY),
                    View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED))
                if (it.visibility == View.GONE) 0 else it.measuredHeight
            }
            val total = heights.sum()
            var acc = 0
            var split = units.size - 1
            for (i in units.indices) {
                if (acc + heights[i] / 2 >= total / 2) { split = i.coerceAtLeast(1); break }
                acc += heights[i]
            }
            val left = LinearLayout(h.activity).apply { orientation = LinearLayout.VERTICAL }
            val right = LinearLayout(h.activity).apply { orientation = LinearLayout.VERTICAL }
            units.forEachIndexed { i, u -> addGroup(h, if (i < split) left else right, u) }
            block.addView(LinearLayout(h.activity).apply {
                orientation = LinearLayout.HORIZONTAL
                addView(left, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
                // A thin upright line between the columns too.
                addView(View(h.activity).apply { setBackgroundColor(Ui.LINE) },
                    LinearLayout.LayoutParams(h.dp(1), LinearLayout.LayoutParams.MATCH_PARENT).apply { leftMargin = gap / 2; rightMargin = gap / 2 })
                addView(right, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            })
        } else {
            for (u in units) addGroup(h, block, u)
        }
        into.addView(block, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))
    }

    /** A group into a column: after the first one, a hairline with room above and below it. */
    private fun addGroup(h: OverlayHost, column: LinearLayout, group: View) {
        if (column.childCount > 0) {
            column.addView(View(h.activity).apply { setBackgroundColor(Ui.LINE) },
                LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, h.dp(1)).apply { topMargin = h.dp(8); bottomMargin = h.dp(8) })
        }
        column.addView(group, fullWidth())
    }

    private fun fullWidth() = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT)

    /** Every block id some page draws (the launcher-side self-check and the log line above use the same map). */
    val drawn: Set<String> get() = builders.keys
}

/** The "after a restart" mark of an item, "" when it applies at once. */
internal fun OverlayHost.tagOf(item: OverlayItem): String = OverlayModel.applyLabel(item.apply(facts))

/** The first page: the HUD over the game and how this panel behaves. */
internal object GamePage {
    val builders: Map<String, OverlayBuilder> = mapOf("hud_mode" to ::hudMode, "hud_place" to ::hudPlace, "panel" to ::panel)

    @Suppress("UNUSED_PARAMETER")
    private fun hudMode(h: OverlayHost, item: OverlayItem) {
        // One button that steps through the modes (user, 2026-12-10). The pipeline rows are switched on in Debug.
        h.cycleRow("HUD", tr("Compact: frames per second and the frame time. Detailed: also CPU, GPU and memory load and " +
            "temperatures.", "Компактный: кадры в секунду и время кадра. Подробный: ещё нагрузка CPU, GPU, памяти и " +
            "температуры.",
                "Компактний: кадри за секунду і час кадру. Докладний: ще навантаження CPU, GPU, пам'яті й температури."), LiveSettings.HUD_LABELS, h.live.hudMode.coerceIn(0, 2)) { i ->
            h.live.hudMode = i
            h.save()
            h.onHudChanged()
        }
    }

    @Suppress("UNUSED_PARAMETER")
    private fun hudPlace(h: OverlayHost, item: OverlayItem) {
        val live = h.live
        h.selectRow(tr("HUD position", "Положение HUD", "Розташування HUD"), "", GameHud.POSITION_LABELS, live.hudPos.coerceIn(0, 5)) { i ->
            live.hudPos = i
            h.save()
            h.onHudChanged()
        }
        h.selectRow(tr("HUD text size", "Размер текста HUD", "Розмір тексту HUD"), "", LiveSettings.HUD_SCALE_LABELS,
            LiveSettings.HUD_SCALES.indexOf(live.hudScale).coerceAtLeast(0)) { i ->
            live.hudScale = LiveSettings.HUD_SCALES[i]
            h.save()
            h.onHudChanged()
        }
        h.sliderRow(tr("HUD opacity", "Непрозрачность HUD", "Непрозорість HUD"), "", 20, 100, live.hudOpacity, 5, { "$it %" },
            onChange = { v ->
                live.hudOpacity = v
                h.onHudChanged()
            },
            onDone = { h.save() })
    }

    @Suppress("UNUSED_PARAMETER")
    private fun panel(h: OverlayHost, item: OverlayItem) {
        val prefs = h.live.overlay
        h.switchRow(tr("Pause while this panel is open", "Пауза, пока открыта панель", "Пауза, поки відкрито панель"),
            tr("The game is told its window lost the focus; most games pause, some only mute the sound.",
                "Игре сообщается, что окно потеряло фокус: большинство игр встаёт на паузу, некоторые только глушат звук.",
                "Грі повідомляється, що вікно втратило фокус: більшість ігор стає на паузу, деякі лише глушать звук."),
            prefs.pauseOnOpen) { on ->
            prefs.pauseOnOpen = on
            h.save()
            h.onPanelPrefs()
        }
        h.selectRow(tr("Panel side", "Сторона панели", "Сторона панелі"), "", listOf(tr("Left", "Слева", "Ліворуч"), tr("Right", "Справа", "Праворуч")),
            if (prefs.leftSide) 0 else 1) { i ->
            prefs.leftSide = i == 0
            h.save()
            h.onPanelPrefs()
        }
    }
}

/** The on-screen controls: which layout, how it shows, how the camera and the gyroscope answer. */
internal object ControlsPage {
    val builders: Map<String, OverlayBuilder> = mapOf(
        "layout" to ::layout, "controls_show" to ::show, "look" to ::look, "haptics" to ::haptics, "gyro" to ::gyro)

    @Suppress("UNUSED_PARAMETER")
    private fun layout(h: OverlayHost, item: OverlayItem) {
        // The same block the launcher's game screen has; here it also opens the editor over the game.
        h.block(ControlProfilesBlock(h.activity, h.ui, h.controls, onChanged = { h.onPadChanged() }, onEdit = { h.onEditLayout() }).root)
    }

    @Suppress("UNUSED_PARAMETER")
    private fun show(h: OverlayHost, item: OverlayItem) {
        val live = h.live
        h.switchRow(tr("On-screen controls", "Экранное управление", "Екранне керування"),
            tr("Off: only the service buttons stay on screen.", "Выкл: на экране остаются только служебные кнопки.",
                "Вимк: на екрані залишаються лише службові кнопки."),
            live.padEnabled) { on ->
            live.padEnabled = on
            h.save()
            h.onPadChanged()
        }
        h.selectRow(tr("Hide when not touched", "Скрывать без касаний", "Ховати без дотиків"),
            tr("Hidden controls keep working: the first touch presses and brings them back.",
                "Скрытые элементы работают: первое касание и нажимает, и возвращает их.",
                "Сховані елементи працюють: перший дотик і натискає, і повертає їх."),
            LiveSettings.AUTO_HIDE_LABELS, LiveSettings.AUTO_HIDE_SECONDS.indexOf(live.padAutoHideSec).coerceAtLeast(0)) { i ->
            live.padAutoHideSec = LiveSettings.AUTO_HIDE_SECONDS[i]
            h.save()
            h.onPadChanged()
        }
        h.sliderRow(tr("Opacity", "Непрозрачность", "Непрозорість"), "", 20, 100, live.padOpacity, 5, { "$it %" },
            onChange = { v ->
                live.padOpacity = v
                h.onPadChanged()
            },
            onDone = { h.save() })
        h.sliderRow(tr("Size of every control", "Размер всех элементов", "Розмір усіх елементів"),
            tr("Each control's own size is in the layout editor.", "Размер каждого элемента отдельно задаётся в редакторе раскладки.",
                "Розмір кожного елемента окремо задається в редакторі розкладки."),
            LiveSettings.PAD_SCALE_MIN, LiveSettings.PAD_SCALE_MAX, live.padScale, 5, { "$it %" },
            onChange = { v ->
                live.padScale = v
                h.onPadChanged()
            },
            onDone = { h.save() })
    }

    @Suppress("UNUSED_PARAMETER")
    private fun look(h: OverlayHost, item: OverlayItem) {
        val live = h.live
        h.sliderRow(tr("Look sensitivity", "Чувствительность обзора", "Чутливість огляду"),
            tr("The camera swipe, the camera area, a fire button that aims, a mouse stick.",
                "Свайп обзора, зона камеры, кнопка огня с прицелом, стик мыши.",
                "Свайп огляду, зона камери, кнопка вогню з прицілом, стік миші."),
            LiveSettings.LOOK_SENS_MIN, LiveSettings.LOOK_SENS_MAX, live.lookSens, 10, { "$it %" },
            onChange = { v ->
                live.lookSens = v
                h.onPadChanged()
            },
            onDone = { h.save() })
    }

    @Suppress("UNUSED_PARAMETER")
    private fun haptics(h: OverlayHost, item: OverlayItem) {
        h.selectRow(tr("Vibration on a press", "Вибрация при нажатии", "Вібрація під час натискання"), "", LiveSettings.HAPTIC_LABELS,
            h.live.padHaptics.coerceIn(0, 2)) { i ->
            h.live.padHaptics = i
            h.save()
            h.onPadChanged()
        }
    }

    @Suppress("UNUSED_PARAMETER")
    private fun gyro(h: OverlayHost, item: OverlayItem) {
        val live = h.live
        val extras = ArrayList<OverlayRow>()
        fun paint() = extras.forEach { it.shown = live.gyroMode != 0 }
        h.selectRow(tr("Gyroscope aiming", "Прицеливание гироскопом", "Прицілювання гіроскопом"),
            tr("\"Marked buttons\": only while a button marked \"Gyroscope while it is on\" is held, the aim button for instance.",
                "«С кнопками»: только пока зажата кнопка с отметкой «Гироскоп, пока включена», например прицел.",
                "«З кнопками»: лише поки затиснуто кнопку з позначкою «Гіроскоп, поки увімкнена», наприклад приціл."),
            LiveSettings.GYRO_LABELS, live.gyroMode.coerceIn(0, 2)) { i ->
            live.gyroMode = i
            h.save()
            h.onPadChanged()
            paint()
        }
        extras += h.sliderRow(tr("Gyroscope speed", "Скорость гироскопа", "Швидкість гіроскопа"), "", LiveSettings.LOOK_SENS_MIN,
            LiveSettings.LOOK_SENS_MAX, live.gyroSens, 10, { "$it %" },
            onChange = { v ->
                live.gyroSens = v
                h.onPadChanged()
            },
            onDone = { h.save() }).first
        extras += h.switchRow(tr("Invert up / down", "Инверсия по вертикали", "Інверсія по вертикалі"), "", live.gyroInvertY) { on ->
            live.gyroInvertY = on
            h.save()
            h.onPadChanged()
        }.first
        extras += h.switchRow(tr("Invert left / right", "Инверсия по горизонтали", "Інверсія по горизонталі"), "", live.gyroInvertX) { on ->
            live.gyroInvertX = on
            h.save()
            h.onPadChanged()
        }.first
        paint()
    }
}

/** Service things, away from the settings a player needs. */
internal object DebugPage {
    val builders: Map<String, OverlayBuilder> = mapOf("hud_pipelines" to ::hudPipelines, "frame_probe" to ::frameProbe,
        "log_tail" to ::logTail, "run_info" to ::runInfo)

    private const val LOG_LINES = 14

    /** The pipeline rows of the detailed HUD (user, 2026-12-10: off unless asked for here). */
    @Suppress("UNUSED_PARAMETER")
    private fun hudPipelines(h: OverlayHost, item: OverlayItem) {
        h.switchRow(tr("Pipelines in the HUD", "Пайплайны в HUD", "Пайплайни в HUD"),
            tr("The detailed HUD also shows the pipeline compiler: built, waiting, compiling.",
                "Подробный HUD показывает ещё и сборку пайплайнов: собрано, в очереди, компилируется.",
                "Докладний HUD показує ще й збирання пайплайнів: зібрано, у черзі, компілюється."),
            h.live.hudPipelines) { on ->
            h.live.hudPipelines = on
            h.save()
            h.onHudChanged()
        }
    }

    /** What every render pass of one frame wrote (PROBE lines in the log), for a black or broken picture. */
    @Suppress("UNUSED_PARAMETER")
    private fun frameProbe(h: OverlayHost, item: OverlayItem) {
        val b = h.ui.ghost(tr("Probe", "Снять", "Зняти"), Ui.ACCENT) {
            val ok = h.onFrameProbe("panel")
            h.toast(if (ok) tr("The next frame is probed: PROBE / PROBETEX lines in the log", "Следующий кадр будет снят: строки PROBE / PROBETEX в логе",
                "Наступний кадр буде знято: рядки PROBE / PROBETEX у лозі")
            else tr("No probe: one is still pending, or the log folder is unknown", "Снимка не будет: предыдущий ещё не снят или папка логов неизвестна",
                "Знімка не буде: попередній ще не знято або папка логів невідома"))
            h.close()
        }
        h.row(tr("Frame probe", "Снимок кадра", "Знімок кадру"),
            tr("Writes what every pass of the next frame drew and read to the log (PROBE / PROBETEX lines), for a black or " +
                "broken picture. The panel closes; the picture stutters for a few seconds.",
                "Записывает в лог, что нарисовал и прочитал каждый проход следующего кадра (строки PROBE / PROBETEX): для " +
                "чёрной или сломанной картинки. Панель закроется, картинка на несколько секунд подтормозит.",
                "Записує в лог, що намалював і прочитав кожен прохід наступного кадру (рядки PROBE / PROBETEX): для чорної " +
                "чи зламаної картинки. Панель закриється, картинка на кілька секунд пригальмує."), b)
    }

    /** The last lines of the runtime log, refreshed while the block is open. */
    private fun logTail(h: OverlayHost, item: OverlayItem) {
        val c = h.foldRow(item.id, tr("Log: last lines", "Лог: последние строки", "Лог: останні рядки"))
        // A log is read line by line and compared by column: the one place of the overlay where the monospaced face belongs.
        val text = TextView(h.activity).apply {
            setTextColor(Ui.MUTED)
            textSize = 10.5f
            typeface = Ui.MONO
            setTextIsSelectable(false)
            background = RoundDrawable(Ui.BG_DEEP, Ui.LINE, h.dp(1).toFloat(), h.dp(10).toFloat())
            setPadding(h.dp(10), h.dp(8), h.dp(10), h.dp(8))
        }
        c.addView(text)
        if (h.facts.logPath.isNotEmpty()) {
            c.addView(h.ui.body(tr("File: ${h.facts.logPath}", "Файл: ${h.facts.logPath}", "Файл: ${h.facts.logPath}"), Ui.DIM, 12f))
        }
        h.ticks += {
            if (c.visibility == View.VISIBLE) text.text = MachlatorJni.nativeGetRecentLog(LOG_LINES).ifEmpty { tr("(nothing yet)", "(пока пусто)",
                "(поки порожньо)") }
        }
    }

    /** What this run was started with: the facts a report about a problem needs (the only place they are shown). */
    private fun runInfo(h: OverlayHost, item: OverlayItem) {
        val f = h.facts
        val c = h.foldRow(item.id, tr("This run", "Этот запуск", "Цей запуск"))
        fun row(key: String, value: String) = c.addView(h.ui.stat(key, value, Ui.TEXT))
        row("Machlator", f.version.ifEmpty { "?" })
        if (f.gameName.isNotEmpty()) row(tr("Game", "Игра", "Гра"), f.gameName)
        row(tr("Game profile", "Профиль игры", "Профіль гри"), f.profileId.ifEmpty { tr("none", "нет", "немає") })
        row(tr("Render size", "Размер рендера", "Розмір рендера"), OverlayModel.resolutionText(f.renderWidth, f.renderHeight))
        row(tr("Vulkan driver", "Драйвер Vulkan", "Драйвер Vulkan"), f.driver.ifEmpty { tr("system", "системный", "системний") })
        if (f.gameRamMb > 0) row(tr("Memory told to the game", "Память, сообщаемая игре", "Пам'ять, яку повідомлено грі"), tr("${f.gameRamMb / 1024} GB", "${f.gameRamMb / 1024} ГБ",
            "${f.gameRamMb / 1024} ГБ"))
        row(tr("MetalFX in the game", "MetalFX в игре", "MetalFX у грі"), when {
            !f.mfxKnown -> tr("not searched yet", "ещё не проверено", "ще не перевірено")
            f.mfxUpscaler && f.mfxFrameGen -> tr("upscaler, frame generation", "апскейлер, генерация кадров", "апскейлер, генерація кадрів")
            f.mfxUpscaler -> tr("upscaler", "апскейлер", "апскейлер")
            f.mfxFrameGen -> tr("frame generation", "генерация кадров", "генерація кадрів")
            else -> tr("none", "нет", "немає")
        })
        row("LSFG", if (f.frameGenLaunched) tr("Lossless.dll handed over", "Lossless.dll передан", "Lossless.dll передано") else tr("no Lossless.dll", "нет Lossless.dll",
            "немає Lossless.dll"))
        if (f.warmupRun) row(tr("Kind of run", "Вид запуска", "Вид запуску"), tr("shader warm-up", "прогрев шейдеров", "прогрів шейдерів"))
    }
}
