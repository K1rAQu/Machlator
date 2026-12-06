package com.K1rAQu.Machlator

import android.app.Activity
import android.os.SystemClock
import android.text.Editable
import android.text.TextWatcher
import android.view.Gravity
import android.view.View
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import kotlin.math.roundToInt

/**
 * The editor of an on-screen layout (GameActivity.startLayoutEditor), drawn over the running game.
 *
 * A bar at the top or bottom: add a control, change the selected one, its size, delete it, reset the whole layout,
 * done. A card at the side of the screen (opposite the selected control): what a new control is ("Add"), or
 * everything about the selected one: what it sends, its name, shape, colour, size, hold mode and when it is shown.
 * Moving and pinching happen on the controls view itself (ControlsView); every change lands in the profile's
 * elements and GameActivity saves the profiles when the editor closes.
 */
class ControlsEditor(private val activity: Activity, private val onDone: () -> Unit) {
    private val ui = UiKit(activity)
    private var view: ControlsView? = null
    private var profiles: ControlProfiles? = null
    private val profile: ControlProfile? get() = profiles?.selected
    private var atTop = true
    private var resetArmedMs = 0L

    private fun dp(v: Int): Int = (v * activity.resources.displayMetrics.density).toInt()
    private fun dpf(v: Float): Float = v * activity.resources.displayMetrics.density

    private val title = TextView(activity).apply {
        setTextColor(Ui.TEXT)
        textSize = 15f
        typeface = Ui.BOLD
    }
    private val info = TextView(activity).apply {
        setTextColor(Ui.MUTED)
        textSize = 12.5f
        typeface = Ui.REGULAR
        setPadding(0, dp(2), 0, 0)
    }
    private lateinit var editBtn: Button
    private lateinit var minusBtn: Button
    private lateinit var plusBtn: Button
    private lateinit var deleteBtn: Button
    private lateinit var resetBtn: Button

    private val bar: LinearLayout = LinearLayout(activity).apply {
        orientation = LinearLayout.VERTICAL
        background = RoundDrawable(Ui.alpha(Ui.BG, 0xF2), Ui.LINE, dpf(1f), dpf(20f))
        setPadding(dp(16), dp(12), dp(16), dp(12))
        isClickable = true  // touches on the bar never reach the controls underneath
        addView(title)
        addView(info)
        editBtn = ui.ghost(tr("Change", "Изменить"), Ui.ACCENT) { view?.selected?.let { openEdit(it.el) } }
        minusBtn = ui.ghost("−", Ui.TEXT) { view?.scaleSelected(1f / 1.1f) }
        plusBtn = ui.ghost("+", Ui.TEXT) { view?.scaleSelected(1.1f) }
        deleteBtn = ui.ghost(tr("Delete", "Удалить"), Ui.DANGER) { view?.selected?.let { delete(it.el) } }
        resetBtn = ui.ghost(tr("Reset", "Сброс"), Ui.DANGER) { resetTapped() }
        val buttons = listOf(
            ui.ghost(tr("Add", "Добавить"), Ui.ACCENT) { openAdd() } to 1.25f,
            editBtn to 1.25f, minusBtn to 0.6f, plusBtn to 0.6f, deleteBtn to 1.1f, resetBtn to 1.1f,
            ui.ghost("⇅", Ui.MUTED) { flip() } to 0.6f,
            ui.primary(tr("Done", "Готово")) { onDone() }.apply {
                textSize = 13.5f
                minHeight = 0
                minimumHeight = 0
                setPadding(dp(12), dp(12), dp(12), dp(12))
            } to 1.2f,
        )
        addView(LinearLayout(activity).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(0, dp(10), 0, 0)
            buttons.forEachIndexed { i, (b, weight) ->
                addView(b, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, weight).apply {
                    if (i > 0) leftMargin = dp(6)
                })
            }
        })
    }

    private val cardContent = LinearLayout(activity).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(dp(16), dp(14), dp(16), dp(20))
    }
    private val card = ScrollView(activity).apply {
        isVerticalScrollBarEnabled = false
        setBackgroundColor(Ui.alpha(Ui.BG, 0xF4))
        isClickable = true
        visibility = View.GONE
        addView(cardContent)
    }
    /** The control whose card is open (null: no card, or the "Add" card). */
    private var cardElement: ControlElement? = null

    /** Over the whole screen; only the bar and the card take touches, the rest goes to the controls underneath. */
    val root: FrameLayout = FrameLayout(activity).apply {
        visibility = View.GONE
        addView(bar, barParams())
        addView(card, cardParams(Gravity.END))
    }

    val isShown: Boolean get() = root.visibility == View.VISIBLE

    private fun barParams(): FrameLayout.LayoutParams {
        val screenW = activity.resources.displayMetrics.widthPixels
        return FrameLayout.LayoutParams(minOf(dp(780), (screenW * 0.94f).toInt()), FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.CENTER_HORIZONTAL or if (atTop) Gravity.TOP else Gravity.BOTTOM).apply {
            topMargin = dp(8)
            bottomMargin = dp(8)
        }
    }

    private fun cardParams(side: Int): FrameLayout.LayoutParams {
        val screenW = activity.resources.displayMetrics.widthPixels
        return FrameLayout.LayoutParams(minOf(dp(380), (screenW * 0.46f).toInt()).coerceAtLeast(dp(260)),
            FrameLayout.LayoutParams.MATCH_PARENT, side)
    }

    private fun flip() {
        atTop = !atTop
        bar.layoutParams = barParams()
    }

    // ---------------------------------------------------------------- bar

    private fun describe(el: ControlElement): String {
        val what = when (el.bind) {
            ControlElement.Bind.SETTINGS -> tr("settings", "настройки")
            ControlElement.Bind.KEY -> tr("key ", "клавиша ") + MacKeys.name(el.codes.firstOrNull() ?: -1)
            ControlElement.Bind.MOUSE_BUTTON -> tr("mouse ", "мышь ") + ControlTemplates.mouseButtonName(el.codes.firstOrNull() ?: 0)
            ControlElement.Bind.PAD_BUTTON -> tr("gamepad ", "геймпад ") + PadButtons.name(el.codes.firstOrNull() ?: -1)
            ControlElement.Bind.PAD_DPAD -> tr("d-pad of the gamepad", "крестовина геймпада")
            ControlElement.Bind.PAD_STICK_LEFT -> tr("left stick of the gamepad", "левый стик геймпада")
            ControlElement.Bind.PAD_STICK_RIGHT -> tr("right stick of the gamepad", "правый стик геймпада")
            ControlElement.Bind.KEYS_STICK -> tr("stick of keys ", "стик клавиш ") + ControlTemplates.autoLabel(el.bind, el.codes)
            ControlElement.Bind.MOUSE_STICK -> tr("stick that moves the mouse", "стик, двигающий мышь")
            else -> ControlTemplates.autoLabel(el.bind, el.codes)
        }
        val name = el.label.ifEmpty { ControlTemplates.autoLabel(el.bind, el.codes) }
        return if (name.isEmpty() || what.endsWith(name)) what else "$name — $what"
    }

    private fun showSelection(item: ControlsView.Item?) {
        val el = item?.el
        info.text = if (el == null) {
            tr("Tap a control to select it, drag it with one finger, pinch with two to resize.",
                "Коснитесь элемента, чтобы выбрать; тяните одним пальцем, двумя пальцами — размер.")
        } else {
            tr("Selected: ${describe(el)} · ${(el.hw * 2).roundToInt()}×${(el.hh * 2).roundToInt()}",
                "Выбрано: ${describe(el)} · ${(el.hw * 2).roundToInt()}×${(el.hh * 2).roundToInt()}")
        }
        val gear = el?.bind == ControlElement.Bind.SETTINGS
        for ((b, on) in listOf(editBtn to (el != null), minusBtn to (el != null), plusBtn to (el != null),
            deleteBtn to (el != null && !gear))) {
            b.isEnabled = on
            b.alpha = if (on) 1f else 0.4f
        }
        // An open card follows the selection: another control → its card; nothing selected → no card.
        if (card.visibility == View.VISIBLE && cardElement != null && cardElement !== el) {
            if (el != null) openEdit(el) else closeCard()
        }
    }

    private fun resetTapped() {
        val p = profile ?: return
        val now = SystemClock.elapsedRealtime()
        if (now - resetArmedMs < 3000L) {
            resetArmedMs = 0L
            resetBtn.text = tr("Reset", "Сброс")
            profiles?.reset(p)
            view?.rebuild()
        } else {
            resetArmedMs = now
            resetBtn.text = tr("Sure?", "Точно?")
            resetBtn.postDelayed({ resetBtn.text = tr("Reset", "Сброс") }, 3000L)
        }
    }

    // ---------------------------------------------------------------- card

    private fun openCard(side: Int) {
        card.layoutParams = cardParams(side)
        card.visibility = View.VISIBLE
        bar.visibility = View.GONE
    }

    private fun closeCard() {
        cardElement = null
        card.visibility = View.GONE
        bar.visibility = View.VISIBLE
        hideKeyboard()
    }

    private fun hideKeyboard() {
        val imm = activity.getSystemService(Activity.INPUT_METHOD_SERVICE) as android.view.inputmethod.InputMethodManager
        imm.hideSoftInputFromWindow(root.windowToken, 0)
    }

    private fun cardTitle(text: String): View = LinearLayout(activity).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        addView(TextView(activity).apply {
            this.text = text
            setTextColor(Ui.TEXT)
            textSize = 20f
            typeface = Ui.BOLD
        }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        addView(TextView(activity).apply {
            this.text = "✕"
            setTextColor(Ui.MUTED)
            textSize = 17f
            gravity = Gravity.CENTER
            background = RoundDrawable(Ui.SURFACE_HI, 0, 0f, dpf(18f))
            setOnClickListener { closeCard() }
        }, LinearLayout.LayoutParams(dp(36), dp(36)))
    }

    private fun onText(edit: EditText, onChange: (String) -> Unit) {
        edit.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {}
            override fun afterTextChanged(s: Editable?) { onChange(s?.toString() ?: "") }
        })
    }

    // ---- "Add" ----

    private fun newId(): String {
        val ids = profile?.elements?.map { it.id }?.toSet() ?: emptySet()
        var n = 1
        while ("c$n" in ids) n++
        return "c$n"
    }

    private fun addElement(make: () -> ControlElement) {
        val p = profile ?: return
        val el = make().apply {
            id = newId()
            ax = 0.5f
            ay = 0.5f
            dx = 0f
            dy = 0f
            // New controls are on screen in gameplay and in menus alike; "when it is shown" narrows that.
            mode = ControlElement.Mode.BOTH
            if (label.isEmpty() && kind != ControlElement.Kind.DPAD) label = ControlTemplates.autoLabel(bind, codes)
        }
        p.elements += el
        view?.rebuild()
        view?.selectElement(el)
        openEdit(el)
    }

    private fun openAdd() {
        cardElement = null
        val c = cardContent
        c.removeAllViews()
        c.addView(cardTitle(tr("New control", "Новый элемент")))
        c.addView(ui.body(tr("It appears in the middle of the screen: drag it into place, then set it up.",
            "Появится в центре экрана: перетащите на место и настройте."), Ui.MUTED, 12.5f))
        val B = ControlElement.Kind.BUTTON
        val S = ControlElement.Kind.STICK
        fun button(bind: ControlElement.Bind, code: Int) = ControlElement("", B, bind, intArrayOf(code), hw = 6f, hh = 6f)
        val kbm: List<Pair<String, () -> ControlElement>> = listOf(
            tr("Key", "Клавиша") to { button(ControlElement.Bind.KEY, MacKeys.SPACE) },
            tr("Left mouse button", "Левая кнопка мыши") to { button(ControlElement.Bind.MOUSE_BUTTON, 0) },
            tr("Right mouse button", "Правая кнопка мыши") to { button(ControlElement.Bind.MOUSE_BUTTON, 1) },
            tr("Middle mouse button", "Средняя кнопка мыши") to { button(ControlElement.Bind.MOUSE_BUTTON, 2) },
            tr("Wheel up", "Колесо вверх") to { ControlElement("", B, ControlElement.Bind.WHEEL_UP) },
            tr("Wheel down", "Колесо вниз") to { ControlElement("", B, ControlElement.Bind.WHEEL_DOWN) },
            tr("Stick: WASD", "Стик: WASD") to { ControlTemplates.wasdStick("") },
            tr("Stick: arrows", "Стик: стрелки") to { ControlTemplates.arrowsStick("") },
            tr("Stick: mouse", "Стик: мышь") to { ControlTemplates.mouseStick("") },
            tr("D-pad: arrows", "Крестовина: стрелки") to {
                ControlTemplates.dpad("", ControlElement.Bind.KEYS_STICK, intArrayOf(MacKeys.UP, MacKeys.DOWN, MacKeys.LEFT, MacKeys.RIGHT))
            },
        )
        val pad: List<Pair<String, () -> ControlElement>> = listOf(
            tr("Gamepad button", "Кнопка геймпада") to { button(ControlElement.Bind.PAD_BUTTON, PadButtons.A) },
            tr("D-pad", "Крестовина") to { ControlTemplates.dpad("", ControlElement.Bind.PAD_DPAD, intArrayOf()) },
            tr("Left stick", "Левый стик") to { ControlElement("", S, ControlElement.Bind.PAD_STICK_LEFT, hw = 15f, hh = 15f) },
            tr("Right stick", "Правый стик") to { ControlElement("", S, ControlElement.Bind.PAD_STICK_RIGHT, hw = 13f, hh = 13f) },
        )
        fun group(name: String, items: List<Pair<String, () -> ControlElement>>) {
            c.addView(ui.label(name, top = 14))
            for (pair in items.chunked(2)) {
                val views = pair.map { (label, make) -> ui.ghost(label, Ui.TEXT) { addElement(make) } as View }.toMutableList()
                if (views.size == 1) views += View(activity)
                c.addView(ui.row(*views.toTypedArray(), gap = 6))
            }
        }
        // The kind of the layout first; the other kind is there too: a layout may mix keys with a gamepad stick.
        if (profile?.type == ControlProfile.Type.KBM) {
            group(tr("Keyboard and mouse", "Клавиатура и мышь"), kbm)
            group(tr("Gamepad", "Геймпад"), pad)
        } else {
            group(tr("Gamepad", "Геймпад"), pad)
            group(tr("Keyboard and mouse", "Клавиатура и мышь"), kbm)
        }
        card.scrollTo(0, 0)
        openCard(Gravity.END)
    }

    // ---- the card of one control ----

    private fun delete(el: ControlElement) {
        if (el.bind == ControlElement.Bind.SETTINGS) return
        profile?.elements?.remove(el)
        view?.rebuild()  // the selection goes with it, and so does its card
        if (card.visibility == View.VISIBLE) closeCard()
    }

    private fun duplicate(el: ControlElement) {
        val p = profile ?: return
        val copy = el.copy().apply {
            id = newId()
            dx += 8f
            dy += 8f
        }
        p.elements += copy
        view?.rebuild()
        view?.selectElement(copy)
    }

    /** Changes what a control sends; a name the player did not type follows the new binding. */
    private fun rebind(el: ControlElement, bind: ControlElement.Bind, codes: IntArray) {
        val auto = el.label.isEmpty() || el.label == ControlTemplates.autoLabel(el.bind, el.codes)
        el.bind = bind
        el.codes = codes
        val name = ControlTemplates.autoLabel(bind, codes)
        if (auto) el.label = if (el.kind == ControlElement.Kind.DPAD) "" else name
        el.sub = if (bind == ControlElement.Bind.KEY || bind == ControlElement.Bind.MOUSE_BUTTON) name else ""
        view?.elementChanged()
    }

    private val buttonBinds = listOf(ControlElement.Bind.KEY, ControlElement.Bind.MOUSE_BUTTON, ControlElement.Bind.WHEEL_UP,
        ControlElement.Bind.WHEEL_DOWN, ControlElement.Bind.PAD_BUTTON, ControlElement.Bind.RIGHT_CLICK_NEXT)
    private val stickBinds = listOf(ControlElement.Bind.KEYS_STICK, ControlElement.Bind.MOUSE_STICK,
        ControlElement.Bind.PAD_STICK_LEFT, ControlElement.Bind.PAD_STICK_RIGHT)

    private val dpadBinds = listOf(ControlElement.Bind.PAD_DPAD, ControlElement.Bind.KEYS_STICK)

    private fun bindName(b: ControlElement.Bind): String = when (b) {
        ControlElement.Bind.PAD_DPAD -> tr("D-pad of the gamepad", "Крестовина геймпада")
        ControlElement.Bind.KEY -> tr("Keyboard key", "Клавиша клавиатуры")
        ControlElement.Bind.MOUSE_BUTTON -> tr("Mouse button", "Кнопка мыши")
        ControlElement.Bind.WHEEL_UP -> tr("Mouse wheel up", "Колесо мыши вверх")
        ControlElement.Bind.WHEEL_DOWN -> tr("Mouse wheel down", "Колесо мыши вниз")
        ControlElement.Bind.PAD_BUTTON -> tr("Gamepad button", "Кнопка геймпада")
        ControlElement.Bind.RIGHT_CLICK_NEXT -> tr("Menus: the next tap is a right click", "В меню: следующее касание — правый клик")
        ControlElement.Bind.KEYS_STICK -> tr("Four keys (WASD, arrows, your own)", "Четыре клавиши (WASD, стрелки, свои)")
        ControlElement.Bind.MOUSE_STICK -> tr("Mouse movement", "Движение мыши")
        ControlElement.Bind.PAD_STICK_LEFT -> tr("Left stick of the gamepad", "Левый стик геймпада")
        ControlElement.Bind.PAD_STICK_RIGHT -> tr("Right stick of the gamepad", "Правый стик геймпада")
        ControlElement.Bind.SETTINGS -> tr("Settings", "Настройки")
    }

    private fun defaultCodes(bind: ControlElement.Bind, old: ControlElement): IntArray = when (bind) {
        ControlElement.Bind.KEY -> intArrayOf(if (old.bind == ControlElement.Bind.KEY) old.codes.firstOrNull() ?: MacKeys.SPACE else MacKeys.SPACE)
        ControlElement.Bind.MOUSE_BUTTON -> intArrayOf(0)
        ControlElement.Bind.PAD_BUTTON -> intArrayOf(PadButtons.A)
        ControlElement.Bind.KEYS_STICK -> intArrayOf(MacKeys.W, MacKeys.S, MacKeys.A, MacKeys.D)
        else -> intArrayOf()
    }

    /** Which direction of a key stick the key grid assigns: 0 up, 1 down, 2 left, 3 right. */
    private var stickDirection = 0

    private fun openEdit(el: ControlElement, keepScroll: Boolean = false) {
        val scrollY = if (keepScroll) card.scrollY else 0
        if (cardElement !== el) stickDirection = 0
        cardElement = el
        val c = cardContent
        c.removeAllViews()
        val isDpad = el.kind == ControlElement.Kind.DPAD
        val isStick = el.kind != ControlElement.Kind.BUTTON
        val isGear = el.bind == ControlElement.Bind.SETTINGS
        c.addView(cardTitle(when {
            isGear -> tr("Settings button", "Кнопка настроек")
            isDpad -> tr("D-pad", "Крестовина")
            isStick -> tr("Stick", "Стик")
            else -> tr("Button", "Кнопка")
        }))
        var labelEdit: EditText? = null
        var typing = false
        fun syncLabel() {
            val e = labelEdit ?: return
            if (e.text.toString() != el.label) {
                typing = true
                e.setText(el.label)
                typing = false
            }
        }

        if (isGear) {
            c.addView(ui.body(tr("Opens the settings in the game. It can be moved, resized and restyled, but every layout keeps it.",
                "Открывает настройки в игре. Её можно двигать, менять размер и вид, но она есть в каждой раскладке."), Ui.MUTED, 12.5f))
        } else {
            // ---- what it sends ----
            c.addView(ui.label(tr("Action", "Действие"), top = 12))
            val binds = if (isDpad) dpadBinds else if (isStick) stickBinds else buttonBinds
            c.addView(ui.select(binds.map { bindName(it) }, binds.indexOf(el.bind).coerceAtLeast(0)) { i ->
                rebind(el, binds[i], defaultCodes(binds[i], el))
                openEdit(el)
            }.first)
            val keyNames = MacKeys.ALL.map { it.second }
            when (el.bind) {
                ControlElement.Bind.KEY -> {
                    c.addView(ui.label(tr("Key", "Клавиша")))
                    c.addView(ui.chips(keyNames, 6, isOn = { MacKeys.ALL[it].first == el.codes.firstOrNull() }) { i ->
                        rebind(el, el.bind, intArrayOf(MacKeys.ALL[i].first))
                        syncLabel()
                    }.first)
                }
                ControlElement.Bind.MOUSE_BUTTON -> {
                    c.addView(ui.label(tr("Button", "Кнопка")))
                    c.addView(ui.segmented(listOf(0, 1, 2).map { ControlTemplates.mouseButtonName(it) },
                        (el.codes.firstOrNull() ?: 0).coerceIn(0, 2)) { i ->
                        rebind(el, el.bind, intArrayOf(i))
                        syncLabel()
                    }.first)
                }
                ControlElement.Bind.PAD_BUTTON -> {
                    c.addView(ui.label(tr("Button", "Кнопка")))
                    c.addView(ui.chips(PadButtons.ALL.map { it.second }, 4, isOn = { PadButtons.ALL[it].first == el.codes.firstOrNull() }) { i ->
                        rebind(el, el.bind, intArrayOf(PadButtons.ALL[i].first))
                        syncLabel()
                    }.first)
                }
                ControlElement.Bind.KEYS_STICK -> {
                    val codes = if (el.codes.size >= 4) el.codes else intArrayOf(MacKeys.W, MacKeys.S, MacKeys.A, MacKeys.D)
                    c.addView(ui.row(
                        ui.ghost("WASD", Ui.TEXT) {
                            rebind(el, el.bind, intArrayOf(MacKeys.W, MacKeys.S, MacKeys.A, MacKeys.D))
                            openEdit(el, keepScroll = true)
                        },
                        ui.ghost(tr("Arrows", "Стрелки"), Ui.TEXT) {
                            rebind(el, el.bind, intArrayOf(MacKeys.UP, MacKeys.DOWN, MacKeys.LEFT, MacKeys.RIGHT))
                            openEdit(el, keepScroll = true)
                        },
                    ))
                    c.addView(ui.label(tr("Your own keys: pick a direction, then its key", "Свои клавиши: выберите направление, затем клавишу")))
                    val arrows = listOf("↑", "↓", "←", "→")
                    c.addView(ui.segmented(arrows.mapIndexed { i, a -> "$a ${MacKeys.name(codes[i])}" }, stickDirection) { i ->
                        stickDirection = i
                        openEdit(el, keepScroll = true)
                    }.first)
                    c.addView(ui.chips(keyNames, 6, isOn = { MacKeys.ALL[it].first == codes[stickDirection] }) { i ->
                        val next = codes.copyOf(4)
                        next[stickDirection] = MacKeys.ALL[i].first
                        rebind(el, el.bind, next)
                        openEdit(el, keepScroll = true)
                    }.first, ui.full(c, 8))
                }
                ControlElement.Bind.MOUSE_STICK -> c.addView(ui.body(tr("The further from the centre, the faster the mouse moves. " +
                    "The speed follows \"Look sensitivity\".", "Чем дальше от центра, тем быстрее движется мышь. Скорость зависит от " +
                    "«Чувствительности обзора»."), Ui.DIM, 12f))
                else -> {}
            }

            // ---- name ----
            c.addView(ui.label(tr("Name on the control", "Надпись")))
            val edit = ui.input(el.label, mono = false)
            labelEdit = edit
            onText(edit) { s ->
                if (!typing) {
                    el.label = s
                    view?.elementChanged()
                }
            }
            c.addView(edit)
        }

        // ---- look ----
        if (!isStick) {
            c.addView(ui.label(tr("Shape", "Форма")))
            val shapes = listOf(ControlElement.Shape.CIRCLE, ControlElement.Shape.ROUNDED, ControlElement.Shape.SQUARE, ControlElement.Shape.PILL)
            c.addView(ui.segmented(listOf(tr("Circle", "Круг"), tr("Rounded", "Скругл."), tr("Square", "Квадрат"), tr("Pill", "Капсула")),
                shapes.indexOf(el.shape).coerceAtLeast(0)) { i ->
                el.shape = shapes[i]
                view?.elementChanged()
            }.first)
        }
        c.addView(ui.label(tr("Colour", "Цвет")))
        val palette = ControlColors.PALETTE.map { it.first }
        val hex = ui.input(String.format("#%06X", el.color and 0xFFFFFF))
        var hexTyping = false
        val (swatchRow, setSwatch) = ui.swatches(palette, palette.indexOf(el.color)) { i ->
            el.color = palette[i]
            hexTyping = true
            hex.setText(String.format("#%06X", el.color and 0xFFFFFF))
            hexTyping = false
            view?.elementChanged()
        }
        c.addView(swatchRow)
        c.addView(ui.label(tr("Any colour, #RRGGBB", "Любой цвет, #RRGGBB"), top = 8))
        onText(hex) { s ->
            if (hexTyping) return@onText
            val digits = s.trim().removePrefix("#")
            if (digits.length == 6) digits.toIntOrNull(16)?.let { rgb ->
                el.color = rgb or 0xFF000000.toInt()
                setSwatch(palette.indexOf(el.color))
                view?.elementChanged()
            }
        }
        c.addView(hex)

        // ---- size ----
        fun size(v: Float) = (v * 2).roundToInt()
        if (isStick || el.shape == ControlElement.Shape.CIRCLE) {
            c.addView(ui.slider(tr("Size, % of the screen height", "Размер, % высоты экрана"), 4, 80, size(el.hw), { "$it" },
                onChange = { v ->
                    el.hw = v / 2f
                    el.hh = v / 2f
                    view?.elementChanged()
                }).first)
        } else {
            c.addView(ui.slider(tr("Width, % of the screen height", "Ширина, % высоты экрана"), 4, 80, size(el.hw), { "$it" },
                onChange = { v ->
                    el.hw = v / 2f
                    view?.elementChanged()
                }).first)
            c.addView(ui.slider(tr("Height, % of the screen height", "Высота, % высоты экрана"), 4, 80, size(el.hh), { "$it" },
                onChange = { v ->
                    el.hh = v / 2f
                    view?.elementChanged()
                }).first)
        }

        // ---- behaviour ----
        if (el.bind == ControlElement.Bind.KEY || el.bind == ControlElement.Bind.MOUSE_BUTTON || el.bind == ControlElement.Bind.PAD_BUTTON) {
            c.addView(ui.toggle(tr("Hold after a tap", "Залипание"),
                tr("A tap presses and holds it, the next tap lets go (sprint, aim).", "Касание зажимает, следующее — отпускает (бег, прицел)."),
                el.toggle) { el.toggle = it }.first)
        }
        if (!isGear && profile?.type == ControlProfile.Type.KBM) {
            c.addView(ui.label(tr("When it is shown", "Когда показывать")))
            val modes = listOf(ControlElement.Mode.GAME, ControlElement.Mode.MENU, ControlElement.Mode.BOTH)
            c.addView(ui.segmented(listOf(tr("In game", "В игре"), tr("In menus", "В меню"), tr("Always", "Всегда")),
                modes.indexOf(el.mode).coerceAtLeast(0)) { i -> el.mode = modes[i] }.first)
            c.addView(ui.body(tr("\"In game\": while the game holds the cursor (camera control). \"In menus\": while the cursor is free.",
                "«В игре» — пока игра удерживает курсор (управление камерой). «В меню» — пока курсор свободен."), Ui.DIM, 12f))
        }
        if (!isGear) {
            c.addView(ui.row(
                ui.ghost(tr("Duplicate", "Дублировать"), Ui.TEXT) { duplicate(el) },
                ui.ghost(tr("Delete", "Удалить"), Ui.DANGER) { delete(el) },
            ))
        }
        // The shape decides which size sliders there are: build the card again when it changes.
        // The card stands on the side away from the control, so the control stays in view while it changes.
        val item = view?.selected
        val right = item != null && item.cx > (view?.width ?: 0) / 2f
        openCard(if (right) Gravity.START else Gravity.END)
        card.post { card.scrollTo(0, scrollY) }
    }

    // ---------------------------------------------------------------- show / hide

    fun show(view: ControlsView, profiles: ControlProfiles) {
        this.view = view
        this.profiles = profiles
        title.text = tr("Layout: ${profiles.selected.name}", "Раскладка: ${profiles.selected.name}")
        view.onSelectionChanged = { showSelection(it) }
        card.visibility = View.GONE
        bar.visibility = View.VISIBLE
        cardElement = null
        showSelection(null)
        root.visibility = View.VISIBLE
        root.bringToFront()
    }

    fun hide() {
        hideKeyboard()
        view?.onSelectionChanged = null
        view = null
        profiles = null
        root.visibility = View.GONE
    }
}

/**
 * The block "which layout is on screen": a drop-down of the game's layouts, add (a virtual gamepad or keyboard and
 * mouse, from a template or as a copy), rename, reset to the template, delete. The same block stands in the
 * launcher's game screen and in the in-game panel; [profiles] gives the list each side holds.
 */
class ControlProfilesBlock(
    private val activity: Activity,
    private val ui: UiKit,
    private val profiles: () -> ControlProfiles,
    /** The layout on screen changed (another one chosen, or this one reset): the list is already saved. */
    private val onChanged: () -> Unit,
    /** Opens the layout editor (in the game only). */
    private val onEdit: (() -> Unit)?,
) {
    val root: LinearLayout = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
    private var form = FORM_NONE
    private var resetArmedMs = 0L
    private var deleteArmedMs = 0L

    private companion object {
        const val FORM_NONE = 0
        const val FORM_ADD = 1
        const val FORM_RENAME = 2
    }

    private fun typeName(t: ControlProfile.Type): String =
        if (t == ControlProfile.Type.KBM) tr("keyboard and mouse", "клавиатура и мышь") else tr("gamepad", "геймпад")

    private fun commit(notify: Boolean = true) {
        profiles().save(activity)
        if (notify) onChanged()
        refresh()
    }

    /** Builds the block again from the list (after a change here or on the other side: launcher / game). */
    fun refresh() {
        val all = profiles()
        val cur = all.selected
        root.removeAllViews()
        root.addView(ui.label(tr("Layout", "Раскладка"), top = 4))
        root.addView(ui.select(all.profiles.map { p -> if (all.isBuiltIn(p)) p.name else "${p.name} · ${typeName(p.type)}" },
            all.profiles.indexOf(cur)) { i ->
            all.select(all.profiles[i].id)
            form = FORM_NONE
            commit()
        }.first)
        root.addView(ui.body(if (cur.type == ControlProfile.Type.KBM)
            tr("Touches act as keyboard and mouse: buttons are keys, a swipe on the free part of the screen turns the " +
                "camera; in menus a finger is the cursor, two fingers scroll.",
                "Касания работают как клавиатура и мышь: кнопки — клавиши, свайп по свободной части экрана — обзор; " +
                "в меню палец — курсор, два пальца — прокрутка.")
        else tr("The game sees a connected controller.", "Игра видит подключённый контроллер."), Ui.MUTED, 12f))

        when (form) {
            FORM_ADD -> buildAdd(all, cur)
            FORM_RENAME -> buildRename(cur)
            else -> buildButtons(all, cur)
        }
    }

    private fun buildButtons(all: ControlProfiles, cur: ControlProfile) {
        val first = ArrayList<View>()
        if (onEdit != null) first += ui.ghost(tr("Edit layout", "Изменить раскладку"), Ui.ACCENT) { onEdit.invoke() }
        first += ui.ghost(tr("New layout", "Новая раскладка"), if (onEdit != null) Ui.TEXT else Ui.ACCENT) {
            form = FORM_ADD
            refresh()
        }
        root.addView(ui.row(*first.toTypedArray()))
        lateinit var resetBtn: Button
        resetBtn = ui.ghost(tr("Reset to default", "Сбросить по умолчанию"), Ui.DANGER) {
            val now = SystemClock.elapsedRealtime()
            if (now - resetArmedMs < 3000L) {
                resetArmedMs = 0L
                all.reset(cur)
                commit()
            } else {
                resetArmedMs = now
                resetBtn.text = tr("Tap again to reset", "Ещё раз — сбросить")
                resetBtn.postDelayed({ resetBtn.text = tr("Reset to default", "Сбросить по умолчанию") }, 3000L)
            }
        }
        val second = arrayListOf<View>(ui.ghost(tr("Rename", "Переименовать"), Ui.TEXT) {
            form = FORM_RENAME
            refresh()
        }, resetBtn)
        root.addView(ui.row(*second.toTypedArray()))
        if (!all.isBuiltIn(cur)) {
            lateinit var del: Button
            del = ui.ghost(tr("Delete this layout", "Удалить эту раскладку"), Ui.DANGER) {
                val now = SystemClock.elapsedRealtime()
                if (now - deleteArmedMs < 3000L) {
                    deleteArmedMs = 0L
                    all.remove(cur.id)
                    commit()
                } else {
                    deleteArmedMs = now
                    del.text = tr("Tap again to delete", "Ещё раз — удалить")
                    del.postDelayed({ del.text = tr("Delete this layout", "Удалить эту раскладку") }, 3000L)
                }
            }
            root.addView(del, ui.full(del, 8))
        }
        if (onEdit == null) {
            root.addView(ui.body(tr("Controls are moved, added and restyled in the game: gear → \"Edit layout\". " +
                "\"Reset\" returns the layout to the template it started from.",
                "Элементы двигаются, добавляются и оформляются в игре: шестерёнка → «Изменить раскладку». " +
                "«Сбросить» возвращает раскладку к шаблону, с которого она начиналась."), Ui.DIM, 12f))
        }
    }

    private fun buildRename(cur: ControlProfile) {
        root.addView(ui.label(tr("Name", "Название")))
        val name = ui.input(cur.name, mono = false)
        root.addView(name)
        root.addView(ui.row(
            ui.ghost(tr("Cancel", "Отмена"), Ui.MUTED) {
                form = FORM_NONE
                refresh()
            },
            ui.ghost(tr("Save", "Сохранить"), Ui.ACCENT) {
                name.text.toString().trim().takeIf { it.isNotEmpty() }?.let { cur.name = it }
                form = FORM_NONE
                commit(notify = false)
            },
        ))
    }

    private var addType = ControlProfile.Type.GAMEPAD
    private var addTemplate = 0

    private fun buildAdd(all: ControlProfiles, cur: ControlProfile) {
        root.addView(ui.divider())
        root.addView(ui.label(tr("New layout", "Новая раскладка"), Ui.TEXT, 14f, top = 2))
        val name = ui.input("", mono = false).apply { hint = tr("Name", "Название") }
        root.addView(name)
        root.addView(ui.label(tr("Kind", "Тип")))
        val types = listOf(ControlProfile.Type.GAMEPAD, ControlProfile.Type.KBM)
        // What a layout of the chosen kind can start from: (label, template id; "" = a copy of the current layout).
        fun templates(): List<Pair<String, String>> {
            val list = ArrayList<Pair<String, String>>()
            if (addType == ControlProfile.Type.GAMEPAD) {
                list += tr("Standard gamepad", "Стандартный геймпад") to ControlTemplates.GAMEPAD
            } else {
                list += tr("General: WASD, mouse, common keys", "Общая: WASD, мышь, частые клавиши") to ControlTemplates.KBM
                if (GameLibrary.current?.profileId == MachlatorJni.PROFILE_CP2077) list += "Cyberpunk 2077" to ControlTemplates.KBM_CP2077
            }
            if (cur.type == addType) list += tr("Copy of \"${cur.name}\"", "Копия «${cur.name}»") to ""
            list += tr("Empty: only the settings button", "Пустая: только кнопка настроек") to ControlTemplates.EMPTY
            return list
        }
        lateinit var setTemplates: (List<String>, Int) -> Unit
        root.addView(ui.segmented(listOf(tr("Gamepad", "Геймпад"), tr("Keyboard and mouse", "Клавиатура и мышь")),
            types.indexOf(addType)) { i ->
            addType = types[i]
            addTemplate = 0
            setTemplates(templates().map { it.first }, 0)
        }.first)
        root.addView(ui.label(tr("Start from", "Основа")))
        addTemplate = addTemplate.coerceIn(0, templates().size - 1)
        val (sel, set) = ui.select(templates().map { it.first }, addTemplate) { i -> addTemplate = i }
        setTemplates = set
        root.addView(sel)
        root.addView(ui.row(
            ui.ghost(tr("Cancel", "Отмена"), Ui.MUTED) {
                form = FORM_NONE
                refresh()
            },
            ui.ghost(tr("Create", "Создать"), Ui.ACCENT) {
                val template = templates()[addTemplate.coerceIn(0, templates().size - 1)].second
                val title = name.text.toString().trim().ifEmpty {
                    tr("Layout ${all.profiles.size + 1}", "Раскладка ${all.profiles.size + 1}")
                }
                val p = if (template.isEmpty()) all.duplicate(cur, title) else all.add(title, addType, template)
                all.select(p.id)
                form = FORM_NONE
                commit()
            },
        ))
    }

    init {
        refresh()
    }
}
