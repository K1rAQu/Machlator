// PC test of the launcher's disk image reader (android-app/.../DmgImage.kt) over a real .dmg on the developer's
// machine, compared with the same game already unpacked there. Run by tests/test_dmg/run_dmg_test.py; both are only read.
//
// Arguments: <image.dmg> <folder that holds the unpacked .app> [full]
//   full = every byte of every file is compared (minutes for a large game); otherwise windows of each file.

import com.K1rAQu.Machlator.DmgImage
import com.K1rAQu.Machlator.HfsVolume
import java.io.File
import java.io.RandomAccessFile
import kotlin.system.exitProcess

private var failures = 0
private var checks = 0

private fun check(what: String, ok: Boolean, detail: String = "") {
    checks++
    if (!ok) {
        failures++
        if (failures <= 40) println("FAIL  $what${if (detail.isNotEmpty()) "  ($detail)" else ""}")
    }
}

fun main(args: Array<String>) {
    val image = File(args[0])
    val reference = File(args[1])
    val full = args.getOrNull(2) == "full"
    val t0 = System.nanoTime()
    DmgImage(image).use { dmg ->
        println("image: ${image.name}, ${image.length() / (1024 * 1024)} MiB, ${dmg.partitions.size} partitions")
        val part = dmg.mainPartition()
        val kinds = part.chunks.groupBy { DmgImage.chunkTypeName(it.type) }
            .map { (k, v) -> "$k ${v.sumOf { it.sectors } * 512 / (1024 * 1024)} MiB in ${v.size}" }
        println("main partition: '${part.name}', ${part.size / (1024 * 1024)} MiB, chunks: ${kinds.joinToString(", ")}")
        if (full) {
            val tc = System.nanoTime()
            val ok = dmg.verifyChecksum(part)
            println("partition CRC-32: image states ${part.crc32?.let { java.lang.Long.toHexString(it) }}, " +
                "whole partition unpacked: ${if (ok == null) "no checksum in the image" else if (ok) "matches" else "DOES NOT MATCH"} " +
                "(${(System.nanoTime() - tc) / 1_000_000_000} s)")
            check("the partition checksum matches", ok == true)
        }
        val vol = HfsVolume { pos, buf, off, len -> dmg.read(part, pos, buf, off, len) }
        println("HFS+ volume: block ${vol.blockSize}, ${vol.totalBlocks} blocks, header says ${vol.fileCount} files / " +
            "${vol.folderCount} folders, catalog read: ${vol.entries.count { !it.isDir }} files / ${vol.entries.count { it.isDir }} folders " +
            "in ${(System.nanoTime() - t0) / 1_000_000} ms")
        check("file count matches the volume header", vol.entries.count { !it.isDir }.toLong() == vol.fileCount,
            "${vol.entries.count { !it.isDir }} vs ${vol.fileCount}")
        // The header's folder count leaves the root folder out.
        check("folder count matches the volume header", vol.entries.count { it.isDir }.toLong() == vol.folderCount + 1,
            "${vol.entries.count { it.isDir }} vs ${vol.folderCount} + root")

        val apps = vol.appBundles()
        println("bundles: ${apps.joinToString { vol.path(it) }}")
        check("one .app bundle found", apps.size == 1, "${apps.size}")
        val app = apps.firstOrNull() ?: exitProcess(1)
        val refApp = File(reference, app.name)
        check("the reference has ${app.name}", refApp.isDirectory, refApp.path)

        val inImage = vol.descendants(app)
        val appPath = vol.path(app)
        val files = inImage.filter { !it.isDir }
        val links = files.count { it.isSymlink }
        val packed = files.count { it.isCompressed }
        println("in the bundle: ${files.size} files (${files.sumOf { it.size } / (1024 * 1024)} MiB), " +
            "${inImage.count { it.isDir }} folders, $links symbolic links, $packed stored with HFS+ compression")
        for (e in files.filter { it.isCompressed }) {
            println("   compressed: type ${e.compressionType}, ${e.contentSize} bytes unpacked, attribute ${e.decmpfs?.size} bytes, " +
                "resource fork ${e.resource?.logicalSize} bytes: ${vol.path(e).removePrefix("$appPath/")}")
        }
        val refFiles = refApp.walkTopDown().filter { it.isFile }.associateBy { it.relativeTo(refApp).invariantSeparatorsPath }
        val imageNames = HashSet<String>()
        val buf = ByteArray(1 shl 20)
        val refBuf = ByteArray(1 shl 20)
        var compared = 0L
        for (e in files) {
            val rel = vol.path(e).removePrefix("$appPath/")
            imageNames += rel
            if (e.isSymlink) continue
            if (e.isCompressed) {
                // Stored with HFS+ compression: unpacked whole and compared whole.
                val ref = refFiles[rel]
                check("reference has $rel", ref != null)
                if (ref == null) continue
                val got = runCatching { vol.unpack(e) }
                check("unpack $rel", got.isSuccess, got.exceptionOrNull()?.message ?: "")
                val bytes = got.getOrNull() ?: continue
                check("unpacked size of $rel", bytes.size.toLong() == ref.length(), "image ${bytes.size}, reference ${ref.length()}")
                check("unpacked bytes of $rel", bytes.contentEquals(ref.readBytes()))
                compared += bytes.size
                continue
            }
            val ref = refFiles[rel]
            check("reference has $rel", ref != null)
            if (ref == null) continue
            check("size of $rel", ref.length() == e.size, "image ${e.size}, reference ${ref.length()}")
            if (ref.length() != e.size) continue
            // Windows to compare: all of a small file; of a large one the two ends and 30 spots in between (or all with "full").
            val windows = ArrayList<Long>()
            if (full || e.size <= 8L * buf.size) {
                var p = 0L
                while (p < e.size) { windows += p; p += buf.size }
            } else {
                windows += 0L
                windows += e.size - buf.size
                val rnd = java.util.Random(e.id)
                repeat(30) { windows += (rnd.nextDouble() * (e.size - buf.size)).toLong() }
            }
            RandomAccessFile(ref, "r").use { r ->
                for (w in windows) {
                    val n = minOf(buf.size.toLong(), e.size - w).toInt()
                    vol.readFile(e, w, buf, 0, n)
                    r.seek(w)
                    r.readFully(refBuf, 0, n)
                    var same = true
                    for (i in 0 until n) if (buf[i] != refBuf[i]) { same = false; break }
                    check("bytes of $rel at $w", same)
                    compared += n
                    if (!same) break
                }
            }
        }
        for (name in refFiles.keys) check("image has $name", name in imageNames)
        println("compared ${compared / (1024 * 1024)} MiB of file data (${if (full) "every byte" else "windows"}) in " +
            "${(System.nanoTime() - t0) / 1_000_000_000} s")
    }
    println(if (failures == 0) "OK: $checks checks" else "FAILED: $failures of $checks checks")
    exitProcess(if (failures == 0) 0 else 1)
}
