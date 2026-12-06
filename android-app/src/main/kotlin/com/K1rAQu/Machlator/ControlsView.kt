package com.K1rAQu.Machlator

import android.content.Context
import android.graphics.Canvas
import android.graphics.DashPathEffect
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PointF
import android.graphics.Rect
import android.graphics.RectF
import android.os.SystemClock
import android.view.MotionEvent
import android.view.View
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.min
import kotlin.math.sin

/**
 * The on-screen controls of a game: one view that draws and runs whatever a [ControlProfile] describes.
 *
 * A layout of the virtual controller feeds the runtime's GCController (MachlatorJni.nativeSetGamepadState); a
 * keyboard-and-mouse layout sends AppKit key and mouse events (nativeKey / nativeMouse*) and, like a mouse, has two
 * states picked by what the game does with its cursor (nativeGetCursorMode):
 *  - gameplay (cursor locked): a swipe on the free part of the screen turns the camera (mouse deltas);
 *  - menus (cursor free): a finger is the cursor: tap = click, drag = drag with the left button, two fingers = wheel.
 * A layout may mix both kinds of controls; the kind of the profile decides only that free-screen behaviour.
 *
 * Editor ([editing] = true): touches no longer reach the game. One finger selects and drags a control, two fingers
 * pinch its size; the editor bar (ControlsEditor) adds, changes and removes controls. Every change is written
 * into the profile's elements; the owner saves the profiles.
 */
class ControlsView(ctx: Context) : View(ctx) {
    private companion object {
        const val FADE_MS = 350L
        const val POLL_MS = 150L
        const val NUDGE_MS = 500L
        const val CLICK_DELAY_MS = 80L
        const val MOUSE_STICK_MS = 16L
        // Stick deflection that presses a key of a key stick.
        const val KEY_THRESHOLD = 0.38f
        // Look: a swipe across the screen's short side is this many mouse points at 100 % sensitivity.
        const val LOOK_POINTS_PER_SHORT_SIDE = 600f
        // A mouse stick at full deflection: mouse points per tick at 100 % sensitivity.
        const val MOUSE_STICK_POINTS = 9f
        const val MODE_GAME = 1
        const val MODE_MENU = 2
    }

    /** A control as it is on this screen: the element plus its place in pixels and its state. */
    class Item(val el: ControlElement) {
        var cx = 0f
        var cy = 0f
        var hw = 0f
        var hh = 0f
        var pressed = false
        var latched = false
        var pointer = -1
        var nx = 0f  // stick position, -1..1 (+y up)
        var ny = 0f

        val isStick get() = el.kind != ControlElement.Kind.BUTTON  // a stick or a d-pad: one finger, a direction
        val isDpad get() = el.kind == ControlElement.Kind.DPAD
        val isGear get() = el.bind == ControlElement.Bind.SETTINGS

        fun hit(x: Float, y: Float, slack: Float): Boolean =
            x >= cx - hw - slack && x <= cx + hw + slack && y >= cy - hh - slack && y <= cy + hh + slack
    }

    private var items = ArrayList<Item>()
    private var unit = 1f

    var profile: ControlProfile? = null
        set(v) {
            reset()
            field = v
            rebuild()
        }

    /** The profile's elements changed (added, removed, restyled, reset): build the items again. */
    fun rebuild() {
        val sel = selected?.el
        items = ArrayList(profile?.elements?.map { Item(it) } ?: emptyList())
        selected = items.firstOrNull { it.el === sel }
        applyLayout()
        onSelectionChanged?.invoke(selected)
    }

    /** A control's size, look or binding changed in the editor: lay out and draw again (the selection stays). */
    fun elementChanged() = applyLayout()

    private val isKbm get() = profile?.type == ControlProfile.Type.KBM

    /** Controls drawn and active. Off: only the gear is left (a physical controller is in use). */
    var controlsEnabled = true
        set(v) {
            if (field == v) return
            field = v
            reset()
            wake()
        }

    /** The gear was tapped: GameActivity opens the settings panel. */
    var onGearTap: (() -> Unit)? = null

    /** Look sensitivity, percent (LiveSettings.lookSens). */
    var lookSens = 100

    /**
     * Maps a point of this view to the game picture (0..1, origin top-left). GameActivity sets it from the surface's
     * place on screen (the picture can have bars); without it the whole view is the picture.
     */
    var toGame: ((Float, Float) -> PointF)? = null

    private fun gamePoint(x: Float, y: Float): PointF =
        toGame?.invoke(x, y) ?: PointF(x / width.coerceAtLeast(1), y / height.coerceAtLeast(1))

    // ---------------------------------------------------------------- layout

    private fun applyLayout() {
        val w = width.toFloat()
        val h = height.toFloat()
        if (w <= 0f || h <= 0f) return
        for (it in items) {
            it.cx = it.el.ax * w + it.el.dx * unit
            it.cy = it.el.ay * h + it.el.dy * unit
            it.hw = it.el.hw * unit
            it.hh = it.el.hh * unit
        }
        // Edge swipes over the controls must reach them, not Android's back gesture.
        val m = 4 * unit
        systemGestureExclusionRects = items.filter { !it.isGear }.take(24).map {
            Rect((it.cx - it.hw - m).toInt(), (it.cy - it.hh - m).toInt(), (it.cx + it.hw + m).toInt(), (it.cy + it.hh + m).toInt())
        }
        invalidate()
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        unit = min(w, h) / 100f
        applyLayout()
    }

    // ---------------------------------------------------------------- mode (gameplay / menu) of a keyboard-and-mouse layout

    private var mode = MODE_MENU
    private var lastNudgeMs = 0L

    /** This view is on screen with a running game: polls the game's cursor mode and sends the keep-alive moves. */
    var active = false
        set(v) {
            if (field == v) return
            field = v
            reset()
            removeCallbacks(poller)
            if (v && isAttachedToWindow) post(poller)
        }

    private val poller = object : Runnable {
        override fun run() {
            if (!active) return
            if (isKbm) {
                val m = if (MachlatorJni.nativeGetCursorMode() == 2) MODE_GAME else MODE_MENU
                if (m != mode) {
                    reset()
                    mode = m
                    invalidate()
                }
                // The game re-checks its cursor lock when the mouse moves. While nothing touches the screen, a zero
                // move now and then lets it say when a menu opened or closed by itself (cut-scene, load).
                val now = SystemClock.uptimeMillis()
                if (controlsEnabled && !editing && activePointers == 0 && now - lastNudgeMs >= NUDGE_MS) {
                    lastNudgeMs = now
                    MachlatorJni.nativeMouseMove(0f, 0f)
                }
            }
            postDelayed(this, POLL_MS)
        }
    }

    /** Whether a control is on screen now: the gear always; the rest by the layout's kind and the game's cursor. */
    private fun shown(it: Item): Boolean {
        if (it.isGear) return true
        if (!controlsEnabled) return false
        if (!isKbm) return true
        return when (it.el.mode) {
            ControlElement.Mode.BOTH -> true
            ControlElement.Mode.GAME -> mode == MODE_GAME
            ControlElement.Mode.MENU -> mode == MODE_MENU
        }
    }

    // ---------------------------------------------------------------- auto-hide / opacity

    /** Milliseconds without a touch before the controls fade out (0 = always visible). */
    var autoHideMs = 5000L
        set(v) {
            field = v
            wake()
        }

    /** Opacity of the visible controls, 0.2..1. */
    var baseAlpha = 0.8f
        set(v) {
            field = v.coerceIn(0.2f, 1f)
            if (!faded) alpha = field
        }

    // A faded view still works: the first touch acts and brings the picture back.
    private var faded = false
    private var activePointers = 0
    private val fadeOut = Runnable {
        if (editing) return@Runnable
        faded = true
        animate().alpha(0f).setDuration(FADE_MS).start()
    }

    init {
        isClickable = true
        alpha = baseAlpha
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        wake()
        if (active) {
            removeCallbacks(poller)
            post(poller)
        }
    }

    override fun onDetachedFromWindow() {
        removeCallbacks(fadeOut)
        removeCallbacks(poller)
        removeCallbacks(mouseStickTick)
        super.onDetachedFromWindow()
    }

    /** Shows the controls now and restarts the auto-hide countdown (it only runs while no finger is down). */
    fun wake() {
        removeCallbacks(fadeOut)
        if (faded) {
            faded = false
            animate().cancel()
        }
        alpha = if (editing) 1f else baseAlpha
        if (!editing && autoHideMs > 0 && activePointers == 0) postDelayed(fadeOut, autoHideMs)
    }

    // ---------------------------------------------------------------- input: what the controls send

    private val keysDown = HashSet<Int>()
    private val mouseDown = HashSet<Int>()

    private fun key(code: Int, down: Boolean) {
        if (down) {
            if (keysDown.add(code)) MachlatorJni.nativeKey(code, true)
        } else if (keysDown.remove(code)) {
            MachlatorJni.nativeKey(code, false)
        }
    }

    private fun mouseButton(button: Int, down: Boolean) {
        if (down) {
            if (mouseDown.add(button)) MachlatorJni.nativeMouseButton(button, true)
        } else if (mouseDown.remove(button)) {
            MachlatorJni.nativeMouseButton(button, false)
        }
    }

    private var lastPad = FloatArray(7) { Float.NaN }

    /** The virtual controller's state from every pad control of the layout. */
    private fun sendPadState() {
        var mask = 0
        var lt = 0f
        var rt = 0f
        var lx = 0f
        var ly = 0f
        var rx = 0f
        var ry = 0f
        var any = false
        for (it in items) {
            when (it.el.bind) {
                ControlElement.Bind.PAD_BUTTON -> {
                    any = true
                    if (it.pressed || it.latched) {
                        when (val code = it.el.codes.firstOrNull() ?: -1) {
                            PadButtons.LT -> lt = 1f
                            PadButtons.RT -> rt = 1f
                            in 0..31 -> mask = mask or (1 shl code)
                        }
                    }
                }
                ControlElement.Bind.PAD_DPAD -> {
                    any = true
                    if (it.ny > 0.5f) mask = mask or (1 shl PadButtons.UP)
                    if (it.ny < -0.5f) mask = mask or (1 shl PadButtons.DOWN)
                    if (it.nx < -0.5f) mask = mask or (1 shl PadButtons.LEFT)
                    if (it.nx > 0.5f) mask = mask or (1 shl PadButtons.RIGHT)
                }
                ControlElement.Bind.PAD_STICK_LEFT -> { any = true; lx = it.nx; ly = it.ny }
                ControlElement.Bind.PAD_STICK_RIGHT -> { any = true; rx = it.nx; ry = it.ny }
                else -> {}
            }
        }
        if (!any) return
        val now = floatArrayOf(mask.toFloat(), lx, ly, rx, ry, lt, rt)
        if (now.contentEquals(lastPad)) return
        lastPad = now
        MachlatorJni.nativeSetGamepadState(mask, lx, ly, rx, ry, lt, rt)
    }

    private fun updateStick(s: Item, x: Float, y: Float) {
        var vx = (x - s.cx) / s.hw
        var vy = -(y - s.cy) / s.hw
        val len = hypot(vx, vy)
        if (s.isDpad) {
            // A d-pad has eight directions: an arm is pressed when the finger is clearly on its side of the centre.
            if (len < 0.25f) {
                vx = 0f
                vy = 0f
            } else {
                vx = if (abs(vx) / len > 0.38f) (if (vx > 0f) 1f else -1f) else 0f
                vy = if (abs(vy) / len > 0.38f) (if (vy > 0f) 1f else -1f) else 0f
            }
        } else if (len > 1f) {
            vx /= len
            vy /= len
        }
        s.nx = vx
        s.ny = vy
        stickChanged(s)
    }

    private fun stickChanged(s: Item) {
        when (s.el.bind) {
            ControlElement.Bind.KEYS_STICK -> {
                val c = s.el.codes
                if (c.size >= 4) {
                    val held = s.pointer >= 0
                    key(c[0], held && s.ny > KEY_THRESHOLD)
                    key(c[1], held && s.ny < -KEY_THRESHOLD)
                    key(c[2], held && s.nx < -KEY_THRESHOLD)
                    key(c[3], held && s.nx > KEY_THRESHOLD)
                }
            }
            ControlElement.Bind.MOUSE_STICK -> {
                removeCallbacks(mouseStickTick)
                if (s.pointer >= 0) post(mouseStickTick)
            }
            else -> {}
        }
    }

    /** A mouse stick keeps moving the mouse while it is held off-centre. */
    private val mouseStickTick = object : Runnable {
        override fun run() {
            var again = false
            for (s in items) {
                if (s.el.bind != ControlElement.Bind.MOUSE_STICK || s.pointer < 0) continue
                again = true
                val k = MOUSE_STICK_POINTS * lookSens / 100f
                if (s.nx != 0f || s.ny != 0f) MachlatorJni.nativeMouseMove(s.nx * k, -s.ny * k)
            }
            if (again) postDelayed(this, MOUSE_STICK_MS)
        }
    }

    private fun releaseStick(s: Item) {
        s.pointer = -1
        s.nx = 0f
        s.ny = 0f
        stickChanged(s)
    }

    private fun press(b: Item, pointer: Int) {
        b.pointer = pointer
        b.pressed = true
        val code = b.el.codes.firstOrNull() ?: 0
        when (b.el.bind) {
            ControlElement.Bind.KEY -> if (b.el.toggle) {
                b.latched = !b.latched
                key(code, b.latched)
            } else key(code, true)
            ControlElement.Bind.MOUSE_BUTTON -> if (b.el.toggle) {
                b.latched = !b.latched
                mouseButton(code, b.latched)
            } else mouseButton(code, true)
            ControlElement.Bind.PAD_BUTTON -> if (b.el.toggle) b.latched = !b.latched
            ControlElement.Bind.WHEEL_UP -> MachlatorJni.nativeMouseScroll(0f, 1f)
            ControlElement.Bind.WHEEL_DOWN -> MachlatorJni.nativeMouseScroll(0f, -1f)
            ControlElement.Bind.RIGHT_CLICK_NEXT -> rmbArmed = !rmbArmed
            else -> {}
        }
    }

    private fun release(b: Item, tapped: Boolean) {
        b.pointer = -1
        b.pressed = false
        val code = b.el.codes.firstOrNull() ?: 0
        when (b.el.bind) {
            ControlElement.Bind.KEY -> if (!b.el.toggle) key(code, false)
            ControlElement.Bind.MOUSE_BUTTON -> if (!b.el.toggle) mouseButton(code, false)
            ControlElement.Bind.SETTINGS -> if (tapped) onGearTap?.invoke()
            else -> {}
        }
    }

    // ---- the free part of the screen (keyboard-and-mouse layouts): look in gameplay, cursor in menus ----

    private var lookPointer = -1
    private var lookX = 0f
    private var lookY = 0f
    private var cursorPointer = -1
    private var cursorDownX = 0f
    private var cursorDownY = 0f
    private var cursorButton = -1        // mouse button held by the cursor finger, -1 = none yet
    private var cursorPending = false     // waiting CLICK_DELAY_MS before pressing (a second finger means scroll)
    private var rmbArmed = false
    private var scrollPointer = -1
    private var scrollLastY = 0f
    private var scrollAccum = 0f
    private var cursorX = -1f
    private var cursorY = -1f
    private var cursorShownUntil = 0L

    private val pressCursor = Runnable { if (cursorPending) pressCursorButton() }

    private fun lookScale(): Float = LOOK_POINTS_PER_SHORT_SIDE / min(width, height).coerceAtLeast(1) * lookSens / 100f

    private fun pressCursorButton() {
        cursorPending = false
        removeCallbacks(pressCursor)
        val b = if (rmbArmed) 1 else 0
        cursorButton = b
        mouseButton(b, true)
    }

    private fun releaseCursorButton() {
        if (cursorButton >= 0) {
            mouseButton(cursorButton, false)
            if (cursorButton == 1) rmbArmed = false
        }
        cursorButton = -1
    }

    private fun moveCursorTo(x: Float, y: Float) {
        val p = gamePoint(x, y)
        MachlatorJni.nativeMouseMoveTo(p.x, p.y)
        cursorX = x
        cursorY = y
        cursorShownUntil = SystemClock.uptimeMillis() + 1500L
    }

    private fun pointerDown(id: Int, x: Float, y: Float) {
        // The gear first: it is the only control left when the others are switched off.
        items.firstOrNull { it.isGear && it.pointer < 0 && it.hit(x, y, unit) }?.let {
            it.pointer = id
            it.pressed = true
            return
        }
        if (!controlsEnabled) return
        items.firstOrNull { it.isStick && shown(it) && it.pointer < 0 && hypot(x - it.cx, y - it.cy) <= it.hw * 1.4f }?.let {
            it.pointer = id
            updateStick(it, x, y)
            return
        }
        items.lastOrNull { !it.isStick && !it.isGear && shown(it) && it.pointer < 0 && it.hit(x, y, unit * 1.2f) }?.let {
            press(it, id)
            return
        }
        if (!isKbm) return
        if (mode == MODE_GAME) {
            if (lookPointer < 0) {
                lookPointer = id
                lookX = x
                lookY = y
            }
            return
        }
        if (cursorPointer == -1 && scrollPointer < 0) {
            cursorPointer = id
            cursorDownX = x
            cursorDownY = y
            moveCursorTo(x, y)
            cursorPending = true
            postDelayed(pressCursor, CLICK_DELAY_MS)
        } else if (cursorPointer >= 0 && cursorPending && scrollPointer < 0) {
            // A second finger before the click: two-finger scroll, no click.
            cursorPending = false
            removeCallbacks(pressCursor)
            scrollPointer = id
            scrollLastY = y
            scrollAccum = 0f
        }
    }

    private fun pointerMove(id: Int, x: Float, y: Float) {
        val held = items.firstOrNull { it.pointer == id }
        if (held != null) {
            when {
                held.isGear -> held.pressed = held.hit(x, y, unit * 2f)  // sliding off the gear cancels the tap
                held.isStick -> updateStick(held, x, y)
                held.el.bind == ControlElement.Bind.PAD_BUTTON && !held.el.toggle -> {
                    // Sliding a finger between pad buttons moves the press (like a real thumb roll).
                    val over = items.firstOrNull {
                        it !== held && it.el.bind == ControlElement.Bind.PAD_BUTTON && !it.el.toggle && it.pointer < 0 &&
                            shown(it) && it.hit(x, y, unit * 0.5f)
                    }
                    if (over != null) {
                        held.pointer = -1
                        held.pressed = false
                        over.pointer = id
                        over.pressed = true
                    }
                }
            }
            return
        }
        if (id == lookPointer) {
            val s = lookScale()
            val dx = (x - lookX) * s
            val dy = (y - lookY) * s
            lookX = x
            lookY = y
            if (dx != 0f || dy != 0f) MachlatorJni.nativeMouseMove(dx, dy)
            return
        }
        if (id == scrollPointer) {
            // Fingers down = content down = wheel up; one notch per 4 % of the short side.
            scrollAccum += y - scrollLastY
            scrollLastY = y
            val step = 4f * unit
            while (abs(scrollAccum) >= step) {
                val dir = if (scrollAccum > 0f) 1f else -1f
                MachlatorJni.nativeMouseScroll(0f, dir)
                scrollAccum -= dir * step
            }
            return
        }
        if (id == cursorPointer && scrollPointer < 0) {
            if (cursorPending && hypot(x - cursorDownX, y - cursorDownY) > 2f * unit) pressCursorButton()
            moveCursorTo(x, y)
        }
    }

    private fun pointerUp(id: Int, x: Float, y: Float) {
        items.firstOrNull { it.pointer == id }?.let {
            when {
                it.isStick -> releaseStick(it)
                it.isGear -> release(it, it.pressed)
                else -> release(it, it.hit(x, y, unit * 2f))
            }
            return
        }
        if (id == lookPointer) {
            lookPointer = -1
            return
        }
        if (id == scrollPointer || (id == cursorPointer && scrollPointer >= 0)) {
            // Scroll ends when either finger leaves; the other one does nothing until all are up.
            scrollPointer = -1
            cursorPointer = -2
            return
        }
        if (id == cursorPointer) {
            if (cursorPending) pressCursorButton()  // a quick tap: press now, release right after
            releaseCursorButton()
            cursorPointer = -1
        }
    }

    private fun controlTouch(ev: MotionEvent) {
        when (ev.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                val i = ev.actionIndex
                pointerDown(ev.getPointerId(i), ev.getX(i), ev.getY(i))
            }
            MotionEvent.ACTION_MOVE -> for (i in 0 until ev.pointerCount) pointerMove(ev.getPointerId(i), ev.getX(i), ev.getY(i))
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> {
                val i = ev.actionIndex
                pointerUp(ev.getPointerId(i), ev.getX(i), ev.getY(i))
                if (ev.actionMasked == MotionEvent.ACTION_UP && cursorPointer == -2) cursorPointer = -1
            }
            MotionEvent.ACTION_CANCEL -> reset()
        }
        sendPadState()
    }

    /** Neutral state to the game: keys, buttons, latches and sticks released. */
    fun reset() {
        removeCallbacks(pressCursor)
        removeCallbacks(mouseStickTick)
        for (it in items) {
            it.pressed = false
            it.latched = false
            it.pointer = -1
            it.nx = 0f
            it.ny = 0f
        }
        for (k in keysDown.toList()) key(k, false)
        for (b in mouseDown.toList()) mouseButton(b, false)
        cursorButton = -1
        cursorPending = false
        cursorPointer = -1
        scrollPointer = -1
        lookPointer = -1
        rmbArmed = false
        activePointers = 0
        sendPadState()
        invalidate()
    }

    // ---------------------------------------------------------------- editor

    /** The selected control changed (null = none). */
    var onSelectionChanged: ((Item?) -> Unit)? = null
    /** A control was moved or resized: the profile has unsaved changes. */
    var onEdited: (() -> Unit)? = null
    var selected: Item? = null
        private set
    private var dragPointer = -1
    private var dragDx = 0f
    private var dragDy = 0f
    private var pinchStartDist = 0f
    private var pinchStartHw = 0f
    private var pinchStartHh = 0f
    private var pinching = false

    var editing = false
        set(v) {
            if (field == v) return
            reset()
            field = v
            activePointers = 0
            dragPointer = -1
            pinching = false
            select(null)
            wake()
            invalidate()
        }

    private fun select(item: Item?) {
        selected = item
        onSelectionChanged?.invoke(item)
        invalidate()
    }

    fun selectElement(el: ControlElement?) = select(items.firstOrNull { it.el === el })

    /** Writes an item's place on screen back into its element: the nearest edge or the middle becomes its anchor. */
    private fun commit(item: Item) {
        val w = width.toFloat()
        val h = height.toFloat()
        if (w <= 0f || h <= 0f) return
        val e = item.el
        e.ax = if (item.cx < w / 3f) 0f else if (item.cx > w * 2f / 3f) 1f else 0.5f
        e.ay = if (item.cy < h / 3f) 0f else if (item.cy > h * 2f / 3f) 1f else 0.5f
        e.dx = (item.cx - e.ax * w) / unit
        e.dy = (item.cy - e.ay * h) / unit
        e.hw = (item.hw / unit).coerceIn(ControlElement.MIN_HALF, ControlElement.MAX_HALF)
        e.hh = (item.hh / unit).coerceIn(ControlElement.MIN_HALF, ControlElement.MAX_HALF)
        onEdited?.invoke()
    }

    private fun clampInside(item: Item) {
        val w = width.toFloat()
        val h = height.toFloat()
        item.cx = item.cx.coerceIn(min(item.hw, w / 2), w - min(item.hw, w / 2))
        item.cy = item.cy.coerceIn(min(item.hh, h / 2), h - min(item.hh, h / 2))
    }

    private fun resize(item: Item, hw: Float, hh: Float) {
        val lo = ControlElement.MIN_HALF * unit
        val hi = ControlElement.MAX_HALF * unit
        item.hw = hw.coerceIn(lo, hi)
        item.hh = if (item.isStick) item.hw else hh.coerceIn(lo, hi)
        clampInside(item)
        commit(item)
        applyLayout()
        onSelectionChanged?.invoke(item)
    }

    /** Editor bar: size of the selected control times [factor]. */
    fun scaleSelected(factor: Float) {
        selected?.let { resize(it, it.hw * factor, it.hh * factor) }
    }

    private fun editTouch(ev: MotionEvent) {
        when (ev.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                val x = ev.x
                val y = ev.y
                val item = items.lastOrNull { it.hit(x, y, unit * 1.5f) }
                select(item)
                pinching = false
                if (item != null) {
                    dragPointer = ev.getPointerId(0)
                    dragDx = item.cx - x
                    dragDy = item.cy - y
                } else {
                    dragPointer = -1
                }
            }
            MotionEvent.ACTION_POINTER_DOWN -> {
                val s = selected
                if (s != null && ev.pointerCount == 2) {
                    pinchStartDist = hypot(ev.getX(0) - ev.getX(1), ev.getY(0) - ev.getY(1)).coerceAtLeast(1f)
                    pinchStartHw = s.hw
                    pinchStartHh = s.hh
                    pinching = true
                    dragPointer = -1
                }
            }
            MotionEvent.ACTION_MOVE -> {
                val s = selected ?: return
                if (pinching && ev.pointerCount >= 2) {
                    val k = hypot(ev.getX(0) - ev.getX(1), ev.getY(0) - ev.getY(1)) / pinchStartDist
                    resize(s, pinchStartHw * k, pinchStartHh * k)
                } else if (dragPointer >= 0) {
                    val i = ev.findPointerIndex(dragPointer)
                    if (i < 0) return
                    s.cx = ev.getX(i) + dragDx
                    s.cy = ev.getY(i) + dragDy
                    clampInside(s)
                    commit(s)
                    invalidate()
                }
            }
            MotionEvent.ACTION_POINTER_UP -> {
                // After a pinch the remaining finger does not drag: lift and touch again to move.
                pinching = false
                if (ev.getPointerId(ev.actionIndex) == dragPointer) dragPointer = -1
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                pinching = false
                dragPointer = -1
            }
        }
    }

    override fun onTouchEvent(ev: MotionEvent): Boolean {
        if (editing) {
            editTouch(ev)
            return true
        }
        controlTouch(ev)
        // Fingers still on the glass after this event: the countdown to the fade starts when the last one leaves.
        activePointers = when (ev.actionMasked) {
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> 0
            MotionEvent.ACTION_POINTER_UP -> ev.pointerCount - 1
            else -> ev.pointerCount
        }
        wake()
        invalidate()
        return true
    }

    // ---------------------------------------------------------------- drawing

    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val stroke = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeCap = Paint.Cap.ROUND; strokeJoin = Paint.Join.ROUND }
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Ui.MEDIUM; textAlign = Paint.Align.CENTER }
    private val subText = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Ui.REGULAR; textAlign = Paint.Align.CENTER }
    private val editPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val rect = RectF()
    private val path = Path()

    private fun cornerRadius(it: Item): Float {
        val m = min(it.hw, it.hh)
        return when (it.el.shape) {
            ControlElement.Shape.CIRCLE, ControlElement.Shape.PILL -> m
            ControlElement.Shape.ROUNDED -> m * 0.42f
            ControlElement.Shape.SQUARE -> m * 0.12f
        }
    }

    /** The control's outline: a circle keeps to a circle (the smaller half size), other shapes fill their box. */
    private fun shapeRect(it: Item) {
        if (it.el.shape == ControlElement.Shape.CIRCLE) {
            val r = min(it.hw, it.hh)
            rect.set(it.cx - r, it.cy - r, it.cx + r, it.cy + r)
        } else {
            rect.set(it.cx - it.hw, it.cy - it.hh, it.cx + it.hw, it.cy + it.hh)
        }
    }

    private fun drawButton(canvas: Canvas, it: Item, active: Boolean) {
        val color = it.el.color
        val r = cornerRadius(it)
        shapeRect(it)
        // At rest: a dark translucent body with a thin rim in the control's colour. Held: filled with the colour.
        fill.color = if (active) Ui.alpha(color, 0xE6) else 0x7A0C0E13
        canvas.drawRoundRect(rect, r, r, fill)
        stroke.strokeWidth = 0.42f * unit
        stroke.color = Ui.alpha(color, if (active) 0xFF else 0xB8)
        canvas.drawRoundRect(rect, r, r, stroke)
        val fg = if (active) Ui.onColor(color) else color
        if (it.isGear) {
            drawGear(canvas, it, fg)
            return
        }
        val m = min(it.hw, it.hh)
        var size = (m * 0.62f).coerceIn(2.2f * unit, 5.2f * unit)
        text.textSize = size
        val maxW = (if (it.el.shape == ControlElement.Shape.CIRCLE) m else it.hw) * 1.7f
        val tw = text.measureText(it.el.label)
        if (tw > maxW && tw > 0f) {
            size *= maxW / tw
            text.textSize = size
        }
        text.color = fg
        val showSub = it.el.sub.isNotEmpty() && it.el.sub != it.el.label && m >= 4.2f * unit
        if (!showSub) {
            canvas.drawText(it.el.label, it.cx, it.cy - (text.ascent() + text.descent()) / 2f, text)
        } else {
            subText.textSize = size * 0.62f
            subText.color = Ui.alpha(fg, 0xB0)
            val th = text.descent() - text.ascent()
            val sh = subText.descent() - subText.ascent()
            val top = it.cy - (th + sh) / 2f
            canvas.drawText(it.el.label, it.cx, top - text.ascent(), text)
            canvas.drawText(it.el.sub, it.cx, top + th - subText.ascent(), subText)
        }
    }

    /** A d-pad: one cross; the arm (or two, on a diagonal) under the finger fills with the control's colour. */
    private fun drawDpad(canvas: Canvas, d: Item) {
        val color = d.el.color
        val r = d.hw
        val a = r * 0.36f  // half the width of an arm
        path.reset()
        path.moveTo(d.cx - a, d.cy - r); path.lineTo(d.cx + a, d.cy - r); path.lineTo(d.cx + a, d.cy - a)
        path.lineTo(d.cx + r, d.cy - a); path.lineTo(d.cx + r, d.cy + a); path.lineTo(d.cx + a, d.cy + a)
        path.lineTo(d.cx + a, d.cy + r); path.lineTo(d.cx - a, d.cy + r); path.lineTo(d.cx - a, d.cy + a)
        path.lineTo(d.cx - r, d.cy + a); path.lineTo(d.cx - r, d.cy - a); path.lineTo(d.cx - a, d.cy - a)
        path.close()
        val round = android.graphics.CornerPathEffect(a * 0.45f)
        fill.pathEffect = round
        stroke.pathEffect = round
        fill.color = 0x7A0C0E13
        canvas.drawPath(path, fill)
        // Arms: up, down, left, right as (direction x, direction y on screen, pressed).
        val arms = arrayOf(
            Triple(0f, -1f, d.ny > 0.5f), Triple(0f, 1f, d.ny < -0.5f), Triple(-1f, 0f, d.nx < -0.5f), Triple(1f, 0f, d.nx > 0.5f))
        for ((ux, uy, on) in arms) {
            if (!on) continue
            fill.color = Ui.alpha(color, 0xE6)
            val x0 = d.cx + ux * a
            val y0 = d.cy + uy * a
            val x1 = d.cx + ux * r
            val y1 = d.cy + uy * r
            rect.set(minOf(x0, x1) - abs(uy) * a, minOf(y0, y1) - abs(ux) * a, maxOf(x0, x1) + abs(uy) * a, maxOf(y0, y1) + abs(ux) * a)
            canvas.drawRoundRect(rect, a * 0.45f, a * 0.45f, fill)
        }
        stroke.strokeWidth = 0.42f * unit
        stroke.color = Ui.alpha(color, 0xB8)
        canvas.drawPath(path, stroke)
        fill.pathEffect = null
        stroke.pathEffect = null
        // The arrow of each arm.
        val t = a * 0.5f
        for ((ux, uy, on) in arms) {
            val mx = d.cx + ux * (r + a) / 2f
            val my = d.cy + uy * (r + a) / 2f
            path.reset()
            path.moveTo(mx + ux * t, my + uy * t)
            path.lineTo(mx - ux * t * 0.6f + uy * t, my - uy * t * 0.6f + ux * t)
            path.lineTo(mx - ux * t * 0.6f - uy * t, my - uy * t * 0.6f - ux * t)
            path.close()
            fill.color = if (on) Ui.onColor(color) else Ui.alpha(color, 0xD0)
            canvas.drawPath(path, fill)
        }
    }

    private fun drawStick(canvas: Canvas, s: Item) {
        val color = s.el.color
        val held = s.pointer >= 0
        fill.color = 0x5C0C0E13
        canvas.drawCircle(s.cx, s.cy, s.hw, fill)
        stroke.strokeWidth = 0.42f * unit
        stroke.color = Ui.alpha(color, if (held) 0xD0 else 0x80)
        canvas.drawCircle(s.cx, s.cy, s.hw, stroke)
        val knob = s.hw * 0.44f
        val kx = s.cx + s.nx * (s.hw - knob * 0.5f)
        val ky = s.cy - s.ny * (s.hw - knob * 0.5f)
        fill.color = Ui.alpha(color, if (held) 0xE6 else 0x66)
        canvas.drawCircle(kx, ky, knob, fill)
        stroke.color = Ui.alpha(color, 0xD0)
        canvas.drawCircle(kx, ky, knob, stroke)
        if (s.el.label.isNotEmpty() && (editing || !held)) {
            text.textSize = (knob * 0.5f).coerceIn(1.8f * unit, 3.4f * unit)
            text.color = if (held) Ui.onColor(color) else Ui.alpha(color, 0xE0)
            val maxW = knob * 1.7f
            val tw = text.measureText(s.el.label)
            if (tw > maxW && tw > 0f) text.textSize *= maxW / tw
            canvas.drawText(s.el.label, kx, ky - (text.ascent() + text.descent()) / 2f, text)
        }
    }

    /** Settings gear: an eight-tooth outline with a hub, drawn (no glyph: fonts differ per device). */
    private fun drawGear(canvas: Canvas, c: Item, color: Int) {
        val ro = min(c.hw, c.hh) * 0.62f
        val ri = ro * 0.72f
        val teeth = 8
        val step = (2.0 * PI / teeth).toFloat()
        path.reset()
        for (i in 0 until teeth) {
            val a = i * step
            val pts = arrayOf(a - step * 0.30f to ri, a - step * 0.17f to ro, a + step * 0.17f to ro, a + step * 0.30f to ri)
            for ((j, p) in pts.withIndex()) {
                val x = c.cx + cos(p.first) * p.second
                val y = c.cy + sin(p.first) * p.second
                if (i == 0 && j == 0) path.moveTo(x, y) else path.lineTo(x, y)
            }
        }
        path.close()
        stroke.color = color
        canvas.drawPath(path, stroke)
        canvas.drawCircle(c.cx, c.cy, ro * 0.30f, stroke)
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        if (editing) canvas.drawColor(0x73000000)
        for (it in items) {
            if (!editing && !shown(it)) continue
            if (it.isDpad) drawDpad(canvas, it) else if (it.isStick) drawStick(canvas, it)
            else drawButton(canvas, it, it.pressed || it.latched || (it.el.bind == ControlElement.Bind.RIGHT_CLICK_NEXT && rmbArmed))
        }
        // Menus of a keyboard-and-mouse layout: where the cursor is (the game's own cursor image is not drawn here).
        if (!editing && isKbm && mode == MODE_MENU && cursorX >= 0f && SystemClock.uptimeMillis() < cursorShownUntil) {
            stroke.strokeWidth = 0.5f * unit
            stroke.color = Ui.ACCENT
            canvas.drawCircle(cursorX, cursorY, 3.2f * unit, stroke)
            canvas.drawCircle(cursorX, cursorY, 0.8f * unit, stroke)
            postInvalidateDelayed(200L)
        }
        if (!editing) return
        val dash = DashPathEffect(floatArrayOf(1.2f * unit, 0.8f * unit), 0f)
        for (it in items) {
            val sel = it === selected
            editPaint.color = if (sel) Ui.ACCENT else 0x99FFFFFF.toInt()
            editPaint.pathEffect = if (sel) null else dash
            editPaint.strokeWidth = (if (sel) 0.6f else 0.3f) * unit
            val m = 1f * unit
            rect.set(it.cx - it.hw - m, it.cy - it.hh - m, it.cx + it.hw + m, it.cy + it.hh + m)
            canvas.drawRoundRect(rect, 1.6f * unit, 1.6f * unit, editPaint)
        }
    }
}
