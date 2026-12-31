package com.K1rAQu.Machlator

/**
 * A magnifier over the game's picture, as on a Steam Deck: a small handheld shows a 1080p game's text and map icons too
 * small to read (user, 2026-12-31). The picture is enlarged around a point of it ([cx], [cy]); the game renders as
 * before and does not know: GameActivity scales the surface view (the compositor enlarges it, no extra GPU work), and
 * every place a touch or a mouse becomes a point of the picture goes through [toPictureX] / [toPictureY], so a tap still lands on what
 * is under the finger.
 *
 * All coordinates are fractions: of the picture (0..1 from its top left, as the game's mouse gets them) or of the
 * view's own unzoomed place on screen. No Android in here (tests/test_controls).
 */
class GameZoom {
    companion object {
        /** How much larger the picture is while the zoom is on. One fixed step, no choice (user, 2026-12-31). */
        const val SCALE = 2f
        /** A stick at its edge moves the enlarged part by its own width in this many seconds. */
        const val PAN_SECONDS = 1f
        /** A pointer this close to the edge of the enlarged part (a part of its size) moves the part along. */
        const val FOLLOW_MARGIN = 0.1f
    }

    var zoomed = false
        private set
    val scale: Float get() = if (zoomed) SCALE else 1f
    /**
     * Where the enlarged part is: the point of the picture at the middle of the view while the zoom is on. Kept while it
     * is off, so the next zoom shows the same part again (user, 2027-01-01). Starts at the middle of the picture.
     */
    private var zx = 0.5f
    private var zy = 0.5f
    /** The point of the picture at the middle of the view: [zx] / [zy] while zoomed, the middle when not. */
    val cx: Float get() = if (zoomed) zx else 0.5f
    val cy: Float get() = if (zoomed) zy else 0.5f
    /** The zoom or its place changed (GameActivity moves the view and the pointers). */
    var onChange: (() -> Unit)? = null

    /** On at [SCALE], at the part shown last time, or off. */
    fun set(on: Boolean) {
        if (on == zoomed) return
        zoomed = on
        onChange?.invoke()
    }

    /**
     * A stick held at ([x], [y]) (-1..1, +y down) for [seconds]: the enlarged part moves that way. Nothing while the zoom
     * is off.
     */
    fun pan(x: Float, y: Float, seconds: Float) {
        if (!zoomed || (x == 0f && y == 0f)) return
        val k = seconds / PAN_SECONDS / scale
        moveTo(zx + x * k, zy + y * k)
    }

    /**
     * The pointer is at this point of the picture: the enlarged part moves so that it stays inside, [FOLLOW_MARGIN] from
     * its edges. True when it moved.
     */
    fun follow(px: Float, py: Float): Boolean {
        if (!zoomed) return false
        val half = 0.5f / scale
        val keep = half * (1f - 2f * FOLLOW_MARGIN)
        var x = zx
        var y = zy
        if (px < x - keep) x = px + keep else if (px > x + keep) x = px - keep
        if (py < y - keep) y = py + keep else if (py > y + keep) y = py - keep
        return moveTo(x, y)
    }

    /** A point of the view's unzoomed place (fractions of it) as a point of the picture. */
    fun toPictureX(fx: Float): Float = cx + (fx - 0.5f) / scale
    fun toPictureY(fy: Float): Float = cy + (fy - 0.5f) / scale

    /** A point of the picture as a point of the view's unzoomed place (fractions; outside 0..1 when it is not in view). */
    fun toViewX(px: Float): Float = 0.5f + (px - cx) * scale
    fun toViewY(py: Float): Float = 0.5f + (py - cy) * scale

    /** The view's translation in pixels for a view of [size] scaled about its middle: [cx] / [cy] then sit there. */
    fun translationX(size: Int): Float = (0.5f - cx) * size * scale
    fun translationY(size: Int): Float = (0.5f - cy) * size * scale

    /** Moves the enlarged part; it stays inside the picture, no empty space at an edge. True when it moved. */
    private fun moveTo(x: Float, y: Float): Boolean {
        val half = 0.5f / SCALE
        val nx = x.coerceIn(half, 1f - half)
        val ny = y.coerceIn(half, 1f - half)
        if (nx == zx && ny == zy) return false
        zx = nx
        zy = ny
        onChange?.invoke()
        return true
    }
}
