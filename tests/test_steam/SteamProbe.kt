// PC probe of the launcher's Steam session (android-app/.../SteamSession.kt). Talks to the real Steam network.
//
// Without arguments beyond app ids: signs on anonymously (no account) and prints what Steam says about those apps -
// which have a macOS build, for which processor, how large. With "qr" as the first argument: signs in with a QR code
// (the address to turn into a code is printed and written to the given file) and lists the account's own apps.
//
// Arguments: <app id>...   |   dump <app id>   |   addons <game id> <add-on id> [language]   |   qr <file for the QR address>

import com.K1rAQu.Machlator.SteamSession
import java.io.File
import kotlin.system.exitProcess

fun show(g: SteamSession.Game) {
    println("${g.appId}  ${g.name}  [${g.type}]  oslist=${g.osList}  osextended=${g.osExtended.ifEmpty { "-" }}  mac=${g.hasMac} processor=${listOf("unknown", "Intel", "Apple silicon")[g.macProcessor]} macBytes=${g.macBytes / (1 shl 20)} MiB")
    if (System.getenv("STEAM_PROBE_DEPOTS") != null) for (d in g.depots) println("      depot ${d.id}  os=${d.os.ifEmpty { "-" }} arch=${d.arch.ifEmpty { "-" }} lang=${d.language.ifEmpty { "-" }} manifest=${d.manifestId} branch=${d.branch} dlc=${d.dlcAppId} ${d.bytes} bytes")
}

fun main(args: Array<String>) {
    val s = SteamSession { println(it) }
    if (!s.connect()) { println("FAIL  no connection to Steam"); exitProcess(1) }
    println("connected")
    if (args.firstOrNull() == "qr") {
        val signed = s.signInWithQr("Machlator test") { url -> println("QR address: $url"); File(args[1]).writeText(url) }
        if (signed == null) { println("FAIL  not signed in"); exitProcess(1) }
        println("signed in as an account; logging on")
        val r = s.logOn(signed.account, signed.refreshToken)
        println("logon: $r")
        if (r != "OK") exitProcess(1)
        val all = s.ownedApps()
        val mac = all.filter { it.type.equals("game", true) && it.hasMac }
        println("${all.size} apps, ${all.count { it.type.equals("game", true) }} games, ${mac.size} with a macOS build")
        mac.sortedBy { it.name }.forEach(::show)
    } else {
        val r = s.logOnAnonymous()
        println("anonymous logon: $r")
        if (r != "OK") exitProcess(1)
        if (args.firstOrNull() == "dump") { println(s.appInfoText(args[1].toInt())); s.close(); exitProcess(0) }
        if (args.firstOrNull() == "addons") {
            // What a download takes of a game with one of its add-ons and a language pack, from Steam's public descriptions.
            val (game, addOn) = s.describe(listOf(args[1].toInt(), args[2].toInt())).let { l -> l.first { it.appId == args[1].toInt() } to l.first { it.appId == args[2].toInt() } }
            val language = args.getOrElse(3) { "" }
            println("${game.name} [${game.type}] + ${addOn.name} [${addOn.type}, parent ${addOn.parent}]")
            println("languages: ${com.K1rAQu.Machlator.SteamDownload.languages(game, listOf(addOn))}")
            println("the add-on adds ${com.K1rAQu.Machlator.SteamDownload.addOnBytes(game, addOn)} bytes: depots ${com.K1rAQu.Machlator.SteamDownload.addOnDepots(game, addOn).map { it.depot.id }}")
            val plain = com.K1rAQu.Machlator.SteamDownload.depotsOf(game).first.map { it.depot.id }
            val full = com.K1rAQu.Machlator.SteamDownload.depotsOf(game, com.K1rAQu.Machlator.SteamDownload.Choice(listOf(addOn), language)).first
            println("the game alone: $plain")
            println("with the add-on and \"$language\": ${full.map { "${it.depot.id}(app ${it.appId})" }}, ${full.sumOf { it.depot.bytes }} bytes")
            val ok = addOn.isAddOn && addOn.parent == game.appId && plain.isNotEmpty() && full.size > plain.size && full.map { it.depot.id }.containsAll(plain)
            println(if (ok) "addons: OK" else "addons: FAILED")
            s.close(); exitProcess(if (ok) 0 else 1)
        }
        val got = s.describe(args.map { it.toInt() })
        got.forEach(::show)
        println("${got.size} of ${args.size} apps described")
        if (got.size != args.size) { s.close(); exitProcess(1) }
    }
    s.close()
    exitProcess(0)
}
