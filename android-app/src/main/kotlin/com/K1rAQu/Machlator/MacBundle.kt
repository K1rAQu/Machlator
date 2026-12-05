package com.K1rAQu.Machlator

import java.io.File
import java.io.RandomAccessFile

/**
 * What the launcher reads from a macOS game on disk: the .app bundle's Info.plist, its icon, the architecture of its
 * executable, the engine and the store. Everything here only reads files, and uses no Android classes: the same code
 * runs in the PC test (tests/test_library) over the real bundles.
 */

/** The best PNG of an .icns file. */
object Icns {
    /** An icon picture inside an .icns: a complete PNG file and its size in pixels. */
    class Picture(val png: ByteArray, val width: Int, val height: Int)

    private val PNG_SIGNATURE = byteArrayOf(0x89.toByte(), 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A)

    /**
     * An .icns is "icns" + total length, then chunks of type (4 chars) + length (big-endian, header included) + data.
     * The modern types (ic07 128, ic08 256, ic09 512, ic10 1024, ic11 32@2x, ic12 64@2x, ic13 256@2x, ic14 512@2x) hold
     * a PNG file as it is; older types (ic04, ic05: ARGB, is32 / il32: packed RGB) and JPEG 2000 payloads are skipped.
     * Returns the largest PNG whose longer side is at most [maxSide], or the smallest one when all are larger; null
     * when the file has no PNG picture.
     */
    fun bestPng(icns: ByteArray, maxSide: Int = 512): Picture? {
        if (icns.size < 16 || icns[0] != 'i'.code.toByte() || icns[1] != 'c'.code.toByte() ||
            icns[2] != 'n'.code.toByte() || icns[3] != 's'.code.toByte()) return null
        var best: Picture? = null
        var off = 8
        while (off + 8 <= icns.size) {
            val len = be32(icns, off + 4)
            if (len < 8 || off.toLong() + len > icns.size) break
            val body = off + 8
            val bodyLen = len - 8
            // PNG: signature, then the IHDR chunk (length, "IHDR", width, height).
            if (bodyLen >= 24 && PNG_SIGNATURE.indices.all { icns[body + it] == PNG_SIGNATURE[it] }) {
                val w = be32(icns, body + 16)
                val h = be32(icns, body + 20)
                if (w in 1..8192 && h in 1..8192) {
                    val side = maxOf(w, h)
                    val cur = best
                    val curSide = cur?.let { maxOf(it.width, it.height) } ?: 0
                    val better = when {
                        cur == null -> true
                        side <= maxSide -> curSide > maxSide || side > curSide
                        else -> curSide > maxSide && side < curSide
                    }
                    if (better) best = Picture(icns.copyOfRange(body, body + bodyLen), w, h)
                }
            }
            off += len
        }
        return best
    }

    private fun be32(b: ByteArray, o: Int): Int =
        ((b[o].toInt() and 0xFF) shl 24) or ((b[o + 1].toInt() and 0xFF) shl 16) or
            ((b[o + 2].toInt() and 0xFF) shl 8) or (b[o + 3].toInt() and 0xFF)
}

/** The CPU architectures of a Mach-O executable (thin or universal). */
object MachO {
    const val CPU_ARM64 = 0x0100000C
    const val CPU_X86_64 = 0x01000007

    /** [cpuTypes] is empty when the file is not a 64-bit Mach-O executable or a universal binary. */
    class Info(val cpuTypes: List<Int>, val universal: Boolean) {
        val isMachO: Boolean get() = cpuTypes.isNotEmpty()
        val hasArm64: Boolean get() = CPU_ARM64 in cpuTypes

        fun describe(): String = when {
            !isMachO -> "not a Mach-O executable"
            else -> cpuTypes.joinToString(" + ") { cpuName(it) } + if (universal) " (universal)" else ""
        }
    }

    fun cpuName(cpu: Int): String = when (cpu) {
        CPU_ARM64 -> "arm64"
        CPU_X86_64 -> "x86_64"
        7 -> "i386"
        12 -> "arm"
        0x0200000C -> "arm64_32"
        else -> "cpu 0x%x".format(cpu)
    }

    /**
     * Thin 64-bit file: magic 0xFEEDFACF (little-endian on disk), then the CPU type. Universal file: magic 0xCAFEBABE
     * (32-bit slice table) or 0xCAFEBABF (64-bit), big-endian, a slice count and one record per slice starting with its
     * CPU type. Java class files share 0xCAFEBABE: there the "slice count" is a class file version (45 and up), so a
     * count above 30 is not taken for a universal binary.
     */
    fun probe(file: File): Info {
        val head = ByteArray(4096)
        val n = try {
            RandomAccessFile(file, "r").use { it.read(head) }
        } catch (_: Exception) {
            -1
        }
        return probe(head, n)
    }

    fun probe(head: ByteArray, length: Int): Info {
        if (length < 8) return Info(emptyList(), false)
        val be = be32(head, 0)
        val le = Integer.reverseBytes(be)
        if (le == 0xFEEDFACF.toInt()) return Info(listOf(Integer.reverseBytes(be32(head, 4))), false)
        if (be == 0xCAFEBABE.toInt() || be == 0xCAFEBABF.toInt()) {
            val count = be32(head, 4)
            val record = if (be == 0xCAFEBABF.toInt()) 32 else 20
            if (count !in 1..30) return Info(emptyList(), false)
            val cpus = ArrayList<Int>()
            for (i in 0 until count) {
                val o = 8 + i * record
                if (o + 4 > length) break
                cpus += be32(head, o)
            }
            return Info(cpus, true)
        }
        return Info(emptyList(), false)
    }

    private fun be32(b: ByteArray, o: Int): Int =
        ((b[o].toInt() and 0xFF) shl 24) or ((b[o + 1].toInt() and 0xFF) shl 16) or
            ((b[o + 2].toInt() and 0xFF) shl 8) or (b[o + 3].toInt() and 0xFF)
}

/** One game found on disk. Paths are absolute; [problem] says why the bundle cannot be used, when it cannot. */
class MacBundle(
    val appDir: File,
    /** CFBundleIdentifier; for a bundle without one, "noid." + the .app's name (so it still has a stable key). */
    val bundleId: String,
    /**
     * CFBundleDisplayName; else CFBundleName unless it only repeats the executable's name (Stray: both are
     * "Stray-Mac-Shipping", a build target, not a title); else the .app's name without the extension.
     */
    val name: String,
    val version: String,
    val executable: File?,
    val arch: MachO.Info,
    val iconFile: File?,
    val engine: String,
    val store: String,
    /** Where the game looks for its files: the folder that holds the .app (Cyberpunk keeps archive/ there). */
    val dataRoot: File,
    val problem: String?,
)

object MacBundles {
    const val MAX_DEPTH = 4

    /**
     * Every *.app with Contents/Info.plist under [root], at most [maxDepth] levels below it ([root] itself may be the
     * .app). A bundle's own contents are not searched (a game's files are never listed), hidden folders and Android's
     * own folders are skipped. [cancelled] is polled between folders.
     */
    fun scan(root: File, maxDepth: Int = MAX_DEPTH, cancelled: () -> Boolean = { false }): List<MacBundle> {
        val out = ArrayList<MacBundle>()
        fun walk(dir: File, depth: Int) {
            if (cancelled()) return
            if (isAppDir(dir)) {
                inspect(dir)?.let { out += it }
                return
            }
            if (depth >= maxDepth) return
            val children = dir.listFiles() ?: return
            for (c in children.sortedBy { it.name.lowercase() }) {
                if (!c.isDirectory || c.name.startsWith(".")) continue
                if (depth == 0 && c.name.equals("Android", ignoreCase = true)) continue
                walk(c, depth + 1)
            }
        }
        walk(root, 0)
        return out
    }

    fun isAppDir(dir: File): Boolean =
        dir.isDirectory && dir.name.endsWith(".app", ignoreCase = true) && infoPlist(dir) != null

    private fun infoPlist(app: File): File? = child(child(app, "Contents"), "Info.plist")?.takeIf { it.isFile }

    /**
     * A file or folder of [dir] by name, the exact spelling first and then any case: the game was made for a
     * case-insensitive file system, and part of the phones' storage is case-sensitive.
     */
    fun child(dir: File?, name: String): File? {
        if (dir == null) return null
        val exact = File(dir, name)
        if (exact.exists()) return exact
        return dir.listFiles()?.firstOrNull { it.name.equals(name, ignoreCase = true) }
    }

    /** Reads one bundle. Null only when [app] has no readable Info.plist dictionary at all. */
    fun inspect(app: File): MacBundle? {
        val plistFile = infoPlist(app) ?: return null
        val plist = try {
            Plist.parseDict(plistFile.readBytes())
        } catch (_: Exception) {
            return null
        }
        fun str(key: String): String? = (plist[key] as? String)?.trim()?.takeIf { it.isNotEmpty() }

        val appName = app.name.let { if (it.length > 4) it.dropLast(4) else it }
        val contents = child(app, "Contents")
        val exeName = str("CFBundleExecutable")
        val exe = exeName?.let { child(child(contents, "MacOS"), it) }?.takeIf { it.isFile }
        val arch = exe?.let { MachO.probe(it) } ?: MachO.Info(emptyList(), false)
        val resources = child(contents, "Resources")
        val icon = str("CFBundleIconFile")?.let { n ->
            child(resources, n)?.takeIf { it.isFile } ?: child(resources, "$n.icns")?.takeIf { it.isFile }
        }
        val dataRoot = app.absoluteFile.parentFile ?: app
        val problem = when {
            exeName == null -> "Info.plist names no executable (CFBundleExecutable)"
            exe == null -> "the executable Contents/MacOS/$exeName is missing"
            !arch.isMachO -> "Contents/MacOS/$exeName is not a Mach-O executable"
            !arch.hasArm64 -> "the executable is ${arch.describe()} only: an Apple Silicon (arm64) build is needed"
            else -> null
        }
        return MacBundle(
            appDir = app.absoluteFile,
            bundleId = str("CFBundleIdentifier") ?: "noid.$appName",
            name = str("CFBundleDisplayName") ?: str("CFBundleName")?.takeIf { it != exeName } ?: appName,
            version = str("CFBundleShortVersionString") ?: str("CFBundleVersion") ?: "",
            executable = exe,
            arch = arch,
            iconFile = icon,
            engine = detectEngine(app, contents, dataRoot, exe),
            store = detectStore(contents, dataRoot, str("CFBundleIdentifier") ?: ""),
            dataRoot = dataRoot,
            problem = problem,
        )
    }

    /**
     * UE4: Contents/UE4/ (Lies of P, Stray); the version from the branch name in the executable. REDengine: archive/,
     * engine/ and r6/ next to the .app (Cyberpunk 2077). "" when neither is recognised.
     */
    private fun detectEngine(app: File, contents: File?, dataRoot: File, exe: File?): String {
        if (child(contents, "UE4")?.isDirectory == true) {
            val v = exe?.let { ueVersion(it) }
            return if (v != null) "UE $v" else "UE4"
        }
        if (child(contents, "UE")?.isDirectory == true) return "UE5"
        if (listOf("archive", "engine", "r6").all { child(dataRoot, it)?.isDirectory == true }) return "REDengine 4"
        return ""
    }

    /**
     * The engine version of an Unreal game from its executable: the branch name "UE4+Release-4.27" (Stray: UTF-16) or
     * the build path ".../UE4/Release-4.27/Engine/Source/..." (Lies of P: ASCII). The file is read once in 1 MiB
     * blocks (a 200 MiB executable takes about a second on a phone); null when no such string is found.
     */
    fun ueVersion(exe: File): String? = try {
        RandomAccessFile(exe, "r").use { ueVersionIn(it) }
    } catch (_: Exception) {
        null
    }

    private fun ueVersionIn(f: RandomAccessFile): String? {
        val block = ByteArray(1 shl 20)
        val keep = 64  // bytes carried over to the next block: a string across the border is still found whole
        val needle = "Release-".toByteArray(Charsets.US_ASCII)
        val version = Regex("^(\\d\\.\\d{1,2})")
        var carry = 0
        while (true) {
            val n = f.read(block, carry, block.size - carry)
            if (n <= 0) return null
            val len = carry + n
            for (wide in intArrayOf(1, 2)) {
                var i = indexOf(block, len, needle, wide, 0)
                while (i >= 0) {
                    val before = readChars(block, len, i - 4 * wide, 4, wide)
                    val after = readChars(block, len, i + needle.size * wide, 6, wide)
                    val m = version.find(after)
                    if (m != null && before in UE_PREFIXES) return m.groupValues[1]
                    i = indexOf(block, len, needle, wide, i + wide)
                }
            }
            if (len <= keep) return null
            System.arraycopy(block, len - keep, block, 0, keep)
            carry = keep
        }
    }

    private val UE_PREFIXES = setOf("UE4+", "UE4/", "UE5+", "UE5/")

    /** [needle] in [hay] as ASCII ([wide] 1) or UTF-16LE ([wide] 2), from [from]; -1 when absent. */
    private fun indexOf(hay: ByteArray, len: Int, needle: ByteArray, wide: Int, from: Int): Int {
        val last = len - needle.size * wide
        var i = from
        outer@ while (i <= last) {
            for (k in needle.indices) {
                if (hay[i + k * wide] != needle[k] || (wide == 2 && hay[i + k * 2 + 1] != 0.toByte())) {
                    i++
                    continue@outer
                }
            }
            return i
        }
        return -1
    }

    /** [count] characters at [at], ASCII or UTF-16LE; '?' for anything that is not printable ASCII or lies outside. */
    private fun readChars(hay: ByteArray, len: Int, at: Int, count: Int, wide: Int): String {
        val sb = StringBuilder()
        for (k in 0 until count) {
            val o = at + k * wide
            if (o < 0 || o + wide > len) {
                sb.append('?')
                continue
            }
            val c = hay[o].toInt() and 0xFF
            sb.append(if ((wide == 2 && hay[o + 1] != 0.toByte()) || c < 0x20 || c > 0x7E) '?' else c.toChar())
        }
        return sb.toString()
    }

    /**
     * GOG: goggame-*.info next to the .app or GOG Galaxy's library among the bundle's frameworks (Cyberpunk 2077:
     * libGalaxy.dylib), or a bundle id ending in ".gog". Steam: steam_appid.txt or the Steam API library (Lies of P:
     * libsteam_api.dylib). App Store: Contents/_MASReceipt. "" when none of them is there (Stray).
     */
    private fun detectStore(contents: File?, dataRoot: File, bundleId: String): String {
        val frameworks = (child(contents, "Frameworks")?.listFiles()?.map { it.name.lowercase() }.orEmpty()) +
            (child(contents, "MacOS")?.listFiles()?.map { it.name.lowercase() }.orEmpty())
        val beside = dataRoot.listFiles()?.map { it.name.lowercase() }.orEmpty()
        return when {
            child(contents, "_MASReceipt") != null -> "App Store"
            beside.any { it.startsWith("goggame-") && it.endsWith(".info") } ||
                frameworks.any { it.startsWith("libgalaxy") } || bundleId.endsWith(".gog") -> "GOG"
            beside.contains("steam_appid.txt") || frameworks.any { it.startsWith("libsteam_api") } -> "Steam"
            else -> ""
        }
    }
}
