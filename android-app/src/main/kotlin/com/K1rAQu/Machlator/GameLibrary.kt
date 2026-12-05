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
) {
    enum class Verdict { SUPPORTED, TRY, BROKEN, MISSING }

    fun verdict(): Verdict = when {
        !File(appDir).isDirectory -> Verdict.MISSING
        problem.isNotEmpty() -> Verdict.BROKEN
        profileId.isNotEmpty() -> Verdict.SUPPORTED
        else -> Verdict.TRY
    }

    fun toJson(): JSONObject = JSONObject()
        .put("id", id).put("name", name).put("version", version).put("appDir", appDir).put("exePath", exePath)
        .put("dataRoot", dataRoot).put("engine", engine).put("store", store).put("arch", arch).put("problem", problem)
        .put("profileId", profileId).put("exeSize", exeSize).put("exeMtime", exeMtime).put("plistMtime", plistMtime)
        .put("updated", updated)

    fun copy(updated: Boolean): GameEntry = GameEntry(id, name, version, appDir, exePath, dataRoot, engine, store, arch,
        problem, profileId, exeSize, exeMtime, plistMtime, updated)

    companion object {
        fun fromJson(o: JSONObject): GameEntry = GameEntry(
            o.getString("id"), o.optString("name"), o.optString("version"), o.getString("appDir"), o.optString("exePath"),
            o.optString("dataRoot"), o.optString("engine"), o.optString("store"), o.optString("arch"), o.optString("problem"),
            o.optString("profileId"), o.optLong("exeSize"), o.optLong("exeMtime"), o.optLong("plistMtime"),
            o.optBoolean("updated"),
        )

        fun fromBundle(b: MacBundle, updated: Boolean = false): GameEntry {
            val plist = MacBundles.child(MacBundles.child(b.appDir, "Contents"), "Info.plist")
            return GameEntry(
                id = b.bundleId, name = b.name, version = b.version, appDir = b.appDir.absolutePath,
                exePath = b.executable?.absolutePath ?: "", dataRoot = b.dataRoot.absolutePath, engine = b.engine,
                store = b.store, arch = b.arch.describe(), problem = b.problem ?: "",
                profileId = GameLibrary.profileFor(b.bundleId),
                exeSize = b.executable?.length() ?: 0L, exeMtime = b.executable?.lastModified() ?: 0L,
                plistMtime = plist?.lastModified() ?: 0L, updated = updated,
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

    fun load(ctx: Context): List<GameEntry> {
        val f = listFile(ctx)
        if (!f.isFile) return emptyList()
        return try {
            val arr = JSONArray(f.readText())
            (0 until arr.length()).map { GameEntry.fromJson(arr.getJSONObject(it)) }
        } catch (_: Exception) {
            emptyList()
        }
    }

    private fun save(ctx: Context, games: List<GameEntry>) {
        val tmp = File(libraryDir(ctx), "games.json.tmp")
        tmp.writeText(JSONArray(games.map { it.toJson() }).toString(1))
        tmp.renameTo(listFile(ctx))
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

    /** The runtime's profile id for a bundle id, "" for none (also when the native library cannot be loaded here). */
    fun profileFor(bundleId: String): String = try {
        MachlatorJni.nativeProfileForBundle(bundleId)
    } catch (_: Throwable) {
        ""
    }

    /** Adds a game or replaces the entry with the same bundle id; its icon is copied out of the bundle's .icns. */
    fun add(ctx: Context, bundle: MacBundle): GameEntry {
        val entry = GameEntry.fromBundle(bundle)
        save(ctx, load(ctx).filter { it.id != entry.id } + entry)
        extractIcon(ctx, bundle)
        return entry
    }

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

    /** Takes a game out of the library; with [deleteData] also its settings and caches. The game's files stay. */
    fun remove(ctx: Context, id: String, deleteData: Boolean) {
        save(ctx, load(ctx).filter { it.id != id })
        iconFile(ctx, id).delete()
        if (deleteData) {
            gameDir(ctx, id).deleteRecursively()
            ctx.deleteSharedPreferences(prefsName(id))
        }
        if (current?.id == id) current = null
    }

    fun clearUpdated(ctx: Context, id: String) {
        val games = load(ctx)
        if (games.any { it.id == id && it.updated }) save(ctx, games.map { if (it.id == id) it.copy(updated = false) else it })
    }

    /**
     * Looks at every game's folder again (off the UI thread): a bundle whose Info.plist or executable changed is read
     * again and marked as updated when its version or executable differs. A missing folder is left in the list (the
     * tile says so): the storage may only be unmounted. Returns the list as it is now.
     */
    fun refresh(ctx: Context): List<GameEntry> {
        val games = load(ctx)
        if (!Environment.isExternalStorageManager()) return games
        var changed = false
        val out = games.map { e ->
            val app = File(e.appDir)
            if (!app.isDirectory) return@map e
            val plist = MacBundles.child(MacBundles.child(app, "Contents"), "Info.plist")
            val exe = File(e.exePath)
            val same = plist != null && plist.lastModified() == e.plistMtime &&
                (e.exePath.isEmpty() || (exe.length() == e.exeSize && exe.lastModified() == e.exeMtime)) &&
                e.profileId == profileFor(e.id)
            if (same) return@map e
            val b = MacBundles.inspect(app) ?: return@map e
            changed = true
            val differs = b.version != e.version || (b.executable?.length() ?: 0L) != e.exeSize
            if (differs) extractIcon(ctx, b)
            GameEntry.fromBundle(b, updated = e.updated || differs)
        }
        if (changed) save(ctx, out)
        return out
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
