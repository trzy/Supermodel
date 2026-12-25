# Supermodel: A Sega Model Series Arcade Emulator
*Copyright 2003-2026 The Supermodel Team*

<p align="center">
  <img src="https://github.com/trzy/Supermodel/blob/readme-assets/Docs/Images/VF_1.gif?raw=true" width="375" height="250" /> <img src="https://github.com/trzy/Supermodel/blob/readme-assets/Docs/Images/Daytona_2.gif?raw=true" width="375" height="250" />
  <img src="https://github.com/trzy/Supermodel/blob/readme-assets/Docs/Images/SWT_1.gif?raw=true" width="375" height="250" /> <img src="https://github.com/trzy/Supermodel/blob/readme-assets/Docs/Images/Bayou_1.gif?raw=true" width="375" height="250" />
</p>

<p align="center">
  <a href="https://github.com/trzy/Supermodel/releases"><b>Download</b></a> ·
  <a href="https://discord.gg/XDd7TMMUMz"><b>Discord</b></a> ·
  <a href="#getting-started"><b>Getting Started</b></a> ·
  <a href="#reference"><b>Options and Settings</b></a>
</p>

Experience your favorite arcade hits from Sega's classic polygon-era. **Supermodel** brings Sega Model 1, Model 2, and Model 3, and more, home to Windows, macOS, and Linux PCs.

## Table of Contents

- [Overview](#overview)
- [The Hardware](#the-hardware)
- [Getting Started](#getting-started)
  - [Download](#download)
  - [ROM Sets](#rom-sets)
  - [Running a Game](#running-a-game)
  - [Bypassing Network Board Errors](#bypassing-network-board-errors)
  - [Where Files Live](#where-files-live)
  - [Running on macOS](#running-on-macos)
- [Using Supermodel](#using-supermodel)
  - [Controls](#controls)
  - [Video](#video)
  - [Force Feedback](#force-feedback)
  - [Audio](#audio)
  - [Network Play](#network-play)
  - [Save States and NVRAM](#save-states-and-nvram)
  - [Outputs](#outputs)
  - [Game-Specific Tips](#game-specific-tips)
  - [ROM Patches](#rom-patches)
  - [System 32](#system-32)
  - [System 22](#system-22)
  - [PRO-1000](#pro-1000)
- [Configuration File](#configuration-file)
  - [File Locations on Linux](#file-locations-on-linux)
- [Reference](#reference)
  - [How to Read These Tables](#how-to-read-these-tables)
  - [General](#general)
  - [Core](#core)
  - [Video Options](#video-options)
  - [Audio Options](#audio-options)
  - [Network Options](#network-options)
  - [Input Options](#input-options)
  - [Force Feedback Options](#force-feedback-options)
  - [Output Options](#output-options)
  - [Debug Options](#debug-options)
  - [Advanced Settings](#advanced-settings)
  - [Input Mappings](#input-mappings)
- [Supported Games](#supported-games)
- [Building from Source](#building-from-source)
  - [Windows](#windows)
  - [Linux](#linux)
  - [macOS](#macos)
  - [Build Options](#build-options)
  - [Enabling the Debugger](#enabling-the-debugger)
- [Project History](#project-history)
- [Community and Contributing](#community-and-contributing)
- [Acknowledgments](#acknowledgments)
- [License](#license)

## Overview

**Supermodel** emulates Sega's trailblazing series of polygon-based arcade platforms from the 1990's: Model 1, Model 2, and Model 3. Relive state-of-art 3D arcade gaming as it existed from 1992 to 1999. It uses OpenGL,
[SDL2](https://libsdl.org), and can run on Windows, Linux, and macOS. It also supports network play on low-latency network connections. The source code is freely available under the terms of the [GNU General Public License](Docs/LICENSE.txt).

The aim of the Supermodel project is to develop an emulator that is accurate and playable with quality of life enhancements that do not compromise the original experience. Supermodel began as an emulator for Sega Model 3, which was painstakingly reverse engineered from scratch over *decades*. Since then, Supermodel has grown to encompass the rest of the Model series -- Model 1 and 2 -- based on [MAME's](https://www.mamedev.org/) work. As a bonus, it also emulates two closely related platforms, the Real3D PRO-1000 image generator (upon which Model 3 is based), and Sega System 32, which shares a CPU in common with Model 1. It also emulates Model 2's rival from Namco, System 22, and its successor, Super System 22.

## The Hardware

### Sega System 32

In the mid-1980's, Sega reached commanding heights in the arcade industry thanks to its legendary "super scaler" series of boards. *Hang-On* roared to the top of the charts in 1985, becoming the best-selling arcade title globally. A rapid succession of pseudo-3D sprite-based classics followed: *Space Harrier*, *Outrun*, *Afterburner*, and more.

But winds of change were blowing and System 32, debuted in 1990, would be the final entry in the company's storied line of 2D hardware.

### Sega Model 1

By the late 1980's, futuristic 3D polygon-based arcade games were beginning to appear in arcades. The pioneering efforts of Namco, Atari, and others made it clear that 3D was the future of gaming. It was against this backdrop in 1989 that Sega began work on their own 3D platform.

In 1992, *CG Board* -- or *Model 1* as it later became known -- exploded onto the scene and dazzled audiences with polygon counts triple that of the nearest competitor, Namco System 21. Powered by the same NEC V60 CPU as System 32 but with Fujitsu DSPs to handle transformation, lighting, and polygon setup, Model 1 was an industry milestone.

The platform's inaugural game, *Virtua Racing*, became an instant classic and was one of the top ten highest-grossing arcade games in 1992 in both the US and Japan. By the following year it climbed to the top five in the US.

*Virtua Fighter* raised the bar even higher in 1993 and became one of Sega's best-selling arcade games of all time. The polygon era had officially begun!

### Namco System 22

Meanwhile, Sega's rival, Namco, were hard at work on the next generation of their own 3D hardware featuring texture mapping and smooth shading. To accomplish this, they partnered with Evans & Sutherland, a leading American computer graphics company, with deep experience in building systems for flight simulators and motion pictures, including groundbreaking work on *Tron*. 

Progress on *System 22* was rapid and *SimDrive*, a prototype driving game, was demonstrated in 1992 with a limited public run. Namco began work on *Ridge Racer* that year, completing the game in only 8 months and releasing it in October 1993. *Super System 22* followed in 1994 with *Alpine Racer* and went on to feature popular titles like *Time Crisis*, *Air Combat 22*, *Tokyo Wars*, *Prop Cycle*, and more.

Namco set a very high bar for arcade graphics, one that Sega was prepared to meet...

### Sega Model 2

Locked into a polygonal arms race, Sega recruited the help of GE Aerospace to build a more advanced texture-mapped successor to Model 1. GE Aerospace pioneered real-time 3D graphics as far back as the Apollo program and had a long history developing flight simulators. Via a series of acquisitions and mergers, the group became Real3D, a divison of defense giant Lockheed Martin.

*Model 2* hit arcades in early 1994 with the iconic *Daytona USA*, arguably the most recognizable arcade racer of all time with its whimsical blue sky aesthetic, number 41 Hornet with cloud reflections, and distinctive vocal sound track. This was followed with a string of hits such as *Virtua Cop*, *Virtua Fighter 2*, *Sega Rally*, and many more, making Model 2 Sega's best-selling arcade platform of all time.

### Sega Model 3

<img src="Docs/Images/Real3D_Logo.png" align="right" height="100"> Model 3 made its debut in 1996 with *Virtua Fighter 3* and *Scud Race*, and for the subsequent three years boasted the most powerful 3D hardware of any gaming platform. Like Model 2, it was co-developed with Real3D and featured capabilities that would not appear on PCs for several years. Using an on-board scene graph and geometry processor, it could store, transform, light, and rasterize tens of thousands of polygons per frame at a fluid 57.524 frames per second.

## Getting Started

### Download

Builds for Windows, macOS and Linux are on the [releases page](https://github.com/trzy/Supermodel/releases). To build it yourself, see [Building from Source](#building-from-source).

Extract the archive to a folder of your choice. It contains:

| Path | Purpose |
|---|---|
| `supermodel` (`supermodel.exe` on Windows) | The emulator |
| `wnaspi32.dll` (Windows only) | Connects PRO-1000 host programs to Supermodel. See [PRO-1000](#pro-1000). Not needed for arcade games. |
| `Config/Games.xml` | Game and ROM set definitions |
| `Config/Music.xml` | Custom MPEG music track definitions |
| `Config/Overlays/` | Where your own ROM patches go. See [ROM Patches](#rom-patches). |
| `Assets/` | Files such as the bitmap crosshairs |
| `NVRAM/`, `Saves/` | Where NVRAM contents and save states are written |
| `ROMs/` | A convenient place for your ROM sets, and where the GUI looks by default |
| `README.txt`, `LICENSE.txt`, `CHANGES.txt` | Documentation, license, and change log |

`Config/Supermodel.ini` is created the first time you run Supermodel.

> **TODO (Bart):** Confirm this list against a release package, and update the `README.txt` row when the manual is retired.

### ROM Sets

Supermodel uses MAME-compatible ROM sets. It identifies a game from the checksums of the files inside its ZIP archive, so file names are not important. You must legally possess the ROM images of any game you run. System 22 games also need two device ROMs: see [Device ROMs](#device-roms). To list every ROM set Supermodel recognizes:

```
supermodel -list-games
```

### Running a Game

Run Supermodel with no arguments to open the settings GUI, where you can change settings and load a game from the ROMs directory. The GUI saves settings to the [configuration file](#configuration-file). Edits apply globally by default unless **Per game settings** is ticked. The tabs then edit solely that game's settings and only those that differ from the global ones are saved in a game-specific section. Unticking **Per game settings** removes the game's own settings and **Load Defaults** sets the game back to the global settings.

A ROM set and [options](#reference) can also be given on the command line. Messages are printed to the console:

```
supermodel scud.zip -fullscreen
```

Default keys and buttons come from `Config/Supermodel.ini`. To see them, or change them, use:

```
supermodel -print-inputs
supermodel -config-inputs
```

By default, keys **3** (above the letter keys) and **4** coin up players 1 and 2, respectively, and **1** and **2** are the corresponding
start buttons. To access the service menu, press **6** (test button). To navigate it, **5** (service button) is typically used.

### Bypassing Network Board Errors

Some network-capable games, such as many Model 3 racing games, will display a network board error:

<p align="center">
  <img src="https://github.com/trzy/Supermodel/blob/readme-assets/Docs/Images/Daytona2_Network_Board_Error.png?raw=true" alt="Network board error">
</p>

Press the test button (**6**) to enter the service menu. Navigate with the service button (**5**) to *Game Assignments* and press test (**6**) to enter this menu. Test always toggles settings or enters menus, service navigates.

<p align="center">
  <img src="https://github.com/trzy/Supermodel/blob/readme-assets/Docs/Images/Daytona2_Test_Menu.png?raw=true" alt="Test menu">
</p>

Change *Link ID* from *Master* to *Single* using the test button (**6**). Then, make sure to navigate to *Exit* in both menus to ensure the changes are saved. Now the game should boot to attract mode and you can coin up (**3**) and press Start (**1**) to play.

<p align="center">
  <img src="https://github.com/trzy/Supermodel/blob/readme-assets/Docs/Images/Daytona2_Game_Assignments_Single.png?raw=true" alt="Game assignments menu with Link ID set to Single">
</p>


### Where Files Live

On Windows and macOS, `Config/`, `NVRAM/`, `Saves/`, `ROMs/` and `Assets/` are relative to the working directory: the folder you start Supermodel from. On Linux, the same is true if the working directory contains a `Config/` folder. Otherwise, Supermodel uses folders in your home directory: see [File Locations on Linux](#file-locations-on-linux).

### Running on macOS

If you run a macOS binary that was downloaded from the internet or built on a different machine, you need to grant macOS permission to execute it. You only need to do this once:

1. Open the folder containing the binary in Finder, and right-click (or Ctrl-click) on it.
2. Click "Open" when macOS says it cannot verify the developer.
3. Close the terminal window that opens.

[More information from Apple](https://support.apple.com/guide/mac-help/open-a-mac-app-from-an-unidentified-developer-mh40616/mac).

## Using Supermodel

### Controls

> **TODO (Bart):** Migrate from `Docs/README.txt` section 6 (line 332), then update for Model 1 and Model 2 games and the GUI.

#### Configuring Controls

> **TODO:** `-print-inputs` and `-config-inputs` walkthrough.

#### Calibrating Controls

> **TODO:** Joystick and analog calibration.

#### Analog Controls

> **TODO:** Key sensitivity and decay. See [Input Options](#input-options).

#### Shifting Gears

> **TODO:** Sequential and 4-speed shifting.

#### Twin Joysticks

> **TODO:** *Virtual On* controls.

#### Light Guns

> **TODO:** Crosshairs, off-screen reload, and `InputAutoTrigger`.

#### Input Systems

> **TODO:** DirectInput, XInput, Raw Input and SDL (add `sdlgamepad`, which the manual omits). A configuration made with one input system does not generally work with another.

#### Troubleshooting Controls

> **TODO:** Migrate the manual's troubleshooting list.

### Video

> **TODO (Bart):** Migrate from `Docs/README.txt` section 4 (line 244). Cover resolution, full screen, aspect ratio and wide-screen, supersampling, 2D upscaling, CRT colors, refresh rate (the original system rate vs 60 Hz) and the 3D engines. All the options are under [Video Options](#video-options).

### Force Feedback

> **TODO (Bart):** Migrate from `Docs/README.txt` section 7 (line 587): supported games, required drive board ROMs, and tuning. The manual and `-help` mention only DirectInput and XInput, but SDL force feedback also exists in the code. All the options are under [Force Feedback Options](#force-feedback-options).

### Audio

> **TODO (Bart):** Migrate from `Docs/README.txt` section 5 (line 286): sound board vs Digital Sound Board, volume keys, channels and balance. All the options are under [Audio Options](#audio-options).

### Network Play

> **TODO (Bart):** New section. The manual has nothing on this. Explain which games link, simulated vs emulated net board, how to form the ring of machines, the Model 1, Model 2 and System 32 communication boards and the System 22 link, frame sync, and latency expectations.

Each machine connects to the next, and the last connects back to the first. All the options are under [Network Options](#network-options).

### Save States and NVRAM

> **TODO (Bart):** Migrate from `Docs/README.txt` section 8 (line 654). Add a note on which platforms support save states. Default keys are F5 (save), F6 (change slot), F7 (load) and Alt+N (clear NVRAM).

### Outputs

> **TODO (Bart):** New section. Explain what outputs are for (lamps, recoil and other cabinet hardware, through MAME Hooker-compatible tools), and the `win` and `net` modes. All the options are under [Output Options](#output-options).

### Game-Specific Tips

> **TODO (Bart):** Migrate from `Docs/README.txt` section 9 (line 678): *Virtual-On Oratorio Tangram*, *Dirt Devils*, *Emergency Call Ambulance*, *Get Bass* / *Sega Bass Fishing*, *Magical Truck Adventure*, *Ski Champ*, *Spikeout*, *Spikeout Final Edition*, *Star Wars Trilogy*, *The Lost World*, *The Ocean Hunter*. Add Model 1 and Model 2 titles as needed.

### ROM Patches

Some games have optional changes to their program ROMs, called *patch sets*. Each one has a name and is on or off by default. `Config/Games.xml` defines these:

| Game | Patch set | Default | What it does |
|---|---|---|---|
| `magtruck` (*Magical Truck Adventure*) | `region_change` | on | Lets you change the region. Turn it off to return to the Japan region. |
| `scudau` (*Scud Race*) | `debug_menu` | off | Turns on the secret debug menu. |
| `srally2` (*Sega Rally 2*) | `forest_course` | off | Adds the hidden FOREST course in PRACTICE mode. |

A clone ROM set does not get the patch sets of its parent. To list the patch sets of all games, or of one game:

```
supermodel -list-patches
supermodel -list-patches=srally2
```

#### Turning Patch Sets On and Off

The `Patches` setting (`-patches` on the command line) lists only the changes to the defaults, separated by commas. `+name` or `name` turns a patch set on, and `-name` turns it off. Supermodel logs unknown names and ignores them. When the game loads, the log lists the patch sets that are active.

```
supermodel srally2.zip -patches=forest_course
supermodel magtruck.zip -patches=-region_change
```

To keep a change, put it in the game's section of the [configuration file](#configuration-file):

```ini
[ srally2 ]
Patches = +forest_course
```

The GUI shows the selected game's patch sets as checkboxes, with each description as a tooltip. To change them, turn on **Per game settings**. Otherwise, the checkboxes are disabled and show the patch sets that the game runs with.

#### Adding Your Own Patches

You can add patches to a game without changing `Games.xml`. Put them in an *overlay*: a file in `Config/Overlays/` (option `GameXMLOverlayDirectory`) that is named after the ROM set, for example `scudau.xml`. Name it after the ROM set, not the ZIP file, because one ZIP file can hold more than one ROM set. When a game starts, the log gives the overlay that Supermodel loaded, or the file name it looked for.

An overlay uses the format of `Games.xml`, but Supermodel reads only the ROM patches from it. This example turns the *Scud Race* debug menu on by default:

```xml
<games>
  <game name="scudau">
    <roms>
      <patches>
        <patchset name="debug_menu" default="on" description="Secret debug menu">
          <patch region="crom" bits="32" offset="0x199DE8" value="0x00050208"
                 expect="0x0004F3D4" />
        </patchset>
      </patches>
    </roms>
  </game>
</games>
```

- **`<patch>`:** writes `value` into the ROM region named by `region`, at the byte `offset`, with a size of 8, 16, 32 or 64 `bits`. The value is big-endian. Use the region names from the game's entry in `Games.xml`.
- **`expect`:** optional. It gives the value that the ROM must contain before it is patched. If the ROM contains a different value, Supermodel ignores the patch, or the whole patch set if the patch is in one, and logs the value that it found. Use `expect` to prevent a patch from damaging a different ROM version.
- **`<patchset>`:** a group of patches that can be turned on or off. `name` can contain only letters, digits and `_`. `default` is `on` or `off` (the default is `off`). `description` is shown by `-list-patches` and in the GUI. A patch set with the same name as one in `Games.xml` replaces it, and Supermodel logs a warning.
- A `<patch>` that is not in a patch set is always applied.

`Config/Overlays/DIR.txt` in the release has the same example.

### System 32

> **TODO (Bart):** Introduce Sega's System 32 and System Multi 32, why they are here, and how far emulation has come. The notes below are taken from the source and the commit history and need your review.

System 32 is Sega's 2D arcade platform of the early 1990s, and the System Multi 32 is its two-screen version. Supermodel emulates both, and System 32 games run like any other game:

```
supermodel radr.zip
```

All 56 ROM sets are listed under [Supported Games](#supported-games).

#### Two-Screen Games

*Hard Dunk*, *OutRunners*, *Stadium Cross* and *Title Fight* run on the System Multi 32, which drives two monitors. Supermodel shows the two screens side by side in one window.

*F1 Exhaust Note* runs on two System 32 boards joined by shared memory, one screen each. Supermodel emulates both boards, shows the second board's screen to the right of the first, and mixes their sound together.

#### Controls

System 32 games use the same inputs as the Model games. A few need a note:

- **_SegaSonic the Hedgehog_:** the trackballs follow the movement of the analog joystick axes, so a mouse works as a trackball. The digital directions turn them too.
- **_Jurassic Park_** and **_Alien3: The Gun_:** see [Light Guns](#light-guns).
- **_Title Fight_:** see [Twin Joysticks](#twin-joysticks).
- **_Air Rescue_:** two analog joysticks and a height lever. The lever starts at the centre. See `InputLeverSpeed` under [Input Options](#input-options).

#### Linked Cabinets

*Rad Rally*, *F1 Super Lap*, *OutRunners* and *Stadium Cross* can link cabinets for races between players. Supermodel simulates the link board, and the machines form a ring through the same options as Model 1 and Model 2: each machine connects to the next, and the last connects back to the first. All the options are under [Network Options](#network-options).

Without `-net`, the board is linked to itself and the game runs alone. For example, two linked copies of *Rad Rally* on one PC:

```
supermodel radr.zip -net -port-in=1970 -port-out=1971
supermodel radr.zip -net -port-in=1971 -port-out=1970
```

By default, the linked machines wait for each other at each frame. To let them run freely, use `-no-net-frame-sync`.

> **TODO (Bart):** Only *Rad Rally* has been tested linked, as two copies on one PC. *F1 Super Lap*, *OutRunners* and *Stadium Cross* are untested.

#### Video

- **Upscaling:** `UpscaleMode` (`-upscalemode`) filters both the tile layers and the sprites. `0` keeps sharp pixels, and draws each one as a block of equal size at any scale.
- **Frame rate:** System 32 runs at 60 Hz, so the default refresh rate and `-true-hz` both give the original speed. With `RefreshRate = 57.524`, System 32 games run about 4% slower.

#### Saving

System 32 games support save states. Each board's EEPROM, where the games keep their settings, is saved as NVRAM.

#### Notes

- **_Jurassic Park_:** the seat's drive board is not emulated. As in MAME, Supermodel patches the game's program so that it runs without one.

> **TODO (Bart):** Add known limitations and the status of each game.

### System 22

> **TODO (Bart):** Introduce Namco's System 22 and Super System 22, why they are here, and how far emulation has come. The notes below are taken from the source and the commit history and need your review.

Namco System 22 and its successor, Super System 22, are Namco's 3D arcade platforms of the mid-1990s. Supermodel emulates both, and their games run like any other game:

```
supermodel ridgerac.zip
```

All 40 ROM sets are listed under [Supported Games](#supported-games).

#### Device ROMs

System 22 games also need the internal ROMs of two Namco custom chips. As in MAME, each is in a ZIP archive of its own, which is not part of any game's ROM set:

| ZIP archive | File | Needed by |
|---|---|---|
| `namcoc71.zip` | `c71.bin` | All System 22 and Super System 22 games. It is the program of the DSPs, which draw the polygons. Without it, there is no 3D. |
| `namcoc74.zip` | `c74.bin` | System 22 games. It is the program of the sound MCU. Without it, there is no sound. Super System 22's MCU has no internal ROM. |

Put them in the same folder as the game's ZIP archive. Supermodel also finds the files inside the game's own archive.

#### Controls

System 22 games use the same inputs as the Model games. A few need a note:

- **_Time Crisis_:** a light gun and its foot pedal (`InputGunPedal`). Hold the pedal to leave cover; release it to hide and reload. See [Light Guns](#light-guns).
- **_Alpine Racer_**, **_Alpine Racer 2_** and **_Alpine Surfer_:** the same controls as *Ski Champ*.
- **_Tokyo Wars_:** the machine gun and cannon buttons of *Desert Tank*.
- **_Air Combat 22_** and **_Cyber Commando_:** two analog joysticks.

#### Linked Cabinets

System 22 cabinets link in a ring, through the same options as the other systems: each machine connects to the next, and the last connects back to the first. All the options are under [Network Options](#network-options). For example, two linked copies of *Ridge Racer 2* on one PC:

```
supermodel ridgera2.zip -net -port-in=1970 -port-out=1971
supermodel ridgera2.zip -net -port-in=1971 -port-out=1970
```

Without `-net`, the game runs alone, as a cabinet with no link cable.

> **TODO (Bart):** Only *Ridge Racer 2* is known to work linked. The link is also used by *Rave Racer*, *Ace Driver*, *Tokyo Wars* and *Dirt Dash*, which are untested.

#### Audio

*Cyber Commando*'s cabinet has rear speakers. Its rear channels are mixed into Supermodel's stereo output with the front ones. The other games have only front speakers.

#### Video

- **Upscaling:** `UpscaleMode` has no effect on System 22.
- **Frame rate:** System 22 runs at 59.904 Hz. The default refresh rate of 60 Hz is very close to it, and `-true-hz` gives the exact rate.

#### Saving

System 22 games support save states. The EEPROM, where the games keep their settings, is saved as NVRAM.

#### Outputs

The games send their lamps and coin counters to [Outputs](#outputs). The names of the lamp bits of the System 22 driving games are not known, so they are sent as raw values.

#### Notes

- **_Alpine Racer 2_:** the camera is offset in parts of the attract mode.
- **_Time Crisis_:** the original hardware can only show a limited number of sprites on each line, and leaves bands of missing sprites. Supermodel does not emulate this limit.

> **TODO (Bart):** Add known limitations and the status of each game.

### PRO-1000

> **TODO (Bart):** Introduce the Real3D PRO-1000, why it is here, and how far emulation has come. The notes below are taken from the source and need your review.

Running PRO-1000 software is very different from running an arcade game. The PRO-1000 is an image generator that a host PC drives over SCSI. Supermodel emulates the image generator. The host program is a separate 32-bit Windows program that runs alongside it.

#### What You Need

- The `pro1000` ROM set, which contains the firmware files `p1_p4.bin` and `p2.bin`.
- A 32-bit Windows PRO-1000 host program, such as an SDK demo.
- `wnaspi32.dll`, a replacement for the ASPI driver DLL. It is included in Windows releases, and [built with Supermodel](#windows) if you have the 32-bit compiler.

#### Running a Host Program

1. Start Supermodel with the PRO-1000 ROM set. It listens for host programs on the TCP port given by `PortIn` (`-port`), which is 1970 by default.

   ```
   supermodel pro1000.zip
   ```

2. Copy `wnaspi32.dll` into the folder of the host program, and run the program.
3. In the "Supermodel PRO-1000 Host" window, enter the host and port of Supermodel. The default is `127.0.0.1`, port 1970.

The DLL connects only once. If the connection is lost, restart the host program.

#### Serial Console

The emulated machine's serial console uses the terminal that Supermodel was started from.

> **TODO (Bart):** Explain what the console is useful for.

#### Hardware Configuration

The `pro1000` entry in `Config/Games.xml` selects the model with `<stepping>`: `1100` for the PRO-1100, `1200` for the PRO-1200 or `1400` for the PRO-1400, with 1, 2 or 4 pixel processors. It selects the polygon memory with `<polygon_memory>` (8, 16, 24 or 32 MB).

> **TODO (Bart):** Add known limitations and which programs have been tested.

## Configuration File

> **TODO (Bart):** Migrate the syntax details and input mapping examples from `Docs/README.txt` section 10 (line 874), including controller settings (line 1059).

Settings are stored in `Config/Supermodel.ini`, which is created the first time you run Supermodel. On Linux, it may be in your home directory instead: see [File Locations on Linux](#file-locations-on-linux). Each section is either `[ Global ]`, or the name of a ROM set for settings that apply only to that game:

```ini
[ Global ]
New3DEngine = true
SoundVolume = 100

; Scud Race
[ scudau ]
SoundVolume = 50
MusicVolume = 200
```

Each value overrides those before it, in this order:

1. Built-in defaults
2. The `[ Global ]` section
3. The section for the game being run
4. The command line

Input mappings and sensitivity settings are read only from the `[ Global ]` section. The file is regenerated when Supermodel saves it (from the GUI or `-config-inputs`), and hand-written comments are not preserved.

### File Locations on Linux

On Windows and macOS, Supermodel's folders are always in the working directory. Linux builds also follow the Unix convention of keeping files in your home directory. They use the first of these locations that applies:

1. **The working directory**, if it contains a `Config/` folder. This is the case when you run Supermodel from the folder you extracted it to.
2. **`~/.supermodel/`**, if it exists. All of the folders are inside it, so the configuration file is `~/.supermodel/Config/Supermodel.ini`.
3. **The XDG base directories.** The configuration goes to `~/.config/supermodel/Config/`, so the file is `~/.config/supermodel/Config/Supermodel.ini`. Everything else goes to `~/.local/share/supermodel/`: `NVRAM/`, `Saves/`, `ROMs/`, `Assets/` and so on. If `~/.config/supermodel` doesn't exist yet and `$XDG_CONFIG_HOME` is set, `$XDG_CONFIG_HOME/supermodel` is used instead. The same goes for `~/.local/share/supermodel` and `$XDG_DATA_HOME`.

Supermodel creates the folders it needs and writes a default `Supermodel.ini`, but it doesn't copy any other files there. It reads `Games.xml` and `Music.xml` from the same `Config/` folder as `Supermodel.ini`, so with the second or third location, copy them there from the release. Otherwise, Supermodel won't recognize any games. It looks for [overlays](#adding-your-own-patches) in the `Overlays/` folder inside the same `Config/` folder. Copy the contents of the release's `Assets/` folder to the `Assets/` folder there too. Alternatively, `-game-xml-file` can point to `Games.xml` wherever it is.

Screenshots and log files are written to the working directory itself with the first location, and to `Screenshots/` and `Log/` folders with the others.

## Reference

### How to Read These Tables

Each row is one option or setting, so most entries show both ways to set it. Not everything has both:

| Example row | Meaning |
|---|---|
| `-vsync`<br>`-no-vsync` and `VSync` | Available both ways |
| `-list-games` and `—` | A command line action, with nothing to store in the configuration file |
| `—` and `ROMDirectory` | Set only in the configuration file or the GUI |

- **Command line:** options are case sensitive, and no spaces are allowed around `=`. Write `-ss=2`, not `-ss = 2`.
- **Booleans:** settings accept `true`/`false`, `on`/`off`, `yes`/`no` and `1`/`0`.
- **Default:** the value used if neither the configuration file nor the command line sets it.

### General

| Command line | Setting | Default | Description |
|---|---|---|---|
| `-?`<br>`-h`<br>`-help`<br>`--help` | — | — | Print command line help and quit. |
| `-version`<br>`--version` | — | — | Print the version and quit. |
| `-list-games` | — | — | List all recognized ROM sets and quit. Not all of them are playable yet. |
| `-list-patches`<br>`-list-patches=<romset>` | — | — | List the [ROM patch sets](#rom-patches) of all games, or of one game, and quit. |
| `-game-xml-file=<file>` | `GameXMLFile` | `Config/Games.xml` | ROM set definition file. Global section only. |
| `-game-xml-overlay-dir=<dir>` | `GameXMLOverlayDirectory` | `Config/Overlays` | Folder of [overlays](#adding-your-own-patches): files named `<romset>.xml` that add ROM patches to one game each. Global section only. |
| `-log-output=<outputs>` | — | `Supermodel.log` | Comma-separated log destinations: `stdout`, `stderr`, `syslog`, or file names. |
| `-log-level=<level>` | — | `info` | Logging threshold: `debug`, `info`, `error` or `all`. |

### Core

| Command line | Setting | Default | Description |
|---|---|---|---|
| `-threads`<br>`-no-threads` | `MultiThreaded` | `true` | Run emulation in multiple threads. Disabling runs everything in a single thread, which is slower. *Model 3, PRO-1000, and the Model 1 low-level geometrizer.* |
| `-gpu-multi-threaded`<br>`-no-gpu-thread` | `GPUMultiThreaded` | `true` | Run graphics rendering in a separate thread. *Model 3 and PRO-1000.* |
| `-idle-skip`<br>`-no-idle-skip` | `IdleSkip` | `true` | Detect PowerPC idle loops and skip to the next event, which saves host CPU time without changing emulated timing. Disable if a game behaves differently with it on. |
| `-ppc-frequency=<mhz>` | `PowerPCFrequency` | `0` | PowerPC frequency in MHz. `0` matches the hardware: 66 MHz for Step 1.0, 100 MHz for Step 1.5, and 166 MHz for Step 2.x. Higher values let games do more per frame but may slow Supermodel down. Lower values can improve performance but may cause timing problems. The GUI offers 0 to 200. *Model 3 and PRO-1000.* |
| `-high-level-geometrizer`<br>`-no-high-level-geometrizer` | `HighLevelGeometrizer` | `true` | Simulate the video board's geometrizer (fast) instead of running its DSP programs (more accurate, slower). On Model 1, the low-level DSPs each get a thread if there are at least 4 CPU cores and `MultiThreaded` is on. *Model 1 and Model 2. On Model 2, only 2B games have the low-level option.* |
| `-load-state=<file>` | `InitStateFile` | *(none)* | Load this save state after starting. |
| `-patches=<list>` | `Patches` | *(none)* | Changes to the game's default [ROM patch sets](#rom-patches), separated by commas: `+name` or `name` turns one on, `-name` turns one off. Put it in the game's section. |
| — | `ROMDirectory` | `ROMs/` | Folder where the GUI looks for `<romset>.zip`. Not used when a ROM set is given on the command line. |

### Video Options

| Command line | Setting | Default | Description |
|---|---|---|---|
| `-print-gl-info` | — | — | Print OpenGL driver information and quit. |
| `-res=<x>,<y>` | `XResolution`<br>`YResolution` | `496`<br>`384` | Display resolution in pixels. The default is the Model 3's native resolution. |
| `-window-pos=<x>,<y>` | `WindowXPosition`<br>`WindowYPosition` | *(centered)* | Window position. |
| `-fullscreen`<br>`-window` | `FullScreen` | `false` | Run in full screen or in a window. |
| `-borderless` | `BorderlessWindow` | `false` | Windowed mode with no border. |
| `-ss=<n>` | `Supersampling` | `1` | Supersampling, from `1` to `8`. |
| `-wide-screen`<br>`-no-wide-screen` | `WideScreen` | `false` | Expand the 3D field of view to the screen width. |
| `-wide-bg`<br>`-no-wide-bg` | `WideBackground` | `false` | With wide-screen on, also expand the 2D background layer to the screen width. |
| `-stretch`<br>`-no-stretch` | `Stretch` | `false` | Fit the viewport to the resolution, ignoring the aspect ratio. |
| `-upscalemode=<n>` | `UpscaleMode` | `2` | Filter for upscaling the 2D layers:<br>`0` none (sharp pixels)<br>`1` biquintic<br>`2` bilinear<br>`3` bicubic |
| `-crtcolors=<n>` | `CRTcolors` | `0` | CRT color emulation:<br>`0` none<br>`1` ARI/D93 (Japanese games)<br>`2` PVM_20M2U/D93<br>`3` BT601_525/D93<br>`4` BT601_525/D65 (US games)<br>`5` BT601_625/D65 (European and Australian games) |
| `-throttle`<br>`-no-throttle` | `Throttle` | `true` | Lock the frame rate. Unthrottled operation may not work on some systems, because graphics drivers can lock the refresh rate themselves. |
| `-vsync`<br>`-no-vsync` | `VSync` | `true` | Lock to the vertical refresh rate. |
| `-true-hz` | `RefreshRate` | `60` | Refresh rate in Hz, with millihertz accuracy. `0` (set by `-true-hz`) selects the original rate of the system: 57.52 Hz on Model 1 and Model 2, 57.524 Hz on Model 3 and PRO-1000, 60 Hz on System 32, and 59.904 Hz on System 22. Other values must be from `50` to `120`. Each frame runs one frame of the game, so the rate also sets the speed of the game and its sound. Rates other than 60 Hz can cause judder on 60 Hz displays. |
| `-show-fps`<br>`-no-fps` | `ShowFrameRate` | `false` | Show the frame rate in the window title bar. |
| `-crosshairs=<n>` | `Crosshairs` | `0` | Crosshairs in gun games: `0` none, `1` player 1, `2` player 2, `3` both. |
| `-crosshair-style=<s>` | `CrosshairStyle` | `vector` | Crosshair style: `vector` or `bmp`. |
| `-new3d`<br>`-legacy3d` | `New3DEngine` | `true` | Use the new 3D engine by Ian Curtis, or the legacy engine (faster but less accurate). *Model 3. `-legacy3d` is not available on macOS.* |
| `-quad-rendering`<br>`-no-quad-rendering` | `QuadRendering` | `true` | Render quads properly, or as triangles. |
| `-no-white-flash`<br>`-white-flash` | `NoWhiteFlash` | `false` | Disable the white flash when games disable 3D rendering. |
| `-multi-texture`<br>`-no-multi-texture` | `MultiTexture` | `false` | Use 8 texture maps for decoding instead of one. *Legacy engine. Not available on macOS.* |
| `-vert-shader=<file>` | `VertexShader` | *(built in)* | External GLSL vertex shader for 3D rendering. Intended for developers. *Legacy engine. Not available on macOS.* |
| `-frag-shader=<file>` | `FragmentShader` | *(built in)* | External GLSL fragment shader for 3D rendering. Intended for developers. *Legacy engine. Not available on macOS.* |

### Audio Options

| Command line | Setting | Default | Description |
|---|---|---|---|
| `-sound-volume=<v>` | `SoundVolume` | `100` | Sound board volume in percent, from `0` (muted) to `200`. |
| `-music-volume=<v>` | `MusicVolume` | `100` | Digital Sound Board (MPEG music) volume in percent, from `0` (muted) to `200`. |
| `-balance=<b>` | `Balance` | `0` | Balance between the two sound processors (front and rear speakers) in percent, from `-100` to `100`. |
| — | `BalanceLeftRight` | `0` | Output mixer balance in percent, from `-100` to `100`. Negative values attenuate the left channels, and positive values the right. |
| — | `BalanceFrontRear` | `0` | Output mixer balance in percent, from `-100` to `100`. Negative values attenuate the front channels, and positive values the rear. |
| `-channels=<c>` | `NbSoundChannels` | `4` | Sound channels on the host: `1`, `2` or `4`. |
| `-flip-stereo`<br>`-no-flip-stereo` | `FlipStereo` | `false` | Swap the left and right channels. |
| `-sound`<br>`-no-sound` | `EmulateSound` | `true` | Emulate the sound board (sound effects). Disabling stops it being emulated at all, rather than muting it. |
| `-dsb`<br>`-no-dsb` | `EmulateDSB` | `true` | Emulate the Digital Sound Board (MPEG music). Disabling stops it being emulated at all, rather than muting it. |

### Network Options

| Command line | Setting | Default | Description |
|---|---|---|---|
| `-net`<br>`-no-net` | `Network` | `false` | Link machines: the Model 3 net board, the Model 1, Model 2 and System 32 communication boards, and the System 22 link. |
| `-simulate-netboard`<br>`-emulate-netboard` | `SimulateNet` | `true` | Simulate the net board, or emulate it. `-emulate-netboard` requires `-no-threads`. *Model 3.* |
| `-net-frame-sync`<br>`-no-net-frame-sync` | `NetFrameSync` | `true` | Linked machines wait for each other at each frame. *Model 1, Model 2, System 32, System 22.* Model 3 always waits. |
| `-port=<n>`<br>`-port-in=<n>` | `PortIn` | `1970` | TCP port of this machine, for links between machines and PRO-1000 host programs. |
| `-port-out=<n>` | `PortOut` | `1971` | TCP port of the next machine. |
| `-address-out=<addr>` | `AddressOut` | `127.0.0.1` | Address of the next machine. |

### Input Options

Sensitivity settings are read only from the `[ Global ]` section.

| Command line | Setting | Default | Description |
|---|---|---|---|
| `-config-inputs` | — | — | Configure keyboards, mice and game controllers interactively. |
| `-print-inputs` | — | — | Print the current input configuration. |
| `-input-system=<s>` | `InputSystem` | Windows: `dinput`<br>Others: `sdl` | Input system: `sdl` or `sdlgamepad`. On Windows, also `dinput`, `xinput` or `rawinput`. |
| — | `InputKeySensitivity` | `25` | How fast analog controls respond to keys, as the percentage of the full range they move each frame, from `1` to `100`. Decimals are allowed. |
| — | `InputKeyDecaySpeed` | `50` | How fast analog controls return to rest after a key is released, as a percentage of the attack speed, from `1` to `200`. Decimals are allowed. |
| — | `InputDigitalSensitivity` | `25` | As `InputKeySensitivity`, for mouse buttons and joystick buttons and hats. |
| — | `InputDigitalDecaySpeed` | `50` | As `InputKeyDecaySpeed`, for mouse buttons and joystick buttons and hats. |
| — | `InputLeverSpeed` | `2` | How fast a lever moves while its up or down button is held, as the percentage of its full range it moves each frame, from `0.1` to `100`. The default moves the lever through its full range in about a second. Applies to the throttle in *Wing War* and *Star Wars Arcade*, and the height lever in *Air Rescue* and *Desert Tank*. |
| — | `InputMouseXDeadZone`<br>`InputMouseYDeadZone`<br>`InputMouseZDeadZone` | `0` | Region at the center of the display in which the mouse is inactive, as a percentage from `0` to `99`. |
| — | `InputJoy<axis>DeadZone` | `3` | Dead zone of an axis as a percentage of its range, from `0` to `99`. |
| — | `InputJoy<axis>Saturation` | `100` | Axis position treated as fully pressed, as a percentage of its range, from `1` to `200`. |
| — | `InputJoy<axis>MinVal`<br>`InputJoy<axis>OffVal`<br>`InputJoy<axis>MaxVal` | `-32768`<br>`0`<br>`32767` | Minimum, rest and maximum values of an axis. Usually set by calibration. |
| — | `InputAutoTrigger`<br>`InputAutoTrigger2` | `0` | If `1`, the off-screen button also reloads automatically, with no need to pull the trigger. |

`<axis>` is `X`, `Y`, `Z`, `RX`, `RY`, `RZ`, `S1` or `S2`, and applies to all joysticks. To target one joystick, put its number first: `InputJoy1XDeadZone`, `InputJoy2RZSaturation`.

### Force Feedback Options

| Command line | Setting | Default | Description |
|---|---|---|---|
| `-force-feedback`<br>`-no-force-feedback` | `ForceFeedback` | `false` | Enable force feedback. Requires a game with a drive board and its ROM. |
| — | `DirectInputConstForceLeftMax`<br>`DirectInputConstForceRightMax` | `100` | Maximum constant force strength to the left and right, in percent. *Windows.* |
| — | `DirectInputSelfCenterMax` | `100` | Maximum self-centering strength in percent. *Windows.* |
| — | `DirectInputFrictionMax` | `100` | Maximum friction strength in percent. *Windows.* |
| — | `DirectInputVibrateMax` | `100` | Maximum vibration strength in percent. *Windows.* |
| — | `XInputConstForceThreshold` | `30` | How strong a constant force command must be before it is sent as vibration, from `0` to `100`. *Windows.* |
| — | `XInputConstForceMax` | `100` | Vibration strength for simulated constant force, in percent. *Windows.* |
| — | `XInputVibrateMax` | `100` | Maximum vibration strength in percent. *Windows.* |
| — | `XInputStereoVibration` | `true` | Vibrate with both motors. *Windows.* |
| — | `SDLConstForceMax` | `100` | Maximum constant force strength in percent. |
| — | `SDLSelfCenterMax` | `100` | Maximum self-centering strength in percent. |
| — | `SDLFrictionMax` | `100` | Maximum friction strength in percent. |
| — | `SDLVibrateMax` | `100` | Maximum vibration strength in percent. |
| — | `SDLConstForceThreshold` | `30` | Constant force threshold, from `0` to `100`. |

### Output Options

| Command line | Setting | Default | Description |
|---|---|---|---|
| `-outputs=<s>` | `Outputs` | `none` | MAME Hooker-compatible outputs: `none`, `net`, or on Windows `win` (Windows messages). |
| — | `OutputsWithLF` | `false` | With `net`, terminate messages with a line ending. |
| — | `OutputsTCPPort` | `8000` | With `net`, TCP port for messages. |
| — | `OutputsUDPBroadcastPort` | `8001` | With `net`, UDP broadcast port for messages. |

### Debug Options

| Command line | Setting | Default | Description |
|---|---|---|---|
| `-dump-memory` | `DumpMemory` | `false` | Write memory regions to files on exit. |
| `-dump-textures` | `DumpTextures` | `false` | Write textures to bitmap image files on exit. |
| `-enter-debugger` | — | — | Enter the debugger at the start of emulation. *[Debugger builds](#enabling-the-debugger) only.* |
| `-disable-debugger` | — | — | Completely disable the debugger. *[Debugger builds](#enabling-the-debugger) only.* |
| `-gfx-state=<file>` | — | — | Produce a graphics analysis for a save state. Works only with the legacy 3D engine, and needs a `GraphicsAnalysis` directory. *Builds with `DEBUG` defined only.* |

### Advanced Settings

These settings have no command line option and do not appear in the GUI. They are mainly useful for development and may change without notice.

> **TODO (Bart):** Decide whether to publish these. The code reads them but they aren't declared in `DefaultConfig()`. Please check the descriptions, which come from reading the code.

| Command line | Setting | Default | Description |
|---|---|---|---|
| — | `ForceFeedbackStrength` | `5` | Drive board force feedback strength. |
| — | `MaxTexMaps` | `9` | Upper limit on texture maps, also limited by the GPU. *Legacy engine.* |
| — | `MaxTexMapExtent` | `4` | Upper limit on texture map size, in multiples of 2048, also limited by the GPU. *Legacy engine.* |
| — | `SoftwareRendering` | `false` | Draw each frame in software instead of with OpenGL. This is slow, and is meant for debugging: the software renderer is the reference for the OpenGL one. *Model 1, Model 2, System 32, System 22.* |
| — | `Model1EdgeExpand` | `0.5` | Polygon edge expansion in the renderer. *Model 1.* |
| — | `Model1CrackFill` | `true` | Fill cracks between polygons in the renderer. *Model 1.* |
| — | `Model1LogIO`<br>`Model2LogIO` | `false` | Log I/O accesses. *Model 1, Model 2.* |

### Input Mappings

Input mappings have no command line options and are read only from the `[ Global ]` section. The easiest way to set them is with `-config-inputs`. To edit them by hand, see the [Configuration File](#configuration-file) section. The defaults below are the values written to a new `Supermodel.ini`.

<details>
<summary><b>Emulator Controls</b> (18)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputUIExit` | Exit UI | `KEY_ESCAPE` |
| `InputUIReset` | Reset | `KEY_ALT+KEY_R` |
| `InputUIPause` | Pause | `KEY_ALT+KEY_P` |
| `InputUIFullScreen` | Toggle Fullscreen | `KEY_ALT+KEY_RETURN` |
| `InputUISaveState` | Save State | `KEY_F5` |
| `InputUIChangeSlot` | Change Save Slot | `KEY_F6` |
| `InputUILoadState` | Load State | `KEY_F7` |
| `InputUIMusicVolUp` | Increase Music Volume | `KEY_F10` |
| `InputUIMusicVolDown` | Decrease Music Volume | `KEY_F9` |
| `InputUISoundVolUp` | Increase Sound Volume | `KEY_F12` |
| `InputUISoundVolDown` | Decrease Sound Volume | `KEY_F11` |
| `InputUIClearNVRAM` | Clear NVRAM | `KEY_ALT+KEY_N` |
| `InputUISelectCrosshairs` | Select Crosshairs | `KEY_ALT+KEY_I` |
| `InputUIToggleFrameLimit` | Toggle Frame Limiting | `KEY_ALT+KEY_T` |
| `InputUIDumpInputState` | Dump Input State | `KEY_ALT+KEY_U` |
| `InputUIDumpTimings` | Dump Frame Timings | `KEY_ALT+KEY_O` |
| `InputUIScreenShot` | Screenshot | `KEY_ALT+KEY_S` |
| `InputUIEnterDebugger` | Enter Debugger | `KEY_ALT+KEY_B` |

</details>

<details>
<summary><b>Common Controls</b> (8)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputStart1` | P1 Start | `KEY_1,JOY1_BUTTON9` |
| `InputStart2` | P2 Start | `KEY_2,JOY2_BUTTON9` |
| `InputCoin1` | P1 Coin | `KEY_3,JOY1_BUTTON10` |
| `InputCoin2` | P2 Coin | `KEY_4,JOY2_BUTTON10` |
| `InputServiceA` | Service A | `KEY_5` |
| `InputServiceB` | Service B | `KEY_7` |
| `InputTestA` | Test A | `KEY_6` |
| `InputTestB` | Test B | `KEY_8` |

</details>

<details>
<summary><b>4-Way Joysticks</b> (8)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputJoyUp` | P1 Joystick Up | `KEY_UP,JOY1_UP` |
| `InputJoyDown` | P1 Joystick Down | `KEY_DOWN,JOY1_DOWN` |
| `InputJoyLeft` | P1 Joystick Left | `KEY_LEFT,JOY1_LEFT` |
| `InputJoyRight` | P1 Joystick Right | `KEY_RIGHT,JOY1_RIGHT` |
| `InputJoyUp2` | P2 Joystick Up | `JOY2_UP` |
| `InputJoyDown2` | P2 Joystick Down | `JOY2_DOWN` |
| `InputJoyLeft2` | P2 Joystick Left | `JOY2_LEFT` |
| `InputJoyRight2` | P2 Joystick Right | `JOY2_RIGHT` |

</details>

<details>
<summary><b>Fighting Game Buttons</b> (8)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputPunch` | P1 Punch | `KEY_A,JOY1_BUTTON1` |
| `InputKick` | P1 Kick | `KEY_S,JOY1_BUTTON2` |
| `InputGuard` | P1 Guard | `KEY_D,JOY1_BUTTON3` |
| `InputEscape` | P1 Escape | `KEY_F,JOY1_BUTTON4` |
| `InputPunch2` | P2 Punch | `JOY2_BUTTON1` |
| `InputKick2` | P2 Kick | `JOY2_BUTTON2` |
| `InputGuard2` | P2 Guard | `JOY2_BUTTON3` |
| `InputEscape2` | P2 Escape | `JOY2_BUTTON4` |

</details>

<details>
<summary><b><i>Spikeout</i> Buttons</b> (4)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputShift` | Shift | `KEY_A,JOY1_BUTTON1` |
| `InputBeat` | Beat | `KEY_S,JOY1_BUTTON2` |
| `InputCharge` | Charge | `KEY_D,JOY1_BUTTON3` |
| `InputJump` | Jump | `KEY_F,JOY1_BUTTON4` |

</details>

<details>
<summary><b><i>Virtua Striker</i> Buttons</b> (6)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputShortPass` | P1 Short Pass | `KEY_A,JOY1_BUTTON1` |
| `InputLongPass` | P1 Long Pass | `KEY_S,JOY1_BUTTON2` |
| `InputShoot` | P1 Shoot | `KEY_D,JOY1_BUTTON3` |
| `InputShortPass2` | P2 Short Pass | `JOY2_BUTTON1` |
| `InputLongPass2` | P2 Long Pass | `JOY2_BUTTON2` |
| `InputShoot2` | P2 Shoot | `JOY2_BUTTON3` |

</details>

<details>
<summary><b>Racing: Steering and Pedals</b> (7)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputSteeringLeft` | Steer Left | `KEY_LEFT` |
| `InputSteeringRight` | Steer Right | `KEY_RIGHT` |
| `InputSteering` | Full Steering | `JOY1_XAXIS` |
| `InputAccelerator` | Accelerator Pedal | `KEY_UP,JOY1_UP` |
| `InputBrake` | Brake Pedal/Front Brake | `KEY_DOWN,JOY1_DOWN` |
| `InputGearShiftUp` | Shift Up | `KEY_Y` |
| `InputGearShiftDown` | Shift Down | `KEY_H` |

</details>

<details>
<summary><b>Racing: 4-Speed Shifter</b> (5)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputGearShift1` | Shift 1 | `KEY_Q,JOY1_BUTTON5` |
| `InputGearShift2` | Shift 2 | `KEY_W,JOY1_BUTTON6` |
| `InputGearShift3` | Shift 3 | `KEY_E,JOY1_BUTTON7` |
| `InputGearShift4` | Shift 4 | `KEY_R,JOY1_BUTTON8` |
| `InputGearShiftN` | Shift Neutral | `KEY_T` |

</details>

<details>
<summary><b>Racing: 4 VR View Buttons</b> (4)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputVR1` | VR1 | `KEY_A,JOY1_BUTTON1` |
| `InputVR2` | VR2 | `KEY_S,JOY1_BUTTON2` |
| `InputVR3` | VR3 | `KEY_D,JOY1_BUTTON3` |
| `InputVR4` | VR4 | `KEY_F,JOY1_BUTTON4` |

</details>

<details>
<summary><b>Racing: Single View Button</b> (1)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputViewChange` | View Change | `KEY_A,JOY1_BUTTON1` |

</details>

<details>
<summary><b>Racing: Handbrake</b> (1)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputHandBrake` | Hand Brake | `KEY_S,JOY1_BUTTON2` |

</details>

<details>
<summary><b><i>Harley-Davidson</i></b> (2)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputRearBrake` | Rear Brake | `KEY_S,JOY1_BUTTON2` |
| `InputMusicSelect` | Music Selection | `KEY_D,JOY1_BUTTON3` |

</details>

<details>
<summary><b><i>Virtual On</i> Twin Joysticks</b> (20)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputTwinJoyTurnLeft` | Macro Turn Left | `KEY_Q,JOY1_RXAXIS_NEG` |
| `InputTwinJoyTurnRight` | Macro Turn Right | `KEY_W,JOY1_RXAXIS_POS` |
| `InputTwinJoyForward` | Macro Forward | `KEY_UP,JOY1_YAXIS_NEG` |
| `InputTwinJoyReverse` | Macro Reverse | `KEY_DOWN,JOY1_YAXIS_POS` |
| `InputTwinJoyStrafeLeft` | Macro Strafe Left | `KEY_LEFT,JOY1_XAXIS_NEG` |
| `InputTwinJoyStrafeRight` | Macro Strafe Right | `KEY_RIGHT,JOY1_XAXIS_POS` |
| `InputTwinJoyJump` | Macro Jump | `KEY_E,JOY1_BUTTON1` |
| `InputTwinJoyCrouch` | Macro Crouch | `KEY_R,JOY1_BUTTON2` |
| `InputTwinJoyLeft1` | Left Joystick Left | *(none)* |
| `InputTwinJoyLeft2` | Right Joystick Left | *(none)* |
| `InputTwinJoyRight1` | Left Joystick Right | *(none)* |
| `InputTwinJoyRight2` | Right Joystick Right | *(none)* |
| `InputTwinJoyUp1` | Left Joystick Up | *(none)* |
| `InputTwinJoyUp2` | Right Joystick Up | *(none)* |
| `InputTwinJoyDown1` | Left Joystick Down | *(none)* |
| `InputTwinJoyDown2` | Right Joystick Down | *(none)* |
| `InputTwinJoyShot1` | Left Shot Trigger | `KEY_A,JOY1_BUTTON5` |
| `InputTwinJoyShot2` | Right Shot Trigger | `KEY_S,JOY1_BUTTON6` |
| `InputTwinJoyTurbo1` | Left Turbo | `KEY_Z,JOY1_BUTTON7` |
| `InputTwinJoyTurbo2` | Right Turbo | `KEY_X,JOY1_BUTTON8` |

</details>

<details>
<summary><b>Analog Joystick</b> (10)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputAnalogJoyLeft` | Analog Left | `KEY_LEFT` |
| `InputAnalogJoyRight` | Analog Right | `KEY_RIGHT` |
| `InputAnalogJoyUp` | Analog Up | `KEY_UP` |
| `InputAnalogJoyDown` | Analog Down | `KEY_DOWN` |
| `InputAnalogJoyX` | Analog X-Axis | `JOY_XAXIS,MOUSE_XAXIS` |
| `InputAnalogJoyY` | Analog Y-Axis | `JOY_YAXIS,MOUSE_YAXIS` |
| `InputAnalogJoyTrigger` | Trigger Button 1 | `KEY_A,JOY_BUTTON1,MOUSE_LEFT_BUTTON` |
| `InputAnalogJoyTrigger2` | Trigger Button 2 | `KEY_D,JOY_BUTTON2` |
| `InputAnalogJoyEvent` | Event Button 1 | `KEY_S,JOY_BUTTON2,MOUSE_RIGHT_BUTTON` |
| `InputAnalogJoyEvent2` | Event Button 2 | *(none)* |

</details>

<details>
<summary><b>Light Guns</b> (16)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputGunLeft` | P1 Gun Left | `KEY_LEFT` |
| `InputGunRight` | P1 Gun Right | `KEY_RIGHT` |
| `InputGunUp` | P1 Gun Up | `KEY_UP` |
| `InputGunDown` | P1 Gun Down | `KEY_DOWN` |
| `InputGunX` | P1 Gun X-Axis | `MOUSE_XAXIS,JOY1_XAXIS` |
| `InputGunY` | P1 Gun Y-Axis | `MOUSE_YAXIS,JOY1_YAXIS` |
| `InputTrigger` | P1 Trigger | `KEY_A,JOY1_BUTTON1,MOUSE_LEFT_BUTTON` |
| `InputOffscreen` | P1 Point Off-screen | `KEY_S,JOY1_BUTTON2,MOUSE_RIGHT_BUTTON` |
| `InputGunLeft2` | P2 Gun Left | *(none)* |
| `InputGunRight2` | P2 Gun Right | *(none)* |
| `InputGunUp2` | P2 Gun Up | *(none)* |
| `InputGunDown2` | P2 Gun Down | *(none)* |
| `InputGunX2` | P2 Gun X-Axis | `JOY2_XAXIS` |
| `InputGunY2` | P2 Gun Y-Axis | `JOY2_YAXIS` |
| `InputTrigger2` | P2 Trigger | `JOY2_BUTTON1` |
| `InputOffscreen2` | P2 Point Off-screen | `JOY2_BUTTON2` |

</details>

<details>
<summary><b>Analog Guns</b> (16)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputAnalogGunLeft` | P1 Analog Gun Left | `KEY_LEFT` |
| `InputAnalogGunRight` | P1 Analog Gun Right | `KEY_RIGHT` |
| `InputAnalogGunUp` | P1 Analog Gun Up | `KEY_UP` |
| `InputAnalogGunDown` | P1 Analog Gun Down | `KEY_DOWN` |
| `InputAnalogGunX` | P1 Analog Gun X-Axis | `MOUSE_XAXIS,JOY1_XAXIS` |
| `InputAnalogGunY` | P1 Analog Gun Y-Axis | `MOUSE_YAXIS,JOY1_YAXIS` |
| `InputAnalogTriggerLeft` | P1 Analog Gun Left Trigger | `KEY_A,JOY1_BUTTON1,MOUSE_LEFT_BUTTON` |
| `InputAnalogTriggerRight` | P1 Analog Gun Right Trigger | `KEY_S,JOY1_BUTTON2,MOUSE_RIGHT_BUTTON` |
| `InputAnalogGunLeft2` | P2 Analog Gun Left | *(none)* |
| `InputAnalogGunRight2` | P2 Analog Gun Right | *(none)* |
| `InputAnalogGunUp2` | P2 Analog Gun Up | *(none)* |
| `InputAnalogGunDown2` | P2 Analog Gun Down | *(none)* |
| `InputAnalogGunX2` | P2 Analog Gun X-Axis | *(none)* |
| `InputAnalogGunY2` | P2 Analog Gun Y-Axis | *(none)* |
| `InputAnalogTriggerLeft2` | P2 Analog Gun Left Trigger | *(none)* |
| `InputAnalogTriggerRight2` | P2 Analog Gun Right Trigger | *(none)* |

</details>

<details>
<summary><b><i>Ski Champ</i></b> (11)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputSkiLeft` | Ski Champ Left | `KEY_LEFT` |
| `InputSkiRight` | Ski Champ Right | `KEY_RIGHT` |
| `InputSkiUp` | Ski Champ Up | `KEY_UP` |
| `InputSkiDown` | Ski Champ Down | `KEY_DOWN` |
| `InputSkiX` | Ski Champ X-Axis | `JOY1_XAXIS` |
| `InputSkiY` | Ski Champ Y-Axis | `JOY1_YAXIS` |
| `InputSkiPollLeft` | Ski Champ Poll Left | `KEY_A,JOY1_BUTTON1` |
| `InputSkiPollRight` | Ski Champ Poll Right | `KEY_S,JOY1_BUTTON2` |
| `InputSkiSelect1` | Ski Champ Select 1 | `KEY_Q,JOY1_BUTTON3` |
| `InputSkiSelect2` | Ski Champ Select 2 | `KEY_W,JOY1_BUTTON4` |
| `InputSkiSelect3` | Ski Champ Select 3 | `KEY_E,JOY1_BUTTON5` |

</details>

<details>
<summary><b><i>Magical Truck Adventure</i></b> (8)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputMagicalLeverUp1` | P1 Magical Lever Up | `KEY_UP` |
| `InputMagicalLeverDown1` | P1 Magical Lever Down | `KEY_DOWN` |
| `InputMagicalLeverUp2` | P2 Magical Lever Up | *(none)* |
| `InputMagicalLeverDown2` | P2 Magical Lever Down | *(none)* |
| `InputMagicalLever1` | P1 Magical Lever | `JOY1_YAXIS` |
| `InputMagicalLever2` | P2 Magical Lever | `JOY2_YAXIS` |
| `InputMagicalPedal1` | P1 Magical Pedal | `KEY_A,JOY1_BUTTON1` |
| `InputMagicalPedal2` | P2 Magical Pedal | `KEY_S,JOY2_BUTTON1` |

</details>

<details>
<summary><b><i>Sega Bass Fishing</i></b> (16)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputFishingRodLeft` | Rod Left | `KEY_LEFT` |
| `InputFishingRodRight` | Rod Right | `KEY_RIGHT` |
| `InputFishingRodUp` | Rod Up | `KEY_UP` |
| `InputFishingRodDown` | Rod Down | `KEY_DOWN` |
| `InputFishingStickLeft` | Stick Left | `KEY_A` |
| `InputFishingStickRight` | Stick Right | `KEY_D` |
| `InputFishingStickUp` | Stick Up | `KEY_W` |
| `InputFishingStickDown` | Stick Down | `KEY_S` |
| `InputFishingRodX` | Rod X-Axis | `JOY1_XAXIS` |
| `InputFishingRodY` | Rod Y-Axis | `JOY1_YAXIS` |
| `InputFishingReel` | Reel Speed | `KEY_SPACE,JOY1_ZAXIS_POS` |
| `InputFishingStickX` | Stick X-Axis | `JOY1_RXAXIS` |
| `InputFishingStickY` | Stick Y-Axis | `JOY1_RYAXIS` |
| `InputFishingCast` | Cast | `KEY_Z,JOY1_BUTTON1` |
| `InputFishingSelect` | Select | `KEY_X,JOY1_BUTTON2` |
| `InputFishingTension` | Tension | `KEY_T,JOY1_ZAXIS_NEG` |

</details>

<details>
<summary><b>Throttle Lever</b> (3)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputThrottleUp` | Throttle Up | `KEY_X` |
| `InputThrottleDown` | Throttle Down | `KEY_Z` |
| `InputThrottle` | Throttle | `JOY1_ZAXIS_POS` |

</details>

<details>
<summary><b>Height Lever</b> (3)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputHeightLeverUp` | Height Lever Up | `KEY_X` |
| `InputHeightLeverDown` | Height Lever Down | `KEY_Z` |
| `InputHeightLever` | Height Lever | `JOY1_ZAXIS` |

</details>

<details>
<summary><b><i>Desert Tank</i> Buttons</b> (2)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputDesertTankMachineGun` | Machine Gun | `KEY_U,JOY2_BUTTON1` |
| `InputDesertTankCannon` | Cannon | `KEY_O,JOY2_BUTTON2` |

</details>

<details>
<summary><b>Light Gun Pedal</b> (1)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputGunPedal` | P1 Gun Pedal | `KEY_D,JOY1_BUTTON3,MOUSE_MIDDLE_BUTTON` |

</details>

<details>
<summary><b>Flight Game View Buttons</b> (4)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputFlightView1` | View 1 | `KEY_Q` |
| `InputFlightView2` | View 2 | `KEY_W` |
| `InputFlightView3` | View 3 | `KEY_E` |
| `InputFlightView4` | View 4 | `KEY_R` |

</details>

<details>
<summary><b>Second Analog Joystick</b> (8)</summary>

| Setting | Control | Default |
|---|---|---|
| `InputAnalogJoy2Left` | Analog 2 Left | `KEY_J` |
| `InputAnalogJoy2Right` | Analog 2 Right | `KEY_L` |
| `InputAnalogJoy2Up` | Analog 2 Up | `KEY_I` |
| `InputAnalogJoy2Down` | Analog 2 Down | `KEY_K` |
| `InputAnalogJoy2X` | Analog 2 X-Axis | `JOY2_XAXIS` |
| `InputAnalogJoy2Y` | Analog 2 Y-Axis | `JOY2_YAXIS` |
| `InputAnalogJoy2Trigger` | Analog 2 Trigger Button 1 | `KEY_U,JOY2_BUTTON1` |
| `InputAnalogJoy2Trigger2` | Analog 2 Trigger Button 2 | `KEY_O,JOY2_BUTTON2` |

</details>

## Supported Games

> **TODO (Bart):** Add compatibility status and comments. The manual's section 3 (line 143) has a Model 3 matrix to start from. Add a shots-or-status summary at the top if you like.

`Config/Games.xml` defines 260 ROM sets, listed below. Not all of them are playable yet.

<details>
<summary><b>Sega Model 1</b> (10)</summary>

| ROM set | Title | Version | Year | Hardware |
|---|---|---|---|---|
| `netmerc` | NetMerc | — | 1993 | Model 1 |
| `swa` | Star Wars Arcade | US | 1994 | Model 1 |
| `swaj` | Star Wars Arcade | Japan | 1994 | Model 1 |
| `vf` | Virtua Fighter | — | 1993 | Model 1 |
| `vr` | Virtua Racing | — | 1992 | Model 1 |
| `vformula` | Virtua Formula | — | 1993 | Model 1 |
| `wingwar` | Wing War | World | 1994 | Model 1 |
| `wingwaru` | Wing War | US | 1994 | Model 1 |
| `wingwarj` | Wing War | Japan | 1994 | Model 1 |
| `wingwar360` | Wing War R360 | US | 1994 | Model 1 |

</details>

<details>
<summary><b>Sega Model 2</b> (91)</summary>

| ROM set | Title | Version | Year | Hardware |
|---|---|---|---|---|
| `airwlkrs` | Air Walkers | — | 1997 | Model 2A |
| `bel` | Behind Enemy Lines | — | 1997 | Model 2C |
| `daytona` | Daytona USA | Revision A | 1994 | Model 2 |
| `daytonase` | Daytona USA Special Edition | Revision A | 1994 | Model 2 |
| `daytona93` | Daytona USA | — | 1993 | Model 2 |
| `daytonas` | Daytona USA | with Saturn advertisements | 1994 | Model 2 |
| `daytonat` | Daytona USA | Turbo hack, set 1 | 1994 | Model 2 |
| `daytonata` | Daytona USA | Turbo hack, set 2 | 1994 | Model 2 |
| `daytonam` | Daytona USA | To The MAXX | 2001 | Model 2 |
| `daytonagtx` | Daytona USA | GTX 2004 Edition | 2003 | Model 2 |
| `desert` | Desert Tank | — | 1994 | Model 2 |
| `doa` | Dead or Alive | Model 2B, Revision C | 1996 | Model 2B |
| `doaa` | Dead or Alive | Model 2A, Revision A | 1996 | Model 2A |
| `doaab` | Dead or Alive | Model 2A | 1996 | Model 2A |
| `doaae` | Dead or Alive | Export, Model 2A, Revision A | 1996 | Model 2A |
| `doab` | Dead or Alive | Model 2B, Revision B | 1996 | Model 2B |
| `dynabb` | Dynamite Baseball | — | 1996 | Model 2B |
| `dynabb97` | Dynamite Baseball 97 | Revision A | 1997 | Model 2B |
| `dynamcop` | Dynamite Cop | Export, Model 2A | 1998 | Model 2A |
| `dyndeka2` | Dynamite Deka 2 | Japan, Model 2A | 1998 | Model 2A |
| `dynamcopb` | Dynamite Cop | Export, Model 2B | 1998 | Model 2B |
| `dyndeka2b` | Dynamite Deka 2 | Japan, Model 2B | 1998 | Model 2B |
| `dynamcopc` | Dynamite Cop | USA, Model 2C | 1998 | Model 2C |
| `fvipers` | Fighting Vipers | Revision D | 1995 | Model 2B |
| `fvipersb` | Fighting Vipers | Revision B | 1995 | Model 2B |
| `fvipersa` | Fighting Vipers | Revision A | 1995 | Model 2B |
| `gunblade` | Gunblade NY | Revision A | 1995 | Model 2B |
| `hotd` | The House of the Dead | Revision A | 1997 | Model 2C |
| `hotdo` | The House of the Dead | — | 1997 | Model 2C |
| `hotdau` | The House of the Dead | Australia | 1997 | Model 2C |
| `hotdp` | The House of the Dead | prototype | 1997 | Model 2C |
| `hpyagu98` | Hanguk Pro Yagu 98 | — | 1998 | Model 2A |
| `indy500` | INDY 500 Twin | Revision A, Newer | 1995 | Model 2B |
| `indy500d` | INDY 500 Deluxe | Revision A | 1995 | Model 2B |
| `indy500to` | INDY 500 Twin | Revision A | 1995 | Model 2B |
| `lastbrnx` | Last Bronx | Export, Revision A | 1996 | Model 2B |
| `lastbrnxu` | Last Bronx | USA, Revision A | 1996 | Model 2B |
| `lastbrnxj` | Last Bronx: Tokyo Bangaichi | Japan, Revision A | 1996 | Model 2B |
| `manxtt` | Manx TT Superbike - DX/Twin | Revision D | 1995 | Model 2A |
| `manxttc` | Manx TT Superbike - DX/Twin | Revision C | 1995 | Model 2A |
| `manxttdx` | Manx TT Superbike - DX | — | 1995 | Model 2A |
| `motoraid` | Motor Raid - Twin | — | 1997 | Model 2A |
| `motoraiddx` | Motor Raid - Twin/DX | — | 1997 | Model 2A |
| `overrev` | Over Rev | Model 2C, Revision A | 1997 | Model 2C |
| `overrevb` | Over Rev | Model 2B, Revision B | 1997 | Model 2B |
| `overrevba` | Over Rev | Model 2B, Revision A | 1997 | Model 2B |
| `pltkids` | Pilot Kids | Model 2B, Revision A | 1998 | Model 2B |
| `pltkidsa` | Pilot Kids | Model 2A | 1998 | Model 2A |
| `powsled` | Power Sled | Slave, Revision A | 1996 | Model 2B |
| `powsledr` | Power Sled | Relay, Revision A | 1996 | Model 2B |
| `powsledm` | Power Sled | Main, hack of Relay | 1996 | Model 2B |
| `rascot2` | Royal Ascot II | — | 1997 | Model 2C |
| `rchase2` | Rail Chase 2 | Revision A | 1994 | Model 2B |
| `rchase2a` | Rail Chase 2 | — | 1994 | Model 2B |
| `schamp` | Sonic Championship | USA | 1996 | Model 2B |
| `sfight` | Sonic the Fighters | Japan | 1996 | Model 2B |
| `segawski` | Sega Water Ski | Japan, Revision A | 1997 | Model 2C |
| `sgt24h` | Super GT 24h | — | 1996 | Model 2B |
| `skisuprg` | Sega Ski Super G | — | 1996 | Model 2C |
| `skytargt` | Sky Target | — | 1995 | Model 2A |
| `srallyc` | Sega Rally Championship - Twin/DX | Revision C | 1995 | Model 2A |
| `srallycb` | Sega Rally Championship - Twin/DX | Revision B | 1995 | Model 2A |
| `srallycc` | Sega Rally Championship - Twin/DX | Revision A | 1995 | Model 2A |
| `srallycdx` | Sega Rally Championship - DX | Revision A | 1995 | Model 2A |
| `srallycdxa` | Sega Rally Championship - DX | — | 1995 | Model 2A |
| `stcc` | Sega Touring Car Championship | newer | 1996 | Model 2C |
| `stccb` | Sega Touring Car Championship | Revision B | 1996 | Model 2C |
| `stcca` | Sega Touring Car Championship | Revision A | 1996 | Model 2C |
| `stcco` | Sega Touring Car Championship | — | 1996 | Model 2C |
| `topskatr` | Top Skater | Export, Revision A | 1997 | Model 2C |
| `topskatru` | Top Skater | USA, Revision A | 1997 | Model 2C |
| `topskatruo` | Top Skater | USA | 1997 | Model 2C |
| `topskatrj` | Top Skater | Japan | 1997 | Model 2C |
| `vcop` | Virtua Cop | Revision B | 1994 | Model 2 |
| `vcopa` | Virtua Cop | Revision A | 1994 | Model 2 |
| `vcop2` | Virtua Cop 2 | — | 1995 | Model 2A |
| `vf2` | Virtua Fighter 2 | Version 2.1 | 1994 | Model 2A |
| `vf2b` | Virtua Fighter 2 | Revision B | 1994 | Model 2A |
| `vf2a` | Virtua Fighter 2 | Revision A | 1994 | Model 2A |
| `vf2o` | Virtua Fighter 2 | — | 1994 | Model 2A |
| `von` | Cyber Troopers Virtual-On - Twin | Export | 1995 | Model 2B |
| `vonu` | Cyber Troopers Virtual-On - Twin | USA, Revision B | 1995 | Model 2B |
| `vonj` | Cyber Troopers Virtual-On - Twin | Japan, Revision B | 1995 | Model 2B |
| `vonr` | Cyber Troopers Virtual-On - Relay | Japan | 1995 | Model 2B |
| `vstriker` | Virtua Striker | Revision A | 1994 | Model 2B |
| `vstrikero` | Virtua Striker | — | 1994 | Model 2B |
| `waverunr` | Wave Runner | Japan, Revision A | 1996 | Model 2C |
| `zerogun` | Zero Gunner | Export, Model 2B | 1997 | Model 2B |
| `zeroguna` | Zero Gunner | Export, Model 2A | 1997 | Model 2A |
| `zerogunaj` | Zero Gunner | Japan, Model 2A | 1997 | Model 2A |
| `zerogunj` | Zero Gunner | Japan, Model 2B | 1997 | Model 2B |

</details>

<details>
<summary><b>Sega Model 3</b> (62)</summary>

| ROM set | Title | Version | Year | Hardware |
|---|---|---|---|---|
| `bassdx` | Sega Bass Fishing | USA, Deluxe | 1997 | Model 3 Step 1.0 |
| `getbassdx` | Get Bass: Sega Bass Fishing | Japan, Deluxe | 1997 | Model 3 Step 1.0 |
| `getbassur` | Get Bass: Sega Bass Fishing | Japan, Upright | 1997 | Model 3 Step 1.0 |
| `getbass` | Get Bass: Sega Bass Fishing | Japan, Standard | 1997 | Model 3 Step 1.0 |
| `daytona2` | Daytona USA 2 - Battle on the Edge | Japan, Revision A | 1998 | Model 3 Step 2.1 |
| `dayto2pe` | Daytona USA 2 - Power Edition | Japan | 1998 | Model 3 Step 2.1 |
| `dirtdvls` | Dirt Devils | Export, Revision A | 1998 | Model 3 Step 2.1 |
| `dirtdvlsu` | Dirt Devils | USA, Revision A | 1998 | Model 3 Step 2.1 |
| `dirtdvlsau` | Dirt Devils | Australia, Revision A | 1998 | Model 3 Step 2.1 |
| `dirtdvlsj` | Dirt Devils | Japan, Revision A | 1998 | Model 3 Step 2.1 |
| `dirtdvlsg` | Dirt Devils | Export, Ver. G? | 1998 | Model 3 Step 2.1 |
| `eca` | Emergency Call Ambulance | Export | 1999 | Model 3 Step 2.1 |
| `ecap` | Emergency Call Ambulance | US location test? | 1999 | Model 3 Step 2.1 |
| `ecau` | Emergency Call Ambulance | USA | 1999 | Model 3 Step 2.1 |
| `ecaj` | Emergency Call Ambulance | Japan | 1999 | Model 3 Step 2.1 |
| `fvipers2` | Fighting Vipers 2 | Japan, Revision A | 1998 | Model 3 Step 2.0 |
| `fvipers2o` | Fighting Vipers 2 | Japan | 1998 | Model 3 Step 2.0 |
| `harley` | Harley-Davidson and L.A. Riders | Export, Revision B | 1997 | Model 3 Step 2.0 |
| `harleya` | Harley-Davidson and L.A. Riders | Export, Revision A | 1997 | Model 3 Step 2.0 |
| `lamachin` | L.A. Machineguns: Rage of the Machines | Japan | 1998 | Model 3 Step 2.1 |
| `lemans24` | Le Mans 24 | Japan, Revision B | 1997 | Model 3 Step 1.5 |
| `lostwsga` | The Lost World | Japan, Revision A | 1997 | Model 3 Step 1.5 |
| `lostwsgp` | The Lost World | Location Test | 1997 | Model 3 Step 1.5 |
| `magtruck` | Magical Truck Adventure | Japan | 1998 | Model 3 Step 2.1 |
| `oceanhun` | The Ocean Hunter | Japan, Revision A | 1998 | Model 3 Step 2.1 |
| `oceanhuna` | The Ocean Hunter | Japan | 1998 | Model 3 Step 2.1 |
| `scud` | Scud Race | Export, Twin/DX | 1996 | Model 3 Step 1.5 |
| `scudau` | Scud Race | Australia, Twin/DX | 1996 | Model 3 Step 1.5 |
| `scuddx` | Scud Race | Export, Deluxe, Revision A | 1996 | Model 3 Step 1.5 |
| `scuddxo` | Scud Race | Export, Deluxe | 1996 | Model 3 Step 1.5 |
| `scudplus` | Scud Race Plus | Export, Twin/DX, Revision A | 1997 | Model 3 Step 1.5 |
| `scudplusa` | Scud Race Plus | Export, Twin/DX | 1997 | Model 3 Step 1.5 |
| `skichamp` | Ski Champ | Japan | 1998 | Model 3 Step 2.0 |
| `spikeofe` | Spikeout Final Edition | Export | 1999 | Model 3 Step 2.1 |
| `spikeout` | Spikeout | Export, Revision C | 1998 | Model 3 Step 2.1 |
| `srally2` | Sega Rally 2 | Export | 1998 | Model 3 Step 2.0 |
| `srally2p` | Sega Rally 2 | Prototype | 1998 | Model 3 Step 2.0 |
| `srally2pa` | Sega Rally 2 | Prototype Version A | 1998 | Model 3 Step 2.0 |
| `srally2dx` | Sega Rally 2 | Export, Deluxe | 1998 | Model 3 Step 2.0 |
| `swtrilgy` | Star Wars Trilogy Arcade | Export, Revision A | 1998 | Model 3 Step 2.1 |
| `swtrilgya` | Star Wars Trilogy Arcade | Export | 1998 | Model 3 Step 2.1 |
| `swtrilgyp` | Star Wars Trilogy Arcade | Location Test, 16.09.98 | 1998 | Model 3 Step 2.1 |
| `vf3` | Virtua Fighter 3 | Japan, Revision D | 1996 | Model 3 Step 1.0 |
| `vf3a` | Virtua Fighter 3 | Japan, Revision A | 1996 | Model 3 Step 1.0 |
| `vf3c` | Virtua Fighter 3 | Japan, Revision C | 1996 | Model 3 Step 1.0 |
| `vf3tb` | Virtua Fighter 3 Team Battle | Japan | 1996 | Model 3 Step 1.0 |
| `von2` | Cyber Troopers Virtual-On Oratorio Tangram | Japan, Revision B | 1998 | Model 3 Step 2.0 |
| `von254g` | Cyber Troopers Virtual-On Oratorio Tangram | Japan, Ver 5.4g | 1998 | Model 3 Step 2.0 |
| `von2a` | Cyber Troopers Virtual-On Oratorio Tangram | Japan, Revision A | 1998 | Model 3 Step 2.0 |
| `von2o` | Cyber Troopers Virtual-On Oratorio Tangram | Japan | 1998 | Model 3 Step 2.0 |
| `vs2` | Virtua Striker 2 | Step 2.0, Export, USA | 1997 | Model 3 Step 2.0 |
| `vs215` | Virtua Striker 2 | Step 1.5, Export, USA | 1997 | Model 3 Step 1.5 |
| `vs215o` | Virtua Striker 2 | Step 1.5, Japan (test?) | 1997 | Model 3 Step 1.5 |
| `vs298` | Virtua Striker 2 '98 | Step 2.0, Japan | 1998 | Model 3 Step 2.0 |
| `vs29815` | Virtua Striker 2 '98 | Step 1.5, Japan | 1998 | Model 3 Step 1.5 |
| `vs2v991` | Virtua Striker 2 '99.1 | Export, USA, Revision B | 1999 | Model 3 Step 2.1 |
| `vs299a` | Virtua Striker 2 '99 | Export, USA, Revision A | 1999 | Model 3 Step 2.1 |
| `vs299` | Virtua Striker 2 '99 | Export, USA | 1999 | Model 3 Step 2.1 |
| `vs299j` | Virtua Striker 2 '99.1 | Japan, Revision B | 1999 | Model 3 Step 2.1 |
| `vs29915` | Virtua Striker 2 '99.1 | Step 1.5 Export, USA, Revision B | 1999 | Model 3 Step 1.5 |
| `vs29915a` | Virtua Striker 2 '99 | Step 1.5 Export, USA | 1999 | Model 3 Step 1.5 |
| `vs29915j` | Virtua Striker 2 '99.1 | Step 1.5 Japan, Revision B | 1999 | Model 3 Step 1.5 |

</details>

<details>
<summary><b>Sega System 32</b> (56)</summary>

| ROM set | Title | Version | Year | Hardware |
|---|---|---|---|---|
| `jpark` | Jurassic Park | World, Rev A | 1993 | System 32 |
| `jparkj` | Jurassic Park | Japan, Rev A, Deluxe | 1993 | System 32 |
| `jparkja` | Jurassic Park | Japan, Deluxe | 1993 | System 32 |
| `jparkjc` | Jurassic Park | Japan, Rev A, Conversion | 1993 | System 32 |
| `f1lap` | F1 Super Lap | World | 1993 | System 32 |
| `f1lapt` | F1 Super Lap | World, Unprotected | 1993 | System 32 |
| `f1lapj` | F1 Super Lap | Japan | 1993 | System 32 |
| `ga2` | Golden Axe: The Revenge of Death Adder | World, Rev B | 1992 | System 32 |
| `ga2u` | Golden Axe: The Revenge of Death Adder | US, Rev A | 1992 | System 32 |
| `ga2j` | Golden Axe: The Revenge of Death Adder | Japan | 1992 | System 32 |
| `alien3` | Alien3: The Gun | World | 1993 | System 32 |
| `alien3u` | Alien3: The Gun | US, Rev A | 1993 | System 32 |
| `alien3j` | Alien3: The Gun | Japan | 1993 | System 32 |
| `arescueu` | Air Rescue | US | 1992 | System 32 |
| `arescue` | Air Rescue | World | 1992 | System 32 |
| `arescuej` | Air Rescue | Japan | 1992 | System 32 |
| `arabfgt` | Arabian Fight | World | 1991 | System 32 |
| `arabfgtu` | Arabian Fight | US | 1991 | System 32 |
| `arabfgtj` | Arabian Fight | Japan | 1991 | System 32 |
| `brival` | Burning Rival | World | 1992 | System 32 |
| `brivalj` | Burning Rival | Japan | 1992 | System 32 |
| `darkedge` | Dark Edge | World | 1992 | System 32 |
| `darkedgej` | Dark Edge | Japan | 1992 | System 32 |
| `holo` | Holosseum | US, Rev A | 1992 | System 32 |
| `radm` | Rad Mobile | World | 1990 | System 32 |
| `radmu` | Rad Mobile | US | 1990 | System 32 |
| `f1en` | F1 Exhaust Note | World, Rev A | 1991 | System 32 ×2 |
| `f1enu` | F1 Exhaust Note | US, Rev A | 1991 | System 32 ×2 |
| `f1enj` | F1 Exhaust Note | Japan, Rev A | 1991 | System 32 ×2 |
| `radr` | Rad Rally | World | 1991 | System 32 |
| `radru` | Rad Rally | US | 1991 | System 32 |
| `radrj` | Rad Rally | Japan | 1991 | System 32 |
| `slipstrm` | Slip Stream | Brazil 950515 | 1995 | System 32 |
| `slipstrmh` | Slip Stream | Hispanic 950515 | 1995 | System 32 |
| `sonic` | SegaSonic the Hedgehog | Japan, Rev C | 1992 | System 32 |
| `sonicp` | SegaSonic the Hedgehog | Japan, prototype | 1992 | System 32 |
| `harddunk` | Hard Dunk | World | 1994 | Multi 32 |
| `harddunkj` | Hard Dunk | Japan | 1994 | Multi 32 |
| `spidman` | Spider-Man: The Videogame | World | 1991 | System 32 |
| `spidmanu` | Spider-Man: The Videogame | US, Rev A | 1991 | System 32 |
| `spidmanj` | Spider-Man: The Videogame | Japan | 1991 | System 32 |
| `svf` | Super Visual Football: European Sega Cup | Rev A | 1994 | System 32 |
| `svfo` | Super Visual Football: European Sega Cup | Original | 1994 | System 32 |
| `svs` | Super Visual Soccer: Sega Cup | US, Rev A | 1994 | System 32 |
| `jleague` | The J.League 1994 | Japan, Rev A | 1994 | System 32 |
| `jleagueo` | The J.League 1994 | Japan | 1994 | System 32 |
| `dbzvrvs` | Dragon Ball Z: V.R. V.S. | Japan, Rev A | 1994 | System 32 |
| `scross` | Stadium Cross | World | 1992 | Multi 32 |
| `scrossa` | Stadium Cross | World, linkable | 1992 | Multi 32 |
| `scrossu` | Stadium Cross | US | 1992 | Multi 32 |
| `titlef` | Title Fight | World | 1992 | Multi 32 |
| `titlefu` | Title Fight | US | 1992 | Multi 32 |
| `titlefj` | Title Fight | Japan | 1992 | Multi 32 |
| `orunners` | OutRunners | World | 1992 | Multi 32 |
| `orunnersu` | OutRunners | US | 1992 | Multi 32 |
| `orunnersj` | OutRunners | Japan | 1992 | Multi 32 |

</details>

<details>
<summary><b>Namco System 22</b> (40)</summary>

| ROM set | Title | Version | Year | Hardware |
|---|---|---|---|---|
| `ridgerac` | Ridge Racer | World, RR2 Ver.B | 1993 | System 22 |
| `ridgeraca` | Ridge Racer | World, RR2 | 1993 | System 22 |
| `ridgeracb` | Ridge Racer | US, RR3 Ver.B | 1993 | System 22 |
| `ridgeracc` | Ridge Racer | US, RR3 | 1993 | System 22 |
| `ridgeracj` | Ridge Racer | Japan, RR1 | 1993 | System 22 |
| `ridgera2` | Ridge Racer 2 | World, RRS2 | 1994 | System 22 |
| `ridgera2j` | Ridge Racer 2 | Japan, RRS1 Ver.B | 1994 | System 22 |
| `ridgera2ja` | Ridge Racer 2 | Japan, RRS1 | 1994 | System 22 |
| `ridgera28` | Ridge Racer 2 | World, RRS8 | 1994 | System 22 |
| `acedrive` | Ace Driver | World, AD2 | 1994 | System 22 |
| `victlap` | Ace Driver: Victory Lap | World, ADV2 Ver.B | 1996 | System 22 |
| `victlapa` | Ace Driver: Victory Lap | World, ADV2 | 1996 | System 22 |
| `victlapj` | Ace Driver: Victory Lap | Japan, ADV1 Ver.C | 1996 | System 22 |
| `cybrcomm` | Cyber Commando | Rev. CY1, Japan | 1994 | System 22 |
| `raverace` | Rave Racer | World, RV2 Ver.B | 1995 | System 22 |
| `raveracej` | Rave Racer | Japan, RV1 Ver.B | 1995 | System 22 |
| `raveraceja` | Rave Racer | Japan, RV1 | 1995 | System 22 |
| `cybrcycc` | Cyber Cycles | World, CB2 Ver.C | 1995 | Super System 22 |
| `cybrcyccj` | Cyber Cycles | Japan, CB1 Ver.C | 1995 | Super System 22 |
| `dirtdash` | Dirt Dash | World, DT2 Ver.C | 1995 | Super System 22 |
| `dirtdasha` | Dirt Dash | World, DT2 Ver.A | 1995 | Super System 22 |
| `dirtdashb` | Dirt Dash | World, DT2 Ver.B | 1995 | Super System 22 |
| `dirtdashj` | Dirt Dash | Japan, DT1 Ver.A | 1995 | Super System 22 |
| `aquajet` | Aqua Jet | World, AJ2 Ver.B | 1996 | Super System 22 |
| `tokyowar` | Tokyo Wars | World, TW2 Ver.A | 1996 | Super System 22 |
| `tokyowarj` | Tokyo Wars | Japan, TW1 Ver.A | 1996 | Super System 22 |
| `airco22b` | Air Combat 22 | Japan, ACS1 Ver.B | 1995 | Super System 22 |
| `alpinerd` | Alpine Racer | World, AR2 Ver.D | 1994 | Super System 22 |
| `alpinerc` | Alpine Racer | World, AR2 Ver.C | 1994 | Super System 22 |
| `alpinerjc` | Alpine Racer | Japan, AR1 Ver.C | 1994 | Super System 22 |
| `alpinr2b` | Alpine Racer 2 | World, ARS2 Ver.B | 1996 | Super System 22 |
| `alpinr2a` | Alpine Racer 2 | World, ARS2 Ver.A | 1996 | Super System 22 |
| `alpines` | Alpine Surfer | World, AF2 Ver.A | 1996 | Super System 22 |
| `timecris` | Time Crisis | World, TS2 Ver.B | 1996 | Super System 22 |
| `timecrisa` | Time Crisis | World, TS2 Ver.A | 1996 | Super System 22 |
| `timecrisj` | Time Crisis | Japan, TS1 Ver.B | 1996 | Super System 22 |
| `adillor` | Armadillo Racing | World, AM2 Ver.A | 1997 | Super System 22 |
| `adillorj` | Armadillo Racing | Japan, AM1 Ver.A | 1997 | Super System 22 |
| `propcycl` | Prop Cycle | World, PR2 Ver.A | 1996 | Super System 22 |
| `propcyclj` | Prop Cycle | Japan, PR1 Ver.A | 1996 | Super System 22 |

</details>

<details>
<summary><b>Real3D PRO-1000</b> (1)</summary>

| ROM set | Title | Version | Year | Hardware |
|---|---|---|---|---|
| `pro1000` | Real3D PRO-1000 | SDK Firmware | 1997 | PRO-1100 |

</details>

## Building from Source

### Windows

The preferred method is GCC and [MSYS2](https://msys2.org), in its UCRT64 environment. MSYS2 no longer builds SDL2_net for the older MINGW64 environment. After installing MSYS2, open the **MSYS2 UCRT64** shell and install the dependencies:

```
pacman -S ucrt64/mingw-w64-ucrt-x86_64-gcc
pacman -S ucrt64/mingw-w64-ucrt-x86_64-make
pacman -S ucrt64/mingw-w64-ucrt-x86_64-SDL2
pacman -S ucrt64/mingw-w64-ucrt-x86_64-sdl2-net
pacman -S mingw32/mingw-w64-i686-gcc
```

You can then use either the MSYS2 UCRT64 shell or the Windows Command Prompt, as long as `gcc` and `mingw32-make` are in your path. In MSYS2 they are in `/ucrt64/bin`. For the Command Prompt, assuming the default MSYS2 location, add `C:\msys64\ucrt64\bin` to your `PATH`.

> **TODO (Bart):** From the Command Prompt, `Makefiles/Makefile.Win32` still looks for SDL2 in `\msys64\mingw64`. It needs to look in `\msys64\ucrt64` before this works.

To build Supermodel:

```
mingw32-make -f Makefiles/Makefile.Win32
```

This produces `bin64/supermodel.exe` and `bin32/wnaspi32.dll`.

#### wnaspi32.dll

On Windows the build also produces `wnaspi32.dll`, a replacement ASPI driver that connects [PRO-1000](#pro-1000) host programs to Supermodel. Those programs are 32-bit, so the DLL must be too. That is why it needs the separate `mingw-w64-i686-gcc` package above, and goes in its own `bin32` directory. You do not need it to play games.

If the 32-bit compiler is missing, the build skips the DLL with a message and carries on. If yours is somewhere other than `/mingw32/bin/g++` (or `\msys64\mingw32\bin\g++` from the Command Prompt), set `CXX32`:

```
mingw32-make -f Makefiles/Makefile.Win32 CXX32=/path/to/g++
```

#### Visual Studio

To build with Visual Studio 2026, run the `Get_Libs.cmd` files in the `Libraries` directory, which pull in the required dependencies. Then build in the IDE, or run `Build.cmd` in the `MSVC` directory. The Visual Studio solution does not build `wnaspi32.dll`.

### Linux

Install SDL2 and the OpenGL utility library. On Ubuntu:

```
sudo apt install libsdl2-dev libsdl2-net-dev libglu1-mesa-dev
```

Then build Supermodel, which produces `bin/supermodel`:

```
make -f Makefiles/Makefile.UNIX
```

### macOS

Install Apple's Xcode Command Line Tools:

```
xcode-select --install
```

Install the latest SDL2 and SDL_net `.dmg` files, following the READMEs inside them (that is, in `/Library/Frameworks`):

- SDL2: https://github.com/libsdl-org/SDL/releases
- SDL_net: https://github.com/libsdl-org/SDL_net/releases

Then build Supermodel, which produces `bin/supermodel`:

```
make -f Makefiles/Makefile.OSX
```

### Build Options

Pass these on the `make` command line, using the Makefile for your platform:

| Option | Effect |
|---|---|
| `ENABLE_DEBUGGER=1` | Include the [console debugger](#enabling-the-debugger) |
| `EXTRA_DEBUG=1` | Add extra debug logging and the legacy 3D engine's render state analyzer. Slows down emulation. |
| `VERBOSE=1` | Print the full build commands |

### Enabling the Debugger

Supermodel has a built-in console debugger, which is left out of normal builds. To include it, do a clean build with `ENABLE_DEBUGGER=1`. The value must be `1`, as anything else (including `yes`) is ignored. The clean step matters because the option changes how every file is compiled, and `make` won't rebuild existing object files on its own.

Linux:

```
make -f Makefiles/Makefile.UNIX clean
make -f Makefiles/Makefile.UNIX ENABLE_DEBUGGER=1
```

macOS:

```
make -f Makefiles/Makefile.OSX clean
make -f Makefiles/Makefile.OSX ENABLE_DEBUGGER=1
```

Windows:

```
mingw32-make -f Makefiles/Makefile.Win32 clean
mingw32-make -f Makefiles/Makefile.Win32 ENABLE_DEBUGGER=1
```

With Visual Studio, add `SUPERMODEL_DEBUGGER` to the project's preprocessor definitions.

Run Supermodel from a console, because that is where the debugger takes its commands. To enter it:

- Press **Alt+B** at any time during emulation (`InputUIEnterDebugger`).
- Or start with `-enter-debugger` to enter it as soon as emulation begins.

`-disable-debugger` turns it off entirely for that run. CPU debugging is available for Model 3 and PRO-1000. All the commands are described in [`Src/Debugger/ReadMe.txt`](Src/Debugger/ReadMe.txt).

## Project History

> **TODO (Bart):** Write the story. The table below lists dated events from the repository to build on. Please correct anything I've misread, and add what git can't show: the releases, the people, the web site and forum, and the gaps between bursts of activity.

| Date | Event | Source |
|---|---|---|
| 2003-07 | First CVS check-in (July 14) and initial import by trzy (July 18), in a directory named `m3`. Contributors on this branch are trzy, vlinde and sthief. | `origin/cvs` |
| 2005-03 | Last commit on the CVS branch, by sthief: fixed 64-bit memory access, FP code translation, and new PowerPC and IR instructions needed to boot *The Lost World* | `origin/cvs` |
| 2006-07 | First commits by Ville Linde on what is now the main line | `master` |
| 2011-01 | The manual gives this as the start of development | `Docs/README.txt` |
| 2011-04 | Original code base moved to `tags/Original` in SVN | `origin/svn/tags/Original` |
| 2011-09 | `0.1.2a` and `0.2a` tagged | `origin/svn/tags/*` |
| 2011-12 | Version number set to `0.3a-WIP` | `master` |
| 2016-03 | New 3D engine by Ian Curtis added, and the old one moved to `Graphics/Legacy3D` | `master` |
| 2022-06 | First GitHub build bot script | `master` |
| 2026-10 | Real3D PRO-1000 emulation and `wnaspi32.dll` | `master` |
| 2026-10 | Sega Model 1 emulation | `master` |
| 2026-11 | Sega Model 2, 2A, 2B and 2C support, and renamed to "A Sega Model Series Arcade Emulator" | `master` |

## Community and Contributing

<table border="0">
  <tr>
    <td><a href="https://discord.gg/XDd7TMMUMz"><img width="32" src="Docs/Images/Discord.svg"></a></td><td><a href="https://discord.gg/XDd7TMMUMz">Join the Discord server</a>.</td>
  </tr>
</table>

We lost our web hosting and have no backup of the recent forum. For now, please use this GitHub page for official releases and [Discord](https://discord.gg/XDd7TMMUMz) for asking questions.

> **TODO (Bart):** Decide how you want contributions and bug reports to work. Decide whether to keep the manual's requests: do not ask about ROMs, do not request features, and do not ask about release dates. Also confirm whether `supermodel.emu@gmail.com` stays as a contact.

## Acknowledgments

> **TODO (Bart):** Migrate the thank-you list from `Docs/README.txt` section 15 (line 2115) and add recent contributors, among them Ian for Namco System 22. Until the third-party notices move to their own file, keep them in the manual, because 59 source files point there.

## License

Supermodel is distributed under the terms of the [GNU General Public License](Docs/LICENSE.txt), version 3 or later.

Parts of it, mainly the Sega Model 1, Model 2, System 32 and Namco System 22 support, are based on code from [MAME](https://www.mamedev.org) by Aaron Giles, Andreas Naive, Angelo Salese, Ariane Fugmann, David Haywood, ElSemi, Ernesto Corvi, Farfetch'd, Karl Stenerud, Matthew Daniels, Miguel Angel Horna, Morten Shearman Kirkegaard, Olivier Galibert, Peter Wilhelmsen, R. Belmont, Robbbert, Samuel Neves, smf, Tony La Porta and Ville Linde. Their code was made available under the BSD 3-Clause License: the full notice is in the Acknowledgments section of [Docs/README.txt](Docs/README.txt).
