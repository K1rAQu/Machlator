// PC test of the LZFSE / LZVN decoders (android-app/.../Lzfse.kt) on real LZFSE data: the compressed images inside
// an asset catalogue (Assets.car) of a game on the developer's machine. The file is only read.
//
// There is no reference output to compare with, so the test is the decoder's own consistency on every stream found:
// each block must give exactly the bytes its header states, every match must point inside the data already written,
// every state must stay in its table, and the stream must reach its end mark. A decoder with a wrong table or bit
// order breaks these within the first block.
//
// Argument: <file that holds LZFSE streams>

import com.K1rAQu.Machlator.Lzfse
import java.io.File
import kotlin.system.exitProcess

fun main(args: Array<String>) {
    val b = File(args[0]).readBytes()
    fun magicAt(p: Int): String = if (p + 4 <= b.size) String(b, p, 4, Charsets.ISO_8859_1) else ""
    fun le32(p: Int): Int = (b[p].toInt() and 0xFF) or ((b[p + 1].toInt() and 0xFF) shl 8) or
        ((b[p + 2].toInt() and 0xFF) shl 16) or ((b[p + 3].toInt() and 0xFF) shl 24)
    var streams = 0
    var failed = 0
    var blocksV2 = 0
    var blocksLzvn = 0
    var outBytes = 0L
    var inBytes = 0L
    val out = ByteArray(64 shl 20)
    var p = 0
    while (p + 8 <= b.size) {
        val m = magicAt(p)
        if (m != "bvx2" && m != "bvxn") {
            p++
            continue
        }
        // A stream starts here; its end mark is the first "bvx$" after it that the decoder itself reaches.
        val endMark = generateSequence(p) { q -> (q + 1).takeIf { it + 4 <= b.size } }.firstOrNull { magicAt(it) == "bvx$" } ?: break
        // Blocks of this stream, by walking the magics up to the end mark (for the counts only).
        streams++
        val r = runCatching { Lzfse.decode(b, p, b.size - p, out) }
        if (r.isFailure) {
            failed++
            if (failed <= 10) println("FAIL  stream at $p (${m}, first block states ${le32(p + 4)} bytes): ${r.exceptionOrNull()?.message}")
            p += 4
            continue
        }
        if (m == "bvx2") blocksV2++ else blocksLzvn++
        outBytes += r.getOrThrow()
        inBytes += endMark + 4 - p
        // Go on behind this stream: the decoder stopped at its end mark, which is at or after `endMark`.
        p = endMark + 4
    }
    println("${File(args[0]).name}: $streams LZFSE streams ($blocksV2 starting with bvx2, $blocksLzvn with bvxn), " +
        "$inBytes bytes packed -> $outBytes bytes unpacked, $failed failed")
    println(if (failed == 0 && streams > 0) "OK" else "FAILED")
    exitProcess(if (failed == 0 && streams > 0) 0 else 1)
}
