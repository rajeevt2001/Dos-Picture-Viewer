# PicView, an image viewer for DOS

PicView shows BMP, JPEG and PNG pictures on a DOS PC, in anything from plain 80x25 text mode to 16 million colors. It has a mouse interface with menus, zoom, rotation and a slideshow, and it can show **hundreds of colors in 16-color modes** by changing the palette while the monitor is drawing.

Yes, the program is made with the help of AI. I design the user interface and test it on real DOS hardware, because I love a DOS and retro-futuristic aesthetic.

Both pictures below are 640x480 with 16 colors. Normal:

![640x480 with 16 colors](Screenshots/16-colors-normal.png)

The same mode with "Use color palette change on every scanline" turned on, over 270 colors on screen:

![640x480 with the palette changed on every scanline](Screenshots/16-colors-scanline-palette.png)

It works in text modes too. This is 132x43 text:

![132x43 text mode](Screenshots/text-132x43.png)

## Features

* **Many display modes:** 16, 256, 32K, 64K and 16M colors, from 320x200 upwards, depending on what your video card offers. Text modes 80x25, 80x50, 132x25 and 132x43.
* **Color palette change on every scanline:** the 16-color palette is rewritten line by line, so each line can have its own colors. Only the colors change, never the monitor timing.
* **Aspect ratios:** 4:3, 16:10 and 16:9 views.
* **Dithering**, zoom, rotation, full screen, picture information and a slideshow.
* **Two skins for the graphics modes:** Skin 1 has small smooth letters. Skin 2 looks like a text-mode program, with the 8x16 letters of your video card. Choose one under Settings, Graphics.
* **Safe mode testing:** a new display mode goes back by itself if you don't confirm it.
* **Two versions:** `PICVIEW.EXE` is 16-bit, `PICVW32.EXE` is 32-bit.

## Usage

Download the `bin` folder and keep its files together.

```bat
C:\> PICVIEW PHOTO.JPG
C:\> PICVW32 PHOTO.JPG
```

| File | What it is for |
| --- | --- |
| `PICVIEW.EXE` | 16-bit version |
| `PICDEC.EXE` | Opens JPEG and PNG files for the 16-bit version |
| `PICVW32.EXE` | 32-bit version, opens JPEG and PNG by itself |
| `CWSDPMI.EXE` | Needed by the 32-bit version in plain DOS |
| `TEST.BMP`, `SUNSET.JPG` | Sample pictures |

### Keys

| Key | What it does |
| --- | --- |
| Ctrl+O | Open a picture |
| Page Up, Page Down | Previous or next picture |
| + and - | Zoom |
| Arrows | Move the picture |
| [ and ] | Rotate left or right |
| F | Full screen |
| F11 | Slideshow (Space pauses it) |
| D | Change the dithering |
| W, A | Next width, next aspect ratio |
| I | Picture information |
| F4 | Settings (K on the Graphics tab changes the skin) |
| Esc | Back, or quit |

### Hundreds of colors in a 16-color mode

Press F4, choose **16** under Colors (or pick a text mode in the Text tab), then tick **Use color palette change on every scanline** or press P. Choose Test to try it, or Save to keep it. The option is only shown for 16-color modes.

![Display settings](Screenshots/display-settings.png)

## Skin 2

Highlighted buttons and menu rows use the main color of the picture.

![Skin 2 in 640x480 with 16 colors](Screenshots/skin-2-menu.png)

The settings in Skin 2:

![Settings in Skin 2](Screenshots/skin-2-settings.png)

320x200 with 256 colors:

![Skin 2 in 320x200](Screenshots/skin-2-320x200.png)

## More screenshots

80x50 text mode, with the palette option on

![80x50 text mode](Screenshots/text-80x50.png)

640x480 with 64K colors

![640x480 with 64K colors](Screenshots/64k-colors.png)

## Known issues

* In modes less than 640 pixels wide, the settings pages always use Skin 1, because Skin 2's pages need 80 columns.
* The palette option has been tested only in DOSBox-X so far, not on a real video card. It makes redrawing slower, and smooth areas such as skies can show faint horizontal streaks.
* **Back up your disk before using `PICVW32.EXE` together with DOSLFN.** On my 486, the root directory of the disk was damaged after an older 32-bit version saved its settings while DOSLFN was loaded. Saving has been rewritten since then, but I have not confirmed the fix on that PC, and the exact cause is not known.

## Tested on

* DOSBox-X (this version)
* Real hardware: Intel 486 with a Trident 8900 ISA video card (an earlier version, without the palette option and Skin 2)

A VGA compatible video card is required. Modes above standard VGA need a card with VESA BIOS support.

## Building

The source is in `src`. The two versions share `picview.cpp`.

* `BUILD16.BAT`: Turbo C++ 3.0
* `BUILD32.BAT`: DJGPP with GCC
* `picdec/PICDEC.C`: Open Watcom, see the first line of the file. Copy `stb_image.h` next to it as `STBIMAGE.H`.

## Credits and license

PicView is licensed under the GNU GPL v3, see [LICENSE](LICENSE).

* JPEG and PNG decoding: [stb_image](https://github.com/nothings/stb) by Sean Barrett and contributors, public domain or MIT.
* `CWSDPMI.EXE` is Copyright (C) 1995-2010 Charles W Sandmann, included unmodified under its own terms, see `bin/CWSDPMI.DOC`. You have the right to receive its source code and updates, which are available at <https://sandmann.dotster.com/cwsdpmi/>.
