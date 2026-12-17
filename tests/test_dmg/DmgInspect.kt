// What the launcher's readers make of a disk image for which there is no unpacked reference: the partitions, the file
// system, the bundles, and checks that need no reference: Info.plist parses, the executable it names is a Mach-O file,
// compressed files unpack to their stated sizes, files do not share blocks, and (with "crc") the whole partition
// matches the checksum the image carries. The image is only read. Run by tests/test_dmg/run_dmg_test.py --inspect.
//
// Arguments: <image.dmg> [hash] [crc]   (in any order after the image)

import com.K1rAQu.Machlator.DmgImage
import com.K1rAQu.Machlator.ImageFs
import com.K1rAQu.Machlator.Plist
import java.io.File
import kotlin.system.exitProcess

fun main(args: Array<String>) {
    val image = File(args[0])
    var failures = 0
    fun check(what: String, ok: Boolean, detail: String = "") {
        if (!ok) {
            failures++
            if (failures <= 40) println("FAIL  $what${if (detail.isNotEmpty()) "  ($detail)" else ""}")
        }
    }
    val t0 = System.nanoTime()
    DmgImage(image).use { dmg ->
        val part = dmg.mainPartition()
        val kinds = part.chunks.groupBy { DmgImage.chunkTypeName(it.type) }
            .map { (k, v) -> "$k ${v.sumOf { it.sectors } * 512 / (1024 * 1024)} MiB in ${v.size}" }
        println("image: ${image.name}, ${image.length() / (1024 * 1024)} MiB; main partition '${part.name}', " +
            "${part.size / (1024 * 1024)} MiB, chunks: ${kinds.joinToString(", ")}; CRC-32 in the image: ${part.crc32 != null}")
        val read = { pos: Long, buf: ByteArray, off: Int, len: Int -> dmg.read(part, pos, buf, off, len) }
        val fs = ImageFs.open(read)
        val bundles = fs.bundles()
        println("file system: ${fs.kind}, opened in ${(System.nanoTime() - t0) / 1_000_000} ms; bundles: $bundles")
        check("a bundle is found", bundles.isNotEmpty())
        for (b in bundles) {
            val items = fs.itemsUnder(b)
            val files = items.filter { !it.isDir && !it.isSymlink }
            val packed = files.filter { it.packed }
            println("$b: ${files.size} files (${files.sumOf { it.size } / (1024 * 1024)} MiB), ${items.count { it.isDir }} folders, " +
                "${items.count { it.isSymlink }} symbolic links, ${packed.size} compressed (types ${packed.groupingBy { it.compressionType }.eachCount()})")
            for (f in files.sortedByDescending { it.size }.take(6)) println("   ${f.size / (1024 * 1024)} MiB  ${f.path}")

            // Files must not share blocks, and every plain file's pieces must cover no more than its size.
            val pieces = ArrayList<Triple<Long, Long, String>>()
            var holes = 0L
            for (f in files.filter { !it.packed }) {
                val ps = fs.pieces(f)
                val covered = ps.sumOf { it.second }
                check("pieces of ${f.path} fit its size", covered <= f.size, "$covered of ${f.size}")
                holes += f.size - covered
                for (p in ps) pieces += Triple(p.first, p.second, f.path)
            }
            pieces.sortBy { it.first }
            var overlaps = 0
            for (i in 1 until pieces.size) if (pieces[i - 1].first + pieces[i - 1].second > pieces[i].first) overlaps++
            check("no two files share blocks", overlaps == 0, "$overlaps overlaps")
            println("   ${pieces.size} pieces, ${holes / (1024 * 1024)} MiB not stored (sparse)")

            fun bytesOf(path: String, limit: Int): ByteArray? {
                val it = files.firstOrNull { it.path == path } ?: return null
                if (it.packed) return fs.unpack(it).let { u -> if (u.size > limit) u.copyOf(limit) else u }
                val n = minOf(it.size, limit.toLong()).toInt()
                val out = ByteArray(n)
                for ((vol, len, off) in fs.pieces(it)) {
                    if (off >= n) continue
                    val k = minOf(len, n - off).toInt()
                    read(vol, out, off.toInt(), k)
                }
                return out
            }
            val plistBytes = bytesOf("Contents/Info.plist", 1 shl 20)
            check("Contents/Info.plist is in the bundle", plistBytes != null)
            val plist = plistBytes?.let { runCatching { Plist.parseDict(it) } }
            check("Info.plist parses", plist?.isSuccess == true, plist?.exceptionOrNull()?.message ?: "")
            val exe = plist?.getOrNull()?.get("CFBundleExecutable") as? String
            println("   Info.plist: executable '$exe', id ${plist?.getOrNull()?.get("CFBundleIdentifier")}, version ${plist?.getOrNull()?.get("CFBundleShortVersionString")}")
            if (exe != null) {
                val head = bytesOf("Contents/MacOS/$exe", 4096)
                val magic = head?.takeIf { it.size >= 4 }?.let { h -> (0 until 4).joinToString("") { String.format("%02x", h[it]) } }
                // A thin 64-bit Mach-O file starts cffaedfe; a universal one cafebabe.
                check("the executable is a Mach-O file", magic == "cffaedfe" || magic == "cafebabe", "first bytes $magic")
                println("   executable: first bytes $magic")
            }
            // The bundle's code signature lists a SHA-256 of every resource file (Contents/_CodeSignature/CodeResources,
            // "files2"): hashes made by the game's publisher, so a check of the file contents that does not depend on
            // this reader. With "hash": every listed file is read through the reader and compared.
            val sealBytes = bytesOf("Contents/_CodeSignature/CodeResources", 64 shl 20)
            val files2 = sealBytes?.let { runCatching { Plist.parseDict(it) }.getOrNull() }?.get("files2") as? Map<*, *>
            println("   code signature seal: ${if (files2 == null) "none" else "${files2.size} files listed"}")
            if (files2 != null && args.contains("hash")) {
                val th = System.nanoTime()
                var hashed = 0
                var hashedBytes = 0L
                var missing = 0
                val buf = ByteArray(8 shl 20)
                for ((rel, v) in files2) {
                    val want = ((v as? Map<*, *>)?.get("hash2") as? ByteArray) ?: continue
                    val item = files.firstOrNull { it.path == "Contents/$rel" }
                    if (item == null) {
                        // Optional and nested-bundle entries need not be plain files here.
                        if ((v as? Map<*, *>)?.get("optional") != true) missing++
                        continue
                    }
                    val md = java.security.MessageDigest.getInstance("SHA-256")
                    if (item.packed) {
                        md.update(fs.unpack(item))
                    } else {
                        // Pieces in file order; what lies between them is zeros.
                        var pos = 0L
                        for ((vol, len, off) in fs.pieces(item).sortedBy { it.third }) {
                            while (pos < off) { val n = minOf(buf.size.toLong(), off - pos).toInt(); java.util.Arrays.fill(buf, 0, n, 0); md.update(buf, 0, n); pos += n }
                            var done = 0L
                            while (done < len) {
                                val n = minOf(buf.size.toLong(), len - done).toInt()
                                read(vol + done, buf, 0, n)
                                md.update(buf, 0, n)
                                done += n
                            }
                            pos = off + len
                        }
                        while (pos < item.size) { val n = minOf(buf.size.toLong(), item.size - pos).toInt(); java.util.Arrays.fill(buf, 0, n, 0); md.update(buf, 0, n); pos += n }
                    }
                    check("SHA-256 of $rel", md.digest().contentEquals(want))
                    hashed++
                    hashedBytes += item.size
                    if (item.size > 1L shl 30) println("   hashed ${item.path} (${item.size / (1024 * 1024)} MiB), ${(System.nanoTime() - th) / 1_000_000_000} s so far")
                }
                check("every listed file is in the image", missing == 0, "$missing missing")
                println("   SHA-256 of $hashed files (${hashedBytes / (1024 * 1024)} MiB) compared with the publisher's seal in " +
                    "${(System.nanoTime() - th) / 1_000_000_000} s; files of the bundle not in the seal: ${files.size - hashed}")
            }
            var unpacked = 0L
            for (f in packed) {
                val r = runCatching { fs.unpack(f) }
                check("unpack ${f.path}", r.isSuccess && r.getOrThrow().size.toLong() == f.size, r.exceptionOrNull()?.message ?: "wrong size")
                unpacked += r.getOrNull()?.size ?: 0
            }
            if (packed.isNotEmpty()) println("   ${packed.size} compressed files unpacked: ${unpacked / 1024} KiB")
        }
        // What an installation needs free (the launcher's own figures).
        for (f in com.K1rAQu.Machlator.DmgInstaller(File(image.parentFile, "unused")).bundlesIn(image)) {
            println("to install ${f.name}: ${f.bytes / (1024 * 1024)} MiB free with the image kept; " +
                "${if (f.consumeRoom < 0) "?" else (f.consumeRoom / (1024 * 1024)).toString()} MiB free with the image used up " +
                "(image ${f.imageBytes / (1024 * 1024)} MiB); links ${f.links}, left out ${f.skipped.size}, publisher's hashes ${f.sealed}, " +
                "processors: ${f.foreignCpu?.let { "$it only" } ?: "arm64 or not known"}")
        }
        if (args.contains("crc")) {
            val tc = System.nanoTime()
            var last = 0L
            val ok = dmg.verifyChecksum(part, { d, t ->
                if (d - last >= 4L * 1024 * 1024 * 1024) {
                    last = d
                    println("   checksum pass: ${d * 100 / t} %")
                }
            })
            println("partition CRC-32: ${if (ok == null) "none in the image" else if (ok) "matches" else "DOES NOT MATCH"} " +
                "(${(System.nanoTime() - tc) / 1_000_000_000} s)")
            check("the partition checksum matches", ok == true)
        }
    }
    println(if (failures == 0) "OK" else "FAILED: $failures")
    exitProcess(if (failures == 0) 0 else 1)
}
