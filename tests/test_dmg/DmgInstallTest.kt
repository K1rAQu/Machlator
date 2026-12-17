// PC test of the launcher's disk image installer (android-app/.../DmgInstaller.kt) in its consuming mode, on a COPY
// of a real image (the copy is used up: that is the point). Run by tests/test_dmg/run_dmg_test.py --install.
//
// The installation is stopped three ways and continued by a new installer object each time, as after a restart of
// the app: a pause between steps, a stop right after a step's data was written (before the state file), and a stop
// right after the state file (before the image is cut). Then the unpacked game is compared, every byte, with the
// reference.
//
// Arguments: <copy of the image> <folder to unpack into> <journal folder> <folder that holds the reference .app, or "-">

import com.K1rAQu.Machlator.DmgInstaller
import java.io.File
import java.io.RandomAccessFile
import kotlin.system.exitProcess

private class Stop : RuntimeException("simulated stop")

fun main(args: Array<String>) {
    val image = File(args[0])
    val destParent = File(args[1])
    val journalDir = File(args[2])
    val reference = File(args[3])
    val original = image.length()
    var failures = 0
    fun check(what: String, ok: Boolean, detail: String = "") {
        if (!ok) {
            failures++
            if (failures <= 40) println("FAIL  $what${if (detail.isNotEmpty()) "  ($detail)" else ""}")
        }
    }
    val t0 = System.nanoTime()
    var peakExtra = 0L
    var steps = 0

    val first = DmgInstaller(journalDir)
    // This test is what proves a consuming installation of an APFS image: it may run before the app is allowed to.
    first.allowUnverifiedApfsConsuming = true
    val found = first.bundlesIn(image)
    println("image holds: ${found.joinToString { "${it.name} (${it.files} files, ${it.bytes / (1024 * 1024)} MiB)" }}")
    check("the game is not taken for an Intel one", found.single().foreignCpu == null, "${found.single().foreignCpu}")
    val plan = first.plan(image, found.single().volumePath, destParent, keepImage = false)
    println("plan: ${plan.files.size} files (${plan.files.count { it.packed }} packed), ${plan.pieces.size} pieces, " +
        "${plan.folders.size} folders, ${plan.links.size} links to be made as copies, ${plan.skippedLinks} links left out, " +
        "${plan.totalBytes / (1024 * 1024)} MiB; publisher's hash list in the bundle: ${plan.sealed}")

    // The check that runs before an image is used up must notice a file that differs from its publisher's hash: one
    // expected hash is changed here, and exactly that file must be reported. (Only a signed bundle has such a list.)
    if (plan.sealed) {
        val probe = DmgInstaller(File(journalDir.parentFile, "journal_probe"))
        var tampered = ""
        probe.sealHook = { want ->
            tampered = want.keys.sorted().first { key -> plan.files.any { it.path == key && !it.packed } }
            want[tampered] = want[tampered]!!.clone().also { it[0] = (it[0] + 1).toByte() }
        }
        val v = probe.verifyImage(plan, { _, _ -> }) { false }
        check("a file that differs from its publisher's hash is noticed", v != null && v.mismatched == listOf(tampered),
            "changed $tampered, reported ${v?.mismatched}")
        println("check with one wrong hash: reported ${v?.mismatched} (${(System.nanoTime() - t0) / 1_000_000_000} s)")
    }

    var unpacking = false
    @Suppress("UNUSED_PARAMETER")
    fun track(done: Long) {
        if (!unpacking) return  // the check of the image before anything is cut reports progress too
        steps++
        // Extra room in use: what is left of the image plus what has been written of the game, over the image's
        // original size. (Until 2026-12-06 this counted the image bytes unpacked instead of the bytes written, which
        // is the same only for an image that is not compressed: Stray's showed 87 MiB and hid that a compressed image
        // needs the difference between the game and the image free.)
        val written = DmgInstaller.writtenAt(plan.chunks, plan.pieces, plan.packedBytes, first.readState().watermark)
        peakExtra = maxOf(peakExtra, image.length() + written - original)
    }
    println("room: the game is ${plan.totalBytes / (1024 * 1024)} MiB, the image ${original / (1024 * 1024)} MiB; an installation that " +
        "uses the image up is predicted to need ${plan.consumingRoom / (1024 * 1024)} MiB free")

    // 1) A pause after three steps.
    var n = 0
    val o1 = first.run(plan, { done, _ -> unpacking = first.phase == DmgInstaller.PHASE_UNPACK; track(done) }) {
        first.phase == DmgInstaller.PHASE_UNPACK && ++n > 3
    }
    check("the image was checked before anything was cut", first.readState().verified)
    val v1 = first.lastVerified
    check("the check ran in this run", v1 != null)
    if (v1 != null) {
        check("the partition matches the image's checksum", if (plan.partitionCrc != null) v1.crc == true else v1.crc == null, "${v1.crc}")
        check("every listed file matches its publisher's hash", v1.mismatched.isEmpty(), v1.mismatched.take(5).toString())
        check("a signed bundle has files to compare", !plan.sealed || v1.sealFiles > 0, "${v1.sealFiles}")
        println("checked before the first cut: checksum ${v1.crc}; ${v1.sealFiles} files (${v1.sealBytes / (1024 * 1024)} MiB) against the " +
            "publisher's hashes, ${v1.mismatched.size} differ; not in the publisher's list: ${v1.unsealedFiles} files " +
            "(${v1.unsealedBytes / (1024 * 1024)} MiB)")
    }
    check("pause after three steps", o1 == DmgInstaller.Outcome.PAUSED, "$o1")
    println("paused: image ${image.length() / (1024 * 1024)} MiB of ${original / (1024 * 1024)}, watermark ${first.readState().watermark}")
    check("the image was cut", image.length() < original)

    // 2) Stopped after a step's data is written, before the state file: the step is repeated.
    val second = DmgInstaller(journalDir)
    val p2 = second.pending()
    check("the journal is found after a restart", p2 != null)
    var k = 0
    second.afterCopy = { if (++k == 4) throw Stop() }
    val before2 = second.readState().watermark
    val r2 = runCatching { second.run(p2!!, { done, _ -> track(done) }) { false } }
    check("stop before the state file", r2.exceptionOrNull() is Stop, "${r2.exceptionOrNull()}")
    println("stopped before the state: watermark $before2 -> ${second.readState().watermark}, image ${image.length() / (1024 * 1024)} MiB")

    // 3) Stopped after the state file, before the cut: the image is longer than it needs to be, nothing is lost.
    val third = DmgInstaller(journalDir)
    val p3 = third.pending()
    var m = 0
    third.afterState = { if (++m == 4) throw Stop() }
    val r3 = runCatching { third.run(p3!!, { done, _ -> track(done) }) { false } }
    check("stop before the cut", r3.exceptionOrNull() is Stop, "${r3.exceptionOrNull()}")
    println("stopped before the cut: watermark ${third.readState().watermark}, image ${image.length() / (1024 * 1024)} MiB")

    // 4) To the end.
    val last = DmgInstaller(journalDir)
    val p4 = last.pending()
    val o4 = last.run(p4!!, { done, _ -> track(done) }) { false }
    check("finished", o4 == DmgInstaller.Outcome.DONE, "$o4")
    check("every link was made", last.linksNotMade.isEmpty(), last.linksNotMade.toString())
    check("the image is gone", !image.exists())
    check("the journal is gone", last.pending() == null && journalDir.listFiles().orEmpty().isEmpty(),
        journalDir.listFiles().orEmpty().joinToString { it.name })
    println("installed in ${(System.nanoTime() - t0) / 1_000_000_000} s, $steps progress calls, extra room at its peak: " +
        "${peakExtra / (1024 * 1024)} MiB measured, ${plan.consumingRoom / (1024 * 1024)} MiB predicted (a step is ${DmgInstaller.STEP / (1024 * 1024)} MiB)")
    check("the room taken stays within the prediction", peakExtra <= plan.consumingRoom, "$peakExtra > ${plan.consumingRoom}")
    check("the prediction is not wildly high", plan.consumingRoom <= maxOf(peakExtra, 0L) + 512L * 1024 * 1024,
        "predicted ${plan.consumingRoom}, measured $peakExtra")

    val app = File(destParent, plan.dest.name)
    if (args[3] == "-") {
        // No unpacked reference: the installed files against the SHA-256 list of the bundle's own code signature
        // (Contents/_CodeSignature/CodeResources, "files2"), which the game's publisher made.
        val seal = File(app, "Contents/_CodeSignature/CodeResources")
        val files2 = seal.takeIf { it.isFile }?.let { com.K1rAQu.Machlator.Plist.parseDict(it.readBytes())["files2"] as? Map<*, *> }
        check("the bundle has a code signature seal to compare with", files2 != null)
        var hashed = 0
        var hashedBytes = 0L
        val buf = ByteArray(8 shl 20)
        for ((rel, v) in files2 ?: emptyMap<Any?, Any?>()) {
            val want = ((v as? Map<*, *>)?.get("hash2") as? ByteArray) ?: continue
            val f = File(app, "Contents/$rel")
            if (!f.isFile) {
                check("installed: $rel", (v as? Map<*, *>)?.get("optional") == true)
                continue
            }
            val md = java.security.MessageDigest.getInstance("SHA-256")
            f.inputStream().use { s ->
                while (true) {
                    val n = s.read(buf)
                    if (n <= 0) break
                    md.update(buf, 0, n)
                }
            }
            check("SHA-256 of installed $rel", md.digest().contentEquals(want))
            hashed++
            hashedBytes += f.length()
        }
        for (f in plan.files) check("size of installed ${f.path}", File(app, f.path).length() == f.size)
        println("SHA-256 of $hashed installed files (${hashedBytes / (1024 * 1024)} MiB) compared with the publisher's seal; " +
            "${plan.files.size} files installed; ${(System.nanoTime() - t0) / 1_000_000_000} s in all")
    } else {    // Every byte against the reference.
    val refApp = File(reference, plan.dest.name)
    val refFiles = refApp.walkTopDown().filter { it.isFile }.associateBy { it.relativeTo(refApp).invariantSeparatorsPath }
    val gotFiles = app.walkTopDown().filter { it.isFile }.associateBy { it.relativeTo(app).invariantSeparatorsPath }
    check("same set of files", refFiles.keys == gotFiles.keys,
        "missing ${(refFiles.keys - gotFiles.keys).take(5)}, extra ${(gotFiles.keys - refFiles.keys).take(5)}")
    val a = ByteArray(8 shl 20)
    val b = ByteArray(8 shl 20)
    var compared = 0L
    for ((rel, ref) in refFiles) {
        val got = gotFiles[rel] ?: continue
        check("size of $rel", got.length() == ref.length(), "${got.length()} vs ${ref.length()}")
        if (got.length() != ref.length()) continue
        RandomAccessFile(ref, "r").use { r ->
            RandomAccessFile(got, "r").use { g ->
                var pos = 0L
                var same = true
                while (pos < ref.length() && same) {
                    val len = minOf(a.size.toLong(), ref.length() - pos).toInt()
                    r.readFully(a, 0, len)
                    g.readFully(b, 0, len)
                    if (!java.util.Arrays.equals(a, 0, len, b, 0, len)) same = false
                    pos += len
                }
                check("bytes of $rel", same, "differs near $pos")
                compared += pos
            }
        }
    }
    println("compared ${compared / (1024 * 1024)} MiB, every byte, in ${(System.nanoTime() - t0) / 1_000_000_000} s in all")
    }
    println(if (failures == 0) "OK" else "FAILED: $failures")
    exitProcess(if (failures == 0) 0 else 1)
}
