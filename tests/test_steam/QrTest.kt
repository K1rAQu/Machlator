// PC test of the QR encoder (android-app/.../QrCode.kt): writes each code as a picture (PGM) for run_steam_test.py,
// which reads it back with OpenCV's decoder and compares the text.
//
// Arguments: <folder for the pictures> <text>...

import com.K1rAQu.Machlator.QrCode
import java.io.File
import kotlin.system.exitProcess

fun main(args: Array<String>) {
    val scale = 8
    val quiet = 4
    for ((n, text) in args.drop(1).withIndex()) {
        val code = QrCode.encode(text)
        if (code == null) { println("FAIL  no code for a text of ${text.length} characters"); exitProcess(1) }
        val side = (code.size + 2 * quiet) * scale
        val out = StringBuilder("P2\n$side $side\n255\n")
        for (y in 0 until side) {
            for (x in 0 until side) {
                val mx = x / scale - quiet
                val my = y / scale - quiet
                val on = mx in code.indices && my in code.indices && code[my][mx]
                out.append(if (on) "0 " else "255 ")
            }
            out.append('\n')
        }
        File(args[0], "qr$n.pgm").writeText(out.toString())
        println("qr$n.pgm: ${code.size} modules for ${text.length} characters")
    }
    if (QrCode.encode("x".repeat(107)) != null) { println("FAIL  a text too long for version 5 got a code"); exitProcess(1) }
}
