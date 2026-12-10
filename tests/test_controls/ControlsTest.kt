// PC test of the on-screen controls: the layout file (reading version 1, writing version 2, import / export), the
// built-in layouts, the editor's undo and snapping, and what fingers do (ControlsEngine) with a sink that records.
// Compiled with ControlModel.kt and ControlsEngine.kt by run_controls_test.py; no Android class is involved.
package com.K1rAQu.Machlator

import kotlin.math.abs
import kotlin.system.exitProcess

/** The launcher's tr() lives in L10n.kt (Android); the test reads the English texts. */
fun tr(en: String, @Suppress("UNUSED_PARAMETER") ru: String, @Suppress("UNUSED_PARAMETER") uk: String? = null): String = en

private var failed = 0
private var passed = 0

private fun check(ok: Boolean, what: String) {
    if (ok) passed++ else {
        failed++
        println("FAIL: $what")
    }
}

private fun <T> eq(got: T, want: T, what: String) = check(got == want, "$what: got $got, want $want")

/** Records what the engine sends and keeps what is held, so a test can ask "is anything still pressed?". */
private class Recorder : ControlSink {
    val keys = HashSet<Int>()
    val mouse = HashSet<Int>()
    val log = ArrayList<String>()
    var moveX = 0f
    var moveY = 0f
    var scroll = 0f
    var pad = floatArrayOf(0f, 0f, 0f, 0f, 0f, 0f, 0f)
    var padSends = 0
    var haptics = 0
    val services = ArrayList<ControlElement.Bind>()
    var cursor: Pair<Float, Float>? = null

    override fun key(code: Int, down: Boolean) {
        check(if (down) keys.add(code) else keys.remove(code), "key ${MacKeys.name(code)} ${if (down) "down twice" else "up without down"}")
        log += "${if (down) "+" else "-"}${MacKeys.name(code)}"
    }

    override fun mouseButton(button: Int, down: Boolean) {
        check(if (down) mouse.add(button) else mouse.remove(button), "mouse $button ${if (down) "down twice" else "up without down"}")
        log += "${if (down) "+" else "-"}M$button"
    }

    override fun mouseMove(dx: Float, dy: Float) {
        moveX += dx
        moveY += dy
    }

    override fun mouseMoveTo(nx: Float, ny: Float) {
        cursor = nx to ny
    }

    override fun mouseScroll(dx: Float, dy: Float) {
        scroll += dy
    }

    override fun pad(buttons: Int, lx: Float, ly: Float, rx: Float, ry: Float, lt: Float, rt: Float) {
        pad = floatArrayOf(buttons.toFloat(), lx, ly, rx, ry, lt, rt)
        padSends++
    }

    override fun haptic() {
        haptics++
    }

    override fun service(bind: ControlElement.Bind) {
        services += bind
    }

    val buttons: Int get() = pad[0].toInt()
    val idle: Boolean get() = keys.isEmpty() && mouse.isEmpty() && pad.all { it == 0f }
}

private const val W = 2000f
private const val H = 900f

private fun engineFor(p: ControlProfile, rec: Recorder): ControlsEngine {
    val e = ControlsEngine(rec)
    e.setProfile(p)
    e.layout(W, H, 1f)
    e.menuMode = false
    return e
}

private fun profile(type: ControlProfile.Type, vararg els: ControlElement): ControlProfile =
    ControlProfile("t", "Test", type, ControlTemplates.EMPTY, els.toMutableList())

private fun ControlsEngine.item(id: String): ControlsEngine.Item = items.first { it.el.id == id }

/** Ticks of 8 ms from [from] for [ms] milliseconds; returns the time after the last one. */
private fun ControlsEngine.run(from: Long, ms: Long): Long {
    var t = from
    while (t < from + ms) {
        t += 8
        tick(t)
    }
    return t
}

// A controls.json as builds up to 0.1.19 wrote it (org.json, no "version" key): the built-in gamepad with one face
// button the player recoloured and moved, and a keyboard layout with a tap-on / tap-off run key.
private val V1 = """
{
 "selected": "kbm",
 "profiles": [
  {
   "id": "gamepad", "name": "Gamepad", "type": "GAMEPAD", "template": "gamepad",
   "elements": [
    {"id": "lstick", "kind": "STICK", "bind": "PAD_STICK_LEFT", "codes": [], "ax": 0, "ay": 1, "dx": 24, "dy": -34, "hw": 15, "hh": 15, "label": "", "sub": "", "shape": "CIRCLE", "color": -1446670, "toggle": false, "mode": "BOTH"},
    {"id": "y", "kind": "BUTTON", "bind": "PAD_BUTTON", "codes": [3], "ax": 1, "ay": 1, "dx": -24, "dy": -46.5, "hw": 5.8, "hh": 5.8, "label": "Y", "sub": "", "shape": "CIRCLE", "color": -18355, "toggle": false, "mode": "BOTH"},
    {"id": "a", "kind": "BUTTON", "bind": "PAD_BUTTON", "codes": [0], "ax": 1, "ay": 1, "dx": -40, "dy": -20, "hw": 7, "hh": 7, "label": "Jump", "sub": "", "shape": "ROUNDED", "color": -16711936, "toggle": false, "mode": "BOTH"},
    {"id": "gear", "kind": "BUTTON", "bind": "SETTINGS", "codes": [], "ax": 0.5, "ay": 1, "dx": 0, "dy": -6, "hw": 4.2, "hh": 4.2, "label": "", "sub": "", "shape": "CIRCLE", "color": -1446670, "toggle": false, "mode": "BOTH"},
    {"id": "keyboard", "kind": "BUTTON", "bind": "KEYBOARD", "codes": [], "ax": 0.5, "ay": 1, "dx": 0, "dy": -16, "hw": 3.8, "hh": 3.8, "label": "", "sub": "", "shape": "CIRCLE", "color": -1446670, "toggle": false, "mode": "BOTH"}
   ]
  },
  {
   "id": "kbm", "name": "Клавиатура и мышь \"моя\"", "type": "KBM", "template": "kbm",
   "elements": [
    {"id": "shift", "kind": "BUTTON", "bind": "KEY", "codes": [56], "ax": 0, "ay": 1, "dx": 44, "dy": -52, "hw": 5.5, "hh": 5.5, "label": "Run", "sub": "Shift", "shape": "CIRCLE", "color": -1446670, "toggle": true, "mode": "GAME"},
    {"id": "lmb", "kind": "BUTTON", "bind": "MOUSE_BUTTON", "codes": [0], "ax": 1, "ay": 1, "dx": -20, "dy": -24, "hw": 10, "hh": 10, "label": "Attack", "sub": "LMB", "shape": "CIRCLE", "color": -41620, "toggle": false, "mode": "GAME"},
    {"id": "gear", "kind": "BUTTON", "bind": "SETTINGS", "codes": [], "ax": 0.5, "ay": 0, "dx": 27, "dy": 7, "hw": 4.2, "hh": 4.2, "label": "", "sub": "", "shape": "CIRCLE", "color": -1446670, "toggle": false, "mode": "BOTH"},
    {"id": "future", "kind": "HOLOGRAM", "bind": "TELEPATHY", "codes": [1], "ax": 0.5, "ay": 0.5, "dx": 0, "dy": 0, "hw": 6, "hh": 6, "label": "?", "sub": "", "shape": "STAR", "color": -1, "toggle": false, "mode": "BOTH"}
   ]
  }
 ]
}
"""

private fun testJson() {
    val text = "{\"a\": [1, -2, 3.5, 1e2], \"s\": \"q\\\"\\\\\\n\\u00e9 ё «»\", \"o\": {\"t\": true, \"f\": false, \"n\": null}, \"big\": 4293520626}"
    val o = MiniJson.parseObject(text)
    eq(o.ints("a").toList(), listOf(1, -2, 3, 100), "json numbers")
    eq(o.str("s"), "q\"\\\né ё «»", "json string escapes")
    eq(o.obj("o")?.bool("t"), true, "json nested true")
    eq(o.int("big"), ControlColors.NEUTRAL, "an unsigned colour wraps to the same bits")
    val again = MiniJson.parseObject(MiniJson.write(o, 1))
    eq(MiniJson.write(again, 0), MiniJson.write(o, 0), "json write / parse round trip")
    for (bad in listOf("", "{", "{\"a\":}", "[1,]", "{\"a\":1} x", "nul")) {
        check(runCatching { MiniJson.parse(bad) }.isFailure, "bad json rejected: $bad")
    }
}

private fun testV1() {
    val all = ControlProfiles.parse(V1)
    check(all != null, "version 1 file is read")
    all ?: return
    eq(all.loadedVersion, 1, "version 1 is recognised")
    eq(all.profiles.size, 2, "both layouts kept")
    eq(all.selectedId, "kbm", "the selection is kept")
    val pad = all.profiles[0]
    val kbm = all.profiles[1]
    eq(kbm.name, "Клавиатура и мышь \"моя\"", "the player's layout name is kept")
    // Colours: only what the old template set is brought to the new look.
    eq(pad.elements.first { it.id == "y" }.color, ControlColors.NEUTRAL, "an untouched face button takes the new colour")
    val a = pad.elements.first { it.id == "a" }
    eq(a.color, 0xFF00FF00.toInt(), "the player's own colour is kept")
    eq(a.label, "Jump", "the player's own label is kept")
    eq(a.dx, -40f, "the player's own place is kept")
    eq(a.hw, 7f, "the player's own size is kept")
    eq(a.shape, ControlElement.Shape.ROUNDED, "the player's own shape is kept")
    eq(pad.elements.first { it.id == "lstick" }.dy, -34f, "an old stick stays where it was")
    // The service buttons of an untouched built-in layout move to the top edge.
    val gear = pad.elements.first { it.bind == ControlElement.Bind.SETTINGS }
    eq(gear.ay, 0f, "the gear of the old gamepad layout moves to the top")
    val kb = pad.elements.first { it.bind == ControlElement.Bind.KEYBOARD }
    eq(kb.ay, 0f, "the keyboard button moves to the top")
    check(abs(gear.dx - kb.dx) > gear.hw + kb.hw, "gear and keyboard do not overlap")
    eq(kbm.elements.first { it.id == "gear" }.dy, 7f, "the gear of the old keyboard layout stays")
    // Press modes.
    eq(kbm.elements.first { it.id == "shift" }.press, ControlElement.Press.TOGGLE, "toggle: true becomes the toggle press")
    eq(kbm.elements.first { it.id == "lmb" }.press, ControlElement.Press.HOLD, "toggle: false is hold")
    eq(kbm.elements.first { it.id == "lmb" }.color, ControlColors.ACCENT, "the old red fire button takes the accent")
    // Unknown values of a newer version fall back instead of dropping the control.
    val f = kbm.elements.first { it.id == "future" }
    eq(f.kind, ControlElement.Kind.BUTTON, "an unknown kind reads as a button")
    eq(f.shape, ControlElement.Shape.CIRCLE, "an unknown shape reads as a circle")
    check(kbm.elements.any { it.bind == ControlElement.Bind.KEYBOARD }, "the keyboard button is added to a layout without one")
    // Written as version 2 and read back: the same.
    val text = all.serialize()
    val back = ControlProfiles.parse(text)
    eq(back?.loadedVersion, ControlProfiles.VERSION, "written as the current version")
    eq(back?.serialize(), text, "write / read / write is stable")
    check(MiniJson.parseObject(text).objects("profiles")[1].objects("elements")[0].bool("toggle"), "\"toggle\" is still written for older builds")
}

private fun testBroken() {
    check(ControlProfiles.parse("") == null, "an empty file is not a list")
    check(ControlProfiles.parse("{}") == null, "a file without layouts is not a list")
    check(ControlProfiles.parse("{\"profiles\": []}") == null, "no layouts is not a list")
    check(ControlProfiles.parse("not json at all") == null, "garbage is not a list")
    val dup = ControlProfiles.parse("""{"version": 2, "selected": "nope", "profiles": [
        {"id": "x", "name": "A", "type": "GAMEPAD", "template": "", "elements": [
            {"id": "c1", "kind": "BUTTON", "bind": "KEY", "codes": [49]}, {"id": "c1", "kind": "BUTTON", "bind": "KEY", "codes": [14]}, 17, "text"]},
        {"id": "x", "name": "B", "type": "KBM", "template": "", "elements": []}]}""")
    check(dup != null, "a hand-edited file is read")
    dup ?: return
    eq(dup.selectedId, dup.profiles[0].id, "an unknown selection falls to the first layout")
    check(dup.profiles[0].id != dup.profiles[1].id, "two layouts never share an id")
    val ids = dup.profiles[0].elements.map { it.id }
    eq(ids.size, ids.toSet().size, "two controls never share an id")
    eq(dup.profiles[0].elements.count { it.bind == ControlElement.Bind.KEY }, 2, "both keys are kept")
    check(dup.profiles[1].elements.any { it.bind == ControlElement.Bind.SETTINGS }, "an empty layout gets its gear")
}

private fun testTemplates() {
    for (type in ControlProfile.Type.values()) {
        val ids = ControlTemplates.choices(type, ControlTemplates.PROFILE_CP2077).map { it.first } + ControlTemplates.EMPTY
        for (t in ids) {
            val p = ControlProfile("p", t, type, t, ControlTemplates.build(t, type).toMutableList())
            val names = p.elements.map { it.id }
            eq(names.size, names.toSet().size, "template $t: unique ids")
            eq(p.elements.count { it.bind == ControlElement.Bind.SETTINGS }, 1, "template $t: one gear")
            eq(p.elements.count { it.bind == ControlElement.Bind.KEYBOARD }, 1, "template $t: one keyboard button")
            val text = MiniJson.write(p.toJson(), 1)
            val back = ControlProfile.fromJson(MiniJson.parseObject(text))
            eq(MiniJson.write(back.toJson(), 1), text, "template $t: write / read round trip")
            // On a phone's screen nothing hangs off the edge and no two buttons lie on each other.
            val rec = Recorder()
            val e = engineFor(p, rec)
            for (it in e.items) {
                check(it.cx - it.hw >= -0.5f && it.cx + it.hw <= W + 0.5f && it.cy - it.hh >= -0.5f && it.cy + it.hh <= H + 0.5f,
                    "template $t: ${it.el.id} is on screen")
            }
            val solid = e.items.filter { !it.el.isZone }
            for (i in solid.indices) for (j in i + 1 until solid.size) {
                val a = solid[i]
                val b = solid[j]
                if (a.el.mode != b.el.mode && a.el.mode != ControlElement.Mode.BOTH && b.el.mode != ControlElement.Mode.BOTH) continue
                // Two round controls are apart by their radii; anything else by its box.
                fun round(i: ControlsEngine.Item) = i.isStick || i.el.shape == ControlElement.Shape.CIRCLE
                val apart = if (round(a) && round(b)) kotlin.math.hypot(a.cx - b.cx, a.cy - b.cy) >= a.hw + b.hw
                else abs(a.cx - b.cx) >= a.hw + b.hw || abs(a.cy - b.cy) >= a.hh + b.hh
                check(apart, "template $t: ${a.el.id} and ${b.el.id} do not overlap")
            }
        }
    }
    eq(ControlTemplates.kbmTemplateFor("cp2077"), ControlTemplates.KBM_CP2077, "the Cyberpunk profile brings its keys")
    eq(ControlTemplates.kbmTemplateFor(""), ControlTemplates.KBM, "other games get the general keys")
    val shooter = ControlTemplates.build(ControlTemplates.SHOOTER, ControlProfile.Type.GAMEPAD)
    check(shooter.any { it.aim && it.codes.contentEquals(intArrayOf(PadButtons.RT)) }, "the shooter has a fire button that aims")
    check(shooter.any { it.kind == ControlElement.Kind.TOUCHPAD }, "the shooter has a touch camera")
    check(shooter.any { it.press == ControlElement.Press.TOGGLE }, "the shooter has a toggle")
}

private fun testImportExport() {
    val all = ControlProfiles.defaults(ControlTemplates.KBM, touchFirst = false)
    eq(all.selectedId, ControlProfiles.ID_GAMEPAD, "a new game starts on the gamepad")
    val custom = all.add("Mine", ControlProfile.Type.GAMEPAD, ControlTemplates.SHOOTER)
    custom.elements.first { it.id == "fire" }.sens = 150
    val text = all.exportText(custom)
    val other = ControlProfiles.defaults(ControlTemplates.KBM, touchFirst = true)
    eq(other.selectedId, ControlProfiles.ID_KBM, "the old touch choice starts on keyboard and mouse")
    val added = other.importText(text)
    eq(added.size, 1, "one layout imported")
    eq(other.profiles.size, 3, "the import is added, nothing replaced")
    eq(added[0].name, "Mine", "the imported name")
    eq(added[0].elements.first { it.id == "fire" }.sens, 150, "the imported values")
    check(other.profiles.map { it.id }.toSet().size == 3, "the import gets its own id")
    eq(other.importText(text)[0].name, "Mine (2)", "a second import of the same name is told apart")
    eq(other.importText(all.serialize()).size, 3, "a whole controls.json imports every layout")
    eq(other.importText(V1).size, 2, "a version 1 file imports too")
    eq(other.importText("hello").size, 0, "text that is not a layout imports nothing")
    eq(other.importText("{\"profile\": {\"id\": \"x\"}}").size, 0, "a layout without controls is not imported")
    check(!other.remove(ControlProfiles.ID_GAMEPAD), "a built-in layout cannot be removed")
    check(other.remove(added[0].id), "an imported layout can be removed")
    val n = other.profiles.size
    other.select(other.profiles.last().id)
    other.selectNext()
    eq(other.selectedId, other.profiles.first().id, "the next layout after the last is the first")
    eq(other.profiles.size, n, "switching adds nothing")
}

private fun testHistory() {
    val p = profile(ControlProfile.Type.KBM, ControlTemplates.key("k", MacKeys.E, "E", 0.5f, 0.5f, 0f, 0f, 6f))
    val h = EditHistory()
    val el = { p.elements.first { it.id == "k" } }
    check(!h.canUndo && !h.canRedo, "a new history is empty")
    // A drag: many marks with one key are one step.
    var t = 1000L
    for (i in 1..10) {
        h.mark(p.elementsText(), "move:k", t)
        el().dx = i.toFloat()
        t += 16
    }
    t += 5000
    h.mark(p.elementsText(), null, t)
    el().label = "Use"
    eq(el().dx, 10f, "before undo")
    check(p.restoreElements(h.undo(p.elementsText()) ?: ""), "undo of the rename")
    eq(el().label, "E", "the rename is undone")
    eq(el().dx, 10f, "the drag is still there")
    check(p.restoreElements(h.undo(p.elementsText()) ?: ""), "undo of the drag")
    eq(el().dx, 0f, "the whole drag is one step")
    check(h.undo(p.elementsText()) == null, "nothing further to undo")
    check(p.restoreElements(h.redo(p.elementsText()) ?: ""), "redo of the drag")
    eq(el().dx, 10f, "the drag is back")
    check(p.restoreElements(h.redo(p.elementsText()) ?: ""), "redo of the rename")
    eq(el().label, "Use", "the rename is back")
    check(!h.canRedo, "nothing further to redo")
    h.undo(p.elementsText())?.let { p.restoreElements(it) }
    h.mark(p.elementsText(), null, t + 9000)
    el().label = "Other"
    check(!h.canRedo, "a new change drops the redo list")
    check(!p.restoreElements("garbage"), "a broken state is refused")
    eq(el().label, "Other", "and changes nothing")
}

private fun testMath() {
    eq(ControlMath.response(0.05f, 10, 100), 0f, "inside the dead zone")
    check(abs(ControlMath.response(0.55f, 10, 100) - 0.5f) < 1e-4f, "the range starts after the dead zone")
    eq(ControlMath.response(1f, 10, 200), 1f, "full deflection is full with any curve")
    check(abs(ControlMath.response(0.5f, 0, 200) - 0.25f) < 1e-4f, "the precise curve squares")
    eq(ControlMath.sector(0f, -10f, 4), 0, "up is sector 0")
    eq(ControlMath.sector(10f, 0f, 4), 1, "right is sector 1")
    eq(ControlMath.sector(0f, 10f, 4), 2, "down is sector 2")
    eq(ControlMath.sector(-10f, 0f, 4), 3, "left is sector 3")
    eq(ControlMath.sector(-1f, -10f, 4), 0, "just left of up is still sector 0")
    eq(ControlMath.sector(5f, 5f, 8), 3, "eight sectors: down-right")
    // Snapping: a control dragged near the middle, near another control's centre line, else to the grid.
    val u = 9f
    val others = listOf(ControlSnap.Box(300f, 700f, 50f, 50f))
    val mid = ControlSnap.snap(W / 2f + 5f, 400f, 40f, 40f, others, W, H, u, 1f)
    eq(mid.cx, W / 2f, "snaps to the middle of the screen")
    eq(mid.guideX, W / 2f, "and shows the guide there")
    val line = ControlSnap.snap(600f, 704f, 40f, 40f, others, W, H, u, 1f)
    eq(line.cy, 700f, "snaps to another control's centre line")
    val edge = ControlSnap.snap(600f, 700f - 50f + 40f + 4f, 40f, 40f, others, W, H, u, 1f)
    eq(edge.cy, 690f, "snaps top edge to top edge")
    eq(edge.guideY, 650f, "the guide is on that edge")
    val grid = ControlSnap.snap(1203f, 207f, 40f, 40f, emptyList(), W, H, u, 1f)
    check(abs((grid.cx - W / 2f) / u - Math.round((grid.cx - W / 2f) / u)) < 1e-3f, "falls on the grid, counted from the anchor")
    check(grid.guideX.isNaN(), "the grid shows no guide")
    val free = ControlSnap.snap(1203f, 207f, 40f, 40f, emptyList(), W, H, u, 0f)
    eq(free.cx, 1203f, "no grid: stays where the finger put it")
}

private fun testLayout() {
    val el = ControlTemplates.key("k", MacKeys.E, "E", 1f, 1f, -20f, -30f, 6f)
    val rec = Recorder()
    val e = engineFor(profile(ControlProfile.Type.KBM, el), rec)
    val it = e.item("k")
    eq(it.cx, W - 20f * 9f, "anchored to the right edge")
    eq(it.cy, H - 30f * 9f, "anchored to the bottom edge")
    it.cx = 200f
    it.cy = 100f
    e.commit(it)
    eq(el.ax, 0f, "moved to the left third: anchored left")
    eq(el.ay, 0f, "moved to the top third: anchored top")
    e.layout(W, H, 1f)
    check(abs(it.cx - 200f) < 1e-2f && abs(it.cy - 100f) < 1e-2f, "commit and layout agree")
    // The overall scale grows a control around its anchor.
    e.layout(W, H, 1.5f)
    check(abs(it.hw - 6f * 9f * 1.5f) < 1e-3f, "scale grows the size")
    check(abs(it.cx - 200f * 1.5f) < 1e-3f, "and the distance from the anchor")
}

private fun testButtons() {
    val rec = Recorder()
    val run = ControlTemplates.key("run", MacKeys.SHIFT, "Run", 0f, 0f, 20f, 20f, 6f, press = ControlElement.Press.TOGGLE)
    val use = ControlTemplates.key("use", MacKeys.E, "Use", 0f, 0f, 40f, 20f, 6f).apply { alt = ControlAction.key(MacKeys.R) }
    val layer = ControlElement("layer", ControlElement.Kind.BUTTON, ControlElement.Bind.LAYER, ax = 0f, ay = 0f, dx = 60f, dy = 20f)
    val turbo = ControlTemplates.mouse("turbo", 0, "T", 0f, 0f, 80f, 20f, 6f, press = ControlElement.Press.TURBO).apply { turboHz = 10 }
    val macro = ControlElement("macro", ControlElement.Kind.BUTTON, ControlElement.Bind.MACRO, ax = 0f, ay = 0f, dx = 100f, dy = 20f).apply {
        steps += ControlAction.key(MacKeys.Q)
        steps += ControlAction.key(MacKeys.W)
        steps += ControlAction.mouse(1)
        stepMs = 40
    }
    val chord = ControlElement("chord", ControlElement.Kind.BUTTON, ControlElement.Bind.MACRO, ax = 0f, ay = 0f, dx = 120f, dy = 20f).apply {
        steps += ControlAction.key(MacKeys.CONTROL)
        steps += ControlAction.key(MacKeys.C)
        chord = true
    }
    val shift2 = ControlTemplates.key("shift2", MacKeys.SHIFT, "Shift", 0f, 0f, 140f, 20f, 6f)
    val e = engineFor(profile(ControlProfile.Type.KBM, run, use, layer, turbo, macro, chord, shift2), rec)
    fun at(id: String) = e.item(id).let { it.cx to it.cy }
    var t = 1000L

    // Hold.
    var (x, y) = at("use")
    e.pointerDown(1, x, y, t)
    check(MacKeys.E in rec.keys, "a held key is down")
    check(rec.haptics == 1, "a press asks for the vibration")
    e.pointerUp(1, x, y, t + 50)
    check(rec.idle, "and up when the finger leaves")

    // Toggle: tap on, tap off; a second control holding the same key does not let it go early.
    at("run").let { x = it.first; y = it.second }
    e.pointerDown(1, x, y, t)
    e.pointerUp(1, x, y, t + 30)
    check(MacKeys.SHIFT in rec.keys, "toggle: stays down after the tap")
    check(e.item("run").latched, "toggle: latched")
    val (sx, sy) = at("shift2")
    e.pointerDown(2, sx, sy, t + 40)
    e.pointerUp(2, sx, sy, t + 60)
    check(MacKeys.SHIFT in rec.keys, "a key two controls hold stays down while one still holds it")
    eq(rec.log.count { it == "+Shift" }, 1, "and is pressed once")
    e.pointerDown(1, x, y, t + 100)
    e.pointerUp(1, x, y, t + 130)
    check(rec.idle, "toggle: the second tap lets go")

    // The shift layer: while it is held, a button with an alternative sends it; it lets go of what it pressed.
    val (lx, ly) = at("layer")
    val (ux, uy) = at("use")
    e.pointerDown(1, lx, ly, t)
    check(e.layerOn, "the layer is on while held")
    e.pointerDown(2, ux, uy, t)
    check(MacKeys.R in rec.keys && MacKeys.E !in rec.keys, "with the layer on the alternative is sent")
    e.pointerUp(1, lx, ly, t + 20)
    check(MacKeys.R in rec.keys, "letting go of the layer first keeps what was pressed")
    e.pointerUp(2, ux, uy, t + 40)
    check(rec.idle, "and the button lets go of the alternative, not of its own key")

    // Turbo: pressed again and again while held.
    rec.log.clear()
    val (tx, ty) = at("turbo")
    t = 5000L
    e.pointerDown(1, tx, ty, t)
    check(0 in rec.mouse, "turbo: down at once")
    t = e.run(t, 500)
    val presses = rec.log.count { it == "+M0" }
    check(presses in 4..6, "turbo at 10 Hz presses about five times in half a second (got $presses)")
    e.pointerUp(1, tx, ty, t)
    check(rec.idle, "turbo: up when released, whatever the phase")

    // A macro in sequence: each step down and up in order, by itself after a tap.
    rec.log.clear()
    val (mx, my) = at("macro")
    t = 9000L
    e.pointerDown(1, mx, my, t)
    e.pointerUp(1, mx, my, t + 10)
    check(e.busy, "a playing macro keeps the engine ticking")
    t = e.run(t + 10, 400)
    eq(rec.log, listOf("+Q", "-Q", "+W", "-W", "+M1", "-M1"), "macro: steps in order")
    check(rec.idle && !e.item("macro").running, "macro: finished and nothing held")
    check(!e.busy, "an idle engine asks for no ticks")

    // A chord: every step together while held.
    val (cx, cy) = at("chord")
    e.pointerDown(1, cx, cy, t)
    check(MacKeys.CONTROL in rec.keys && MacKeys.C in rec.keys, "chord: both keys down")
    e.pointerUp(1, cx, cy, t + 30)
    check(rec.idle, "chord: both up")
}

private fun testShooterKbm() {
    val rec = Recorder()
    val p = ControlProfile("s", "Shooter", ControlProfile.Type.KBM, ControlTemplates.SHOOTER_KBM,
        ControlTemplates.build(ControlTemplates.SHOOTER_KBM, ControlProfile.Type.KBM).toMutableList())
    val e = engineFor(p, rec)
    val fire = e.item("fire")
    val move = e.item("move")
    var t = 1000L

    // The left thumb walks: the floating stick's centre is where it lands.
    val mx = move.cx - 60f
    val my = move.cy + 40f
    e.pointerDown(1, mx, my, t)
    eq(move.ox, mx, "floating stick: the centre is under the thumb")
    check(rec.keys.isEmpty(), "floating stick: nothing pressed at its centre")
    val r = e.stickRadius(move)
    e.pointerMove(1, mx, my - r * 0.6f, t + 10)
    check(rec.keys == setOf(MacKeys.W), "floating stick: up is W")
    e.pointerMove(1, mx, my - r * 1.0f, t + 20)
    check(rec.keys == setOf(MacKeys.W, MacKeys.SHIFT), "run stick: at the edge it holds Shift")
    e.pointerMove(1, mx, my - r * 0.6f, t + 30)
    check(rec.keys == setOf(MacKeys.W), "run stick: back from the edge it lets Shift go")

    // The right thumb fires and aims with the same finger, while the left one keeps walking.
    e.pointerDown(2, fire.cx, fire.cy, t + 40)
    check(0 in rec.mouse, "fire: the button is held")
    eq(rec.moveX, 0f, "fire: a still finger does not turn the camera")
    e.pointerMove(2, fire.cx + 2f, fire.cy, t + 45)
    eq(rec.moveX, 0f, "fire: a tremor does not turn the camera")
    for (i in 1..20) e.pointerMove(2, fire.cx + i * 10f, fire.cy - i * 5f, t + 50 + i * 8)
    check(rec.moveX > 50f, "fire and aim: dragging right turns right (${rec.moveX})")
    check(rec.moveY < -20f, "fire and aim: dragging up turns up (${rec.moveY})")
    check(0 in rec.mouse, "fire and aim: still firing while aiming, far off the button")
    check(MacKeys.W in rec.keys, "fire and aim: the other thumb still walks")
    e.pointerUp(2, fire.cx + 200f, fire.cy - 100f, t + 300)
    check(0 !in rec.mouse, "fire: released")
    e.pointerUp(1, mx, my - r * 0.6f, t + 320)
    check(rec.idle, "both thumbs up: nothing held")

    // The camera area: a swipe is mouse movement at its own speed; a button standing on it wins the touch.
    val look = e.item("look")
    rec.moveX = 0f
    rec.moveY = 0f
    val lx = look.cx
    val ly = look.cy - look.hh + 30f
    check(e.items.none { it !== look && !it.el.isZone && e.shown(it) && it.hit(lx, ly, 12f) }, "test point is free of buttons")
    e.pointerDown(3, lx, ly, t)
    e.pointerMove(3, lx + 90f, ly, t + 10)
    val base = rec.moveX
    check(abs(base - 90f * 600f / H) < 0.5f, "touch camera: a swipe is look points by the short side ($base)")
    look.el.sens = 200
    look.el.invertY = true
    e.pointerMove(3, lx + 180f, ly + 10f, t + 20)
    check(abs(rec.moveX - base * 3f) < 1f, "touch camera: its own speed")
    check(rec.moveY < 0f, "touch camera: inverted up / down")
    e.pointerUp(3, lx + 180f, ly + 10f, t + 30)
    look.el.sens = 100
    look.el.invertY = false

    // The radial menu: hold, slide to a sector, let go.
    val wheel = e.item("weapons")
    rec.log.clear()
    e.pointerDown(1, wheel.cx, wheel.cy, t)
    e.pointerMove(1, wheel.cx + 150f, wheel.cy, t + 20)
    eq(wheel.sector, 1, "radial: sliding right picks the second sector")
    e.pointerUp(1, wheel.cx + 150f, wheel.cy, t + 40)
    eq(rec.log, listOf("+2"), "radial: its key is tapped")
    t = e.run(t + 40, 200)
    eq(rec.log, listOf("+2", "-2"), "radial: and released by itself")
    e.pointerDown(1, wheel.cx, wheel.cy, t)
    e.pointerUp(1, wheel.cx, wheel.cy, t + 20)
    eq(rec.log.size, 2, "radial: letting go in the middle does nothing")

    // A finger whose "up" never comes (the system took the gesture): what it held is let go.
    e.pointerDown(5, fire.cx, fire.cy, t)
    e.pointerDown(6, mx, my, t)
    e.pointerMove(6, mx + r, my, t + 10)
    check(0 in rec.mouse && MacKeys.D in rec.keys, "two fingers hold fire and D")
    e.syncPointers(intArrayOf(6), t + 20)
    check(0 !in rec.mouse && MacKeys.D in rec.keys, "a lost finger lets go of fire; the other keeps D")
    e.syncPointers(IntArray(0), t + 30)
    check(rec.idle, "all fingers lost: nothing held")
    eq(e.pointerCount, 0, "and none counted")

    // Going to the background with a latch on: reset lets go of everything.
    val aim = e.item("aim")
    e.pointerDown(1, aim.cx, aim.cy, t)
    e.pointerUp(1, aim.cx, aim.cy, t + 20)
    check(1 in rec.mouse && aim.latched, "aim is latched")
    e.pointerDown(2, fire.cx, fire.cy, t + 30)
    e.reset()
    check(rec.idle && !aim.latched, "reset: latches and held buttons are released")

    // Hide: only the service buttons are left, the camera swipe still works; the next tap brings them back.
    val hide = e.item("hide")
    e.pointerDown(1, hide.cx, hide.cy, t)
    e.pointerUp(1, hide.cx, hide.cy, t + 20)
    check(e.hidden, "hide: on")
    check(!e.shown(fire) && e.shown(hide) && e.shown(e.items.first { it.el.bind == ControlElement.Bind.SETTINGS }), "hide: only service buttons are shown")
    e.pointerDown(1, fire.cx, fire.cy, t + 30)
    check(0 !in rec.mouse, "hide: a hidden button takes no touch")
    rec.moveX = 0f
    e.pointerMove(1, fire.cx + 50f, fire.cy, t + 40)
    check(rec.moveX > 0f, "hide: the free screen still turns the camera")
    e.pointerUp(1, fire.cx + 50f, fire.cy, t + 50)
    e.pointerDown(1, hide.cx, hide.cy, t + 60)
    e.pointerUp(1, hide.cx, hide.cy, t + 80)
    check(!e.hidden && e.shown(fire), "hide: off again")

    // The gear is a tap; sliding off it cancels.
    val gear = e.items.first { it.el.bind == ControlElement.Bind.SETTINGS }
    e.pointerDown(1, gear.cx, gear.cy, t)
    e.pointerUp(1, gear.cx, gear.cy, t + 20)
    eq(rec.services, listOf(ControlElement.Bind.SETTINGS), "the gear's tap reaches the activity")
    e.pointerDown(1, gear.cx, gear.cy, t)
    e.pointerMove(1, gear.cx + 300f, gear.cy + 300f, t + 10)
    e.pointerUp(1, gear.cx + 300f, gear.cy + 300f, t + 20)
    eq(rec.services.size, 1, "sliding off the gear cancels the tap")

    // Menus: the finger is the cursor; game-only controls are off.
    e.menuMode = true
    check(!e.shown(fire), "menus: gameplay controls are not shown")
    e.pointerDown(1, 500f, 450f, t)
    eq(rec.cursor, 0.25f to 0.5f, "menus: the cursor goes under the finger")
    check(rec.mouse.isEmpty(), "menus: the click waits a moment (a second finger would scroll)")
    t = e.run(t, 100)
    check(0 in rec.mouse, "menus: then the left button goes down")
    e.pointerUp(1, 500f, 450f, t)
    check(rec.idle, "menus: and up with the finger")
    e.pointerDown(1, 500f, 450f, t)
    e.pointerDown(2, 600f, 450f, t + 10)
    e.pointerMove(2, 600f, 450f + 4f * e.unit * 2.5f, t + 20)
    check(rec.scroll == 2f && rec.mouse.isEmpty(), "menus: two fingers scroll and do not click")
    e.pointerUp(2, 600f, 500f, t + 30)
    e.pointerUp(1, 500f, 450f, t + 40)
    check(rec.idle, "menus: nothing held after the scroll")
}

private fun testShooterPad() {
    val rec = Recorder()
    val p = ControlProfile("s", "Shooter", ControlProfile.Type.GAMEPAD, ControlTemplates.SHOOTER,
        ControlTemplates.build(ControlTemplates.SHOOTER, ControlProfile.Type.GAMEPAD).toMutableList())
    val e = engineFor(p, rec)
    val fire = e.item("fire")
    var t = 1000L
    e.pointerDown(1, fire.cx, fire.cy, t)
    eq(rec.pad[6], 1f, "fire: the right trigger is pulled")
    eq(rec.pad[3], 0f, "fire: the camera is still")
    // Dragging right and up at a steady speed: the right stick leans that way.
    for (i in 1..30) {
        t += 8
        e.pointerMove(1, fire.cx + i * 8f, fire.cy - i * 4f, t)
        e.tick(t)
    }
    check(rec.pad[3] > 0.3f, "fire and aim: the right stick leans right (${rec.pad[3]})")
    check(rec.pad[4] > 0.15f, "fire and aim: and up (${rec.pad[4]})")
    eq(rec.pad[6], 1f, "fire and aim: the trigger stays pulled")
    // The finger stops: the stick comes back by itself.
    t = e.run(t, 300)
    eq(rec.pad[3], 0f, "a stopped finger lets the stick go back")
    eq(rec.pad[6], 1f, "the trigger is still pulled")
    e.pointerUp(1, fire.cx + 240f, fire.cy - 120f, t)
    t = e.run(t, 100)
    check(rec.idle, "released: the pad is neutral")
    check(!e.busy, "and the engine is at rest")

    // The floating left stick with the run button at its edge.
    val move = e.item("move")
    val r = e.stickRadius(move)
    e.pointerDown(1, move.cx, move.cy, t)
    e.pointerMove(1, move.cx + r * 0.04f, move.cy, t + 8)
    eq(rec.pad[1], 0f, "the stick's dead zone holds a resting thumb")
    e.pointerMove(1, move.cx + r * 0.5f, move.cy, t + 16)
    check(rec.pad[1] > 0.4f && rec.pad[1] < 0.5f, "past the dead zone the range starts from zero (${rec.pad[1]})")
    e.pointerMove(1, move.cx, move.cy - r * 2f, t + 24)
    check(rec.pad[2] > 0.99f, "pushed past the rim it is full deflection (${rec.pad[2]})")
    check(rec.buttons and (1 shl PadButtons.L3) != 0, "run stick: L3 is held at the edge")
    check(move.oy < move.cy, "the floating centre follows the thumb past the rim")
    e.pointerUp(1, move.cx, move.cy - r * 2f, t + 32)
    check(rec.idle, "stick released: neutral")

    // The toggle on the left trigger, a roll of the thumb across two face buttons.
    val aim = e.item("aim")
    e.pointerDown(1, aim.cx, aim.cy, t)
    e.pointerUp(1, aim.cx, aim.cy, t + 20)
    eq(rec.pad[5], 1f, "toggle: the left trigger stays pulled")
    val jump = e.item("jump")
    val crouch = e.item("crouch")
    e.pointerDown(2, jump.cx, jump.cy, t + 30)
    check(rec.buttons == (1 shl PadButtons.A), "A is down")
    e.pointerMove(2, crouch.cx, crouch.cy, t + 40)
    check(rec.buttons == (1 shl PadButtons.B), "the thumb rolled from A to B")
    e.pointerUp(2, crouch.cx, crouch.cy, t + 50)
    eq(rec.buttons, 0, "buttons up")
    eq(rec.pad[5], 1f, "the latch survives other presses")
    e.pointerDown(1, aim.cx, aim.cy, t + 60)
    e.pointerUp(1, aim.cx, aim.cy, t + 80)
    check(rec.idle, "toggle off: neutral")

    // The d-pad: eight directions.
    val dpad = e.item("dpad")
    e.pointerDown(1, dpad.cx + dpad.hw * 0.7f, dpad.cy - dpad.hw * 0.7f, t)
    eq(rec.buttons, (1 shl PadButtons.UP) or (1 shl PadButtons.RIGHT), "d-pad: a diagonal presses two arms")
    e.pointerUp(1, dpad.cx, dpad.cy, t + 10)
    check(rec.idle, "d-pad released")

    // A real controller took over: the on-screen ones are off, only gear and keyboard are left.
    e.enabled = false
    check(!e.shown(fire) && !e.shown(e.item("hide")) && e.shown(e.items.first { it.el.bind == ControlElement.Bind.KEYBOARD }),
        "controls off: only the gear and the keyboard button are shown")
    e.pointerDown(1, fire.cx, fire.cy, t)
    e.pointerUp(1, fire.cx, fire.cy, t + 10)
    check(rec.idle, "controls off: a touch does nothing")
    e.enabled = true
}

private fun testGyro() {
    val recK = Recorder()
    val k = engineFor(profile(ControlProfile.Type.KBM, ControlTemplates.mouse("aim", 1, "Aim", 0.5f, 0.5f, 0f, 0f, 6f,
        press = ControlElement.Press.TOGGLE).apply { gyro = true }), recK)
    k.gyro(1f, 0.5f, 0.02f)
    eq(recK.moveX, 0f, "gyroscope off: nothing")
    k.gyroMode = ControlsEngine.GYRO_MARKED
    k.gyro(1f, 0.5f, 0.02f)
    eq(recK.moveX, 0f, "marked buttons: nothing until one is on")
    val aim = k.item("aim")
    k.pointerDown(1, aim.cx, aim.cy, 0L)
    k.pointerUp(1, aim.cx, aim.cy, 10L)
    k.gyro(1f, 0.5f, 0.02f)
    check(recK.moveX > 0f && recK.moveY < 0f, "aim latched: turning right and up moves the mouse right and up")
    val x = recK.moveX
    k.gyroInvertX = true
    k.gyroSens = 200
    k.gyro(1f, 0f, 0.02f)
    check(abs(recK.moveX - (x - 2f * x)) < 1e-3f, "gyroscope speed and inversion")
    k.menuMode = true
    val before = recK.moveX
    k.gyro(1f, 0f, 0.02f)
    eq(recK.moveX, before, "in menus the gyroscope does not move the cursor")

    val recP = Recorder()
    val g = engineFor(profile(ControlProfile.Type.GAMEPAD, ControlTemplates.pad("a", PadButtons.A, 0.5f, 0.5f, 0f, 0f, 6f)), recP)
    g.gyroMode = ControlsEngine.GYRO_ALWAYS
    g.gyro(1.2f, -0.6f, 0.02f)
    check(abs(recP.pad[3] - 0.5f) < 1e-3f && abs(recP.pad[4] + 0.25f) < 1e-3f, "a gamepad layout gets the right stick")
    g.gyro(0.001f, 0f, 0.02f)
    eq(recP.pad[3], 0f, "sensor noise is not a turn")
    g.gyro(1.2f, 0f, 0.02f)
    g.gyroMode = ControlsEngine.GYRO_OFF
    g.gyro(0f, 0f, 0f)
    check(recP.idle, "gyroscope switched off: the stick is let go")
}

fun main() {
    testJson()
    testV1()
    testBroken()
    testTemplates()
    testImportExport()
    testHistory()
    testMath()
    testLayout()
    testButtons()
    testShooterKbm()
    testShooterPad()
    testGyro()
    println("controls test: $passed checks passed, $failed failed")
    if (failed > 0) exitProcess(1)
}
