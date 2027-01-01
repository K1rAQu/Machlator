// The branches of a game on Steam ("betas"), as SteamSession.kt reads them and SteamDownload.kt downloads them. Without
// arguments: a description written out here, no network. With app ids: also what Steam says of those (anonymous).

import com.K1rAQu.Machlator.SteamDownload
import com.K1rAQu.Machlator.SteamSession
import `in`.dragonbra.javasteam.types.KeyValue
import kotlin.system.exitProcess

private var checks = 0
private var failed = 0
private fun check(what: String, ok: Boolean) { checks++; if (!ok) { failed++; println("FAIL  $what") } }

private const val APP = """
"appinfo"
{
    "common" { "name" "Example" "type" "Game" "oslist" "windows,macos" }
    "config" { "launch" {
        "0" { "executable" "Example.app" "type" "default" "config" { "oslist" "macos" } }
        "1" { "executable" "Test/Example Test.app/Contents/MacOS/x" "description" "Test" "config" { "oslist" "macos" "betakey" "pre-release" } }
        "2" { "executable" "Example.exe" "config" { "oslist" "windows" } } } }
    "depots"
    {
        "11" { "config" { "oslist" "macos" } "manifests" {
            "public" { "gid" "100" "size" "10000000" } "pre-release" { "gid" "200" "size" "12000000" } "secret" { "gid" "300" "size" "1" }
            "before the Mac" { "gid" "400" "size" "0" } } }
        "12" { "manifests" { "public" { "gid" "101" "size" "10" } } }
        "13" { "config" { "oslist" "windows" } "manifests" { "public" { "gid" "102" "size" "5" } "pc only" { "gid" "302" "size" "6" } } }
        "14" { "config" { "oslist" "macos" } "manifests" { "pre-release" { "gid" "205" "size" "7" } } }
        "branches"
        {
            "public" { "buildid" "1" "timeupdated" "1700000000" }
            "pre-release" { "buildid" "2" "description" "Tests: a|b;c, d" "timeupdated" "1710000000" }
            "secret" { "buildid" "3" "pwdrequired" "1" "timeupdated" "1720000000" }
            "pc only" { "buildid" "4" "timeupdated" "1705000000" }
            "before the Mac" { "buildid" "5" "timeupdated" "1600000000" }
        }
    }
}
"""

private fun depots(g: SteamSession.Game, branch: String) =
    SteamDownload.depotsOf(g, SteamDownload.Choice(branch = branch)).first.map { "${it.depot.id}:${it.depot.manifestId}@${it.depot.branch}" }

fun main(args: Array<String>) {
    val g = SteamSession.game(1, KeyValue.loadFromString(APP)!!)!!
    check("a branch with a password and the public one are not listed: ${g.branches.map { it.name }}", g.branches.map { it.name } == listOf("pre-release", "pc only", "before the Mac"))
    // "pc only" has nothing for a Mac, "before the Mac" an empty list of Mac files: as an update it would delete the game.
    check("only a branch with Mac files is offered: ${g.macBranches.map { it.name }}", g.macBranches.map { it.name } == listOf("pre-release"))
    check("the description is kept", g.branches[0].description == "Tests: a|b;c, d")
    check("the usual version: ${depots(g, "public")}", depots(g, "public") == listOf("11:100@public", "12:101@public"))
    // A depot the branch has nothing of its own for is the public one's there; one only the branch has comes with it.
    check("the branch: ${depots(g, "pre-release")}", depots(g, "pre-release") == listOf("11:200@pre-release", "12:101@public", "14:205@pre-release"))
    check("a branch that is gone or closed is the usual version", depots(g, "secret") == depots(g, "public") && depots(g, "gone") == depots(g, "public"))
    val b = g.on("pre-release")
    check("its size and its day", b.macBytes == 12000000L + 10 + 7 && b.publishedAt == 1710000000L && g.publishedAt == 1700000000L)
    check("what is started: ${b.macLaunch.map { it.app }}", b.macLaunch.map { it.app } == listOf("Test/Example Test.app", "Example.app") && g.macLaunch.map { it.app } == listOf("Example.app"))
    check("back from the branch's description to the game's", depots(g.on("pre-release"), "public") != depots(g, "public") && depots(g, "public").size == 2)
    // The list kept on the phone.
    val builds = g.depots[0].builds
    val kept = SteamSession.unpackBuilds(SteamSession.packBuilds(builds))
    check("the builds are read back", kept.keys == setOf("pre-release", "before the Mac") && kept.getValue("pre-release").let { it.manifest == 200L && it.bytes == 12000000L })
    val text = SteamSession.packBranches(g.branches)
    check("nothing in them parts the fields of the list: $text", text.none { it in "|;\t\n" } && SteamSession.packBuilds(mapOf("a|b;c,d:e" to SteamSession.Build(1, 2))).none { it in "|;\t\n" })
    check("the branches are read back", SteamSession.unpackBranches(text).map { Triple(it.name, it.description, it.updatedAt) } == g.branches.map { Triple(it.name, it.description, it.updatedAt) })
    check("nothing is read back as nothing", SteamSession.unpackBuilds("").isEmpty() && SteamSession.unpackBranches("").isEmpty())
    // A newer build of a branch is news too.
    val later = SteamSession.game(1, KeyValue.loadFromString(APP.replace("\"200\"", "\"201\""))!!)!!
    check("a new build of a branch shows", later.state != g.state && SteamSession.game(1, KeyValue.loadFromString(APP)!!)!!.state == g.state)
    // Add-ons whose files are not here: the game's depots for them, whoever owns them, and an owned one's own depot.
    val withAddOns = SteamSession.game(1, KeyValue.loadFromString(APP.replace("""        "branches"
""", """        "21" { "dlcappid" "501" "config" { "oslist" "macos" } "manifests" { "public" { "gid" "301" "size" "70" } "pre-release" { "gid" "303" "size" "71" } } }
        "22" { "dlcappid" "501" "manifests" { "public" { "gid" "302" "size" "5" } } }
        "23" { "dlcappid" "502" "config" { "oslist" "windows" } "manifests" { "public" { "gid" "304" "size" "9" } } }
        "24" { "dlcappid" "503" "config" { "oslist" "macos" "language" "japanese" } "manifests" { "public" { "gid" "305" "size" "8" } } }
        "25" { "dlcappid" "504" "config" { "oslist" "macos" } }
        "26" { "dlcappid" "505" "config" { "oslist" "macos" } "manifests" { "public" { "gid" "306" "size" "3" } } }
        "branches"
"""))!!)!!
    val own = SteamSession.game(506, KeyValue.loadFromString(""""appinfo" { "common" { "name" "Own" "type" "DLC" "parent" "1" } "depots" { "31" { "config" { "oslist" "macos" } "manifests" { "public" { "gid" "401" "size" "40" } } } } }""")!!)!!
    val inGame = SteamSession.game(507, KeyValue.loadFromString(""""appinfo" { "common" { "name" "Part of the game" "type" "DLC" "parent" "1" } }""")!!)!!
    val none = SteamDownload.addOnsNotHere(withAddOns, listOf(own, inGame), SteamDownload.Choice(), setOf(505))
    check("the add-ons that are not here: $none", none == mapOf(501 to 75L, 506 to 40L))
    val other = SteamDownload.addOnsNotHere(withAddOns, emptyList(), SteamDownload.Choice(language = "japanese", branch = "pre-release"), setOf(505, 507))
    check("with a language and a branch: $other", other == mapOf(501 to 76L, 503 to 8L))
    check("a game without any", SteamDownload.addOnsNotHere(g, listOf(inGame), SteamDownload.Choice(), emptySet()).isEmpty())
    check("the plain choice", SteamDownload.Choice().plain && !SteamDownload.Choice(branch = "pre-release").plain)
    // Depots for 32-bit and 64-bit Macs: the old one is left out only where there is a newer one.
    fun arches(vararg a: String) = SteamSession.game(2, KeyValue.loadFromString(""""appinfo" { "common" { "name" "Old" "type" "Game" "oslist" "macos" } "depots" { """ +
        a.withIndex().joinToString(" ") { (i, x) -> """"${41 + i}" { "config" { "oslist" "macos" "osarch" "$x" } "manifests" { "public" { "gid" "${500 + i}" "size" "10" } } }""" } + " } }")!!)!!
    check("a 32-bit depot beside a 64-bit one is left out", depots(arches("32", "64"), "public") == listOf("42:501@public"))
    check("a game with a 32-bit one only has it", arches("32").hasMac && depots(arches("32"), "public") == listOf("41:500@public"))
    println("branches: $checks checks, $failed failed")
    if (failed > 0) exitProcess(1)
    if (args.isEmpty()) exitProcess(0)

    val s = SteamSession { println(it) }
    if (!s.connect() || s.logOnAnonymous() != "OK") { println("FAIL  no connection to Steam"); exitProcess(1) }
    for (a in s.describe(args.map { it.toInt() })) {
        println("${a.appId}  ${a.name}: ${a.branches.size} open branches, with Mac files: ${a.macBranches.joinToString { "${it.name} (${it.description})" }.ifEmpty { "none" }}")
        println("   public: ${depots(a, "public")}")
        for (x in a.macBranches) println("   ${x.name}: ${depots(a, x.name)}, ${a.on(x.name).macBytes shr 20} MiB")
    }
    s.close()
    exitProcess(0)
}
