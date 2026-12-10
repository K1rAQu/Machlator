<p align="center">
  <img src="android-app/src/main/res/mipmap-xxxhdpi/ic_launcher.png" width="128" alt="Machlator icon">
</p>

<h1 align="center">Machlator</h1>

<p align="center">
  Runs <b>native macOS games built for Apple silicon (arm64)</b> on Android phones with Snapdragon chips,<br>
  with no CPU emulation, no Wine and no virtual machine.
</p>

---

Mac games for Apple silicon and Android phones both run arm64 code, so Machlator loads the game's own Mach-O binaries
and runs them directly on the phone's CPU. Around them it provides only the part of macOS a game actually uses: the
Darwin system layer, the Objective-C runtime, the frameworks games call (Foundation, AppKit, GameController, IOKit,
CoreAudio and others) and **Metal on top of Vulkan**, with its own AIR → SPIR-V shader translator and a persistent
pipeline cache.

It is not a macOS emulator and not a virtual machine. There is no x86 emulation either: only games with an arm64 or
universal Mac build can run. **Intel-only Mac games will not start.** Anything a game asks for that is not implemented
is written to the log by name.

> **You need your own copy of each game, in its macOS version.** Machlator contains no game files and never will.
> Do not open issues asking for them, and do not attach them anywhere.

## Status

Early development. Developed and tested on a single phone: **OPPO K13 Turbo Pro** (Snapdragon 8s Gen 4, Adreno 825,
Android 16, 12 GB RAM, not rooted). Expect crashes, graphical errors, long first starts while shaders compile, heat,
and changes between versions.

## Games

| Game | Engine | Status | Notes |
| --- | --- | --- | --- |
| Cyberpunk 2077 (+ Phantom Liberty) | REDengine 4 | **Supported** | GOG macOS 2.5 build. Saves load, the world is playable. |
| Lies of P | Unreal Engine 4 | **Supported** | |
| Control | Northlight | **Supported** | |
| Sid Meier's Civilization VI | Firaxis (Aspyr port) | **Supported** | Steam macOS build 1.4.6. Single player: a new world is created and runs at about 60 fps. Online multiplayer **does not work** (the 2K server refuses the sign-in). Long games are not tested yet; memory is tight on 12 GB. |
| Stray | Unreal Engine 4 | Experimental | Starts, picture correct; still in testing. |
| Palworld | Unreal Engine 5 | Experimental | Starts; nearby objects and the player are not drawn yet. Online play needs Game Center and **does not work**. |
| Frostpunk 2 | Unreal Engine 5 | Experimental | Starts; only the interface is drawn, the world is black. |

"Supported" means the game is playable on the test phone, within the notes above. "Experimental" means it starts but has known problems.
Other arm64 Mac games may or may not start: there is no general compatibility yet. Reports with logs are welcome.

## Features

- **Game library.** Add a game from its folder, or install it from your own Mac disk image (`.dmg`, HFS+ or APFS); the
  launcher reads the bundle, icon, engine and store by itself.
- **Stores (experimental).** Sign in to **Steam**, **Epic Games** or **GOG** and download the Mac builds of games your
  account owns.
- **Steam for games.** Games that talk to Steam use Valve's own Steam client for Android arm64, downloaded on your
  phone from Valve's servers (never shipped in the APK).
- **Saves.** Export and import a game's saves as a `.zip`, and browse them in the system **Files** app (the
  "Machlator" location; read-only while a game is running).
- **Upscaling and frame generation.** The game's own MetalFX upscaler runs on Machlator's implementation, on **AMD
  FSR 3.1** or on **Snapdragon GSR**; output upscaling and a render-resolution setting; **LSFG** frame generation using
  the shaders from *your own* `Lossless.dll` (Lossless Scaling). FSR 4 is experimental (Debug tab).
- **Per-game settings.** Graphics, upscaler, FPS limit, CPU cores, memory budget and controls are kept per game.
- **Controls.** An on-screen layout editor (gamepad, keyboard and mouse, or mixed, per game), gyro aiming, and USB /
  Bluetooth controllers.
- **Custom Vulkan drivers.** Install Mesa **Turnip** or Qualcomm driver packages (adrenotools `.zip`) from the launcher.
- **In-game overlay.** HUD (FPS, temperatures, CPU / GPU / RAM load) and live settings.
- English, Ukrainian and Russian interface.

## Requirements

**Phone**

- Android 12 or newer (API 31+), 64-bit ARM (arm64-v8a). No root needed.
- A Snapdragon SoC with an **Adreno 7xx or 8xx** GPU and Vulkan 1.3. Adreno 825 (Snapdragon 8s Gen 4) is the only
  tested GPU. Mali, Xclipse and PowerVR have not been tried and are not expected to work.
- RAM: 12 GB is the only tested size. 8 GB phones may run lighter games; big games can be closed by the system for
  lack of memory.
- Free storage for the games, plus room for the shader cache (several GB for large games).

**GPU driver**

- Qualcomm's own driver works. Mesa Turnip builds can be installed per game from the launcher and are sometimes faster
  or fix rendering problems, sometimes the opposite. If a game misbehaves, try the other driver and say which one you
  used when you report it.

**Games** (yours)

- The **macOS** version of the game, with an arm64 (Apple silicon) or universal binary.
- Either a Mac disk image (`.dmg`), the installed game folder (the folder with the `.app`) copied to the phone, or a
  download from a store where your account owns the game.

## Install and update

1. Download `Machlator-<version>.apk` from the [Releases](../../releases) page and install it. Android will ask to allow
   installs from your browser or file manager.
2. Open Machlator and grant **All files access** when asked: the runtime needs it to read game files and write logs.
3. Add a game: tap **+** in the library and choose a game folder or a `.dmg`, or sign in to a store and download one.
4. Tap the game, then **Start**. The first start compiles a large number of shaders and can take several minutes. Later
   starts reuse the cache.

**Updating:** install the new APK over the old one. Your games, saves and settings stay. Every release is signed with
the same key; if Android refuses to update (a build from somewhere else), back up your saves before uninstalling.

## Logs and bug reports

Each start writes a log named `machlator_<date>.log` into the `logs` folder next to the game. The game's screen in the
launcher (the **Logs** tab) shows the latest log and can share it.

To report a bug, open an [issue](../../issues/new/choose) and attach:

- the game, its version and where it came from (store, `.dmg`, folder);
- what you did and what happened;
- **the log file** of that start. It already names the Machlator version, the phone, its processor, GPU and driver.

Never attach game files.

## Building

The APK is built with `python tools/build_apk.py` (or `build.bat` / `build.sh`). It needs Python 3.9+; the JDK, the
Kotlin compiler and the Android SDK / NDK are found on the machine or downloaded into `.deps/`. Every build increases
`versionCode` / `versionName`. The result is `work/Machlator.apk`.

## Credits

Machlator grew out of [CyPort-Android](https://github.com/K1rAQu/CyPort-Android), which runs Cyberpunk 2077 the same
way and was guided by [Thijs2004/CyPort](https://github.com/Thijs2004/CyPort) (MIT). Most of the code is written by an
AI coding assistant (Claude by Anthropic) under the author's direction; every build is tested on a real phone.

## Licence

Machlator's own code is released under the [MIT licence](LICENSE). The APK also contains third-party code under other
licences, among them the LSFG frame-generation engine (**GPL-3.0**), built as a separate library that is loaded only
when LSFG is on. [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) lists every component with its licence; the APK
carries the same texts.

## Disclaimer

Machlator is an unofficial fan project. It is not affiliated with, endorsed by, or supported by Apple, Valve, Epic
Games, GOG, Qualcomm, AMD, Google, or the developers and publishers of any game. Game titles, *Steam*, *Epic Games*,
*GOG*, *Metal*, *macOS* and *Apple silicon* are trademarks of their respective owners.

- Machlator contains **no game code or assets**. It is meant for people who own their games and want to play them on
  their own device.
- **Copy protection and ownership checks are not bypassed.** A game checks its licence itself, as it does on a Mac.
- The store sign-ins are experimental. These stores' terms do not provide for third-party clients, so using them is at
  your own risk. Passwords are typed only into the stores' own sign-in; the launcher keeps only the token the store
  issues, until you sign out.
- Use at your own risk: games can make the phone very hot, and custom GPU drivers can be unstable.

---

## По-русски

Machlator запускает **нативные macOS-игры для Apple silicon (arm64)** на Android-смартфонах со Snapdragon. Код с обеих
сторон arm64, поэтому эмуляции процессора нет, Wine и виртуальной машины тоже. Рантайм загружает Mach-O игры и даёт ту
часть macOS, которой игра реально пользуется: Darwin, Objective-C, нужные фреймворки и Metal поверх Vulkan со своим
переводчиком шейдеров. Игры только под Intel не запустятся.

- **Игры.** Поддерживаются Cyberpunk 2077, Lies of P, Control и Sid Meier's Civilization VI (версия Steam, одиночная
  игра; сетевая пока не работает: сервер 2K отклоняет вход). Экспериментально: Stray (тестируется), Palworld (не
  рисуются ближние объекты; сетевая игра требует Game Center и не работает), Frostpunk 2 (виден только интерфейс).
- **Требования.** Android 12+, Snapdragon с Adreno 7xx/8xx и Vulkan 1.3, root не нужен. Проверено на одном телефоне:
  OPPO K13 Turbo Pro (Snapdragon 8s Gen 4, Adreno 825, Android 16, 12 ГБ).
- **Установка.** APK со страницы Releases, доступ ко всем файлам, игра из папки, образа `.dmg` или магазина (Steam,
  Epic, GOG — экспериментально). Обновление — новый APK поверх старого, игры и сохранения остаются.
- **Ошибки.** Создайте issue: игра, что произошло и **файл лога** `machlator_<дата>.log` из папки `logs` рядом с
  игрой. Версия приложения, телефон, процессор, GPU и драйвер в логе уже записаны.
- **Игры должны быть ваши.** Файлов игр в проекте нет, защита от копирования и проверки владения не обходятся.
  Проект неофициальный и не связан с Apple, Valve, Epic, GOG и издателями игр.
- **Как это сделано.** Большую часть кода пишет ИИ-ассистент (Claude от Anthropic) под руководством автора; каждая
  сборка проверяется на реальном телефоне.
