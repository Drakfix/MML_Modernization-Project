<p align="center">
  <img src="art/icon/android_432.png" alt="Mega Man Legends Modernization Project logo" width="160">
</p>

<h1 align="center">Mega Man Legends Modernization Project</h1>

<p align="center">
  <a href="https://recomplauncher.com/game/mml-modernization-project"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>
  <a href="https://quiverlauncher.com/apps/mega-man-legends-mml-modernization-project"><img alt="Mega Man Legends Modernization Project on Quiver Launcher" src="art/readme/quiver-badge.png" height="48"></a>
</p>

![Mega Man running at a Reaverbot boss inside a ruin, in widescreen](art/readme/screens/boss-fight.jpg)

A modernization project for the 2001 PC port of Mega Man Legends, for Windows and Android, with
an experimental Linux version. It replaces the game's renderer, input and timing with modern
versions and adds true widescreen, 60 fps, modern controls and an in-game settings menu.

The project works with your own copy of the game. It contains no game assets: the game's data,
music and voices always come from your copy. It does include a translation of the game's
program code (see [How it works](#how-it-works)), which only runs with the files of your own
copy.

**Current version: 0.9.20 beta.** What changed in each version is listed in the
[release notes](../../releases). The 0.1 releases are kept on the
[`legacy-0.1`](../../tree/legacy-0.1) branch and are no longer maintained.

## Download

| Platform | Download | Install |
|----------|----------|---------|
| Windows 10 / 11 | `MML-Setup.exe`, or `MML-<version>-windows-x64.zip` (portable) | [Windows](#installation-on-windows), [RecompLauncher](#installation-with-recomplauncher) |
| Android 9 or newer | `MML-<version>-android-arm64.apk` | [Android](#installation-on-android), [RecompLauncher](#installation-with-recomplauncher) |
| Linux (experimental) | `mml-linux-<version>-x86_64.tar.gz` | [Linux](#installation-on-linux-experimental), [RecompLauncher](#installation-with-recomplauncher) |

## Features

<table>
  <tr>
    <td width="33%" valign="top">
      <img src="art/readme/thumbs/shooter.jpg" alt="Shooter combat style hitting a Reaverbot"><br>
      <b>Shooter style</b><br>
      <sub>Over the shoulder, free aim, crosshair.</sub>
    </td>
    <td width="33%" valign="top">
      <img src="art/readme/thumbs/lockon.jpg" alt="Adventure combat style, shooting while locked on"><br>
      <b>Adventure style</b><br>
      <sub>Lock on and circle the target while firing.</sub>
    </td>
    <td width="33%" valign="top">
      <img src="art/readme/thumbs/skates.jpg" alt="Jet Skates down an Uptown avenue"><br>
      <b>Jet Skates on RB</b><br>
      <sub>No start-up pause, analog speed, jumps.</sub>
    </td>
  </tr>
  <tr>
    <td width="33%" valign="top">
      <img src="art/readme/thumbs/boat.jpg" alt="A boat shooting section at Lake Jyun"><br>
      <b>Boat sections</b><br>
      <sub>Modern controls, crosshair, zoom on LT.</sub>
    </td>
    <td width="33%" valign="top">
      <img src="art/readme/thumbs/textures.jpg" alt="Test HD textures on Mega Man and the Flutter"><br>
      <b>HD texture packs</b><br>
      <sub>Any texture, any size. Packs not included.</sub>
    </td>
    <td width="33%" valign="top">
      <img src="art/readme/thumbs/crt.jpg" alt="A CRT shader preset at full size"><br>
      <b>Shader presets</b><br>
      <sub>RetroArch CRT and more, on every platform.</sub>
    </td>
  </tr>
  <tr>
    <td width="33%" valign="top">
      <img src="art/readme/thumbs/distance.jpg" alt="Outside City Hall with fog turned off"><br>
      <b>Draw distance</b><br>
      <sub>Terrain twice as far, fog reduced or off.</sub>
    </td>
    <td width="33%" valign="top">
      <img src="art/readme/thumbs/settings.jpg" alt="The in-game settings menu over Downtown"><br>
      <b>In-game settings</b><br>
      <sub>F1 or Back + Start, applied while playing.</sub>
    </td>
    <td width="33%" valign="top">
      <img src="art/readme/thumbs/startmenu.jpg" alt="The start menu on its Display page"><br>
      <b>Start menu</b><br>
      <sub>Every setting, the game import, updates.</sub>
    </td>
  </tr>
  <!-- Languages tile (to add): art/readme/thumbs/subtitles.jpg (480x270)
  <tr>
    <td width="33%" valign="top">
      <img src="art/readme/thumbs/subtitles.jpg" alt="A cutscene with English subtitles over the Japanese voices"><br>
      <b>Rockman DASH and subtitles</b><br>
      <sub>The Japanese version, English subtitles, Japanese voices.</sub>
    </td>
  </tr>
  -->
</table>

**60 fps.** The same recording at 30 fps on the left, as in the original, and 60 fps on the
right. The game still runs at 30 and the renderer draws a frame in between.

https://github.com/user-attachments/assets/22fb5782-7eae-485a-ae4f-bc2d960174fd

**Widescreen.** The same spot outside City Hall with the original 4:3 picture (left) and
**Fill screen** (right). The 3D view gains width on the sides.

<p>
  <img src="art/readme/screens/widescreen-4-3.jpg" alt="Outside City Hall in the original 4:3 picture" width="42%">
  <img src="art/readme/screens/widescreen-fill.jpg" alt="The same spot with Fill screen at 16:9" width="56%">
</p>

**Cutscene sets rebuilt for widescreen.** The cutscenes were framed for 4:3, so at 16:9 some
sets stop before the edge of the picture. The project continues them with the game's own
textures. Each pair shows widescreen without the reconstruction (left) and with it (right).

<p>
  <img src="art/readme/screens/cutscene-dining-before.jpg" alt="A dining room with black gaps where the side walls should be" width="49%">
  <img src="art/readme/screens/cutscene-dining-after.jpg" alt="The same dining room with green paneled side walls" width="49%">
</p>

<p>
  <img src="art/readme/screens/cutscene-corridor-before.jpg" alt="A ship corridor with black wedges at both sides" width="49%">
  <img src="art/readme/screens/cutscene-corridor-after.jpg" alt="The same corridor with the walls and pipes continued to the edges" width="49%">
</p>

<p>
  <img src="art/readme/screens/cutscene-clouds-before.jpg" alt="An airship over the sea, with the cloud layer cut into hard vertical strips" width="49%">
  <img src="art/readme/screens/cutscene-clouds-after.jpg" alt="The same shot with the clouds covering the full width" width="49%">
</p>

**Fog.** The original fog (left) and fog turned off (right), with the terrain drawn twice as far
as in the original.

<p>
  <img src="art/readme/screens/fog-original.jpg" alt="Outside City Hall with the original fog" width="49%">
  <img src="art/readme/screens/fog-off.jpg" alt="The same spot with fog turned off" width="49%">
</p>

**HD texture packs.** The same frame with HD textures off (left) and on (right). Texture packs
are not included with the project: the textures shown here are a test made for this comparison.
See [Shaders, ReShade and texture packs](#shaders-reshade-and-texture-packs).

<p>
  <img src="art/readme/screens/hd-textures-off.jpg" alt="Mega Man and the Flutter with HD textures off" width="49%">
  <img src="art/readme/screens/hd-textures-on.jpg" alt="The same frame with test HD textures on" width="49%">
</p>


**Adventure combat style.** Lock on, move around the target while shooting, and dodge roll in
any direction.

https://github.com/user-attachments/assets/70428cda-d69b-431c-88dd-ace83f477c9a

**Jet Skates on RB.** Skate at once with no start-up pause, with analog speed and jumps.

https://github.com/user-attachments/assets/fb09b2bd-8df2-4b71-be05-b0ba29e5be6a

<details>
<summary><b>Full feature list</b></summary>

### Graphics

- **True widescreen.** The 3D view gets the extra width, HUD elements sit at the screen's edges
  at correct proportions, and 4:3 backgrounds are stretched to fit. Cutscene sets that were only
  built for the 4:3 view are extended to the edges (scenes found so far). Aspect ratio choices:
  - **Fill screen** (default, experimental): as wide as your display, including 16:10,
    ultrawide monitors and phones. Screens wider than 16:9 have not been tested much yet.
  - **16:9:** a 16:9 picture on any screen, with bars on wider or narrower displays.
  - **4:3:** the original framing.
- **60 fps.** The game logic still runs at 30 fps and the renderer draws an interpolated frame in
  between. 30 fps remains available.
- **120 fps** (experimental, tested on Android only). Three interpolated frames per game frame,
  for 120 Hz screens. It falls back to 60 fps where the screen or the GPU can't keep up.
- **Image quality.** Render at your display's resolution or at 1x to 4x the game's resolution,
  with up to 8x MSAA and nearest-neighbor, bilinear or 16x anisotropic texture filtering.
- **Draw distance.** Terrain is drawn twice as far as in the original, and far scenery no longer
  appears only as you approach. Fog can be reduced or removed, and full-detail models can be
  kept at any distance.
- **Renderers.** Direct3D 11 or Vulkan on Windows, Vulkan on Android and Linux.
- **Display modes** (Windows): borderless, exclusive fullscreen or windowed.
- **Shaders.** RetroArch shader presets (CRT and others) on every platform, and ReShade with a
  working depth buffer (Windows, Direct3D 11).
- **HD texture packs.** Replace any game texture with a PNG of any size, or dump the originals
  to make your own.
- **Animation blending.** Mega Man's animation changes cross-fade instead of snapping.
- **HUD layout.** The minimap moves to the top-left corner, the HUD can be made smaller, and the
  boss and Roll gauges sit above the dialogue boxes.

### Controls and combat

- **Modern controls.** Camera-relative movement, a free camera on the right stick, aim on the
  triggers, analog walking and running, and dodge rolls in any direction. They can be switched
  off at any time to play with the original controls and camera.
- **Combat styles,** chosen on first launch and changeable at any time:
  - **Classic:** plays like the original.
  - **Adventure:** lock-on over the shoulder, and movement around the target while shooting.
  - **Shooter:** a third-person shooter with an over-the-shoulder camera, free aim, a crosshair
    and aim assist.
- **Lock-on targeting.** Hold aim to lock on to the nearest enemy in view and switch targets with
  the right stick or the mouse wheel.
- **Over-the-shoulder camera** and **camera aim** (optional): shots go to what is under the
  crosshair, up and down included. See [Camera aim](#camera-aim).
- **Moving while shooting.** Mega Man can backpedal while shooting and move around a locked-on
  target, which the original does not allow.
- **Camera framing.** The camera keeps Mega Man in view when looking up or standing against a
  wall, and he turns see-through when it comes close.
- **Camera reset on LB.** Swings the camera back behind Mega Man.
- **Jet Skates on RB.** Skate at once with no start-up pause, with analog speed and jumps.
- **Boat shooting sections** use the modern layout, with lock-on, zoom and a crosshair.
- **Any controller.** Xbox, PlayStation, Switch and most other pads through SDL3, and the
  built-in controls of Android handhelds. Button prompts match the controller.
- **Mouse and keyboard** (Windows and Linux) and **touch controls** (Android).
- **Remapping** of every button and key used by the modern controls.

### Quality of life

- **Start menu** with every setting, the game import and the updates, before the game starts. It
  can be skipped.
- **In-game settings menu** (F1, or Back + Start). Changes apply instantly.
- **Save pages:** nine pages of ten saves. LB / RB change the page on the Load and Save screens.
- **Quick save** (F6, or Back + RB) to a page of its own, which keeps the last ten.
- **Autosave (experimental)** on the way through doors, to a slot of its own. Off by default.
- **Separate volumes** for music, sound effects and voices. Music can go up to 400% for the quiet
  tracks some audio mods use, without distorting.
- **Continuous music:** going into an area with the same track, such as a shop, keeps it playing.
- **Loop points:** tracks repeat from their loop point, as on the PlayStation, so an intro plays once.
  Replacement tracks can bring their own: a loop saved in the WAV file, or `BGM\loops.ini`.
- **PlayStation music** (optional): the PlayStation version's songs in higher quality, made from a
  disc image of your own copy. The start menu recognizes
  the Unfinished Business music mod and recommends this instead, once.
- **Cheat menu** (optional, off by default): F3, or Back + LB. Cheats belong to each save.
- **Faster room transitions** (optional): 2, 4 or 8 times faster.
- **All difficulties from the start** (optional). Saves are not changed.
- **Updates** from the start menu, and an FPS counter if you want one.
- **New intro video,** which can be skipped.

### Fixes to the original game

- The cutscene audio drift on modern PCs.
- The Green Sharukurusu in the Cardon Ruins, nearly invisible in the US version because of a
  misplaced texture. The correction is applied as the file loads; your files are not changed.
- The forest's wind and bird ambience loops instead of playing once and going silent.
- Pressing Start and Select together no longer resets the game.

### Languages

- **Rockman DASH,** the Japanese PC version, is supported on every platform and can be installed
  beside the US version, each with its own saves.
- **English subtitles for the cutscenes** (US version, experimental), which the original release
  never had. They are the work of the
  [Rockman DASH PSP English project](https://github.com/JamesAZ0/RockmanDASH-PSP-English-Patcher)
  and are downloaded from its repository (see [Credits](#subtitles-and-japanese-voices)).
- **Japanese voices** for the US version (experimental), built from your own copy of Rockman
  DASH.
- **Localization names** (US version, experimental): the original Japanese release's names (Rock,
  the Kobun, Digouters, Reaverbirds and more) in the US text and subtitles.
- **Animal reactions** (US version): cats, birds and Paprika react to being hit, as in the original
  Japanese release.
- **Magazine** (US version): the original magazine instead of the comic book, read from your own copy
  of Rockman DASH.

The subtitles and the Japanese voices have not been checked through the whole game yet.

</details>

## Contents

- [Download](#download)
- [Features](#features)
- [Requirements](#requirements)
- [Installation on Windows](#installation-on-windows)
- [Installation on Android](#installation-on-android)
- [Installation on Linux (experimental)](#installation-on-linux-experimental)
- [Installation with RecompLauncher](#installation-with-recomplauncher)
- [Controls](#controls)
- [Settings](#settings)
- [Shaders, ReShade and texture packs](#shaders-reshade-and-texture-packs)
- [Uninstalling](#uninstalling)
- [Known issues](#known-issues)
- [Roadmap](#roadmap)
- [Reporting bugs](#reporting-bugs)
- [How it works](#how-it-works)
- [Building from source](#building-from-source)
- [Credits and licenses](#credits-and-licenses)

## Requirements

All platforms need your own copy of the **Mega Man Legends PC port** (2001 Capcom CD-ROM
release) or of **Rockman DASH**, the Japanese PC version. The game executable is verified by
hash, and only supported builds are patched.

| Platform | System | Also |
|----------|--------|------|
| Windows | Windows 10 or 11 (64-bit), a GPU with Direct3D 11 (Vulkan 1.1 for the Vulkan renderer) | Controller optional |
| Android | Android 9 or newer, 64-bit (arm64), Vulkan 1.1 | About 2.5 GB free; a controller or the touch controls |
| Linux | x86-64 with glibc 2.38 or newer (SteamOS 3.5, Ubuntu 24.04, Fedora 39, Debian 13, current Arch), Vulkan 1.1 | About 2.5 GB free; XDG portal or `zenity` for the folder picker; `curl` or `wget` for downloads |

## Installation on Windows

<details>
<summary>Steps, updates and Smart App Control</summary>

1. Download `MML-Setup.exe` from the [latest release](../../releases).
2. Run it, choose where to install the app (any folder, on any disk) and click **Install**. To
   play your game where it is, choose the game's own folder (the one with `MEGAMAN.EXE`).
3. Start **Mega Man Legends** from the desktop shortcut (or `mml_run64.exe --menu` in the app's
   folder). The start menu opens.
4. If you installed into another folder, the start menu asks for your game: choose **Import Mega
   Man Legends (US)** and pick the folder with `MEGAMAN.EXE`, or **Import Rockman DASH (JP)** and
   pick the folder with `ROCKMAN.EXE`. To import from a disc image of the game's CD instead (an
   `.iso`, or the `.cue` of a `.bin`), press Left on the row and pick the image. The files are read
   straight from the image, so the original installer is not needed.
5. Press **Play** (Start, or Enter).

**What happens to your files** depends on where you installed:

| Installed into | Behavior |
|----------------|----------|
| Its own folder | The import copies the game into the app's folder (Rockman DASH into `Japanese`, with its own saves) and patches the copy. The folder you picked is not changed. To bring your saves along, make sure the `DASH*.MCD` files are in it. |
| The game folder | The app plays that copy with its saves, and nothing is copied. `MEGAMAN.EXE` is not changed: the patched program is added as `MEGAMAN_NATIVE.EXE`. Conflicting wrapper DLLs are moved to `Modernization\quarantined-wrappers`, and the intro is kept as `CAPCOM.AVI.original`. |

The other version can be imported at any time on the **Game** page. In a Rockman DASH folder, the
US version can't be added: for both versions, install the app into a folder of its own.

**Updating:** the start menu checks GitHub for a new release when it opens and installs it with
**Update**. You can also run the new `MML-Setup.exe` on the same folder. Imported games, settings
and saves are kept.

**Updating from an old release** that patched the game folder and used `MML Launcher.exe`: run
Setup on that folder. The start menu replaces the launcher, shortcuts are redirected and settings
are kept. The original executable stays as `MEGAMAN.EXE.vanilla-backup`.

### Smart App Control (Windows 11)

If Windows says that Smart App Control blocked `MML-Setup.exe`, or that it can't verify the
publisher, Smart App Control is on. It only runs programs that Microsoft already knows or that
are signed with a paid code-signing certificate. This project is free and unsigned, so Smart App
Control blocks Setup and the game. Windows offers no way to allow a single app, and signing only
Setup would not help: the patched game (`MEGAMAN_NATIVE.EXE`) is created on your PC.

To play, turn it off:

1. Open **Windows Security**.
2. Go to **App & browser control** > **Smart App Control settings**.
3. Choose **Off**.

Microsoft Defender Antivirus and SmartScreen keep protecting your PC. On some versions of
Windows, Smart App Control can't be turned back on without reinstalling Windows, so read what the
setting says on your PC before you decide. If the app worked at first and is blocked after a
restart, Smart App Control was in evaluation mode and has since turned itself on.

This is not the same as the blue **Windows protected your PC** screen (SmartScreen). There, click
**More info** and then **Run anyway**.

</details>

## Installation on Android

<details>
<summary>Steps and updates</summary>

1. Copy your Mega Man Legends folder (the one with `MEGAMAN.EXE`, `DAT`, `BGM` and `SPH`) to the
   device, for example into `Download`. To bring your saves along, include the `DASH*.MCD`
   files.
2. Download `MML-<version>-android-arm64.apk` from the [latest release](../../releases) and install it (allow
   installing apps from your browser or file manager when Android asks).
3. Open **Mega Man Legends**, choose **Import Mega Man Legends (US)**, pick the game folder and
   allow access.
4. Wait for the copy to finish (a few minutes), then press **Play**.

A disc image of the game's CD works too: copy the `.iso` (or the `.bin` of a `.bin`/`.cue`) to the
device, press Left on the import row and pick the image.

The import verifies and patches the executable like the Windows installer, copies only what the
game uses and leaves the picked folder unchanged. That folder can be deleted afterwards.

**Rockman DASH, subtitles and voices** are on the **Game** page:

- **Rockman DASH (JP)** imports the folder with `ROCKMAN.EXE`. **Version to play** picks which
  one **Play** starts.
- **English subtitles** downloads the cutscene subtitles, then turns them on and off.
- **Voice language** builds the Japanese voices from an imported Rockman DASH (about 260 MB),
  then switches between the two.
- **Music** makes the PlayStation version's songs from a disc image of your own US PlayStation copy
  (about 400 MB), then switches between the two soundtracks. Pick the `.bin`, or the `.cue` on
  Windows and Linux.

**Updating:** use **Update** in the start menu, or install the new APK over the old one. The
imported game and the saves stay.

</details>

## Installation on Linux (experimental)

The Linux version has only been tested on Windows' Linux subsystem (WSL) with a software
renderer, not on real Linux hardware or the Steam Deck. [Reports](#reporting-bugs) are welcome.

<details>
<summary>Steps and updates</summary>

1. Download `mml-linux-<version>-x86_64.tar.gz` from the [latest release](../../releases) and
   extract it anywhere.
2. Copy your Mega Man Legends folder to the computer, with the `DASH*.MCD` files if you want
   your saves.
3. Start `mml` in the extracted `mml-linux` folder.
4. Choose **Import Mega Man Legends (US)** and pick the game folder.
5. Wait for the copy to finish, then press **Play** (Start, or Enter).

The game is copied into `~/.local/share/mml-modernization` (or
`$XDG_DATA_HOME/mml-modernization`), which also holds `mml.ini`, the saves and `mml.log`. To use
another folder, start with `./mml --game-dir <folder>`. Rockman DASH, subtitles and voices work as
on [Android](#installation-on-android).

**Updating:** use **Update** in the start menu (it needs write access to the `mml-linux` folder),
or extract the new archive over the old folder. The game and the saves are kept.

In the start menu, the arrow keys choose, Space changes, Enter plays, Esc quits, and Q and E
switch pages.

</details>

## Installation with RecompLauncher

[RecompLauncher](https://recomplauncher.com) installs, updates and starts the project on Windows,
Linux and Android. The project ships a `recomplauncher.json` in every release, so the launcher
knows how to set it up.

<details>
<summary>Steps, saves and updates</summary>

1. Add Mega Man Legends Modernization Project in the launcher.
2. When it asks for your game, pick your Mega Man Legends folder (the one with `MEGAMAN.EXE`,
   `DAT`, `BGM` and `SPH`; a Rockman DASH folder with `ROCKMAN.EXE` works too). Include the
   `DASH*.MCD` files if you want your saves.
3. The launcher copies and patches the game once. Then press **Play**.

On Windows and Linux everything the game makes (the copy of your game, `mml.ini`, saves and logs)
goes into the launcher's data folder for this game, `recompdata` next to the app. Saves are the
`DASH*.MCD` files in it, and in its `Japanese` folder for Rockman DASH. The game's own
settings are in the launcher's settings for the game and in the in-game start menu. Hold **Back**
(**F2** on the keyboard) on the title screen to open the start menu again.

The launcher updates the app, so **Update** is hidden in the start menu. An existing Setup
install is not touched; to keep its saves, pick its folder as the game in the launcher once. A
Setup install and the launcher can stay side by side.

On Android the launcher starts the same app as the APK. The import works as described in
[Installation on Android](#installation-on-android). The app lets the launcher copy its saves
folder, so the launcher can back up and restore saves there as well. This phone folder is not
shared with the PC saves.

</details>

## Controls

<details>
<summary>Controller, mouse and keyboard, touch, camera aim, boat sections and quick save</summary>

### Controller (modern controls)

| Input | Action |
|-------|--------|
| Left stick / D-pad | Move (light tilt walks) |
| Right stick | Camera; while locked on, flick to switch targets |
| A | Jump |
| B | Special weapon |
| X | Dodge roll |
| Y | Talk / check |
| LT | Aim / lock-on |
| LB | Camera reset: back behind Mega Man (not while aiming or locked on) |
| RT | Shoot |
| RB (hold) | Jet Skates |
| L3 | Modern controls on/off |
| R3 | Swap shoulders (over-the-shoulder camera) |
| Start | Game menu |
| Back | Select |
| Back + Start | Settings menu |
| Back + RB | Quick save |
| Back + LB | Cheat menu (when turned on) |
| Back (hold, title screen) | Back to the start menu |

LB was a second aim button up to version 0.9.16. Settings that still have that default change to
the camera reset once. The **Buttons** page of the start menu changes it back.

In the start menu, **Start** plays, **B** quits, and holding **Y** opens the Developer page (options
for modders and testing). On Android, the system's **Back** button
closes the settings menu, or closes the game when pressed twice.

### Mouse and keyboard (Windows and Linux, modern controls)

| Input | Action |
|-------|--------|
| W A S D / arrow keys | Move |
| Mouse | Camera |
| Left Ctrl (hold) | Walk |
| Space | Jump |
| Left click | Shoot |
| Right click | Aim / lock-on |
| Mouse wheel | Next target while locked on |
| Left Shift | Dodge roll |
| E | Talk / check |
| Q | Special weapon |
| Tab | Game menu |
| M | Select |
| C or mouse button 4 (hold) | Jet Skates |
| Middle click | Swap shoulders (over-the-shoulder camera) |
| F5 | Modern controls on/off |
| F1 | Settings menu |
| F3 | Cheat menu (when turned on) |
| F6 | Quick save |
| F2 (hold, title screen or settings menu) | Back to the start menu |
| F4 (hold, settings menu) | Quit the game |

Buttons and keys can be remapped on the **Buttons** page. With modern controls off, or with the
control scheme set to Original, the game uses its original controls and camera.

### Touch controls (Android)

A controller drawn semi-transparent over the game. Several fingers work at once.

| Area | What it does |
|------|--------------|
| Left side of the screen | Left stick: touch anywhere and drag; double-tap and hold for L3 |
| Right side of the screen | Camera: drag outside the buttons; double-tap and hold for R3 |
| A, B, X, Y | Face buttons; slide your thumb from one to the next |
| LT, LB (top left), RB, RT (top right) | Triggers and shoulder buttons |
| Back (under LT), Start (under RT) | Press both for the settings menu |

**Touch controls** (Controls page): **Auto** (default) shows them only while no controller is
connected; **On** and **Off** force them. **Touch opacity** ranges from 20% to 80% (default 40%).
The button labels follow **Button prompts**.

### Camera aim

With **Shots aim: Camera** (Combat page), shooting works like a third-person shooter while modern
controls are on:

| Situation | What happens |
|-----------|--------------|
| Fire (shoot or special weapon) | Mega Man turns to where the camera looks, and the shot goes there, up and down included |
| Move while firing | He keeps facing the camera's direction and runs or strafes around it; sideways and backward are slower than forward |
| Move toward the camera while firing | He backpedals (or jogs backward), still shooting the camera's way |
| Stop firing | He keeps facing that way for a moment, then moves freely again |
| Fire while jumping | He keeps facing where the camera looks; the jump drifts where the stick points |
| Talk, check or kick | He faces what he is interacting with |
| Aim / lock-on held | Lock-on works as usual |

With **Shots aim: Character** (default), shots go where Mega Man faces, as in the original.

The **crosshair** shows where camera-aimed shots go. It appears with the first shot, fades out a
few seconds after the last one and uses the lock-on reticle colour.

Backpedaling and moving while locked on apply to the buster. Special weapons keep Mega Man
planted while they fire, as in the original (the few that the original lets fire while running
still do).

<details>
<summary>Aiming settings in <code>mml.ini</code> (section <code>[controls]</code>)</summary>

| Key | Values |
|-----|--------|
| `aim` | `character` (default), `camera` |
| `crosshair` | `1` (default, while aiming), `always`, `0` |
| `walk_shoot` | `1` (default): backpedal while shooting and move around a locked-on target. `0`: as in the original |
| `backpedal` | `walk` (default), `jog` (experimental, faster) |
| `aim_button` | `lockon` (default): Z-targeting. `free`: aim over the shoulder, no lock-on |
| `camera_shoulder` | `0` (default). `1`: the camera stays over the shoulder, and aiming zooms in |
| `aim_assist` | `0` (default). `1`: the camera slows and the crosshair closes in over an enemy |
| `shot_homing` | How crosshair-aimed buster shots home in. `high`: as in the original, onto an enemy near the middle of the screen at any height. `low`: only onto the enemy under the crosshair. `off`: never |

Lock-on and special weapons always keep their homing. The combat styles set `shot_homing`:
Classic `high`, Adventure `low`, Shooter `off`. The game's enemy hitboxes are forgiving, so a shot
that passes near the edge of an enemy can still hit it.

</details>

### Boat shooting sections

On the boat rides Roll steers, and Mega Man only turns, aims and shoots. With modern controls on:

| Input | Action |
|-------|--------|
| Either stick, D-pad, mouse or W A S D | Turn and aim (analog) |
| RT / left click | Shoot |
| B / Q | Special weapon |
| LT / right click (hold) | Lock on to an enemy or missile in range; with none, zoom in |
| Right stick flick / mouse wheel (locked on) | Switch targets |

With **Aim button** set to free aim (as in the Shooter style), the button always zooms and never
locks on. The crosshair appears while zoomed and with each shot.

### Save pages, quick save and autosave

| On the Load Data and Save Data screens | Action |
| --- | --- |
| LB / RB | Previous / next page |
| Q / E, or Page Up / Page Down | Previous / next page |

- There are nine pages of ten saves. Page 1 holds the game's own saves.
- Quick saves have their own page on the load screen. The newest is first, and the last ten are kept.
- A warning appears when all ten are used, and each time a new one replaces the oldest.
- **Save hints** (start menu **Game** page and in-game menu) turns off the hint line, the warning and the Start menu's Load / Reset mark.
- The autosave has its own page on the load screen.
- Each save shows its difficulty, and a **Cheats** tag if cheats were used in it.
- **X** (keyboard: **Delete**) deletes the save under the cursor. It asks first, and the cursor starts
  on **Cancel**.
- **Load game** is in the Reset / Resume menu (Start, then Select), so loading a save does not need the title screen. The Start menu shows the button and key that open it.
- A row of tabs under the list shows which pages hold saves, and a line explains what to press.
- The load screen skips empty pages.
- Both screens open on the numbered page you used last. Quick saving and autosaving do not change it.
- Quick save only works while you are in control of Mega Man.

| Autosave (experimental) | |
| --- | --- |
| When | As Mega Man goes through a door, up a ladder or out of an area |
| What it holds | The game as it was just before, so loading puts you in front of the door |
| Cutscenes | Room changes made by cutscenes do not save |
| Slots | One, written over each time. Your own saves are never touched |
| Setting | **Autosave (experimental)** on the start menu's **Game** page and in the in-game menu (off by default) |

</details>

## Settings

Settings are changed in the start menu, and most of them in the in-game menu while playing. Both
edit `mml.ini` in the app's or the game's folder. The start menu describes each setting beside the
list. To return to it from the game, hold Back (or F2) on the title screen.

<details>
<summary>All settings</summary>

| Page | Settings |
|------|----------|
| Game | Version to play, game import, English subtitles, voice language, localization names, animal reactions, magazine, music, effects and voice volume, continuous music, start menu at launch, intro video, title screen hints, room transitions, all difficulties, cheat menu, updates |
| Display | Graphics API, display mode, render resolution, aspect ratio, frame rate, FPS counter, V-Sync, executable |
| Graphics | Anti-aliasing, texture filtering, upscaling filter, shader preset and input resolution, fog distance, draw distance, level of detail, texture replacement, animation blending, HUD size |
| Controls | Control scheme, modern controls on launch, input API, confirm button (Rockman DASH), button prompts, touch controls and opacity, camera sensitivity and inversion, stick dead zone, light stick tilt, dodge roll speed, Jet Skates speed, mouse sensitivity |
| Combat | Combat style, camera position, fade up close, aim button, lock-on camera, shots aim, aim sensitivity, aim assist, shot homing, move while shooting, backpedal, crosshair, reticle colour |
| Buttons | Controller and keyboard remapping |
| Developer (hold Y) | Sound packs, sound and texture dump, music loop points, testing aids, log options |

Settings that don't apply to a platform are hidden on it.

**Executable** (Windows):

- **Original (32-bit)** (default): the game's own executable with `mml.dll`.
- **Recompiled (64-bit):** `mml_run64.exe`, the recompiled game.

**DirectDraw (legacy)** uses DDrawCompat instead of the project's renderer. It has no 60 fps,
shaders, ReShade depth, in-game menu, notices or title screen shortcuts, and is only meant as a
fallback.

</details>

## Shaders, ReShade and texture packs

<details>
<summary>RetroArch shaders, ReShade and HD texture packs</summary>

- **RetroArch shaders:** presets are not included. Put RetroArch's
  [slang-shaders](https://github.com/libretro/slang-shaders) in `Modernization\shaders` (on
  Android and Linux, have it in the game folder when you import), then pick a **Shader preset**
  on the Graphics page. CRT presets work best with the shader input resolution set to Native.
  The first start of a preset can stutter while the shaders compile.
- **ReShade** (Windows, Direct3D 11, Original executable): install ReShade for `MEGAMAN.EXE`
  with the DirectX 10/11/12 API. Depth-based effects work with anti-aliasing off. The installer
  leaves an existing ReShade in place.
- **Sound packs:** your own effects, voice lines, cutscene audio and music, see
  [docs/SOUND-PACKS.md](docs/SOUND-PACKS.md). Recompiled engine only.
- **Texture packs:** see [docs/TEXTURE-PACKS.md](docs/TEXTURE-PACKS.md). On Android and Linux,
  packs go into the app's `Modernization\textures` folder (they are copied with the import when
  they are in the game folder).

</details>

## Uninstalling

Saves are the `DASH*.MCD` files. Copy them out first if you want to keep them.

<details>
<summary>Steps for each platform</summary>

**Windows, app in its own folder:** delete the app's folder (by default
`C:\Games\Mega Man Legends Modernization`) and the desktop shortcut. The saves are in that folder
and in its `Japanese` folder. The folder you imported from is not changed.

**Windows, app in the game folder:** don't delete the folder, it is your game.

1. Restore any wrappers you had from `Modernization\quarantined-wrappers`.
2. Rename `CAPCOM.AVI.original` back to `CAPCOM.AVI`.
3. Delete `MEGAMAN_NATIVE.EXE` (or `ROCKMAN_NATIVE.EXE`), `mml.dll`, `mml_run64.exe`, `mml.ini`,
   `DDrawCompat.ini.16to9`, `DDrawCompat.ini.4to3`, `THIRD-PARTY-NOTICES.txt`, and the `x64`,
   `licenses` and `Modernization` folders.
4. Delete the added DLLs: `SDL3.dll`, `librashader.dll`, `ddraw.dll`, `dinput.dll`, `dsound.dll`
   and `dsoal-aldrv.dll`.

**Windows, a game folder patched in place by an old release:**

1. Restore any wrappers you had from `Modernization\quarantined-wrappers`.
2. Rename `MEGAMAN.EXE.vanilla-backup` back to `MEGAMAN.EXE`, and `CAPCOM.AVI.original` back to
   `CAPCOM.AVI`.
3. Delete `mml.dll`, `mml_run64.exe`, `mml.ini`, `DDrawCompat.ini`, `THIRD-PARTY-NOTICES.txt`,
   and the `Modernization`, `x64` and `licenses` folders.
4. Delete the added DLLs listed above.

**Android:** uninstall the app. This also removes the imported game and saves, which are in
`Android/data/org.mml.legends/files` (the saves in its `saves` folder).

**Linux:** delete the `mml-linux` folder and `~/.local/share/mml-modernization`.

**RecompLauncher:** remove the game in the launcher. Its data folder (`recompdata`) holds the
saves, so copy the `DASH*.MCD` files out first.

</details>

## Known issues

- Some in-engine cutscenes may show black or missing textures.
- Anti-aliasing disables depth-based ReShade effects.
- ReShade depth works only with the Original executable on Direct3D 11.
- The in-game menu, notices, title screen shortcuts and the way back to the start menu need the
  project's own renderers (not DirectDraw legacy).
- With the DirectInput (legacy) input API, the controller still reaches the game while the in-game
  menu is open.
- Android: no mouse and keyboard support, and the touch controls' layout can't be changed.
- Subtitles and Japanese voices are experimental. With the Japanese voices, the subtitles (timed
  to the English acting) are not always in sync, lines that only the Japanese version voices stay
  silent, and a long line can be cut off.
- Linux: not tested on real hardware or the Steam Deck. It needs glibc 2.38 or newer.
- Running the Windows version through Proton or Wine has not been tested.
- Windows 11: [Smart App Control](#smart-app-control-windows-11) blocks the app, because it is not
  signed.

## Roadmap

- **Linux:** testing on real hardware and the Steam Deck, and a build for older distributions.
- **Touch controls:** an editable layout (after 1.0).
- Later candidates: bloom and ambient occlusion, HUD repositioning options and further mod
  support.

## Reporting bugs

Open an [issue](../../issues) and include:

- `mml.log`, copied right after the problem (it is rewritten on every start):

  | Platform | Location |
  |----------|----------|
  | Windows | The app's folder (the game folder, if installed there) |
  | Android | `Android/data/org.mml.legends/files` |
  | Linux | `~/.local/share/mml-modernization` |

- On Windows, also `Modernization\menu.log` (the start menu).
- What you were doing, and a screenshot if the problem is visual.
- If your game was rejected by the installer or the import: the hash it reported (in `menu.log`
  on Windows, `mml.log` elsewhere). Other builds of the PC port exist, and their hashes help add
  support for them.

## How it works

<details>
<summary>The patch, the recompiled code and the runtime</summary>

- **A small static patch** to `MEGAMAN.EXE` enlarges renderer tables that overflow with the
  extended draw distance, fixes the culling around them and adds `mml.dll` to the executable's
  imports. The patch is hash-verified. The Android and Linux imports apply the same patch.
- **The recompiled game.** A static recompiler ([tools/recomp](tools/recomp), built on Ghidra)
  translates the game's x86 program into C. That code runs the game in the Recompiled (64-bit)
  executable, on Android and on Linux, without the original executable's code ever running. The
  executable is still loaded for its data, so your own copy is always needed.
- **The runtime** (C) replaces the game's DirectDraw / Direct3D 3 output with its own renderer
  (Direct3D 11 or Vulkan) on its own thread, reads controllers through SDL3, implements the modern
  controls and fixes the timing. With the Original executable it is `mml.dll`; in the recompiled
  game it also provides the Windows functions the game calls.
- **Wrappers** (Windows, Original executable) handle the rest: DSOAL and OpenAL Soft for the
  game's DirectSound3D audio, DDrawCompat for DirectDraw (legacy), and Xidi for DirectInput
  (legacy).
- The start menu and the in-game menu only edit `mml.ini`.

The reverse-engineering tooling (a Ghidra project setup and symbol map) is in
[tools/ghidra](tools/ghidra).

</details>

## Building from source

The recompiled game code is generated from your own `MEGAMAN.EXE` with
[tools/recomp](tools/recomp) and is never stored in the repository. Without it, the runtime builds
without the recompiled game.

<details>
<summary>Build steps</summary>

**Windows.** Requirements: Visual Studio Build Tools (C++ workload, x86 and x64 tools), the
Android NDK's `clang-cl` (set `RECOMP_CLANG` to it) and Python 3 with
`pip install pyinstaller pillow`.

| Command | Output |
|---------|--------|
| `native\build.bat` | `native\build\mml.dll` |
| `native\build_runner.bat x64` | `native\build\mml_run64.exe` |
| `build\build_release.bat` | `dist\MML-Setup.exe` and `dist\MML-<version>-windows-x64.zip` (the portable build for RecompLauncher; also rebuilds the runtime and the start menu) |
| `python tools\make_portable.py` | only the portable zip, from an assembled `dist\release` (`--folder <dir>` writes a folder to try in the launcher's developer tools) |

`build_release.bat` needs `MML_GAME_DIR` set to a game folder that holds the redistributable DLLs
(`SDL3.dll`, `x64\SDL3.dll`, `librashader.dll` and the wrappers) and the intro video. librashader
is built from source; see [docs/BUILDING-librashader.md](docs/BUILDING-librashader.md).

**Android.** Requirements: the Android SDK with build-tools, platform 35 and NDK 27, the JDK that
comes with Android Studio, SDL3's source and SDL3 built for Android (arm64-v8a).

| Command | Output |
|---------|--------|
| `python android/build_android.py` | `android\build\mml.apk` |

Paths are set with `ANDROID_SDK`, `JAVA_HOME`, `SDL3_SRC` and `SDL3_ANDROID`; `MML_GAME_DIR`
provides the intro video. See the top of `android/build_android.py`.

**Linux.** Requirements: clang, Python 3, `glslangValidator` and `spirv-opt`, the development
files of FreeType and fontconfig, and SDL3 built for Linux (a folder with `include` and `lib`).

| Command | Output |
|---------|--------|
| `python3 linux/build_linux.py` | `linux/build/mml-linux` and `mml-linux-<version>-x86_64.tar.gz` |

Paths are set with `SDL3_LINUX`, `SDL3_SRC` and `MML_LINUX_OUT`; `MML_GAME_DIR` provides the intro
video. See the top of `linux/build_linux.py`.

Icons are made from the artwork in `art/icon` with `tools/icons/make_icons.py`.

</details>

## Credits and licenses

<details>
<summary>Components, licenses, subtitles, voices and research</summary>

The project's own code is MIT licensed (see [LICENSE](LICENSE)). It ships these open-source
components; full licenses are in [licenses/](licenses) and sources in
[THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt):

- [SDL3](https://github.com/libsdl-org/SDL) (controller input; on Android and Linux also the
  window, audio and the app), zlib
- [librashader](https://github.com/SnowflakePowered/librashader) (RetroArch shader presets), MPL-2.0
- [pl_mpeg](https://github.com/phoboslab/pl_mpeg) (intro video), MIT
- [DSOAL](https://github.com/kcat/dsoal) and [OpenAL Soft](https://github.com/kcat/openal-soft) (audio), LGPL-2.1
- [DDrawCompat](https://github.com/narzoul/DDrawCompat) (DirectDraw legacy), 0BSD
- [Xidi](https://github.com/samuelgr/Xidi) (DirectInput legacy), BSD-3-Clause

On Linux, text is drawn with the system's own FreeType and fontconfig, which are not included.

The DirectInput (legacy) controller configuration builds on the Xidi setup from KuroRaiden's
*Mega Man Legends PC Fix* repack (@NC_KuroRaiden).

### Subtitles and Japanese voices

The Japanese voices are built on the player's own computer or device from their copy of Rockman
DASH. Nothing of either game comes with the patch.

- **Subtitles:** the English subtitles are the work of the
  [Rockman DASH PSP English project](https://github.com/JamesAZ0/RockmanDASH-PSP-English-Patcher)
  (JamesAZ0 and its contributors), who transcribed the US voice acting and timed the lines to it.
  Setup or the start menu downloads its `script/subtitles_en.csv` (commit `7d49ceb`) from that
  repository and converts it for the PC version; this repository and the patch's downloads never
  contain it. That project's work is under the MIT license (Copyright (c) 2026 The Rockman DASH
  PSP English project contributors). The lines belong to Capcom.
- **Through that project:** it credits OpenAI's Whisper, which it used to transcribe the English
  voice acting for the timings, Estil's GameFAQs script, which it used to check the transcripts,
  and OmbraRD's [DashEditor](https://github.com/OmbraRD/DashEditor), whose research into the
  game's file formats was the starting point of its tools.
- **The Japanese PSX English patch:** Gaiko's Mega Man Legends Japanese PSX English patch
  (v1.1.13, [Romhacking.net](https://www.romhacking.net/translations/7838/)) led us to the PSP
  project and its subtitle timing.

### Research

- [The Cutting Room Floor](https://tcrf.net/Mega_Man_Legends): its list of the regional
  differences between Mega Man Legends and Rockman DASH guides the optional Japanese-version
  features.

</details>

Mega Man Legends is a trademark of Capcom. This project is not affiliated with Capcom.
