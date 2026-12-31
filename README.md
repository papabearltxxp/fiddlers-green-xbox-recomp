# Land of the Dead: Road to Fiddler's Green – native PC port of the Xbox version

The original **Xbox** version of the game (2005), running natively on Windows. It is not an emulator: the Xbox program is translated into C code and compiled into a normal PC program, on your own PC, from your own disc.

> [!IMPORTANT]
> **There is no game in here.** You need an image (`.iso`) of your own Xbox disc. Please do not ask where to download one.

> [!WARNING]
> **Nobody has played this port through to the end yet, the author included.** The beginning has been tested. Later levels may still break, and the port may need more work down the road. If something goes wrong, please open an issue with the level, what happened, and the file `lotd_log.txt`.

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

## How to build your game

1. Download the zip from **Releases** and unpack it to a short path, for example `C:\Games`.
2. Drag your `.iso` onto **`Drop your Xbox disc image here.bat`**.
3. A black window shows every step. It asks before it downloads anything:
   - a free compiler, [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (191 MB)
   - for RTX cards, NVIDIA's [DLSS file](https://github.com/NVIDIA/DLSS) (59 MB)
4. Start `Land of the Dead.exe` in the new folder `Land of the Dead`.

You only do this once. Your disc image is only read, never changed.

## How long it takes

**Translating and compiling the game is heavy work for the processor.** A Core i9-14900K needs about 4 to 6 minutes. On older or slower hardware it can take much longer. The bar may seem to stand still for a while; that is normal, just let it run. You can keep using the PC.

The sharper textures are optional and run on the graphics card afterwards: about 25 minutes on an RTX 5070 Ti, an hour or more on slower cards. You can play in the meantime, stop any time, and continue later with `Make the textures sharper.bat`.

## What you need

- Windows 10 or 11, 64 bit
- a graphics card with DirectX 11
- 5 GB of free space, 7 GB with the sharper textures
- an image of the Xbox disc. The builder knows one version of the game and tells you if yours is a different one

It has only been tested on one PC so far (Windows 11, i9-14900K, RTX 5070 Ti). AMD and Intel graphics cards are untested. Reports are welcome.

## How it works

`builder/build.py` is the whole builder, in readable text: it checks and unpacks the disc image, translates `Default.xbe` into C with [xboxrecomp](https://github.com/sp00nznet/xboxrecomp), applies the changes for the PC, and compiles everything. The port's own code (graphics, input, settings menu) is in `builder/kit/port/src`. The small DLSS helper is in `dlss`.

The small Python that the builder runs on is included, so nothing has to be installed. The only other finished program file is `lotd_dlss.dll`, made from `dlss/lotd_dlss.c`.

## Credits and licences

- [xboxrecomp](https://github.com/sp00nznet/xboxrecomp) by sp00nz and contributors, MIT; the changes made for this port are included. Parts come from [xemu](https://github.com/xemu-project/xemu), LGPL 2.1
- [Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN) by Xintao Wang and others, BSD 3-clause
- [Capstone](https://www.capstone-engine.org), BSD; Python, PSF licence; [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) by Martin Storsjö
- NVIDIA DLSS: this software contains source code provided by NVIDIA Corporation
- The port's own code: MIT, see `LICENSE`
- Made with the help of Claude (Anthropic)

This is an unofficial fan project. It has nothing to do with the makers, publishers or rights holders of the game or the film. All names belong to their owners.
