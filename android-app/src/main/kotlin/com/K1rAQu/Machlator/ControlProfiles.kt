package com.K1rAQu.Machlator

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/** macOS virtual key codes (Carbon kVK_*): what a game's view reads as -[NSEvent keyCode]. */
object MacKeys {
    const val A = 0
    const val S = 1
    const val D = 2
    const val F = 3
    const val X = 7
    const val C = 8
    const val V = 9
    const val Q = 12
    const val W = 13
    const val E = 14
    const val R = 15
    const val T = 17
    const val I = 34
    const val M = 46
    const val TAB = 48
    const val SPACE = 49
    const val ESCAPE = 53
    const val SHIFT = 56
    const val CONTROL = 59
    const val LEFT = 123
    const val RIGHT = 124
    const val DOWN = 125
    const val UP = 126

    /** Every key a control can be bound to: code and the name shown on the button and in the picker. */
    val ALL: List<Pair<Int, String>> = listOf(
        0 to "A", 11 to "B", 8 to "C", 2 to "D", 14 to "E", 3 to "F", 5 to "G", 4 to "H", 34 to "I", 38 to "J",
        40 to "K", 37 to "L", 46 to "M", 45 to "N", 31 to "O", 35 to "P", 12 to "Q", 15 to "R", 1 to "S", 17 to "T",
        32 to "U", 9 to "V", 13 to "W", 7 to "X", 16 to "Y", 6 to "Z",
        18 to "1", 19 to "2", 20 to "3", 21 to "4", 23 to "5", 22 to "6", 26 to "7", 28 to "8", 25 to "9", 29 to "0",
        49 to "Space", 36 to "Enter", 53 to "Esc", 48 to "Tab", 51 to "Backspace", 117 to "Delete",
        56 to "Shift", 59 to "Ctrl", 58 to "Alt", 55 to "Cmd", 60 to "Right Shift", 62 to "Right Ctrl", 61 to "Right Alt",
        57 to "Caps Lock",
        126 to "↑", 125 to "↓", 123 to "←", 124 to "→",
        122 to "F1", 120 to "F2", 99 to "F3", 118 to "F4", 96 to "F5", 97 to "F6", 98 to "F7", 100 to "F8",
        101 to "F9", 109 to "F10", 103 to "F11", 111 to "F12",
        115 to "Home", 119 to "End", 116 to "Page Up", 121 to "Page Down",
        27 to "-", 24 to "=", 33 to "[", 30 to "]", 41 to ";", 39 to "'", 43 to ",", 47 to ".", 44 to "/", 42 to "\\",
        50 to "`",
    )

    fun name(code: Int): String = ALL.firstOrNull { it.first == code }?.second ?: "key $code"
}

/**
 * Buttons of the virtual controller. Bit numbers must match VirtualGamepadButton in
 * runtime/frameworks/frameworks_core.hpp; the two triggers are analog axes, not bits.
 */
object PadButtons {
    const val A = 0
    const val B = 1
    const val X = 2
    const val Y = 3
    const val LB = 4
    const val RB = 5
    const val L3 = 6
    const val R3 = 7
    const val UP = 8
    const val DOWN = 9
    const val LEFT = 10
    const val RIGHT = 11
    const val MENU = 12
    const val OPTIONS = 13
    const val LT = 100
    const val RT = 101

    val ALL: List<Pair<Int, String>> = listOf(
        A to "A", B to "B", X to "X", Y to "Y", LB to "LB", RB to "RB", LT to "LT", RT to "RT", L3 to "L3", R3 to "R3",
        UP to "▲", DOWN to "▼", LEFT to "◀", RIGHT to "▶", MENU to "≡", OPTIONS to "⧉",
    )

    fun name(code: Int): String = ALL.firstOrNull { it.first == code }?.second ?: "?"
}

/**
 * One control on the screen: what it is, what it sends, where it sits and how it looks. Everything a player can
 * change in the editor is here, so a layout is data: a game can keep its own shapes and colours.
 *
 * Place: the centre is ([ax] x view width + [dx] units, [ay] x view height + [dy] units), a unit being 1 % of the
 * view's shorter side; [hw] / [hh] are the half sizes in units. So a control stays at the same distance from its
 * edge or from the middle on every screen.
 */
class ControlElement(
    var id: String,
    var kind: Kind,
    var bind: Bind,
    /** Key code, mouse button (0 left, 1 right, 2 middle), PadButtons code; for a stick of keys: up, down, left, right. */
    var codes: IntArray = intArrayOf(),
    var ax: Float = 0.5f,
    var ay: Float = 0.5f,
    var dx: Float = 0f,
    var dy: Float = 0f,
    var hw: Float = 6f,
    var hh: Float = 6f,
    var label: String = "",
    var sub: String = "",
    var shape: Shape = Shape.CIRCLE,
    var color: Int = ControlColors.NEUTRAL,
    /** Press once to hold, press again to let go (sprint, aim). */
    var toggle: Boolean = false,
    /** Keyboard-and-mouse layouts: shown while the game holds the cursor (gameplay), in menus, or always. */
    var mode: Mode = Mode.BOTH,
) {
    enum class Kind { BUTTON, STICK, DPAD }

    enum class Bind {
        PAD_BUTTON, PAD_STICK_LEFT, PAD_STICK_RIGHT,   // the virtual controller
        PAD_DPAD,                                      // its d-pad as one cross (Kind.DPAD; a cross of four keys is KEYS_STICK)
        KEY, MOUSE_BUTTON, WHEEL_UP, WHEEL_DOWN,       // keyboard and mouse buttons
        KEYS_STICK, MOUSE_STICK,                       // a stick that presses four keys / moves the mouse
        RIGHT_CLICK_NEXT,                              // menus: the next tap is a right click
        SETTINGS,                                      // the gear: opens the in-game panel (always present)
    }

    enum class Shape { CIRCLE, ROUNDED, SQUARE, PILL }

    enum class Mode { GAME, MENU, BOTH }

    fun copy(): ControlElement = fromJson(toJson())

    fun toJson(): JSONObject = JSONObject()
        .put("id", id).put("kind", kind.name).put("bind", bind.name).put("codes", JSONArray(codes.toList()))
        .put("ax", ax.toDouble()).put("ay", ay.toDouble()).put("dx", dx.toDouble()).put("dy", dy.toDouble())
        .put("hw", hw.toDouble()).put("hh", hh.toDouble()).put("label", label).put("sub", sub)
        .put("shape", shape.name).put("color", color).put("toggle", toggle).put("mode", mode.name)

    companion object {
        fun fromJson(o: JSONObject): ControlElement {
            val arr = o.optJSONArray("codes") ?: JSONArray()
            return ControlElement(
                id = o.getString("id"),
                kind = enumOr(o.optString("kind"), Kind.BUTTON),
                bind = enumOr(o.optString("bind"), Bind.KEY),
                codes = IntArray(arr.length()) { arr.optInt(it) },
                ax = o.optDouble("ax", 0.5).toFloat().coerceIn(0f, 1f),
                ay = o.optDouble("ay", 0.5).toFloat().coerceIn(0f, 1f),
                dx = o.optDouble("dx", 0.0).toFloat(),
                dy = o.optDouble("dy", 0.0).toFloat(),
                hw = o.optDouble("hw", 6.0).toFloat().coerceIn(MIN_HALF, MAX_HALF),
                hh = o.optDouble("hh", 6.0).toFloat().coerceIn(MIN_HALF, MAX_HALF),
                label = o.optString("label"),
                sub = o.optString("sub"),
                shape = enumOr(o.optString("shape"), Shape.CIRCLE),
                color = o.optInt("color", ControlColors.NEUTRAL),
                toggle = o.optBoolean("toggle"),
                mode = enumOr(o.optString("mode"), Mode.BOTH),
            )
        }

        const val MIN_HALF = 2f
        const val MAX_HALF = 40f

        private inline fun <reified T : Enum<T>> enumOr(name: String, fallback: T): T =
            enumValues<T>().firstOrNull { it.name == name } ?: fallback
    }
}

/** The colours a control can take: the app's palette, so layouts keep to its look unless a player picks otherwise. */
object ControlColors {
    const val NEUTRAL = 0xFFE9ECF2.toInt()
    val PALETTE: List<Pair<Int, String>>
        get() = listOf(
            NEUTRAL to tr("White", "Белый"),
            Ui.ACCENT to tr("Violet", "Фиолетовый"),
            Ui.ACCENT2 to tr("Blue", "Голубой"),
            Ui.OK to tr("Green", "Зелёный"),
            Ui.WARN to tr("Amber", "Янтарный"),
            Ui.DANGER to tr("Red", "Красный"),
            0xFFFF7AC6.toInt() to tr("Pink", "Розовый"),
            0xFFFCEE0A.toInt() to tr("Yellow", "Жёлтый"),
        )
}

/** A named layout of controls: a virtual controller, or keyboard and mouse. */
class ControlProfile(
    var id: String,
    var name: String,
    val type: Type,
    /** The built-in layout this one started from ("" for one made from nothing): what "reset" goes back to. */
    val template: String,
    val elements: MutableList<ControlElement>,
) {
    enum class Type { GAMEPAD, KBM }

    fun toJson(): JSONObject = JSONObject().put("id", id).put("name", name).put("type", type.name)
        .put("template", template).put("elements", JSONArray(elements.map { it.toJson() }))

    companion object {
        fun fromJson(o: JSONObject): ControlProfile {
            val arr = o.optJSONArray("elements") ?: JSONArray()
            val list = (0 until arr.length()).mapNotNull { runCatching { ControlElement.fromJson(arr.getJSONObject(it)) }.getOrNull() }
            return ControlProfile(o.getString("id"), o.optString("name"),
                if (o.optString("type") == Type.KBM.name) Type.KBM else Type.GAMEPAD, o.optString("template"),
                list.toMutableList()).also { ensureGear(it) }
        }

        /** Every layout keeps the gear: without it the in-game panel (and the editor) could not be opened again. */
        fun ensureGear(p: ControlProfile) {
            if (p.elements.none { it.bind == ControlElement.Bind.SETTINGS }) p.elements += ControlTemplates.gear(0.5f, 1f, 0f, -6f)
        }
    }
}

/**
 * The control layouts of the current game (files/games/<id>/controls.json): the list and which one is on screen.
 * Written by the game process (editor, in-game panel) and by the launcher; each side loads it when it needs it.
 */
class ControlProfiles private constructor(val profiles: MutableList<ControlProfile>, var selectedId: String) {
    val selected: ControlProfile get() = profiles.firstOrNull { it.id == selectedId } ?: profiles.first()

    fun select(id: String) {
        if (profiles.any { it.id == id }) selectedId = id
    }

    /** A new layout from a built-in template; its id is unique among the game's layouts. */
    fun add(name: String, type: ControlProfile.Type, template: String): ControlProfile {
        var n = 1
        while (profiles.any { it.id == "custom$n" }) n++
        val p = ControlProfile("custom$n", name, type, template, ControlTemplates.build(template, type).toMutableList())
        ControlProfile.ensureGear(p)
        profiles += p
        return p
    }

    /** A new layout with the same controls as [src] (and the same template to reset to). */
    fun duplicate(src: ControlProfile, name: String): ControlProfile {
        var n = 1
        while (profiles.any { it.id == "custom$n" }) n++
        val p = ControlProfile("custom$n", name, src.type, src.template, src.elements.map { it.copy() }.toMutableList())
        profiles += p
        return p
    }

    /** Removes a layout the player made; the two built-in ones stay (they can only be reset). */
    fun remove(id: String): Boolean {
        val p = profiles.firstOrNull { it.id == id } ?: return false
        if (isBuiltIn(p)) return false
        profiles.remove(p)
        if (selectedId == id) selectedId = profiles.first().id
        return true
    }

    fun isBuiltIn(p: ControlProfile): Boolean = p.id == ID_GAMEPAD || p.id == ID_KBM

    /** Back to the template the layout started from: every move, size, binding and look the player changed is dropped. */
    fun reset(p: ControlProfile) {
        p.elements.clear()
        p.elements += ControlTemplates.build(p.template, p.type)
        ControlProfile.ensureGear(p)
    }

    fun save(ctx: Context) {
        val o = JSONObject().put("selected", selectedId).put("profiles", JSONArray(profiles.map { it.toJson() }))
        val target = file(ctx)
        val tmp = File(target.parentFile, target.name + ".tmp")
        try {
            tmp.writeText(o.toString(1))
            if (!tmp.renameTo(target)) {
                target.delete()
                tmp.renameTo(target)
            }
        } catch (_: Exception) {
            tmp.delete()
        }
    }

    companion object {
        const val ID_GAMEPAD = "gamepad"
        const val ID_KBM = "kbm"

        private fun file(ctx: Context): File = File(GameLibrary.currentDir(ctx), "controls.json")

        /**
         * The game's layouts; the first time, the two built-in ones: "Gamepad", and "Keyboard and mouse" from the
         * template of the game's profile when there is one (Cyberpunk 2077's touch scheme) or the general one.
         */
        fun load(ctx: Context): ControlProfiles {
            val f = file(ctx)
            if (f.isFile) {
                try {
                    val o = JSONObject(f.readText())
                    val arr = o.getJSONArray("profiles")
                    val list = (0 until arr.length()).mapNotNull {
                        runCatching { ControlProfile.fromJson(arr.getJSONObject(it)) }.getOrNull()
                    }.toMutableList()
                    if (list.isNotEmpty()) {
                        val sel = o.optString("selected")
                        return ControlProfiles(list, if (list.any { it.id == sel }) sel else list.first().id)
                    }
                } catch (_: Exception) {
                    // an unreadable file: start again from the built-in layouts below
                }
            }
            val kbmTemplate = ControlTemplates.kbmTemplateFor(GameLibrary.current?.profileId ?: "")
            val list = mutableListOf(
                ControlProfile(ID_GAMEPAD, tr("Gamepad", "Геймпад"), ControlProfile.Type.GAMEPAD, ControlTemplates.GAMEPAD,
                    ControlTemplates.build(ControlTemplates.GAMEPAD, ControlProfile.Type.GAMEPAD).toMutableList()),
                ControlProfile(ID_KBM, tr("Keyboard and mouse", "Клавиатура и мышь"), ControlProfile.Type.KBM, kbmTemplate,
                    ControlTemplates.build(kbmTemplate, ControlProfile.Type.KBM).toMutableList()),
            )
            // Builds before the layouts kept the choice "gamepad / touch" in the live settings.
            val touch = LiveSettings.load(ctx).controlScheme == LiveSettings.SCHEME_TOUCH
            return ControlProfiles(list, if (touch) ID_KBM else ID_GAMEPAD)
        }
    }
}

/** The built-in layouts and the ready-made pieces the editor's "Add" offers. */
object ControlTemplates {
    const val GAMEPAD = "gamepad"
    const val KBM = "kbm"
    const val KBM_CP2077 = "kbm_cp2077"
    const val EMPTY = "empty"

    private val B = ControlElement.Kind.BUTTON
    private val S = ControlElement.Kind.STICK

    /** The keyboard-and-mouse template a game profile brings, or the general one. */
    fun kbmTemplateFor(profileId: String): String = if (profileId == MachlatorJni.PROFILE_CP2077) KBM_CP2077 else KBM

    fun build(template: String, type: ControlProfile.Type): List<ControlElement> = when (template) {
        GAMEPAD -> gamepad()
        KBM -> kbm()
        KBM_CP2077 -> kbmCp2077()
        else -> if (type == ControlProfile.Type.GAMEPAD && template != EMPTY) gamepad() else listOf(gear(0.5f, 1f, 0f, -6f))
    }

    fun gear(ax: Float, ay: Float, dx: Float, dy: Float): ControlElement = ControlElement(
        "gear", B, ControlElement.Bind.SETTINGS, ax = ax, ay = ay, dx = dx, dy = dy, hw = 4.2f, hh = 4.2f,
        shape = ControlElement.Shape.CIRCLE, color = ControlColors.NEUTRAL)

    private fun pad(id: String, code: Int, ax: Float, ay: Float, dx: Float, dy: Float, hw: Float, hh: Float = hw,
                    shape: ControlElement.Shape = ControlElement.Shape.CIRCLE, color: Int = ControlColors.NEUTRAL) =
        ControlElement(id, B, ControlElement.Bind.PAD_BUTTON, intArrayOf(code), ax, ay, dx, dy, hw, hh,
            PadButtons.name(code), "", shape, color)

    /** An Xbox-layout controller: left stick and d-pad, face buttons and right stick, shoulders above. */
    private fun gamepad(): List<ControlElement> {
        return listOf(
            ControlElement("lstick", S, ControlElement.Bind.PAD_STICK_LEFT, ax = 0f, ay = 1f, dx = 24f, dy = -34f, hw = 15f, hh = 15f),
            ControlElement("rstick", S, ControlElement.Bind.PAD_STICK_RIGHT, ax = 1f, ay = 1f, dx = -62f, dy = -18f, hw = 13f, hh = 13f),
            dpad("dpad", ControlElement.Bind.PAD_DPAD, intArrayOf()).apply { ax = 0f; ay = 1f; dx = 56f; dy = -15f },
            pad("y", PadButtons.Y, 1f, 1f, -24f, -46.5f, 5.8f, color = Ui.WARN),
            pad("a", PadButtons.A, 1f, 1f, -24f, -25.5f, 5.8f, color = Ui.OK),
            pad("x", PadButtons.X, 1f, 1f, -34.5f, -36f, 5.8f, color = Ui.ACCENT2),
            pad("b", PadButtons.B, 1f, 1f, -13.5f, -36f, 5.8f, color = Ui.DANGER),
            pad("l3", PadButtons.L3, 0f, 1f, 45f, -52f, 4.2f),
            pad("r3", PadButtons.R3, 1f, 1f, -62f, -40f, 4.2f),
            pad("lt", PadButtons.LT, 0f, 0f, 11f, 38f, 7f, 4.2f, ControlElement.Shape.PILL),
            pad("lb", PadButtons.LB, 0f, 0f, 28f, 38f, 7f, 4.2f, ControlElement.Shape.PILL),
            pad("rb", PadButtons.RB, 1f, 0f, -28f, 38f, 7f, 4.2f, ControlElement.Shape.PILL),
            pad("rt", PadButtons.RT, 1f, 0f, -11f, 38f, 7f, 4.2f, ControlElement.Shape.PILL),
            pad("options", PadButtons.OPTIONS, 0.5f, 1f, -15f, -6f, 5f, 3.6f, ControlElement.Shape.PILL),
            gear(0.5f, 1f, 0f, -6f),
            pad("menu", PadButtons.MENU, 0.5f, 1f, 15f, -6f, 5f, 3.6f, ControlElement.Shape.PILL),
        )
    }

    fun key(id: String, code: Int, label: String, ax: Float, ay: Float, dx: Float, dy: Float, hw: Float, hh: Float = hw,
            shape: ControlElement.Shape = ControlElement.Shape.CIRCLE, color: Int = ControlColors.NEUTRAL,
            toggle: Boolean = false, mode: ControlElement.Mode = ControlElement.Mode.GAME) =
        ControlElement(id, B, ControlElement.Bind.KEY, intArrayOf(code), ax, ay, dx, dy, hw, hh, label, MacKeys.name(code),
            shape, color, toggle, mode)

    fun mouse(id: String, button: Int, label: String, ax: Float, ay: Float, dx: Float, dy: Float, hw: Float,
              color: Int = ControlColors.NEUTRAL, toggle: Boolean = false) =
        ControlElement(id, B, ControlElement.Bind.MOUSE_BUTTON, intArrayOf(button), ax, ay, dx, dy, hw, hw, label,
            mouseButtonName(button), ControlElement.Shape.CIRCLE, color, toggle, ControlElement.Mode.GAME)

    /** What a control is called when the player gave it no name of their own: the key, the button, the stick. */
    fun autoLabel(bind: ControlElement.Bind, codes: IntArray): String = when (bind) {
        ControlElement.Bind.KEY -> MacKeys.name(codes.firstOrNull() ?: -1)
        ControlElement.Bind.MOUSE_BUTTON -> mouseButtonName(codes.firstOrNull() ?: 0)
        ControlElement.Bind.WHEEL_UP -> tr("Wheel ↑", "Колесо ↑")
        ControlElement.Bind.WHEEL_DOWN -> tr("Wheel ↓", "Колесо ↓")
        ControlElement.Bind.PAD_BUTTON -> PadButtons.name(codes.firstOrNull() ?: -1)
        ControlElement.Bind.RIGHT_CLICK_NEXT -> tr("Right click", "Правый клик")
        ControlElement.Bind.KEYS_STICK -> when {
            codes.contentEquals(intArrayOf(MacKeys.W, MacKeys.S, MacKeys.A, MacKeys.D)) -> "WASD"
            codes.contentEquals(intArrayOf(MacKeys.UP, MacKeys.DOWN, MacKeys.LEFT, MacKeys.RIGHT)) -> "↑↓←→"
            else -> codes.take(4).joinToString(" ") { MacKeys.name(it) }
        }
        ControlElement.Bind.MOUSE_STICK -> tr("Mouse", "Мышь")
        ControlElement.Bind.PAD_DPAD -> ""
        ControlElement.Bind.PAD_STICK_LEFT -> "L"
        ControlElement.Bind.PAD_STICK_RIGHT -> "R"
        ControlElement.Bind.SETTINGS -> ""
    }

    fun mouseButtonName(button: Int): String = when (button) {
        0 -> tr("LMB", "ЛКМ")
        1 -> tr("RMB", "ПКМ")
        else -> tr("MMB", "СКМ")
    }

    /** A d-pad: one cross that presses the controller's d-pad ([ControlElement.Bind.PAD_DPAD]) or four keys. */
    fun dpad(id: String, bind: ControlElement.Bind, codes: IntArray): ControlElement =
        ControlElement(id, ControlElement.Kind.DPAD, bind, codes, hw = 11f, hh = 11f)

    fun wasdStick(id: String = "move"): ControlElement = ControlElement(id, S, ControlElement.Bind.KEYS_STICK,
        intArrayOf(MacKeys.W, MacKeys.S, MacKeys.A, MacKeys.D), 0f, 1f, 22f, -30f, 15f, 15f, "WASD",
        mode = ControlElement.Mode.GAME)

    fun arrowsStick(id: String): ControlElement = ControlElement(id, S, ControlElement.Bind.KEYS_STICK,
        intArrayOf(MacKeys.UP, MacKeys.DOWN, MacKeys.LEFT, MacKeys.RIGHT), 0f, 1f, 22f, -30f, 15f, 15f, "↑↓←→",
        mode = ControlElement.Mode.GAME)

    fun mouseStick(id: String): ControlElement = ControlElement(id, S, ControlElement.Bind.MOUSE_STICK, ax = 1f, ay = 1f,
        dx = -30f, dy = -30f, hw = 13f, hh = 13f, label = tr("Mouse", "Мышь"), mode = ControlElement.Mode.GAME)

    private fun rightClickNext(): ControlElement = ControlElement("rmb", B, ControlElement.Bind.RIGHT_CLICK_NEXT, ax = 1f, ay = 0f,
        dx = -10f, dy = 18f, hw = 6.5f, hh = 4f, label = tr("Right click", "Правый клик"), shape = ControlElement.Shape.PILL,
        mode = ControlElement.Mode.MENU)

    /**
     * Keyboard and mouse for any game: the stick is WASD, a swipe on the free part of the screen moves the mouse (look),
     * the usual first- and third-person keys around the right thumb; in menus a finger is the cursor.
     */
    private fun kbm(): List<ControlElement> {
        val pill = ControlElement.Shape.PILL
        val both = ControlElement.Mode.BOTH
        return listOf(
            wasdStick(),
            key("shift", MacKeys.SHIFT, tr("Run", "Бег"), 0f, 1f, 44f, -52f, 5.5f, toggle = true),
            mouse("lmb", 0, tr("Attack", "Атака"), 1f, 1f, -20f, -24f, 10f, Ui.DANGER),
            mouse("rmbtn", 1, tr("Aim", "Прицел"), 1f, 1f, -42f, -14f, 7f, Ui.ACCENT2, toggle = true),
            key("space", MacKeys.SPACE, tr("Jump", "Прыжок"), 1f, 1f, -10f, -46f, 6f),
            key("ctrl", MacKeys.CONTROL, tr("Crouch", "Присед"), 1f, 1f, -30f, -44f, 6f),
            key("e", MacKeys.E, tr("Use", "Действие"), 1f, 1f, -50f, -32f, 5.5f),
            key("r", MacKeys.R, "R", 1f, 1f, -66f, -12f, 5.5f),
            key("q", MacKeys.Q, "Q", 0.5f, 1f, -9f, -12f, 6.5f, 4f, pill),
            key("f", MacKeys.F, "F", 0.5f, 1f, 6f, -12f, 6.5f, 4f, pill),
            key("tab", MacKeys.TAB, "Tab", 0.5f, 0f, -18f, 7f, 6.5f, 4f, pill),
            key("m", MacKeys.M, "M", 0.5f, 0f, -3f, 7f, 6.5f, 4f, pill),
            key("i", MacKeys.I, "I", 0.5f, 0f, 12f, 7f, 6.5f, 4f, pill),
            gear(0.5f, 0f, 27f, 7f),
            key("esc", MacKeys.ESCAPE, "Esc", 1f, 0f, -10f, 7f, 6.5f, 4f, pill, mode = both),
            rightClickNext(),
        )
    }

    /** Cyberpunk 2077's keys (its default keyboard bindings), the layout of the earlier touch scheme. */
    private fun kbmCp2077(): List<ControlElement> {
        val pill = ControlElement.Shape.PILL
        val both = ControlElement.Mode.BOTH
        return listOf(
            wasdStick(),
            key("sprint", MacKeys.SHIFT, tr("Sprint", "Бег"), 0f, 1f, 44f, -52f, 5.5f, toggle = true),
            mouse("fire", 0, tr("Fire", "Огонь"), 1f, 1f, -20f, -24f, 10f, Ui.DANGER),
            mouse("aim", 1, tr("Aim", "Прицел"), 1f, 1f, -42f, -14f, 7f, Ui.ACCENT2, toggle = true),
            key("jump", MacKeys.SPACE, tr("Jump", "Прыжок"), 1f, 1f, -10f, -46f, 6f),
            key("crouch", MacKeys.C, tr("Crouch", "Присед"), 1f, 1f, -30f, -44f, 6f),
            key("reload", MacKeys.R, tr("Reload", "Перезар."), 1f, 1f, -50f, -32f, 5.5f),
            key("use", MacKeys.F, tr("Action", "Действие"), 1f, 1f, -66f, -12f, 7.5f, 4.5f, pill, Ui.ACCENT),
            key("scan", MacKeys.TAB, tr("Scanner", "Сканер"), 0.5f, 1f, -9f, -12f, 6.5f, 4f, pill),
            ControlElement("weapon", B, ControlElement.Bind.WHEEL_DOWN, ax = 0.5f, ay = 1f, dx = 6f, dy = -12f, hw = 6.5f, hh = 4f,
                label = tr("Weapon", "Оружие"), sub = tr("Wheel", "Колесо"), shape = pill, mode = ControlElement.Mode.GAME),
            key("heal", MacKeys.X, tr("Heal", "Лечение"), 0.5f, 1f, -9f, -22f, 6.5f, 4f, pill),
            key("gadget", MacKeys.Q, tr("Grenade", "Граната"), 0.5f, 1f, 6f, -22f, 6.5f, 4f, pill),
            key("map", MacKeys.M, tr("Map", "Карта"), 0.5f, 0f, -33f, 7f, 6.5f, 4f, pill),
            key("inv", MacKeys.I, tr("Items", "Вещи"), 0.5f, 0f, -18f, 7f, 6.5f, 4f, pill),
            key("phone", MacKeys.T, tr("Phone", "Телефон"), 0.5f, 0f, -3f, 7f, 6.5f, 4f, pill),
            key("car", MacKeys.V, tr("Car", "Машина"), 0.5f, 0f, 12f, 7f, 6.5f, 4f, pill),
            gear(0.5f, 0f, 27f, 7f),
            key("esc", MacKeys.ESCAPE, tr("Menu", "Меню"), 1f, 0f, -10f, 7f, 6.5f, 4f, pill, mode = both),
            rightClickNext(),
        )
    }
}
