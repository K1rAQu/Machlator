// PC test of how the store downloader (android-app/.../StoreDownload.kt) lays files on a disk, with a made-up store and
// no network: files grow with their data and are never given their full length ahead of it (a USB drive would fill it
// with zeros), a pause is honoured before the first chunk, a paused download goes on where it was, and data that is
// gone is downloaded again. Run by tests/test_library/run_store_files_test.py <empty folder>.

import com.K1rAQu.Machlator.StoreDownload
import java.io.File
import java.io.RandomAccessFile
import java.security.MessageDigest
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong

private const val CHUNK = 64 * 1024
private var failures = 0
private fun check(what: String, ok: Boolean, detail: Any? = null) {
    println((if (ok) "ok    " else "FAIL  ") + what + (detail?.let { "  ($it)" } ?: ""))
    if (!ok) failures++
}

private fun data(file: Int, chunk: Int, size: Int) = ByteArray(size).also { java.util.Random(file * 100_003L + chunk).nextBytes(it) }
private fun sha(vararg parts: ByteArray) = MessageDigest.getInstance("SHA-1").let { m -> parts.forEach { m.update(it) }; m.digest() }

private class Shop : StoreDownload.Source {
    override val hashAlgorithm = "SHA-1"
    override val servers = 4
    val fetched = AtomicInteger()
    /** The first asking of this (file, chunk) fails: it comes later than the ones behind it. */
    var late: Pair<Int, Int>? = null
    var onFetch: () -> Unit = {}
    override fun serverName(server: Int) = "server $server"
    override fun fetch(item: StoreDownload.Item, chunk: StoreDownload.Chunk, server: Int, dest: ByteArray): Int {
        @Suppress("UNCHECKED_CAST") val at = chunk.ref as Pair<Int, Int>
        onFetch()
        if (at == late) { late = null; throw java.net.SocketTimeoutException("late on purpose") }
        data(at.first, at.second, chunk.size).copyInto(dest)
        fetched.incrementAndGet()
        return chunk.size
    }
}

private fun plan(work: File): StoreDownload.Plan {
    val sizes = listOf(40 * CHUNK + 1234, 0, 5, 60 * CHUNK, CHUNK)
    val files = sizes.mapIndexed { fi, size ->
        val parts = (0 until (size + CHUNK - 1) / CHUNK).map { data(fi, it, minOf(CHUNK, size - it * CHUNK)) }
        StoreDownload.Item("d$fi/f$fi.bin", size.toLong(), if (size == 0) ByteArray(0) else sha(*parts.toTypedArray()), "g",
            parts.mapIndexed { ci, b -> StoreDownload.Chunk(sha(b), ci.toLong() * CHUNK, b.size, fi to ci) }, false)
    }
    return StoreDownload.layOut("Test", File(work, "game"), File(work, "journal"), files, listOf("empty"), emptyList(), emptyList(), "v1")
}

private fun complete(p: StoreDownload.Plan) = p.files.all { f ->
    File(p.dest, f.path).let { it.isFile && it.length() == f.size && (f.size == 0L || sha(it.readBytes()).contentEquals(f.hash)) }
}

fun main(args: Array<String>) {
    val root = File(args[0])
    val quiet = { _: Long, _: Long, _: Int -> }

    // A pause asked before the first chunk: nothing is fetched, no file takes room.
    run {
        val p = plan(File(root, "a")); val shop = Shop()
        val out = StoreDownload(shop).run(p, 8, quiet, { true })
        check("a pause at 0% is honoured", out == StoreDownload.Outcome.PAUSED && shop.fetched.get() == 0, out)
        check("... and no file was made at its full length", p.files.none { File(p.dest, it.path).length() > 0 })
    }

    val work = File(root, "b")
    val p = plan(work)
    val chunks = p.files.sumOf { it.chunks.size }
    // Stopped in the middle: files hold their data and little more.
    val shop = Shop()
    var stop = false
    val most = AtomicLong()
    shop.onFetch = {
        val onDisk = p.files.sumOf { File(p.dest, it.path).length() }
        val got = (shop.fetched.get() + 1L) * CHUNK
        most.accumulateAndGet(onDisk - got) { a, b -> maxOf(a, b) }
        if (shop.fetched.get() >= 30) stop = true
    }
    val first = StoreDownload(shop).run(p, 8, quiet, { stop })
    val kept = StoreDownload(shop).readJournal(p).chunks.size
    check("the download pauses in the middle", first == StoreDownload.Outcome.PAUSED && kept in 1 until chunks, "$kept of $chunks")
    check("files are not longer than what was fetched, but for the chunks under way", most.get() <= 8L * CHUNK, "${most.get() / CHUNK} chunks ahead")
    check("an unfinished file is shorter than it will be", p.files.any { f -> File(p.dest, f.path).let { it.isFile && it.length() < f.size } })

    // Continued, a chunk coming late: only what is missing is fetched, everything matches.
    val shop2 = Shop().apply { late = 3 to 20 }
    check("it goes on to the end", StoreDownload(shop2).run(p, 8, quiet, { false }) == StoreDownload.Outcome.DONE && shop2.late == null)
    check("only the missing chunks were fetched", shop2.fetched.get() == chunks - kept, "${shop2.fetched.get()} of ${chunks - kept}")
    check("every file matches", complete(p))
    check("the empty file and folder are there", File(p.dest, "d1/f1.bin").isFile && File(p.dest, "empty").isDirectory)

    // Data that is gone while the journal knows it: a file deleted, one cut short, one too long (cut back, its data is there).
    File(p.dest, "d4/f4.bin").delete()
    RandomAccessFile(File(p.dest, "d0/f0.bin"), "rw").use { it.setLength(10L * CHUNK + 7) }
    RandomAccessFile(File(p.dest, "d2/f2.bin"), "rw").use { it.setLength(999) }
    val shop3 = Shop()
    check("after files were spoiled it ends well", StoreDownload(shop3).run(p, 8, quiet, { false }) == StoreDownload.Outcome.DONE && complete(p))
    check("only the lost chunks were fetched", shop3.fetched.get() == 1 + 31, shop3.fetched.get())

    // The journal lost, a file unfinished: what is there is taken over.
    File(work, "journal").deleteRecursively()
    RandomAccessFile(File(p.dest, "d3/f3.bin"), "rw").use { it.setLength(50L * CHUNK) }
    val shop4 = Shop()
    check("without its journal it ends well", StoreDownload(shop4).run(p, 8, quiet, { false }) == StoreDownload.Outcome.DONE && complete(p))
    check("... and takes over an unfinished file", shop4.fetched.get() == 10, shop4.fetched.get())

    // What 0.3.15 left: every file at its full length, zeros, the journal knowing nothing of them.
    val q = plan(File(root, "c"))
    for (f in q.files) File(q.dest, f.path).let { it.parentFile.mkdirs(); RandomAccessFile(it, "rw").use { r -> r.setLength(f.size) } }
    check("files left at full length and empty are filled", StoreDownload(Shop()).run(q, 8, quiet, { false }) == StoreDownload.Outcome.DONE && complete(q))

    // Another version of the game in the folder, no journal (an installed game repaired): what is the same stays, also in
    // a file that is longer there; the room asked for is not that of data written over old data.
    File(work, "journal").deleteRecursively()
    RandomAccessFile(File(p.dest, "d3/f3.bin"), "rw").use { it.seek(59L * CHUNK); it.write(ByteArray(3 * CHUNK) { 7 }) }
    RandomAccessFile(File(p.dest, "d0/f0.bin"), "rw").use { it.seek(2L * CHUNK); it.write(ByteArray(CHUNK) { 7 }) }
    val shop5 = Shop(); val down5 = StoreDownload(shop5)
    val before = File(p.dest, "d3/f3.bin").length()
    val (_, journal5) = down5.adoptExisting(p)
    check("a look at another version's files changes none of them", File(p.dest, "d3/f3.bin").length() == before && before > p.files[3].size)
    check("... and finds what differs", down5.remaining(p, journal5) == 2L * CHUNK, down5.remaining(p, journal5))
    check("... for which no new room is asked", down5.roomNeeded(p, journal5) == StoreDownload.MARGIN, down5.roomNeeded(p, journal5))
    check("it is repaired", down5.run(p, 8, quiet, { false }) == StoreDownload.Outcome.DONE && complete(p))
    check("... with only the differing chunks fetched", shop5.fetched.get() == 2, shop5.fetched.get())

    println(if (failures == 0) "store files: OK" else "store files: FAILED $failures")
    kotlin.system.exitProcess(if (failures == 0) 0 else 1)
}
