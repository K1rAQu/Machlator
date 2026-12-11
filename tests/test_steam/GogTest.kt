// PC test of the launcher's GOG part (android-app/.../GogSession.kt), as far as it goes without an account: the
// public description of a game's Mac build is read from GOG and laid out as a download plan, and the small pieces
// that need no network are checked (the sign-in page's code, a chunk's address, unpacking a chunk).
// What needs an account - the list of owned games and the chunks themselves - is NOT covered here.
//
// Arguments: <empty folder> <product id>...

import com.K1rAQu.Machlator.GogSession
import com.K1rAQu.Machlator.StoreDownload
import java.io.File
import java.security.MessageDigest
import java.util.zip.Deflater
import java.util.zip.DeflaterOutputStream
import kotlin.system.exitProcess

/**
 * GOG's large chunks (20 MB, the largest of Cyberpunk 2077) in a heap as small as a phone's (the script gives 256 MB):
 * served by a web server on this PC, downloaded by 8 workers. [held]: the source keeps each packed chunk in memory
 * whole, as the launcher up to 0.3.20 did, and the limit is off: the memory does run out, and the download must go on.
 */
private fun largeChunks(work: File, held: Boolean, check: (String, Boolean, String) -> Unit) {
    val size = 20 shl 20
    val count = 24
    val served = File(work, "served").apply { mkdirs() }
    val data = ByteArray(size)
    val ids = (0 until count).map { n ->
        java.util.Random(n.toLong()).nextBytes(data)
        val z = File(served, "$n")
        if (!z.isFile) DeflaterOutputStream(z.outputStream(), Deflater(1), 1 shl 16).use { it.write(data) }
        MessageDigest.getInstance("MD5").digest(data)
    }
    val server = com.sun.net.httpserver.HttpServer.create(java.net.InetSocketAddress("127.0.0.1", 0), 0)
    server.executor = java.util.concurrent.Executors.newCachedThreadPool { Thread(it).apply { isDaemon = true } }
    server.createContext("/") { x ->
        val f = File(served, x.requestURI.path.substring(1))
        x.sendResponseHeaders(200, f.length())
        runCatching { x.responseBody.use { out -> f.inputStream().use { it.copyTo(out, 1 shl 16) } } }
    }
    server.start()
    val noMemory = java.util.concurrent.atomic.AtomicInteger(0)
    val session = GogSession {}
    val source = object : StoreDownload.Source {
        override val hashAlgorithm = "MD5"
        override val servers = 8
        override fun serverName(server: Int) = "local"
        override fun fetch(item: StoreDownload.Item, chunk: StoreDownload.Chunk, server: Int, dest: ByteArray): Int {
            val url = "http://127.0.0.1:${largeChunksPort.get()}/${chunk.ref}"
            return if (held) GogSession.inflate(session.http(url, null), dest) else session.chunk(url, dest)
        }
    }
    largeChunksPort.set(server.address.port)
    val name = if (held) "held" else "streamed"
    val files = ids.chunked(6).mapIndexed { f, part ->
        StoreDownload.Item("f$f.bin", part.size.toLong() * size, ByteArray(0), "1",
            part.mapIndexed { i, id -> StoreDownload.Chunk(id, i.toLong() * size, size, f * 6 + i) }, false)
    }
    val plan = StoreDownload.layOut(name, File(work, name), File(work, "$name.journal"), files, emptyList(), emptyList(), emptyList(), name)
    val down = StoreDownload(source) { if ("no memory" in it) noMemory.incrementAndGet() }
    if (held) down.memory = Long.MAX_VALUE
    val most = java.util.concurrent.atomic.AtomicLong(0)
    val end = runCatching { down.run(plan, 8, { _, _, _ -> Runtime.getRuntime().let { r -> most.accumulateAndGet(r.totalMemory() - r.freeMemory(), ::maxOf) } }, { false }) }
    server.stop(0)
    check("large chunks, $name: downloaded and every file checked, heap of ${Runtime.getRuntime().maxMemory() shr 20} MB",
        end.getOrNull() == StoreDownload.Outcome.DONE, "${end.exceptionOrNull() ?: end.getOrNull()}; out of memory $noMemory times; most in use ${most.get() shr 20} MB")
    if (held) check("... after the memory did run out", noMemory.get() > 0, "$noMemory times")
    else check("... without running out of memory", noMemory.get() == 0, "$noMemory times")
    File(work, name).deleteRecursively()
}
private val largeChunksPort = java.util.concurrent.atomic.AtomicInteger(0)

fun main(args: Array<String>) {
    var failures = 0
    fun check(what: String, ok: Boolean, detail: String = "") {
        println((if (ok) "ok    " else "FAIL  ") + what + if (detail.isNotEmpty()) "  ($detail)" else "")
        if (!ok) failures++
    }
    val work = File(args[0])
    val gog = GogSession { println(it) }

    check("the sign-in page's code is read", GogSession.codeFrom("https://embed.gog.com/on_login_success?origin=client&code=AbC-12_3") == "AbC-12_3")
    check("... and only from that page", GogSession.codeFrom("https://example.com/on_login_success?code=x") == null &&
        GogSession.codeFrom("https://embed.gog.com/on_login_success?origin=client") == null)
    val ep = GogSession.Endpoint("test", "{base_url}/token=nva={expires_at}~dirs={dirs}~token={token}{path}",
        mapOf("base_url" to "https://cdn.example", "path" to "/content-system/v2/store/1", "expires_at" to "9", "dirs" to "4", "token" to "t"))
    check("a chunk's address", ep.urlFor("0123456789abcdef0123456789abcdef") ==
        "https://cdn.example/token=nva=9~dirs=4~token=t/content-system/v2/store/1/01/23/0123456789abcdef0123456789abcdef", ep.urlFor("0123456789abcdef0123456789abcdef"))
    val data = ByteArray(300_000) { (it * 31 % 251).toByte() }
    val packed = ByteArray(400_000)
    val n = Deflater().run { setInput(data); finish(); deflate(packed) }
    val out = ByteArray(data.size)
    check("a chunk unpacks", GogSession.inflate(packed.copyOf(n), out) == data.size && out.contentEquals(data))
    check("a chunk longer than expected is refused", runCatching { GogSession.inflate(packed.copyOf(n), ByteArray(data.size - 1)) }.isFailure)
    check("a chunk cut short is refused", runCatching { GogSession.inflate(packed.copyOf(n / 2), ByteArray(data.size)) }.isFailure)

    for (id in args.drop(1)) {
        val builds = gog.builds(id)
        println("$id: ${builds.size} Mac builds listed; newest ${builds.firstOrNull()?.version} (branch ${builds.firstOrNull()?.branch})")
        if (builds.isEmpty()) continue
        val p = gog.plan(id, "Game $id", File(work, id), File(work, "$id.journal"), emptySet()) { throw IllegalStateException("no account in this test") }
        val plan = p.plan
        val exe = plan.files.filter { it.path.contains(".app/Contents/MacOS/") && it.executable }
        println("   build ${p.build.version}: ${plan.files.size} files, ${plan.bytes / (1 shl 20)} MiB, ${plan.files.sumOf { it.chunks.size }} chunks, " +
            "${plan.folders.size} folders, ${plan.links.size} links; left out: ${plan.leftOut}")
        println("   executables: ${exe.map { it.path }}; Info.plist: ${plan.files.any { it.path.endsWith(".app/Contents/Info.plist") }}")
        check("$id: a public build without a branch is chosen", p.build.branch == null)
        check("$id: the plan has files and every chunk has a 16-byte checksum", plan.files.isNotEmpty() && plan.files.all { f -> f.chunks.all { it.id.size == 16 } })
        check("$id: every file that has data has a checksum of its own", plan.files.all { it.size == 0L || it.hash.size == 16 })
        check("$id: an .app with an executable is in the plan", exe.isNotEmpty())
        check("$id: nothing was written", !File(work, id).exists())
    }
    // Cyberpunk 2077: GOG marks the game (1423049311) Windows only and the pack it is sold in (2093619782) for Mac;
    // the Mac build belongs to the game. The launcher up to 0.3.18 went by the mark and did not list it.
    val game = GogSession.Game("1423049311", "Cyberpunk 2077", false, "")
    val pack = GogSession.Game("2093619782", "Cyberpunk 2077", true, "")
    check("a game not marked for Mac is found to have a Mac build", gog.installable(game, setOf(game.id)).let { it.product == game.id && it.build != null })
    check("a pack leads to its game's Mac build", gog.installable(pack, setOf(pack.id)).let { it.product == game.id && it.build != null })
    check("... but not when the game is listed itself", gog.installable(pack, setOf(pack.id, game.id)).build == null)
    check("a Windows-only game has no Mac build", gog.installable(GogSession.Game("1597316373", "REDmod", false, ""), emptySet()).build == null)
    val all = gog.builds(game.id)
    val tested = GogSession.TESTED.getValue(game.id)
    check("Cyberpunk 2077: the build that runs here is chosen, not the newest", gog.chosenBuild(game.id, all)?.id == tested.id, "${tested.version}; newest ${gog.publicBuild(all)?.version}")
    check("... also when GOG's list no longer names it", gog.chosenBuild(game.id, all.filter { it.id != tested.id })?.link == tested.link)
    check("... and the kept link is the one GOG lists", all.none { it.id == tested.id } || all.any { it.id == tested.id && it.link == tested.link })
    val sizes = gog.plan(game.id, "CP", File(work, "cp"), File(work, "cp.journal"), setOf("1256837418")) { throw IllegalStateException("no account") }
        .plan.files.associate { it.path.lowercase() to it.size }
    val listed = File("android-app/src/main/assets/game_files.tsv").readLines().filter { it.isNotBlank() && !it.startsWith("#") }.map { it.split('\t') }
    val wrong = listed.filter { it[0] != "voice" && (sizes[it[3].lowercase()] == null || it[1] == "size" && sizes[it[3].lowercase()] != it[2].toLong()) }
    check("... and its files are what the launcher's file check wants", wrong.isEmpty(), "${listed.size} listed, wrong ${wrong.map { it[3] }.take(5)}")
    largeChunks(work, held = false) { a, b, c -> check(a, b, c) }
    largeChunks(work, held = true) { a, b, c -> check(a, b, c) }
    File(work, "served").deleteRecursively()
    val none = gog.builds("999999999999")
    check("a product GOG does not know gives no builds", none.isEmpty(), "${none.size}: ${none.firstOrNull()?.version}")
    println(if (failures == 0) "gog: OK" else "gog: FAILED $failures")
    exitProcess(if (failures == 0) 0 else 1)
}
