// PC test of three Android-free pieces of the launcher (0.2.19):
//  - DownloadControl: what a tap and the cross on a download's card do, and what becomes of a cancelled download;
//  - SteamRegions: Steam's list of download regions (app 7's client_cell_list) and their readable names;
//  - SteamRuntimePackage: Valve's client manifest, the package checksum, the unpacking rules, the token's SteamID.
// Run by tests/test_library/run_store_logic_test.py. The manifest and appinfo samples are written here in the shape
// Valve's files have; no file of Valve's is used.

import com.K1rAQu.Machlator.DownloadControl
import com.K1rAQu.Machlator.DownloadControl.Phase
import com.K1rAQu.Machlator.SteamRegions
import com.K1rAQu.Machlator.SteamRuntimePackage
import com.K1rAQu.Machlator.TlsNames
import java.io.File
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

private var failures = 0
private var checks = 0

private fun check(what: String, ok: Boolean, detail: String = "") {
    checks++
    if (ok) println("ok   $what") else { failures++; println("FAIL $what ${if (detail.isNotEmpty()) "-- $detail" else ""}") }
}

private fun <T> eq(what: String, got: T, want: T) = check(what, got == want, "got <$got>, want <$want>")

fun downloadControlTests() {
    // A tap pauses what runs or waits, continues what is paused or stopped.
    eq("tap running", DownloadControl.tap(Phase.RUNNING, stopping = false, discarding = false), DownloadControl.Tap.PAUSE)
    eq("tap preparing", DownloadControl.tap(Phase.PREPARING, false, false), DownloadControl.Tap.PAUSE)
    eq("tap queued", DownloadControl.tap(Phase.QUEUED, false, false), DownloadControl.Tap.PAUSE)
    eq("tap paused", DownloadControl.tap(Phase.PAUSED, false, false), DownloadControl.Tap.RESUME)
    eq("tap failed", DownloadControl.tap(Phase.FAILED, false, false), DownloadControl.Tap.RESUME)
    // While a pause is under way a second tap does not undo it (0.2.18: taps seemed to do nothing).
    eq("tap while pausing", DownloadControl.tap(Phase.RUNNING, stopping = true, discarding = false), DownloadControl.Tap.NONE)
    eq("tap while cancelling", DownloadControl.tap(Phase.RUNNING, true, discarding = true), DownloadControl.Tap.NONE)
    eq("tap paused, stop flag left over", DownloadControl.tap(Phase.PAUSED, stopping = true, discarding = false), DownloadControl.Tap.RESUME)
    // The cross: now for what does not run; stop first, then remove, for what runs.
    eq("cross running", DownloadControl.cross(Phase.RUNNING, false), DownloadControl.Cross.STOP_THEN_DISCARD)
    eq("cross preparing", DownloadControl.cross(Phase.PREPARING, false), DownloadControl.Cross.STOP_THEN_DISCARD)
    eq("cross paused", DownloadControl.cross(Phase.PAUSED, false), DownloadControl.Cross.DISCARD_NOW)
    eq("cross failed", DownloadControl.cross(Phase.FAILED, false), DownloadControl.Cross.DISCARD_NOW)
    eq("cross queued", DownloadControl.cross(Phase.QUEUED, false), DownloadControl.Cross.DISCARD_NOW)
    eq("cross twice", DownloadControl.cross(Phase.RUNNING, true), DownloadControl.Cross.NONE)
    // The worker ends.
    eq("ended, cancelled", DownloadControl.afterWorker(installed = false, discarding = true), DownloadControl.After.DISCARD)
    eq("ended, paused", DownloadControl.afterWorker(false, false), DownloadControl.After.KEEP)
    eq("ended installed, cancel too late", DownloadControl.afterWorker(true, true), DownloadControl.After.INSTALLED)
    // What a cancel deletes: never anything but the store's files in a folder that was there before.
    eq("own folder: all", DownloadControl.filesToDelete(listOf("A.app/x"), createdByDownload = true), null)
    eq("folder was there: the list", DownloadControl.filesToDelete(listOf("A.app/x", "A.app/y"), false), listOf("A.app/x", "A.app/y"))
    eq("folder was there, no list: nothing", DownloadControl.filesToDelete(null, false), emptyList<String>())
    eq("unknown (before 0.2.19), list known: the list", DownloadControl.filesToDelete(listOf("a"), null), listOf("a"))
    eq("unknown, no list: the folder (as the dialog says)", DownloadControl.filesToDelete(null, null), null)
    eq("paths leaving the folder dropped", DownloadControl.filesToDelete(listOf("../x", "/etc/y", "a/../../z", "ok/f"), false), listOf("ok/f"))
}

private val APP7 = """
"7"
{
	"common"
	{
		"name"		"Steam Client"
	}
	"config"
	{
		"client_cell_list"
		{
			"1"
			{
				"loc_name"		"us_chicago"
			}
			"5"
			{
				"loc_name"		"de_frankfurt"
			}
			"7"
			{
				"loc_name"		"ru_moscow"
			}
			"31"
			{
				"loc_name"		"us_seattle"
			}
			"29"
			{
				"loc_name"		"iceland"
			}
			"73"
			{
				"loc_name"		"ua_kiev"
			}
			"127"
			{
				"loc_name"		"ua_dubai"
			}
			"4"
			{
				"loc_name"		"uk_london"
			}
			"172"
			{
				"loc_name"		"caucasus"
			}
			"25"
			{
				"loc_name"		"br_sao_paulo"
			}
		}
		"other"		"x"
	}
}
""".trimIndent()

fun regionTests() {
    val list = SteamRegions.parse(APP7)
    eq("regions read", list.size, 10)
    eq("cell 5 token", list.firstOrNull { it.cell == 5 }?.token, "de_frankfurt")
    eq("no list", SteamRegions.parse("\"7\" { \"common\" { } }").size, 0)
    fun en(c: Int) = list.first { it.cell == c }.name(false)
    fun ru(c: Int) = list.first { it.cell == c }.name(true)
    eq("Frankfurt en", en(5), "Germany – Frankfurt")
    eq("Moscow en", en(7), "Russia – Moscow")
    eq("Seattle en", en(31), "US – Seattle")
    eq("Iceland en", en(29), "Iceland")
    eq("Kyiv en", en(73), "Ukraine – Kyiv")
    eq("Dubai (Valve's ua_) en", en(127), "United Arab Emirates – Dubai")
    eq("London en", en(4), "UK – London")
    eq("Caucasus en", en(172), "Caucasus")
    eq("São Paulo en", en(25), "Brazil – São Paulo")
    eq("Frankfurt ru", ru(5), "Германия – Frankfurt")
    eq("Seattle ru", ru(31), "США – Seattle")
    eq("Caucasus ru", ru(172), "Кавказ")
    // Kept and read back, sorted by name.
    val back = SteamRegions.decode(SteamRegions.encode(list))
    eq("encode/decode", back.map { it.cell to it.token }, list.map { it.cell to it.token })
    val sorted = SteamRegions.sorted(list, false).map { it.cell }
    eq("sorted by name", sorted.first(), 25)  // Brazil first
}

private val MANIFEST = """
"linuxarm64"
{
	"version"		"1794536281"
	"tenfoot_images_all"
	{
		"file"		"tenfoot_images_all.zip.86419c7a"
		"size"		"6582204"
		"sha2"		"990676bc29d01736477c6b571b5048258a6156284ef242503112fc68567cbf01"
	}
	"bins_androidarm64_linuxarm64"
	{
		"file"		"bins_androidarm64_linuxarm64.zip.ec30574db5a55f379b52c6d6a6846f7f186bc24b"
		"size"		"18072653"
		"sha2"		"aeeb896e29d54952c5d4c4e239463c502b512455688903c7c8dcded2dcdd0990"
		"zipvz"		"bins_androidarm64_linuxarm64.zip.vz.faad5b16242e3b85e4a01ec22822bf671a981582_9019931"
	}
}
""".trimIndent()

fun runtimePackageTests(work: File) {
    val p = SteamRuntimePackage.parse(MANIFEST)
    check("package found", p != null)
    eq("version", p?.version, "1794536281")
    eq("size", p?.size, 18072653L)
    eq("url", p?.url, "https://client-update.steamstatic.com/bins_androidarm64_linuxarm64.zip.ec30574db5a55f379b52c6d6a6846f7f186bc24b")
    eq("no package", SteamRuntimePackage.parse(MANIFEST.replace("bins_androidarm64_linuxarm64", "bins_other")), null)
    eq("path in file name refused", SteamRuntimePackage.parse(MANIFEST.replace("\"file\"\t\t\"bins_", "\"file\"\t\t\"../bins_")), null)
    eq("bad checksum refused", SteamRuntimePackage.parse(MANIFEST.replace("aeeb896e", "zzzz896e")), null)

    eq("entry lib", SteamRuntimePackage.entryName("androidarm64/libsteamclient.so"), "libsteamclient.so")
    eq("entry other folder", SteamRuntimePackage.entryName("linuxarm64/libsteamclient.so"), null)
    eq("entry nested", SteamRuntimePackage.entryName("androidarm64/x/libevil.so"), null)
    eq("entry dotdot", SteamRuntimePackage.entryName("androidarm64/../libevil.so"), null)
    eq("entry not a library", SteamRuntimePackage.entryName("androidarm64/readme.txt"), null)

    // A package made here: the checksum and the unpacking.
    work.mkdirs()
    val zip = File(work, "pkg.zip")
    ZipOutputStream(zip.outputStream()).use { z ->
        for (n in SteamRuntimePackage.REQUIRED) { z.putNextEntry(ZipEntry("androidarm64/$n")); z.write(n.toByteArray()); z.closeEntry() }
        z.putNextEntry(ZipEntry("androidarm64/../escape.so")); z.write(byteArrayOf(1)); z.closeEntry()
        z.putNextEntry(ZipEntry("other/libx.so")); z.write(byteArrayOf(2)); z.closeEntry()
    }
    val sum = SteamRuntimePackage.sha256(zip)
    val good = SteamRuntimePackage.Package("1", "pkg.zip", zip.length(), sum)
    check("verify good", SteamRuntimePackage.verify(zip, good))
    check("verify wrong size", !SteamRuntimePackage.verify(zip, SteamRuntimePackage.Package("1", "pkg.zip", zip.length() + 1, sum)))
    check("verify wrong sum", !SteamRuntimePackage.verify(zip, SteamRuntimePackage.Package("1", "pkg.zip", zip.length(), "0".repeat(64))))
    val dest = File(work, "runtime/1")
    val names = SteamRuntimePackage.unpack(zip, dest)
    eq("unpacked", names.sorted(), SteamRuntimePackage.REQUIRED.sorted())
    check("nothing escaped", !File(work, "runtime/escape.so").exists() && !File(work, "escape.so").exists())
    // Valve's real package (client 1794536281): 20 bytes of its own before the first "PK\3\4" (0.2.36 found no entry).
    val prefixed = File(work, "prefixed.zip")
    prefixed.outputStream().use { o -> o.write(ByteArray(20) { (0x66 + it).toByte() }); o.write(zip.readBytes()) }
    eq("prefix found", SteamRuntimePackage.localHeaderStart(prefixed), 20L)
    eq("plain zip", SteamRuntimePackage.localHeaderStart(zip), 0L)
    eq("unpacked with a prefix", SteamRuntimePackage.unpack(prefixed, File(work, "runtime/3")).sorted(), SteamRuntimePackage.REQUIRED.sorted())
    // A package without the client: refused, nothing left.
    val bad = File(work, "bad.zip")
    ZipOutputStream(bad.outputStream()).use { z -> z.putNextEntry(ZipEntry("androidarm64/libtier0_s.so")); z.write(byteArrayOf(1)); z.closeEntry() }
    val refused = runCatching { SteamRuntimePackage.unpack(bad, File(work, "runtime/2")) }.isFailure
    check("incomplete package refused", refused && !File(work, "runtime/2").exists())

    // The SteamID in a refresh token (a JWT; only the middle part is read).
    val payload = java.util.Base64.getUrlEncoder().withoutPadding().encodeToString(
        "{\"iss\":\"steam\",\"sub\":\"76561198000000001\",\"aud\":[\"client\",\"web\"]}".toByteArray())
    eq("jwt sub", SteamRuntimePackage.jwtSubject("eyJhbGciOiJFZERTQSJ9.$payload.c2ln"), "76561198000000001")
    eq("not a jwt", SteamRuntimePackage.jwtSubject("abc"), null)
}

fun tlsNameTests() {
    // RFC 6125 name matching of the game's SecTrust checks (HostNet.verifyChain).
    check("exact", TlsNames.patternMatches("api.epicgames.dev", "API.EpicGames.dev"))
    check("wildcard one label", TlsNames.patternMatches("*.epicgames.dev", "api.epicgames.dev"))
    check("wildcard not the bare domain", !TlsNames.patternMatches("*.epicgames.dev", "epicgames.dev"))
    check("wildcard not two labels", !TlsNames.patternMatches("*.epicgames.dev", "a.b.epicgames.dev"))
    check("wildcard too wide", !TlsNames.patternMatches("*.com", "epicgames.com"))
    check("other host", !TlsNames.patternMatches("api.epicgames.dev", "api.epicgames.dev.evil.com"))
    check("trailing dot", TlsNames.patternMatches("api.epicgames.dev.", "api.epicgames.dev"))
    check("empty", !TlsNames.patternMatches("", "a.b"))
    eq("empty der not apple root", TlsNames.appleRootTrustName(ByteArray(0)), null)
    eq("arbitrary der not apple root", TlsNames.appleRootTrustName(byteArrayOf(0x30, 0x03, 0x01, 0x01, 0x00)), null)
}

fun main(args: Array<String>) {
    val work = File(args.firstOrNull() ?: "work/test_store_logic")
    downloadControlTests()
    regionTests()
    runtimePackageTests(work)
    tlsNameTests()
    println("\n$checks checks, $failures failed")
    if (failures > 0) kotlin.system.exitProcess(1)
}
