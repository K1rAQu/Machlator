package com.K1rAQu.Machlator

/**
 * What the launcher does differently for a game with a runtime game profile (runtime/profiles/<id>; its id is
 * [GameEntry.profileId]). Every such check is here: the rest of the launcher asks these questions and names no game.
 * Before 0.4.14 the ids were repeated in ControlModel, GameGraphics, OverlayModel and MachlatorJni, and checked in place.
 */
object GameProfiles {
    const val CP2077 = "cp2077"
    const val PALWORLD = "palworld"
    const val POE = "pathofexile"

    /** A keyboard-and-mouse template of its own (ControlModel.KBM_CP2077), offered next to the general ones. */
    fun hasOwnKeyboardLayout(id: String?): Boolean = id == CP2077

    /** Groups of engine variables in "Game graphics" (GameGraphics; Cyberpunk 2077's presets, Palworld's view distance). */
    fun hasGraphicsGroups(id: String?): Boolean = id == CP2077 || id == PALWORLD

    /** The note on the game's page that the graphics groups are switched in the game (Cyberpunk 2077's presets). */
    fun hasGraphicsPresetsNote(id: String?): Boolean = id == CP2077

    /** The crowd density setting (GameGraphics.applyPopulation). */
    fun hasPopulation(id: String?): Boolean = id == CP2077

    /** The game's own FSR 3 frame generation menu on its page. */
    fun hasGameFrameGeneration(id: String?): Boolean = id == CP2077

    /** A switch between the game's own gamepad controls and the runtime's pad-as-mouse (Path of Exile). */
    fun hasOwnGamepadSwitch(id: String?): Boolean = id == POE

    /** The in-game "Game graphics" page holds this profile's own settings and is named "Game profile" / "Profile". */
    fun graphicsPageIsProfile(id: String?): Boolean = id == POE

    /** Its "Memory for the game" setting, with its own text; up to 0.4.12 it was the only game with one (a global one). */
    fun hasOwnMemoryText(id: String?): Boolean = id == CP2077

    /** The global "Memory for the game" of 0.4.12 and older was this profile's: carried over into its per-game setting. */
    fun inheritsGlobalMemorySetting(id: String?): Boolean = id == CP2077

    /** Games whose hero walks after the cursor: the pad-as-mouse scheme starts as WALK (by bundle id). */
    fun walksAfterCursor(bundleId: String): Boolean = bundleId.startsWith("com.GGG.PathOfExile", ignoreCase = true)
}
