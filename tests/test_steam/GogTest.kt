// PC test of the launcher's GOG part (android-app/.../GogSession.kt), as far as it goes without an account: the
// public description of a game's Mac build is read from GOG and laid out as a download plan, and the small pieces
// that need no network are checked (the sign-in page's code, a chunk's address, unpacking a chunk).
// What needs an account - the list of owned games and the chunks themselves - is NOT covered here.
//
// Arguments: <empty folder> <product id>...

import com.K1rAQu.Machlator.GogSession
import java.io.File
import java.util.zip.Deflater
import kotlin.system.exitProcess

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
    val none = gog.builds("999999999999")
    check("a product GOG does not know gives no builds", none.isEmpty(), "${none.size}: ${none.firstOrNull()?.version}")
    println(if (failures == 0) "gog: OK" else "gog: FAILED $failures")
    exitProcess(if (failures == 0) 0 else 1)
}
