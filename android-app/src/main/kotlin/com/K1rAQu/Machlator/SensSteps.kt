package com.K1rAQu.Machlator

import kotlin.math.abs

/**
 * The speeds the sliders of the camera, the pointer, the mouse, the right stick and the gyroscope stop at, in percent: 20 to
 * 300 by tens, as up to 0.6.91, then wider steps up to 1000 (pull request 303: 300 % was still slow in some 3D games). With
 * even steps the whole range up to 300 % had a quarter of the bar, and 100 % could hardly be hit with a finger.
 * No Android classes: a PC test compiles this file (tests/test_library).
 */
object SensSteps {
    private val ALL: List<Int> = (20..300 step 10).toList() + listOf(350, 400, 450, 500, 600, 700, 800, 900, 1000)

    /** The slider's last position; the first one is 0. */
    val LAST: Int = ALL.size - 1

    /** The position nearest to [percent], the lower one between two. */
    fun toSlider(percent: Int): Int = ALL.indices.minByOrNull { abs(ALL[it] - percent) } ?: 0

    fun fromSlider(pos: Int): Int = ALL[pos.coerceIn(0, LAST)]

    fun text(pos: Int): String = "${fromSlider(pos)} %"

    /** A stored value as the game gets it: what an older or edited settings file says stays as it is inside the range. */
    fun stored(percent: Int): Int = percent.coerceIn(ALL.first(), ALL.last())
}
