// PC test of the in-game overlay's model (OverlayModel.kt): the sections and what stands in each, what needs a
// restart, the choices of the upscaler, frame generation and HUD selects, the panel's own settings and their keys, the two-tap confirmation, the swipe that shuts
// the sheet, the implementations of the game's MetalFX upscaler (MtlfxUpscaler.kt) and when they are offered
// (MetalFxProbe.kt). Compiled with those files by run_overlay_test.py; no Android class is involved.
package com.K1rAQu.Machlator

import kotlin.system.exitProcess

/** The launcher's tr() lives in L10n.kt (Android); the test can read either language. */
var russian = false
fun tr(en: String, ru: String, @Suppress("UNUSED_PARAMETER") uk: String? = null): String = if (russian) ru else en

private var failed = 0
private var passed = 0

private fun check(ok: Boolean, what: String) {
    if (ok) passed++ else {
        failed++
        println("FAIL: $what")
    }
}

private fun <T> eq(got: T, want: T, what: String) = check(got == want, "$what: got $got, want $want")

private val CP2077 = OverlayFacts(profileId = "cp2077", frameGenLaunched = true, renderWidth = 1920, renderHeight = 1080,
    driver = "libvulkan_freedreno.so", gameRamMb = 16384, version = "0.1.107", logPath = "/sdcard/x/machlator.log", gameName = "Cyberpunk 2077",
    mfxKnown = true, mfxUpscaler = true, mfxFrameGen = true)
private val OTHER = OverlayFacts(profileId = "", frameGenLaunched = false, renderWidth = 2400, renderHeight = 1080)

private fun testCatalogue() {
    val ids = OverlayModel.ITEMS.map { it.id }
    eq(ids.size, ids.toSet().size, "every block has its own id")
    for (id in OverlayModel.LEGACY_IDS) check(id in ids, "nothing the old panel offered is lost: $id")
    // Every section of a full run has something in it, and the order on the rail is the order of the enum.
    eq(OverlayModel.sections(CP2077), OverlaySection.values().toList(), "a game with a profile has every section")
    for (s in OverlaySection.values()) check(OverlayModel.items(s, CP2077).isNotEmpty(), "section $s is not empty")
    // The engine's presets belong to the game they were measured in.
    check(OverlaySection.GAME_GRAPHICS !in OverlayModel.sections(OTHER), "another game has no engine presets")
    // Path of Exile's profile is about its controller support: the page has that switch alone and its own name.
    val poe = OverlayFacts(profileId = GameProfiles.POE)
    eq(OverlayModel.items(OverlaySection.GAME_GRAPHICS, poe).map { it.id }, listOf("own_gamepad"), "Path of Exile's profile page")
    eq(OverlayModel.ITEMS.first { it.id == "own_gamepad" }.apply(poe), OverlayApply.LIVE, "its switch works while the game runs")
    check(OverlayModel.items(OverlaySection.GAME_GRAPHICS, CP2077).none { it.id == "own_gamepad" }, "another profile does not have it")
    for (ru in listOf(false, true)) {
        russian = ru
        check(OverlayModel.title(OverlaySection.GAME_GRAPHICS, poe) != OverlayModel.title(OverlaySection.GAME_GRAPHICS, CP2077), "the page is named after the profile")
        check(OverlayModel.railTitle(OverlaySection.GAME_GRAPHICS, poe).length <= 10, "its name on the rail is short")
    }
    russian = false
    check(OverlayModel.items(OverlaySection.CONTROLS, OTHER).any { it.id == "pad_mode" }, "every game has the choice of what a controller is")
    eq(OverlayModel.sections(OTHER).first(), OverlaySection.GAME, "the panel opens on the game page")
    eq(OverlayModel.sections(OTHER).last(), OverlaySection.DEBUG, "debug is the last section")
    // 2026-12-10: the way back and out are the rail's buttons, the HUD is on the game page, nothing is offered twice.
    val ids0 = OverlayModel.ITEMS.map { it.id }
    check("resume" !in ids0 && "quit" !in ids0, "back to the game and quit are rail buttons, not page items")
    check(ids0.none { it.startsWith("quick_") }, "no quick copies of other pages' settings")
    eq(ids0.count { it == "fps_limit" }, 1, "the frame limit once")
    eq(ids0.indexOf("screen_rate"), ids0.indexOf("fps_limit") + 1, "the screen rate for the game stands under the frame limit")
    val game = OverlayModel.items(OverlaySection.GAME, OTHER).map { it.id }
    eq(game.first(), "hud_mode", "the HUD's mode opens the game page")
    // Service things are on the debug page and nowhere else.
    eq(OverlayModel.ITEMS.first { it.id == "frame_probe" }.section, OverlaySection.DEBUG, "the frame probe is a debug thing")
    eq(OverlayModel.ITEMS.first { it.id == "hud_pipelines" }.section, OverlaySection.DEBUG, "the HUD's pipelines are switched in debug")
    check(OverlayModel.items(OverlaySection.GAME, CP2077).none { it.id == "frame_probe" }, "and is not among the game's actions")
    // The run's facts live in Debug → This run only.
    check(ids0.none { it in listOf("game_ram", "driver", "resolution") }, "no separate fact blocks")
    // 0.2.26: the frame probe is a debugging tool, offered only while the launcher's debug mode is on.
    check(OverlayModel.items(OverlaySection.DEBUG, OTHER).none { it.id == "frame_probe" }, "no frame probe outside debug mode")
    check(OverlayModel.ITEMS.filter { it.id == "wait_for_shaders" }.all { it.section == OverlaySection.DEBUG } &&
        OverlayModel.items(OverlaySection.DEBUG, OTHER).none { it.id == "wait_for_shaders" } &&
        OverlayModel.items(OverlaySection.DEBUG, OverlayFacts(debugMode = true)).any { it.id == "wait_for_shaders" },
        "waiting for shader compiles is offered in debug mode only")
    check(OverlayModel.items(OverlaySection.DEBUG, OverlayFacts(debugMode = true)).any { it.id == "frame_probe" }, "frame probe in debug mode")
    // The upscaler row is always there (MetalFX's implementation or FSR 1 / SGSR 1); the generator only with MetalFX FG.
    val pic = { f: OverlayFacts -> OverlayModel.items(OverlaySection.PICTURE, f).map { it.id } }
    check("upscaler" in pic(OTHER) && "upscaler" in pic(OverlayFacts(mfxKnown = true, mfxUpscaler = true)), "the upscaler row always")
    check("game_fg" !in pic(OTHER), "no generator choice while the game's MetalFX is unknown")
    check("game_fg" !in pic(OverlayFacts(mfxKnown = true, mfxUpscaler = true)), "no generator choice without MetalFX frame generation")
    check("game_fg" in pic(OverlayFacts(mfxKnown = true, mfxFrameGen = true)), "the generator choice with it")
    check("frame_gen" in pic(OTHER) && "widescreen" in pic(OTHER), "frame generation and the aspect are always there")
}

private fun testChoices() {
    val mfx = OverlayFacts(mfxKnown = true, mfxUpscaler = true, frameGenLaunched = true)
    val plain = OverlayFacts(mfxKnown = true)
    // Spatial upscalers only where MetalFX is not.
    check(!OverlayModel.spatialUpscalers(mfx), "a MetalFX game chooses MetalFX's implementation")
    check(OverlayModel.spatialUpscalers(plain), "another game gets FSR 1 / SGSR 1")
    // 2026-12-14: an engine's MetalFX code in the files is not enough, the game must have run it; the first pass seen in
    // a run brings the choices while the panel is in use.
    val named = OverlayFacts(mfxKnown = true, mfxNamed = true, frameGenLaunched = true)
    check(OverlayModel.spatialUpscalers(named), "MetalFX only named in the files: FSR 1 / SGSR 1")
    eq(OverlayModel.frameGenChoices(named), listOf(FrameGenChoice.OFF, FrameGenChoice.LSFG), "and no FSR 3.1 frame generation")
    eq(OverlayModel.frameGenChoice(2, true, named), FrameGenChoice.LSFG, "a saved FSR 3.1 reads as LSFG until then")
    named.mfxUpscaler = true
    check(!OverlayModel.spatialUpscalers(named), "once it ran: MetalFX's implementation")
    eq(OverlayModel.frameGenChoice(2, true, named), FrameGenChoice.FSR, "and the saved FSR 3.1 is back")
    // Frame generation: FSR 3.1 only with a MetalFX upscaler; LSFG greyed out without a Lossless.dll.
    eq(OverlayModel.frameGenChoices(mfx), listOf(FrameGenChoice.OFF, FrameGenChoice.LSFG, FrameGenChoice.FSR), "all three with MetalFX")
    eq(OverlayModel.frameGenChoices(plain), listOf(FrameGenChoice.OFF, FrameGenChoice.LSFG), "no FSR 3.1 without MetalFX")
    check(OverlayModel.frameGenEnabled(FrameGenChoice.LSFG, mfx), "LSFG with a Lossless.dll")
    check(!OverlayModel.frameGenEnabled(FrameGenChoice.LSFG, plain), "LSFG greyed out without one")
    check(OverlayModel.frameGenEnabled(FrameGenChoice.OFF, plain) && OverlayModel.frameGenEnabled(FrameGenChoice.FSR, mfx), "off and FSR always")
    eq(OverlayModel.frameGenChoice(0, true, mfx), FrameGenChoice.OFF, "multiplier 0 is off")
    eq(OverlayModel.frameGenChoice(2, true, mfx), FrameGenChoice.FSR, "FSR engine reads as FSR")
    eq(OverlayModel.frameGenChoice(2, true, plain), FrameGenChoice.LSFG, "an FSR this game cannot run reads as LSFG")
    eq(OverlayModel.frameGenChoice(3, false, mfx), FrameGenChoice.LSFG, "the LSFG engine")
    // The HUD's one button: off → compact → detailed → off.
    eq(OverlayModel.nextHudMode(0), 1, "off → compact")
    eq(OverlayModel.nextHudMode(1), 2, "compact → detailed")
    eq(OverlayModel.nextHudMode(2), 0, "detailed → off")
    eq(OverlayModel.nextHudMode(7), 0, "a log mode steps back to off")
}

private fun testMtlfxUpscaler() {
    eq(MtlfxUpscaler.choices(false).map { MtlfxUpscaler.label(it) }, listOf("FSR 3.1", "SGSR 2"), "FSR 3.1 first, no upscaler of the port's own")
    eq(MtlfxUpscaler.choices(true).map { MtlfxUpscaler.label(it) }, listOf("FSR 3.1", "SGSR 2", "FSR 4"), "FSR 4 in debug mode")
    // The stored ids are the runtime's and stay what they were.
    eq(listOf(MtlfxUpscaler.SGSR2, MtlfxUpscaler.FSR3, MtlfxUpscaler.FSR4), listOf(1, 2, 3), "the runtime's ids")
    eq(MtlfxUpscaler.stored(null), MtlfxUpscaler.FSR3, "nothing stored: FSR 3.1")
    eq(MtlfxUpscaler.stored(0), MtlfxUpscaler.FSR3, "the port's own upscaler, no longer offered: FSR 3.1")
    eq(MtlfxUpscaler.stored(1), MtlfxUpscaler.SGSR2, "a stored SGSR 2 stays")
    eq(MtlfxUpscaler.stored(9), MtlfxUpscaler.FSR3, "an unknown id: FSR 3.1")
    eq(MtlfxUpscaler.inUse(MtlfxUpscaler.FSR4, false), MtlfxUpscaler.FSR3, "FSR 4 outside debug mode runs as FSR 3.1")
    eq(MtlfxUpscaler.inUse(MtlfxUpscaler.FSR4, true), MtlfxUpscaler.FSR4, "and as itself in debug mode")
    for (debug in listOf(false, true)) for (saved in -1..4) {
        check(MtlfxUpscaler.inUse(MtlfxUpscaler.stored(saved), debug) in MtlfxUpscaler.choices(debug), "what runs ($saved, $debug) is a choice on screen")
    }
}

private fun testMetalFxRun() {
    val dir = java.io.File(System.getProperty("java.io.tmpdir"), "mlr_metalfx_${System.nanoTime()}")
    check(!MetalFxProbe.hasRun(dir), "a game without a data folder has not run MetalFX")
    MetalFxProbe.noteRun(dir)
    check(MetalFxProbe.hasRun(dir), "the first run is kept")
    MetalFxProbe.noteRun(dir)
    check(MetalFxProbe.hasRun(dir), "a second note changes nothing")
    dir.deleteRecursively()
    // The names in the files are searched across the read buffer's borders.
    val text = ByteArray((4 shl 20) + 64) { 'x'.code.toByte() }
    val name = "MTLFXTemporalScaler".toByteArray()
    System.arraycopy(name, 0, text, (4 shl 20) + 10, name.size)
    eq(MetalFxProbe.search(text.inputStream(), true, true), true to false, "the scaler's name, and no interpolator")
}

private fun testApply() {
    fun apply(id: String, f: OverlayFacts) = OverlayModel.ITEMS.first { it.id == id }.apply(f)
    eq(apply("upscaler", OTHER), OverlayApply.LIVE, "the upscaler switches while the game runs")
    eq(apply("widescreen", OTHER), OverlayApply.MAYBE_NEXT_START, "widescreen may need a restart")
    eq(apply("screen_rate", OTHER), OverlayApply.NEXT_START, "the game reads its screen's rate at its start")
    eq(apply("frame_gen", CP2077), OverlayApply.LIVE, "frame generation is live when the run got a Lossless.dll")
    eq(apply("frame_gen", OTHER), OverlayApply.LIVE, "and without one too: the built-in FSR 3.1 engine needs no file")
    eq(apply("frame_gen", OverlayFacts(warmupRun = true)), OverlayApply.NEXT_START, "the warm-up run shows no game")
    eq(OverlayModel.applyLabel(OverlayApply.LIVE), "", "a live setting carries no mark")
    for (a in listOf(OverlayApply.MAYBE_NEXT_START, OverlayApply.NEXT_START)) {
        check(OverlayModel.applyLabel(a).isNotEmpty(), "$a is marked")
        check(OverlayModel.applyLabel(a).contains("restart"), "$a says restart")
    }
    russian = true
    eq(OverlayModel.applyLabel(OverlayApply.NEXT_START), "после перезапуска", "the mark in Russian")
    for (s in OverlaySection.values()) {
        check(OverlayModel.title(s).isNotEmpty() && OverlayModel.railTitle(s).isNotEmpty(), "section $s has its names")
        check(OverlayModel.railTitle(s).length <= 10, "the rail's name of $s is one short word (${OverlayModel.railTitle(s)})")
        check(OverlayModel.title(s).none { it.isLetter() && it.isUpperCase() && it != OverlayModel.title(s).first() },
            "the title of $s is in sentence case")
    }
    russian = false
}

private fun testTexts() {
    eq(OverlayModel.resolutionText(1920, 1080), "1920×1080 (16:9)", "a 16:9 size is named")
    eq(OverlayModel.resolutionText(2400, 1080), "2400×1080 (20.0:9)", "a wide size names its width in ninths")
    eq(OverlayModel.resolutionText(1024, 768), "1024×768 (4:3)", "a 4:3 size is named")
    eq(OverlayModel.resolutionText(0, 0), "—", "no size is a dash")
    eq(OverlayModel.pictureLine(IntArray(7)), null, "nothing is said before the first frame")
    eq(OverlayModel.pictureLine(intArrayOf(0, 1576, 720, 1576, 720, 0, 0)), "Now: frame 1576×720, stretched by the phone.",
        "no upscaler, a game whose scene cannot be told")
    eq(OverlayModel.pictureLine(intArrayOf(1, 1576, 720, 2362, 1080, 1576, 720)), "Now: scene 1576×720, frame 1576×720, FSR 1 → 2362×1080.",
        "FSR 1 runs")
    eq(OverlayModel.pictureLine(intArrayOf(2, 1576, 720, 2362, 1080, 1056, 480)), "Now: scene 1056×480, frame 1576×720, SGSR 1 → 2362×1080. " +
        "The game itself draws the scene smaller: its dynamic resolution or its own upscaler.", "the game's own scaling is named")
    eq(OverlayModel.pictureLine(intArrayOf(0, 1280, 720, 1920, 1080, 0, 0)), "Now: frame 1280×720, plain stretching → 1920×1080.",
        "an enlargement without an upscaler")
    russian = true
    eq(OverlayModel.pictureLine(intArrayOf(0, 1576, 720, 1576, 720, 1576, 720)), "Сейчас: сцена 1576×720, кадр 1576×720, растягивает телефон.",
        "in Russian")
    russian = false
    eq(OverlayModel.sentenceCase("ULTRA"), "Ultra", "a preset stored in capitals reads in sentence case")
    eq(OverlayModel.sentenceCase("ВЫКЛ"), "Выкл", "in Russian too")
    eq(OverlayModel.sentenceCase("FSR 3.1"), "Fsr 3.1", "capitals only: lowered")
    eq(OverlayModel.sentenceCase("Medium"), "Medium", "a label already in sentence case is left alone")
    eq(OverlayModel.sentenceCase(""), "", "an empty label stays empty")
}

private fun testPrefs() {
    // A settings file from before the overlay had settings: the old behaviour (no pause, the right edge).
    val old = OverlayPrefs().apply { read { null } }
    check(!old.pauseOnOpen && !old.leftSide, "without keys: no pause, the panel at the right")
    val p = OverlayPrefs()
    p.pauseOnOpen = true
    p.leftSide = true
    val file = HashMap<String, String>()
    p.write { k, v -> file[k] = v }
    eq(file[OverlayPrefs.K_PAUSE], "true", "the pause is written under its key")
    eq(file[OverlayPrefs.K_SIDE], "left", "the side is written under its key")
    eq(file.size, 2, "two keys and no more")
    val back = OverlayPrefs().apply { read { file[it] } }
    check(back.pauseOnOpen && back.leftSide, "written and read back")
    val odd = OverlayPrefs().apply { read { if (it == OverlayPrefs.K_SIDE) " LEFT " else "yes" } }
    check(!odd.pauseOnOpen && !odd.leftSide, "values this build does not know read as the defaults")
    check(OverlayPrefs.K_PAUSE.startsWith("overlay_") && OverlayPrefs.K_SIDE.startsWith("overlay_"), "the keys cannot meet another setting's")
}

private fun testState() {
    val all = OverlayModel.sections(CP2077)
    val few = OverlayModel.sections(OTHER)
    val s = OverlayState()
    eq(s.current(all), OverlaySection.GAME, "a new game starts on the game page")
    eq(s.select(OverlaySection.GAME_GRAPHICS, all), OverlaySection.GAME_GRAPHICS, "a section is chosen")
    eq(s.current(all), OverlaySection.GAME_GRAPHICS, "and remembered")
    eq(s.current(few), OverlaySection.GAME, "a section this run does not have falls back to the first")
    eq(s.select(OverlaySection.GAME_GRAPHICS, few), OverlaySection.GAME, "and cannot be chosen")
    eq(s.select(OverlaySection.CONTROLS, few), OverlaySection.CONTROLS, "another one can")
    eq(s.current(emptyList()), OverlaySection.GAME, "no sections at all: still an answer")
    check("frame_probe" !in s.unfolded, "debug blocks start folded")
    s.fold("frame_probe", true)
    s.fold("upscaler", true)
    check("frame_probe" in s.unfolded && "upscaler" in s.unfolded, "what was unfolded is remembered")
    s.fold("frame_probe", false)
    check("frame_probe" !in s.unfolded && "upscaler" in s.unfolded, "and what was folded again")
}

private fun testConfirm() {
    val c = ConfirmTap(3000L)
    check(!c.armed(0L), "not armed at first")
    check(!c.tap(1000L), "the first tap only arms")
    check(c.armed(2000L), "armed for a while")
    check(c.tap(3999L), "a second tap in time confirms")
    check(!c.armed(4000L), "and disarms")
    check(!c.tap(5000L), "armed again")
    check(!c.armed(8000L), "the arming runs out")
    check(!c.tap(8000L), "a late second tap only arms again")
    check(c.tap(8001L), "and the next one confirms")
    val r = ConfirmTap(3000L)
    check(!r.tap(100L), "armed")
    r.reset()
    check(!r.armed(200L) && !r.tap(300L), "a reset disarms: the next tap only arms")
    // A clock that went backwards (never on elapsedRealtime, but the rule must not confirm by accident).
    check(!c.tap(9000L), "armed")
    check(!c.tap(100L), "a tap from before the arming does not confirm")
}

private fun testGesture() {
    val slop = 24f
    // The sheet at the right edge leaves to the right.
    check(!OverlayGesture.starts(40f, 0f, slop, 1f), "a small move is not a drag yet (a slider gets to take its own)")
    check(OverlayGesture.starts(60f, 10f, slop, 1f), "a clear move towards the edge starts the drag")
    check(!OverlayGesture.starts(-60f, 0f, slop, 1f), "a move away from the edge does not")
    check(!OverlayGesture.starts(60f, 50f, slop, 1f), "a diagonal move is the page's scroll")
    check(OverlayGesture.starts(-60f, 5f, slop, -1f), "a sheet at the left edge leaves to the left")
    check(!OverlayGesture.starts(60f, 5f, slop, -1f), "and not to the right")
    eq(OverlayGesture.offset(120f, 1f, 800f), 120f, "the sheet follows the finger")
    eq(OverlayGesture.offset(-50f, 1f, 800f), 0f, "never inwards of its open place")
    eq(OverlayGesture.offset(2000f, 1f, 800f), 800f, "never past its closed place")
    eq(OverlayGesture.offset(-120f, -1f, 800f), 120f, "the same at the left edge")
    val fling = 2000f
    check(!OverlayGesture.closes(100f, 0f, 800f, fling), "let go near its place: it springs back")
    check(OverlayGesture.closes(300f, 0f, 800f, fling), "let go a third out: it shuts")
    check(OverlayGesture.closes(40f, 2500f, 800f, fling), "a flick towards the edge shuts it from anywhere")
    check(!OverlayGesture.closes(500f, -2500f, 800f, fling), "a flick back keeps it open however far out it was")
    // The sheet leaves the game in view: never the whole screen of a phone held sideways.
    for (w in listOf(640, 720, 800, 854, 915, 1000, 1280)) {
        val sheet = OverlayGesture.sheetWidthDp(w)
        check(sheet <= w * 0.56f, "a $w dp wide screen keeps the game in view (sheet $sheet dp)")
        check(sheet >= 300, "and the sheet is wide enough to use ($sheet dp)")
    }
    eq(OverlayGesture.sheetWidthDp(1280), 704, "a tablet gets a wider sheet, room for two columns")
    check(OverlayGesture.sheetWidthDp(1280) - 96 >= OverlayModel.TWO_COLUMNS_DP, "and its page splits in two")
    check(OverlayGesture.sheetWidthDp(915) < OverlayModel.TWO_COLUMNS_DP, "a phone's page stays one column")
    eq(OverlayGesture.sheetWidthDp(280), 280, "a tiny screen: no wider than the screen")
}

fun main() {
    testCatalogue()
    testApply()
    testChoices()
    testMtlfxUpscaler()
    testMetalFxRun()
    testTexts()
    testPrefs()
    testState()
    testConfirm()
    testGesture()
    println("overlay test: $passed checks passed, $failed failed")
    if (failed > 0) exitProcess(1)
}
