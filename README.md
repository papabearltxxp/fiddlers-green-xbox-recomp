# Land of the Dead: Road to Fiddler's Green – native PC port of the Xbox version

The original **Xbox** version of the game (2005), running natively on Windows. It is not an emulator: the Xbox program is translated into C code and compiled into a normal PC program, on your own PC, from your own disc.

![The game in 4K, 16:9](pictures/play.jpg)

> [!IMPORTANT]
> **There is no game in here.** You need an image (`.iso`) of your own Xbox disc. Please do not ask where to download one.

> [!WARNING]
> **Nobody has played this port through to the end yet, the author included.** The beginning has been tested. Later levels may still break, and the port may need more work down the road. If something goes wrong, please open an issue with the level, what happened, and the newest file from the folder `Land of the Dead\logs`.

> [!CAUTION]
> **Do not unlock the frame rate for now, and keep the FPS limit at 160 or below.** Above 160 fps the game's sound engine has problems. The standard setting never goes above that. This stays so until a patch fixes it.

## What it does

- **Full gamepad support**: Xbox pads and DualSense, a modern camera, every button can be changed
- **Full keyboard and mouse support**: every key can be changed, and the menus work with the mouse
- Button prompts follow what you use: keyboard, Xbox or PlayStation
- 4K and 16:9, up to 160 fps, adjustable field of view
- DLSS and DLAA on NVIDIA RTX cards, supersampling on all others
- Optional: your disc's textures redrawn at four times the size
- **F9** opens the settings in the game and pauses it: picture, quality, color, keys, controller
- Quit Game in the main menu

Not available: online play and system link.

## Pictures

| Main menu in 4K, with Quit Game | F9 pauses the game and opens the settings |
| --- | --- |
| ![Main menu](pictures/menu.jpg) | ![Settings over the game](pictures/f9.jpg) |

**Every key and button can be changed.**

| Keyboard and mouse | Controller |
| --- | --- |
| ![Keys](pictures/keys.jpg) | ![Buttons](pictures/pad.jpg) |

**The prompts follow what you use:** keyboard, Xbox controller, PlayStation controller.

![Button prompts](pictures/prompts.jpg)

**Textures:** as they are on the disc (left) and redrawn at four times the size (right).

![Original and sharper textures](pictures/textures.jpg)

**Picture shape:** the 4:3 picture of the Xbox (left) and the wide one (right).

![4:3 and 16:9](pictures/shape.jpg)

All pictures were taken in the game in 4K and made smaller for this page.

## How to build your game

1. Download the zip from **Releases** and unpack it to a short path, for example `C:\Games`.
2. Drag your `.iso` onto **`Land of the Dead.exe`**, or start it and choose the file.
3. A window shows every step. It asks two things:
   - whether it may download NVIDIA's [DLSS file](https://github.com/NVIDIA/DLSS) (59 MB), for RTX cards
   - whether you want the sharper textures
4. When it is done, start **`Land of the Dead.exe`** again: from now on it starts the game.

You only do this once. Your disc image is only read, never changed. Nothing else is downloaded; the compiler is in the zip.

**With [RecompLauncher](https://recomplauncher.com):** the zip has the file it needs (`recomplauncher.json`). The launcher asks for your disc image, builds the game with a progress bar, gets NVIDIA's file for RTX cards, and shows the most important settings on the game's page. It is not in the launcher's catalog yet: press **Add a Recomp** in your Library and paste the address of this page.

**New version?** Unpack it over the old one and drag your `.iso` onto `Land of the Dead.exe` again. Settings, saves and sharper textures stay.

## How long it takes

**Translating and compiling the game is heavy work for the processor.** A Core i9-14900K needs about 4 to 6 minutes. On older or slower hardware it can take much longer. The bar may seem to stand still for a while; that is normal, just let it run. You can keep using the PC.

The sharper textures are optional and run on the graphics card afterwards: about 25 minutes on an RTX 5070 Ti, an hour or more on slower cards. You can play in the meantime, stop any time, and continue later with `Make the textures sharper.bat`.

## What you need

- Windows 10 or 11, 64 bit
- a graphics card with DirectX 11
- 5 GB of free space, 7 GB with the sharper textures
- an image of the Xbox disc. The builder knows one version of the game and tells you if yours is a different one

It has only been tested on one PC so far (Windows 11, i9-14900K, RTX 5070 Ti). AMD and Intel graphics cards are untested, and so is Linux (Proton). Reports are welcome.

## How it works

`builder/build.py` is the whole builder, in readable text: it checks and unpacks the disc image, translates `Default.xbe` into C with [xboxrecomp](https://github.com/sp00nznet/xboxrecomp), applies the changes for the PC, and compiles everything. The port's own code (graphics, input, settings menu) is in `builder/kit/port/src`. The small DLSS helper is in `dlss`, the start program in `start`.

The small Python that the builder runs on is included, so nothing has to be installed. The only other finished program file is `lotd_dlss.dll`, made from `dlss/lotd_dlss.c`. The download is put together by GitHub itself with `tools/make_release.py`: it adds the compiler from its makers and compiles the start program.

## Credits and licences

- [xboxrecomp](https://github.com/sp00nznet/xboxrecomp) by sp00nz and contributors, MIT; the changes made for this port are included. Parts come from [xemu](https://github.com/xemu-project/xemu), LGPL 2.1
- [Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN) by Xintao Wang and others, BSD 3-clause
- [Capstone](https://www.capstone-engine.org), BSD; Python, PSF licence; [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) by Martin Storsjö
- NVIDIA DLSS: this software contains source code provided by NVIDIA Corporation
- The port's own code: MIT, see `LICENSE`
- Made with the help of Claude (Anthropic)

This is an unofficial fan project. It has nothing to do with the makers, publishers or rights holders of the game or the film. All names belong to their owners.
