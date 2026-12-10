package com.K1rAQu.Machlator

import android.content.Context
import android.os.Environment
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/**
 * One game of the library: what [MacBundles.inspect] read from its .app when it was added or last changed. The key is
 * the bundle id (CFBundleIdentifier); the game's settings and caches in the app's own storage are filed under it.
 */
class GameEntry(
    val id: String,
    val name: String,
    val version: String,
    val appDir: String,
    val exePath: String,
    /** The folder that holds the .app: the game's working directory, and where its logs folder goes. */
    val dataRoot: String,
    val engine: String,
    val store: String,
    val arch: String,
    /** Why the bundle cannot be started (no executable, x86_64 only ...), in English; "" when nothing is wrong. */
    val problem: String,
    /** The runtime's game profile for this bundle id (runtime/game/game_profile.hpp), "" when there is none. */
    val profileId: String,
    val exeSize: Long,
    val exeMtime: Long,
    val plistMtime: Long,
    /** The game changed on disk (another version or executable) since the player last opened it. */
    val updated: Boolean = false,
    /** The wrapper the bundle's files show ("eON", "Cider", "Wine"; [WrapperCheck]), "" for none. */
    val wrapper: String = "",
    /** Which checks the entry was read with ([GameLibrary.CHECKS]); an entry of older checks is read again. */
    val checks: Int = 0,
    /** Who put the game's files on the phone: "steam" / "gog" (the Store tab), "dmg" (a disk image); "" = the player. */
    val installedBy: String = "",
    /** The folder that installation made for this game (all of it is the game's); "" when the player added the game. */
    val installDir: String = "",
    /**
     * A game run from a PC over the local network (NetHosts.kt, runtime/vfs): the paired PC's id, its shared folder
     * and the game folder (the one holding the .app) inside it. "" for a game on the phone. [appDir], [exePath] and
     * [dataRoot] of such a game point into its local mirror, files/games/<id>/netcache/tree.
     */
    val netHost: String = "",
    val netRoot: String = "",
    val netBase: String = "",
    /**
     * The game's name in the store it was installed from (Steam, GOG, Epic), "" for none. When set, it is [name]: the
     * bundle's own names are often short or a build target ("DDLC", "fm", "DeadIsland2"); the store's is the title.
     */
    val storeTitle: String = "",
    /**
     * The store's own id of the game it installed (Steam app id, GOG product id, Epic app name), "" for none. With
     * [installedBy] and [installDir] it says which store tab shows the game as installed (0.2.17: the tabs matched by
     * folder name only, so a game installed from one store showed as installed in every store that lists it).
     */
    val storeAppId: String = "",
    /** The bundle's launch script as [LaunchScript] read it: arguments, "KEY=VALUE" variables, working folder. */
    val launchArgs: List<String> = emptyList(),
    val launchEnv: List<String> = emptyList(),
    val launchCwd: String = "",
    /** [problem] in Russian ("" when there is none, or for an entry read before 0.2.91: English then shows). */
    val problemRu: String = "",
    /** [problem] in Ukrainian, the same way. */
    val problemUk: String = "",
) {
    val isNet: Boolean get() = netHost.isNotEmpty()

    /** [problem] for the player, in the interface language. */
    fun shownProblem(): String = when {
        wrapper.isNotEmpty() -> tr("A Windows game in a $wrapper wrapper (eON, Cider or Wine): Machlator will not run it.",
            "Windows-игра в обёртке $wrapper (eON, Cider или Wine): Machlator её не запустит.",
            "Windows-гра в обгортці $wrapper (eON, Cider або Wine): Machlator її не запустить.")
        L10n.russian && problemRu.isNotEmpty() -> problemRu
        L10n.ukrainian && problemUk.isNotEmpty() -> problemUk
        else -> problem
    }

    enum class Verdict { SUPPORTED, TRY, BROKEN, MISSING }

    /**
     * SUPPORTED only for a game the player confirmed playable ([GameLibrary.CONFIRMED]). A profile alone does not make a
     * game supported: Palworld's (2026-12-07) holds only diagnostics, and the game is not playable yet.
     */
    fun verdict(): Verdict = when {
        !File(appDir).isDirectory -> Verdict.MISSING
        problem.isNotEmpty() -> Verdict.BROKEN
        GameLibrary.isConfirmed(this) -> Verdict.SUPPORTED
        else -> Verdict.TRY
    }

    fun toJson(): JSONObject = JSONObject()
        .put("id", id).put("name", name).put("version", version).put("appDir", appDir).put("exePath", exePath)
        .put("dataRoot", dataRoot).put("engine", engine).put("store", store).put("arch", arch).put("problem", problem)
        .put("profileId", profileId).put("exeSize", exeSize).put("exeMtime", exeMtime).put("plistMtime", plistMtime)
        .put("updated", updated).put("wrapper", wrapper).put("checks", checks)
        .put("installedBy", installedBy).put("installDir", installDir)
        .put("netHost", netHost).put("netRoot", netRoot).put("netBase", netBase).put("storeTitle", storeTitle)
        .put("storeAppId", storeAppId).put("launchArgs", JSONArray(launchArgs)).put("launchEnv", JSONArray(launchEnv))
        .put("launchCwd", launchCwd).put("problemRu", problemRu).put("problemUk", problemUk)

    fun copy(updated: Boolean): GameEntry = GameEntry(id, name, version, appDir, exePath, dataRoot, engine, store, arch,
        problem, profileId, exeSize, exeMtime, plistMtime, updated, wrapper, checks, installedBy, installDir,
        netHost, netRoot, netBase, storeTitle, storeAppId, launchArgs, launchEnv, launchCwd, problemRu, problemUk)

    /** The entry with the store's id of the game ([storeAppId]). */
    fun withStoreAppId(appId: String): GameEntry = GameEntry(id, name, version, appDir, exePath, dataRoot, engine, store,
        arch, problem, profileId, exeSize, exeMtime, plistMtime, updated, wrapper, checks, installedBy, installDir,
        netHost, netRoot, netBase, storeTitle, appId, launchArgs, launchEnv, launchCwd, problemRu, problemUk)

    /** The entry named as the store names the game ([storeTitle]). */
    fun withStoreTitle(title: String): GameEntry = GameEntry(id, title, version, appDir, exePath, dataRoot, engine, store,
        arch, problem, profileId, exeSize, exeMtime, plistMtime, updated, wrapper, checks, installedBy, installDir,
        netHost, netRoot, netBase, title, storeAppId, launchArgs, launchEnv, launchCwd, problemRu, problemUk)

    companion object {
        fun fromJson(o: JSONObject): GameEntry = GameEntry(
            o.getString("id"), o.optString("name"), o.optString("version"), o.getString("appDir"), o.optString("exePath"),
            o.optString("dataRoot"), o.optString("engine"), o.optString("store"), o.optString("arch"), o.optString("problem"),
            o.optString("profileId"), o.optLong("exeSize"), o.optLong("exeMtime"), o.optLong("plistMtime"),
            o.optBoolean("updated"), o.optString("wrapper"), o.optInt("checks"),
            o.optString("installedBy"), o.optString("installDir"),
            o.optString("netHost"), o.optString("netRoot"), o.optString("netBase"),
            o.optString("storeTitle"),
            o.optString("storeAppId"),
            strings(o.optJSONArray("launchArgs")), strings(o.optJSONArray("launchEnv")), o.optString("launchCwd"),
            o.optString("problemRu"), o.optString("problemUk"),
        )

        private fun strings(a: JSONArray?): List<String> = if (a == null) emptyList() else (0 until a.length()).map { a.optString(it) }

        fun fromBundle(b: MacBundle, updated: Boolean = false, installedBy: String = "", installDir: String = "",
                       netHost: String = "", netRoot: String = "", netBase: String = "", storeTitle: String = "",
                       storeAppId: String = ""): GameEntry {
            val plist = MacBundles.child(MacBundles.child(b.appDir, "Contents"), "Info.plist")
            return GameEntry(
                id = b.bundleId, name = storeTitle.ifEmpty { b.name }, version = b.version, appDir = b.appDir.absolutePath,
                exePath = b.executable?.absolutePath ?: "", dataRoot = b.dataRoot.absolutePath, engine = b.engine,
                store = b.store, arch = b.arch.describe(), problem = b.problem ?: "",
                profileId = GameLibrary.profileFor(b.bundleId),
                exeSize = b.executable?.length() ?: 0L, exeMtime = b.executable?.lastModified() ?: 0L,
                plistMtime = plist?.lastModified() ?: 0L, updated = updated,
                wrapper = b.wrapper?.kind ?: "", checks = GameLibrary.CHECKS,
                installedBy = installedBy, installDir = installDir,
                netHost = netHost, netRoot = netRoot, netBase = netBase, storeTitle = storeTitle,
                storeAppId = storeAppId,
                launchArgs = b.launch?.args ?: emptyList(),
                launchEnv = b.launch?.env?.map { (k, v) -> "$k=$v" } ?: emptyList(),
                launchCwd = b.launch?.workDir ?: "",
                problemRu = b.problemRu ?: "",
                problemUk = b.problemUk ?: "",
            )
        }
    }
}

/**
 * The games the player added, and where each game's own data lives in the app's storage:
 *
 *   files/library/games.json            the list
 *   files/library/icons/<id>.png        the icon taken from the bundle's .icns (the player's own file, never shipped)
 *   files/games/<id>/                   settings of this game (preferences "game_<id>", live settings, control layout)
 *   files/games/<id>/data/              the runtime's folder for it: HOME, shader and pipeline caches, served configs
 *
 * Both processes (launcher and ":game") read it; only the launcher writes it. The game a screen works on is
 * [current]: MainActivity and GameActivity set it from their intent before anything reads a setting.
 */
object GameLibrary {
    /** Bundle id of Cyberpunk 2077 (GOG): the game the single-game builds up to 0.1.1 were for (see [migrateLegacy]). */
    const val CP2077_ID = "com.cdprojektred.cyberpunk.gog"
    private const val KEY_LAST_GAME = "last_game_id"
    /**
     * 1: the wrapper check (eON, Cider, Wine) was added to the reading of a bundle. 2: launch scripts (0.2.17).
     * 3: Aspyr Game Guide launchers: the executable is the one GameGuide names (Civilization VI, 2026-12-10).
     * 4: the reason a bundle cannot run is also kept in Russian (0.2.91). 5: and in Ukrainian (0.2.95).
     * 6: a small launcher that starts a program of a nested bundle: that program is the executable (Valheim, 2026-12-10).
     */
    const val CHECKS = 6

    @Volatile
    var current: GameEntry? = null
        private set

    private fun libraryDir(ctx: Context): File = File(ctx.filesDir, "library").apply { mkdirs() }
    private fun listFile(ctx: Context): File = File(libraryDir(ctx), "games.json")

    /** A bundle id as a file name: letters, digits, '.', '-' and '_' stay, anything else becomes '_'. */
    fun safeId(id: String): String = id.map { if (it.isLetterOrDigit() || it == '.' || it == '-' || it == '_') it else '_' }
        .joinToString("").ifEmpty { "_" }

    fun iconFile(ctx: Context, id: String): File = File(File(libraryDir(ctx), "icons").apply { mkdirs() }, safeId(id) + ".png")
    fun gameDir(ctx: Context, id: String): File = File(File(ctx.filesDir, "games"), safeId(id)).apply { mkdirs() }
    fun dataDir(ctx: Context, id: String): File = File(gameDir(ctx, id), "data")
    fun prefsName(id: String): String = "game_" + safeId(id)

    /** Folder of the current game's settings files; the app's files folder when no game is selected (never in use). */
    fun currentDir(ctx: Context): File = current?.let { gameDir(ctx, it.id) } ?: ctx.filesDir

    /** The list before the last change; read when games.json is damaged. */
    private fun backupFile(ctx: Context): File = File(libraryDir(ctx), "games.json.bak")

    /** The entries of a list file; null when it is not a list at all. One entry that cannot be read costs only itself. */
    private fun parse(f: File): List<GameEntry>? {
        val arr = try { JSONArray(f.readText()) } catch (_: Exception) { return null }
        return (0 until arr.length()).mapNotNull { i ->
            runCatching { GameEntry.fromJson(arr.getJSONObject(i)) }
                .onFailure { StoreLog.i("MLR_STORE", "library: entry $i of ${f.name} cannot be read: $it") }.getOrNull()
        }
    }

    /**
     * The games of the library. A damaged list is not an empty one: the list before the last change is used instead,
     * and the damaged file is kept beside it (games.json.damaged) before anything writes over it.
     */
    fun load(ctx: Context): List<GameEntry> {
        val f = listFile(ctx)
        val bak = backupFile(ctx)
        if (!f.isFile) return emptyList()
        parse(f)?.let { return it }
        val kept = File(libraryDir(ctx), "games.json.damaged")
        if (!kept.exists() || kept.lastModified() < f.lastModified()) runCatching { f.copyTo(kept, overwrite = true) }
        val old = if (bak.isFile) parse(bak) else null
        StoreLog.i("MLR_STORE", "library: games.json (${f.length()} bytes) is damaged; " +
            if (old != null) "the list before the last change is used: ${old.size} games" else "there is no earlier list")
        return old ?: emptyList()
    }

    /** Writes the list. Only from inside [edit]: two changes at once would lose one of them. */
    private fun save(ctx: Context, games: List<GameEntry>) {
        val f = listFile(ctx)
        // The backup is made of a list that can be read, never of a damaged one.
        if (f.isFile && parse(f) != null) {
            val b = File(libraryDir(ctx), "games.json.bak.tmp")
            runCatching { f.copyTo(b, overwrite = true); b.renameTo(backupFile(ctx)) }
        }
        val tmp = File(libraryDir(ctx), "games.json.tmp")
        java.io.FileOutputStream(tmp).use { it.write(JSONArray(games.map { e -> e.toJson() }).toString(1).toByteArray()); it.fd.sync() }
        if (!tmp.renameTo(f)) throw java.io.IOException("games.json could not be replaced")
    }

    /** One change of the list at a time: read, change, written. [change] is quick (it also runs on the UI thread). */
    private fun edit(ctx: Context, change: (List<GameEntry>) -> List<GameEntry>): List<GameEntry> = synchronized(this) {
        val games = load(ctx)
        val out = change(games)
        if (out !== games) save(ctx, out)
        out
    }

    fun find(ctx: Context, id: String?): GameEntry? = if (id.isNullOrEmpty()) null else load(ctx).firstOrNull { it.id == id }

    /** Makes [id] the game this process works on (and the one the launcher reopens). Null when it is not in the library. */
    fun select(ctx: Context, id: String?): GameEntry? {
        val e = find(ctx, id)
        current = e
        if (e != null) {
            ctx.getSharedPreferences(LogStorage.PREFS_NAME, Context.MODE_PRIVATE).edit().putString(KEY_LAST_GAME, e.id).apply()
        }
        return e
    }

    fun lastGameId(ctx: Context): String? =
        ctx.getSharedPreferences(LogStorage.PREFS_NAME, Context.MODE_PRIVATE).getString(KEY_LAST_GAME, null)

    /**
     * Games the player confirmed playable on the phone (2026-12-07: Cyberpunk 2077, Lies of P, Control), by bundle id;
     * Cyberpunk 2077 also by its profile (its bundle id differs between builds). Others are shown as experimental.
     */
    val CONFIRMED: Set<String> = setOf(
        "com.cdprojektred.Cyberpunk2077",
        "com.neowiz.game.lop",          // Lies of P
        "com.remedygames.control-ue",   // Control Ultimate Edition
    )

    fun isConfirmed(e: GameEntry): Boolean = e.id in CONFIRMED || e.profileId == MachlatorJni.PROFILE_CP2077

    /** The runtime's profile id for a bundle id, "" for none (also when the native library cannot be loaded here). */
    fun profileFor(bundleId: String): String = try {
        MachlatorJni.nativeProfileForBundle(bundleId)
    } catch (_: Throwable) {
        ""
    }

    /**
     * Adds a game or replaces the entry with the same bundle id; its icon is copied out of the bundle's .icns.
     * [installedBy] / [installDir]: set when Machlator itself installed the game (Store tab, disk image) into a folder of
     * its own; when not given, what the entry of the same .app said is kept.
     */
    fun add(ctx: Context, bundle: MacBundle, installedBy: String = "", installDir: String = "", storeTitle: String = "",
            storeAppId: String = ""): GameEntry {
        val old = load(ctx).firstOrNull { it.id == bundle.bundleId && it.appDir == bundle.appDir.absolutePath }
        val entry = if (installedBy.isNotEmpty()) GameEntry.fromBundle(bundle, installedBy = installedBy, installDir = installDir,
                        storeTitle = storeTitle.trim(), storeAppId = storeAppId)
                    else GameEntry.fromBundle(bundle, installedBy = old?.installedBy ?: "", installDir = old?.installDir ?: "",
                        storeTitle = old?.storeTitle ?: "", storeAppId = old?.storeAppId ?: "")
        bundle.wrapper?.let { StoreLog.i("MLR_STORE", "library: ${bundle.name} is a Windows game in a wrapper: ${it.describe()}") }
        edit(ctx) { games -> games.filter { it.id != entry.id } + entry }
        extractIcon(ctx, bundle)
        return entry
    }

    /**
     * Adds a game that stays on a PC ([NetAddUi]): [bundle] is read from its mirror (files/games/<id>/netcache/tree),
     * which holds the bundle's Info.plist, executables and icons by then.
     */
    fun addNet(ctx: Context, bundle: MacBundle, hostId: String, root: String, base: String): GameEntry {
        val entry = GameEntry.fromBundle(bundle, netHost = hostId, netRoot = root, netBase = base)
        edit(ctx) { games -> games.filter { it.id != entry.id } + entry }
        extractIcon(ctx, bundle)
        return entry
    }

    /** files/games/<id>/netcache: the mirror of a game run from a PC and its block cache. */
    fun netCacheDir(ctx: Context, id: String): File = File(gameDir(ctx, id), "netcache")
    fun netTreeDir(ctx: Context, id: String): File = File(netCacheDir(ctx, id), "tree")
    /** files/games/<id>/overlay: every file such a game writes into its own folder (the PC's copy is never changed). */
    fun overlayDir(ctx: Context, id: String): File = File(gameDir(ctx, id), "overlay")

    private fun extractIcon(ctx: Context, bundle: MacBundle) {
        val out = iconFile(ctx, bundle.bundleId)
        val icns = bundle.iconFile
        // .icns files run to a few MiB (Lies of P: 2.8); anything far larger is not an icon.
        val pic = if (icns != null && icns.length() in 1..(32L shl 20)) {
            runCatching { Icns.bestPng(icns.readBytes(), 512) }.getOrNull()
        } else {
            null
        }
        if (pic != null) out.writeBytes(pic.png) else out.delete()
    }

    /** The game's saves: the runtime's HOME for it (macOS ~/Library/Application Support and the like live there). */
    fun savesDir(ctx: Context, id: String): File = File(dataDir(ctx, id), "home")

    /**
     * Takes a game out of the library; with [deleteData] also its settings and caches, and with [deleteSaves] as well
     * its saves ([savesDir]; kept otherwise). The game's own files are not touched here ([GameRemoval] deletes those).
     */
    fun remove(ctx: Context, id: String, deleteData: Boolean, deleteSaves: Boolean = false) {
        val wasNet = load(ctx).any { it.id == id && it.isNet }
        edit(ctx) { games -> games.filter { it.id != id } }
        iconFile(ctx, id).delete()
        // A game from a PC: its mirror, block cache and overlay go with the entry (the PC's files are never touched).
        // Off the calling (UI) thread: the mirror holds every file name of the game.
        if (wasNet) {
            val cache = File(File(File(ctx.filesDir, "games"), safeId(id)), "netcache")
            val overlay = File(File(File(ctx.filesDir, "games"), safeId(id)), "overlay")
            Thread({
                GameRemoval.deleteTree(cache)
                GameRemoval.deleteTree(overlay)
            }, "mlr-net-remove").start()
        }
        if (deleteData) deleteOwnData(ctx, id, deleteSaves)
        if (current?.id == id) current = null
    }

    /** Machlator's settings and caches of a game; its saves only with [deleteSaves]. */
    fun deleteOwnData(ctx: Context, id: String, deleteSaves: Boolean) {
        val dir = File(File(ctx.filesDir, "games"), safeId(id))  // not gameDir(): that would make it
        if (deleteSaves) {
            GameRemoval.deleteTree(dir)
        } else {
            val data = File(dir, "data")
            val saves = File(data, "home")
            dir.listFiles()?.forEach { if (it.name != data.name) GameRemoval.deleteTree(it) }
            // The automatic backups taken before a save import (SavesUi.backupDir) are saves too.
            data.listFiles()?.forEach { if (it.name != saves.name && it.name != "save_backups") GameRemoval.deleteTree(it) }
            // An empty saves folder is no saves at all: nothing is left behind then.
            if (saves.list().isNullOrEmpty()) GameRemoval.deleteTree(dir)
        }
        ctx.deleteSharedPreferences(prefsName(id))
        SavesDocumentsProvider.notifyRoots(ctx)  // the Files app: free space, and the game's folder is gone
    }

    fun clearUpdated(ctx: Context, id: String) {
        edit(ctx) { games ->
            if (games.none { it.id == id && it.updated }) games
            else games.map { if (it.id == id) it.copy(updated = false) else it }
        }
    }

    /**
     * Looks at every game's folder again (off the UI thread): a bundle whose Info.plist or executable changed is read
     * again and marked as updated when its version or executable differs. A missing folder is left in the list (the
     * tile says so): the storage may only be unmounted. Returns the list as it is now.
     */
    fun refresh(ctx: Context): List<GameEntry> {
        applyStoreTitles(ctx)
        val games = load(ctx)
        if (!Environment.isExternalStorageManager()) return games
        // The bundles are read without the lock (seconds); what was found goes into the list as it is by then, so a
        // game added, removed or opened meanwhile is not undone.
        class Read(val of: GameEntry, val bundle: MacBundle, val differs: Boolean)
        val read = games.mapNotNull { e ->
            // A game from a PC: its mirror is brought up to date when it starts (runtime/vfs), not here — an
            // executable that changed on the PC is an empty sparse file in the mirror until then.
            if (e.isNet) return@mapNotNull null
            val app = File(e.appDir)
            if (!app.isDirectory) return@mapNotNull null
            val plist = MacBundles.child(MacBundles.child(app, "Contents"), "Info.plist")
            val exe = File(e.exePath)
            val same = plist != null && plist.lastModified() == e.plistMtime &&
                (e.exePath.isEmpty() || (exe.length() == e.exeSize && exe.lastModified() == e.exeMtime)) &&
                e.profileId == profileFor(e.id) && e.checks == CHECKS
            if (same) return@mapNotNull null
            val b = MacBundles.inspect(app) ?: return@mapNotNull null
            b.wrapper?.let { StoreLog.i("MLR_STORE", "library: ${b.name} is a Windows game in a wrapper: ${it.describe()}") }
            // An entry read with older checks may now name another executable (CHECKS 3): not an update of the game.
            val differs = b.version != e.version || (e.checks == CHECKS && (b.executable?.length() ?: 0L) != e.exeSize)
            if (differs) extractIcon(ctx, b)
            Read(e, b, differs)
        }
        if (read.isEmpty()) return load(ctx)
        return edit(ctx) { now ->
            now.map { e ->
                val r = read.firstOrNull { it.of.id == e.id && it.of.appDir == e.appDir && it.of.exeMtime == e.exeMtime &&
                    it.of.plistMtime == e.plistMtime && it.of.checks == e.checks } ?: return@map e
                GameEntry.fromBundle(r.bundle, updated = e.updated || r.differs, installedBy = e.installedBy, installDir = e.installDir,
                    storeTitle = e.storeTitle, storeAppId = e.storeAppId)
            }
        }
    }

    fun storeRecs(games: List<GameEntry>): List<StoreInstalls.Rec> =
        games.map { StoreInstalls.Rec(it.installedBy, it.storeAppId, it.installDir, it.appDir) }

    /**
     * 0.2.17 migration: entries [store] installed before store ids were kept get the id of the game whose folder they
     * are ([StoreInstalls.migrate]; [candidates] = the store's games: id and folder). Only the list is written; no
     * game file is touched. Returns the list as it is now.
     */
    @Synchronized
    fun migrateStoreAppIds(ctx: Context, store: String, candidates: List<Pair<String, String>>): List<GameEntry> {
        val games = load(ctx)
        val ids = StoreInstalls.migrate(storeRecs(games), store, candidates)
        if (ids.isEmpty()) return games
        val out = games.mapIndexed { i, e -> ids[i]?.let { e.withStoreAppId(it) } ?: e }
        runCatching { save(ctx, out) }.onFailure { StoreLog.i("MLR_STORE", "library: store ids not saved: $it"); return games }
        StoreLog.i("MLR_STORE", "library: $store ids of earlier installations: " +
            ids.entries.joinToString("; ") { (i, id) -> "${games[i].name} -> $id" })
        return out
    }

    /** The stores whose installations carry the store's title ([GameEntry.storeTitle]). */
    private val TITLED_STORES = setOf("steam", "gog", "epic")

    /**
     * Names the games installed from a store as that store names them now (its cached list; a store whose list is
     * not loaded in this process changes nothing). Only an installation that holds one game of the library: a folder
     * the store filled with several .app bundles keeps the bundles' own names. Returns whether anything changed.
     * Called after a store's list was read and whenever the library is looked at again.
     */
    @Synchronized
    fun applyStoreTitles(ctx: Context): Boolean {
        val games = load(ctx)
        val perDir = games.filter { it.installDir.isNotEmpty() }.groupingBy { it.installDir }.eachCount()
        val renamed = ArrayList<String>()
        val out = games.map { e ->
            if (e.installedBy !in TITLED_STORES || e.installDir.isEmpty() || perDir[e.installDir] != 1) return@map e
            val title = runCatching { storeTitleOf(ctx, e) }.getOrNull()?.trim().orEmpty()
            if (title.isEmpty() || (title == e.storeTitle && title == e.name)) return@map e
            renamed += "${e.name} -> $title"
            e.withStoreTitle(title)
        }
        if (renamed.isEmpty()) return false
        runCatching { save(ctx, out) }.onFailure { StoreLog.i("MLR_STORE", "library: store titles not saved: $it"); return false }
        StoreLog.i("MLR_STORE", "library: named as the store names them: ${renamed.joinToString("; ")}")
        return true
    }

    /** The store's title of a game it installed, from the store's cached list; null when the list does not name it. */
    private fun storeTitleOf(ctx: Context, e: GameEntry): String? {
        val dir = File(e.installDir).absolutePath
        val parent = File(e.installDir).parentFile ?: return null
        fun at(title: String, fallback: String) = StoreJob.folderFor(parent, title, fallback).absolutePath == dir
        return when (e.installedBy) {
            "epic" -> {
                // The store kept which app it installed into which folder.
                val app = EpicStore.installedFor(ctx, e.appDir)?.appName
                val g = EpicStore.games.firstOrNull { it.appName == app } ?: EpicStore.games.firstOrNull { at(it.title, "Epic ${it.appName}") }
                // A title that is only the app's code name (the catalog did not answer) is no better than the bundle's.
                g?.title?.takeIf { it != g.appName }
            }
            "steam" -> SteamStore.games.firstOrNull { at(it.name, "Steam ${it.appId}") }?.name
            "gog" -> GogStore.games.firstOrNull { at(it.title, "GOG ${it.id}") }?.title
            else -> null
        }
    }

    /**
     * One-time move of a single-game installation (Machlator 0.1.0 / 0.1.1) into the library: Cyberpunk 2077 from the
     * folder that build was pointed at becomes the first game, and its settings, control layout and caches
     * (files/cp2077_data: ~850 MiB of translated shaders) are moved under its bundle id instead of being rebuilt.
     * Does nothing once the library file exists or while the game folder cannot be read.
     */
    fun migrateLegacy(ctx: Context) {
        if (listFile(ctx).isFile || !Environment.isExternalStorageManager()) return
        val old = ctx.getSharedPreferences(LogStorage.PREFS_NAME, Context.MODE_PRIVATE)
        val legacyData = File(ctx.filesDir, "cp2077_data")
        val root = File(old.getString(LogStorage.KEY_GAME_ROOT, null)?.trim()?.takeIf { it.isNotEmpty() }
            ?: LogStorage.DEFAULT_GAME_ROOT)
        val app = MacBundles.child(root, "Cyberpunk2077.app")
        val bundle = app?.takeIf { MacBundles.isAppDir(it) }?.let { MacBundles.inspect(it) }
        if (bundle == null) {
            // Nothing to carry over on a fresh installation; the empty list marks the migration as done.
            if (!legacyData.exists() && old.all.isEmpty()) save(ctx, emptyList())
            return
        }
        val entry = add(ctx, bundle)
        val dir = gameDir(ctx, entry.id)
        // Lossless.dll is the player's file for every game: out of the game's data folder first.
        val lsfg = File(legacyData, "lsfg")
        if (lsfg.isDirectory && !sharedLsfgDir(ctx).exists()) lsfg.renameTo(sharedLsfgDir(ctx))
        if (legacyData.isDirectory && !dataDir(ctx, entry.id).exists()) legacyData.renameTo(dataDir(ctx, entry.id))
        for (name in listOf("live_settings.properties", "controls_layout.properties")) {
            val f = File(ctx.filesDir, name)
            if (f.isFile && !File(dir, name).exists()) f.renameTo(File(dir, name))
        }
        val game = ctx.getSharedPreferences(prefsName(entry.id), Context.MODE_PRIVATE)
        if (game.all.isEmpty()) {
            val ed = game.edit()
            for ((k, v) in old.all) {
                when (v) {
                    is String -> ed.putString(k, v)
                    is Int -> ed.putInt(k, v)
                    is Boolean -> ed.putBoolean(k, v)
                    is Long -> ed.putLong(k, v)
                    is Float -> ed.putFloat(k, v)
                }
            }
            ed.apply()
        }
    }

    /** The player's Lossless.dll (LSFG frame generation), one copy for all games. */
    fun sharedLsfgDir(ctx: Context): File = File(ctx.filesDir, "lsfg")
}
