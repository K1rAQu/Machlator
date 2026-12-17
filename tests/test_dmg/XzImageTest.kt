// PC test of LZMA-packed disk images (android-app/.../DmgImage.kt): the images tests/test_dmg/udif_images.py wrote,
// good ones against the bytes they were made from, damaged ones refused with a DmgFormatException and no wrong bytes.
//
// Argument: <folder with the images>

import com.K1rAQu.Machlator.DmgFormatException
import com.K1rAQu.Machlator.DmgImage
import com.K1rAQu.Machlator.FileSource
import com.K1rAQu.Machlator.ManySources
import java.io.File
import kotlin.system.exitProcess

fun main(args: Array<String>) {
    val dir = File(args[0])
    var failures = 0
    fun check(what: String, ok: Boolean, detail: String = "") {
        if (!ok) failures++
        println("${if (ok) "ok  " else "FAIL"}  $what${if (detail.isNotEmpty()) "  ($detail)" else ""}")
    }
    for (name in listOf("mixed", "no_crc")) {
        val want = File(dir, "$name.raw").readBytes()
        DmgImage(File(dir, "$name.dmg")).use { dmg ->
            val part = dmg.mainPartition()
            val whole = ByteArray(want.size)
            dmg.read(part, 0, whole, 0, whole.size)
            check("$name: ${part.chunks.size} chunks, ${want.size} bytes, all equal", whole.contentEquals(want))
            check("$name: checksum", dmg.verifyChecksum(part) == if (name == "mixed") true else null)
            // Reads that start and end anywhere, back and forth between chunks.
            val rnd = java.util.Random(7)
            var wrong = 0
            repeat(300) {
                val at = rnd.nextInt(want.size)
                val n = minOf(want.size - at, 1 + rnd.nextInt(if (it % 50 == 0) 5_000_000 else 70_000))
                val b = ByteArray(n)
                dmg.read(part, at.toLong(), b, 0, n)
                if (!b.contentEquals(want.copyOfRange(at, at + n))) wrong++
            }
            check("$name: 300 reads at random places", wrong == 0, "$wrong differ")
        }
    }
    DmgImage(File(dir, "crc_wrong.dmg")).use { check("a wrong checksum is told", it.verifyChecksum(it.mainPartition()) == false) }
    for (f in dir.listFiles().orEmpty().filter { it.name.startsWith("bad_") }.sorted()) {
        val r = runCatching { DmgImage(f).use { it.read(it.mainPartition(), 0, ByteArray(1 shl 20), 0, 1 shl 20) } }
        val e = r.exceptionOrNull()
        check("${f.name} is refused", e is DmgFormatException, e?.toString() ?: "it was read")
    }
    tablesInOtherWays(File(dir, "mixed.dmg"), File(dir, "mixed.raw").readBytes(), ::check)
    println(if (failures == 0) "LZMA images: all passed" else "LZMA images: $failures FAILED")
    if (failures != 0) exitProcess(1)
}

/**
 * The trailer and the partition list are read in the other ways when the first gives them wrong (2026-12-15: a 27.8 GB
 * image on an NTFS drive ended on "chunk table cut short" while only the chunks had the other ways). A way here is the
 * image file with one byte of the list's base64 spoilt, always or only on the first read.
 */
private fun tablesInOtherWays(image: File, want: ByteArray, check: (String, Boolean, String) -> Unit) {
    val koly = ByteArray(512)
    java.io.RandomAccessFile(image, "r").use { it.seek(image.length() - 512); it.readFully(koly) }
    val xmlAt = java.nio.ByteBuffer.wrap(koly, 216, 8).long
    val xmlLen = java.nio.ByteBuffer.wrap(koly, 224, 8).long.toInt()
    val xml = ByteArray(xmlLen)
    java.io.RandomAccessFile(image, "r").use { it.seek(xmlAt); it.readFully(xml) }
    val spoilt = xmlAt + String(xml, Charsets.ISO_8859_1).indexOf("<data>") + 6 + 8  // a base64 character of the first table

    class Spoiling(way: String, private val times: Int) : FileSource(image, way) {
        var reads = 0
        override fun read(at: Long, buf: ByteArray, off: Int, len: Int) {
            super.read(at, buf, off, len)
            if (spoilt in at until at + len && reads++ < times) buf[off + (spoilt - at).toInt()] = '*'.code.toByte()
        }
    }

    // The first way spoils the list on every read, the second reads well: the image opens, the log says by which way.
    run {
        val notes = ArrayList<String>()
        val r = runCatching {
            DmgImage(image, ManySources(listOf(Spoiling("bad", Int.MAX_VALUE), FileSource(image, "good"))) { notes += it }).use { d ->
                val part = d.mainPartition()
                ByteArray(want.size).also { d.read(part, 0, it, 0, it.size) }
            }
        }
        check("tables: a spoilt list is read in the other way", r.getOrNull()?.contentEquals(want) == true, r.exceptionOrNull()?.toString() ?: "")
        check("tables: the log names the way that read them", notes.any { "tables read by good" in it }, notes.joinToString(" | "))
        check("tables: the log has the spoilt list's crc and a second read", notes.any { "bad:" in it && "crc of the list" in it && "same bytes" in it },
            notes.joinToString(" | "))
    }
    // Every way spoils it: the first way's error, and both ways in the log.
    run {
        val notes = ArrayList<String>()
        val e = runCatching {
            DmgImage(image, ManySources(listOf(Spoiling("one", Int.MAX_VALUE), Spoiling("two", Int.MAX_VALUE))) { notes += it }).close()
        }.exceptionOrNull()
        check("tables: spoilt in every way, refused", e is DmgFormatException, e?.toString() ?: "it was read")
        check("tables: spoilt in every way, both in the log", notes.count { "crc of the list" in it } == 2, notes.joinToString(" | "))
    }
    // Spoilt on the first read only: a second read in the same way parses, and the log says so.
    run {
        val notes = ArrayList<String>()
        val r = runCatching {
            DmgImage(image, ManySources(listOf(Spoiling("once", 1), FileSource(image, "good"))) { notes += it }).use { it.partitions.size }
        }
        check("tables: spoilt once, the image opens", r.isSuccess, r.exceptionOrNull()?.toString() ?: "")
        check("tables: spoilt once, the log says the second read parses", notes.any { "the second read parses" in it }, notes.joinToString(" | "))
    }
    // One way only (an image in the phone's own storage): no lines in the log, the error as before.
    run {
        val notes = ArrayList<String>()
        val e = runCatching { DmgImage(image, ManySources(listOf(Spoiling("only", Int.MAX_VALUE))) { notes += it }).close() }.exceptionOrNull()
        check("tables: one way, refused with no log lines", e is DmgFormatException && notes.isEmpty(), "${e} ${notes}")
    }
}