upsilon version created by deepseek flash.

# HP Prime G1 native file manager
#### G1 SDK rewrite

A C++ rewrite of the existing GUI file manager (`FileManager.hpappdir/fm.py`, the Python
app in the workspace) on top of the G1 SDK: Upsilon external app, `arm-none-eabi-gcc`,
Project Muteki syscalls.  Layout, key bindings and behaviour follow the Python original;
the colours are a minimal black/white/light-blue palette and the user interface is drawn
with **GNU Unifont** instead of the firmware font.

```
g1fm/
├── Makefile                 build fm.elf / armfir.elf, font generation, host tests
├── src/
│   ├── fm.cpp               the whole application (filesystem + UI + input)
│   ├── wfcopy.s             _wfcopy (0x10276) syscall stub, missing from the SDK headers
│   └── unifont_data.s       .incbin of the generated Unifont blob
├── tools/
│   ├── gen_font.py          Unifont .hex -> page-table blob + header
│   ├── coverage-fit.py      pick the Unifont ranges that fit the 1 MB app window
│   ├── preview_render.py    render strings as terminal ASCII art (font sanity check)
│   └── run_host_test.sh     build/run the host font tests
├── host/                    SDK shim + unit tests so fm.cpp can be built on a PC
└── build/font-<tier>/       generated font data (rebuilt by `make font`)
```

## Size limit (important)

The firmware's external app loader only accepts an ELF that lives inside
**0x30900000..0x31000000 (1 MiB)** -- `readme.txt`: "The app.elf must be compiled at a free
location inside the memory area end of Upsilon firmware 0x30900000 to 0x31000000".
A larger app makes the calculator reboot the moment it is started (exactly what the first
1.43 MiB build did).  `make` now fails the build if the size crosses the limit.

The font tables and the file-manager buffers dominate the image: the UI/GB2312 tables are
generated into `.rodata`, and the recursive copy/delete scratch plus the viewer window live
in `.bss`.  `make` prints the section sizes and fails if the linked image crosses the
1 MiB window.

```sh
make                                   # default: Chinese UI (fm.elf) + English UI (fmen.elf)
make check                             # host-side font/viewer unit tests (no calculator)
make DEFINES_EXTRA="-UFM_DIAG"         # quiet build: no boot trace / key debug logging
make DEFINES_EXTRA="-DFM_NO_FB"        # force the FillRect drawing fallback (diagnostics)
```

## Build

```sh
apt-get install gcc-arm-none-eabi unifont      # toolchain + Unifont .hex source
make                                           # -> fm.elf  (linked at 0x30900000)
make check                                     # host-side font unit tests (no calculator)
make firmware                                  # -> armfir.elf (boot firmware, 0x30600000)
make install APPDSK_DIR=/mnt/appdisk           # copy to <appdisk>/apps/fm.elf
```

`make` needs the SDK next to this directory, i.e. `../g1sdk/HP/g1sdk/` from the extracted
`g1sdk.zip`.  The Unifont source defaults to `/usr/share/unifont/unifont.hex`; override it
with `make UNIFONT_HEX=/path/to/unifont.hex` (or point it at `unifont_jp.hex` for the
Japanese variant).  `tools/gen_font.py` accepts `--coverage FILE` (extra ranges) and
`--extra FILE` (extra single characters) to widen the embedded subset.

> **预编译二进制 / Prebuilt binaries**：不想本地装工具链的话，直接取 GitHub Release `v1.1`
> 的资产（`fm.elf` 中文版、`fmen.elf` 英文版）。仓库里不保存 `.elf`（见 `.gitignore`）。
>
> ```bash
> gh release download v1.1 -R nbprime-team/nb-manager-upsilon -D .
> ```

Install to the calculator: copy `fm.elf` into the `apps` directory of the Prime's C: drive
(Upsilon: Vars key while connected to a PC), then start it from the External app.

## What it does

| Feature | Notes |
|---|---|
| Directory listing | `_wfindfirst`/`_wfindnext` (LFN) first, `_afindfirst`/`_afindnext` (8.3) only as fallback; mask 0, directories first, case-insensitive name sort |
| Long file names | the UTF-16 long name is decoded to UTF-8 (CJK included), so Chinese names display and resolve; the DOS 8.3 name is only the fallback |
| Dual pane | MT Manager style: two independent panes side by side (own directory, cursor, scroll); **left/right** picks the pane, the active one has the light-blue header and cursor |
| Navigation | up/down select (hold to repeat), Enter/v opens, **Esc**/u goes up (back onto the folder you came from), **Del** deletes the selection after confirmation, **On** quits immediately (q still asks first), r refreshes both panes, **s** opens the active pane's directory in the other pane; touch: tap a row to select it (tap the selected row again to open), drag up/down to scroll pixel by pixel, long-press a row for the action menu, or a pane title for the header menu |
| File viewer | code/text up to 64 KB is loaded whole (larger files scroll window by window); no line wrapping, a fixed line-number gutter, pixel drag scrolling in both axes and a draggable scrollbar on the right. A hex preview has no gutter and scrolls vertically by pixels with the same scrollbar. No bottom bar; esc returns |
| Info page | name, full path, size (human + bytes), FAT timestamp, attribute flags (D/R/H/S/A), type; no bottom status bar |
| Delete | **Del** or **x**, recursive for directories, with the "删除中，请稍候..." dialog |
| Copy / move | **c** copies, **o** moves the selection from the active pane into the other pane's directory, after a confirmation that shows the target (files via `_wfcopy`, directories recursive; a move is a rename on the same drive, otherwise copy + delete).  Refuses when both panes show the same directory or the target is inside the source, and asks before overwriting |
| Rename / mkdir | **y** / **m**, with a modal text input dialog |
| Colours | minimal white background, near-black text and light-blue accents (header `#DBEAFE`, selection `#BFDBFE`, folder icons `#60A5FA`); **night mode** switches to a dark palette |
| Header menu | long-press a pane title bar: sync the other pane to this directory, info, night mode, about |
| Layout | per pane: path bar (shows the tail of long paths), 11 rows of icon + name, scrollbar; bottom status bar with position, full name, size and date of the active selection (not shown on the info page); **help/h** shows the key guide |

Differences from the Python version, deliberately:

* Two panes instead of one list (MT Manager layout).  Each pane is 159 px wide, i.e. about
  17 ASCII or 8 CJK characters of name after the icon; the status bar repeats the full name
  of the selection.  Rows are 18 px (16 px Unifont + 2 px air), 11 per pane.
* The code/text viewer is a pixel scroller, not a wrapping text page: the line-number
  gutter is fixed, long lines are clipped and reached by horizontal dragging (or left/right
  key pixel jumps), and a tap on the screen no longer closes the file.  Files up to 64 KB
  are loaded whole, so the scrollbar spans the complete file; larger files are paged
  window by window and the scrollbar seeks by byte offset.  A binary chunk opens as a hex
  dump instead (no gutter) and scrolls vertically by pixels, 4 KB at a time; its scrollbar
  also seeks through the file.
* The old copy mode (press c, browse, press y to paste) is gone: the other pane *is* the
  target, which is the whole point of the dual pane layout.
* The list repaints row by row (and pixel-scrolled rows are clipped to the pane), so cursor
  movement and dragging do not blank the whole panel first; the old full-screen clear made
  every refresh flash.
* Touch supports pixel scrolling with a clipped viewport, tap-to-select (tap the selected
  row again to open) and a long-press action menu (open/copy/move/rename/delete/info).
* Text is drawn with Unifont 16 px bitmaps instead of the firmware's `TEXTSIZE`/`textout_p`
  calls.
* Text input is a drawn modal dialog (the Python version used PPL `input()`, which opens the
  firmware's own prompt).
* Touch events are consumed by a background thread (`GetEvent` blocks), which is what the
  SDK's own event samples do; the main loop polls the resulting state.
* The current directory is tracked by the app (validated once at startup through
  `_wgetcurdir`) instead of being re-read before every refresh.

## UI font: embedded bitmap tables, no firmware text API

`build/font-uf/font_uf.h` holds the UI's GNU Unifont subset (ASCII 8x16 plus the interface's
CJK/graphic glyphs, 207 entries); `build/font-gb/font_gb.h` holds the 7 444 GB2312 Han glyphs
plus the byte-pair -> Unicode map, so Chinese text in GB2312/GBK files can be decoded and
drawn without a firmware font.  `tools/gen_gb2312.py` generates both from
`/usr/share/unifont/unifont.hex` (override with `UNIFONT_HEX=...`) and they are compiled into
the binary.

Text is drawn exclusively from these bitmaps -- directly into the LCD framebuffer when it is
available, otherwise with `rgbSetColor` + `FillRect`.  `objdump` on the final ELF shows
**zero** calls to `SetFontType`, `GetFontType`, `GetFontHeight`, `GetCharWidth`,
`WriteString`, `WriteChar` or `WriteAlignString`.

* Advances are uniform per glyph: 8 px for the ASCII half-width face, 16 px for CJK/wide
  glyphs; `text_width()` is the sum of those advances.
* Add characters to `tools/cjk_chars.txt` and run `make font`; missing codepoints draw a
  placeholder box.
* The current build is about 343 KB of code/rodata plus 527 KB of `.bss`, i.e. roughly
  870 KB inside the 1 MB app window.

### Why the preview is fast now

`FillRect` is a syscall, and one screen of 8x16 bitmap text used to be several thousand tiny
`FillRect` calls.  At startup `fb_init()` asks `GetActiveLCD()` for the active surface; when
it is the G1's 32-bit `0xAARRGGBB` framebuffer (`pixel_bits == 32`, `window1_bufferstart`
inside `0x30000000..0x31FFFFFF`), `fill_span()` writes the pixels directly and text drawing
skips `rgbSetColor` per glyph.  The same path is used by the SDK's Doom/Nofrendo ports.  If
the surface is missing or has another depth, every helper falls back to `FillRect`, so the
app still works.

The viewer stores its window as one byte buffer plus `(offset, length)` line entries, so a
long line needs no per-line copy and horizontal scrolling can reach every character.  Touch
moves update the scroll offset and repaint once per poll batch (the queue holds 64 events),
instead of repainting synchronously for every move event.

The debug build keeps a diagnostic trail in `C:\APPS\fm.log`: `fm build: viewer v2 ...`,
the `fb: lcd ...` / `fb: indirect ...` candidate fields, whether a 32-bit surface was
accepted, and `view open/down/drag/up` lines with the scroll offsets.  The viewer header also
shows a small `v2` in debug builds, so it is immediately clear whether the running ELF is the
new one (an old image has neither the marker nor the scrollbar).


## Keys: the device keycode table only

`primetcc/rt/hp_input.h` documents the hardware-verified scan codes, and `primeLua/README.md`
records the trap this app originally fell into: the PPL GETKEY numbering used by the Python
original overlaps the device table, so **the right arrow's device code `0x04` is GETKEY's
`esc`** and the left arrow's `0x02` is GETKEY's up.  Matching both tables at once therefore
breaks navigation (pressing right quits, left goes up).

fm.elf now uses only the device codes:

| key | code | key | code |
|---|---|---|---|
| esc | `0x01` | backspace | `0x0C` |
| left | `0x02` | enter | `0x0D` |
| up | `0x03` | space | `0x20` |
| right | `0x04` | ON | `0x83` |
| down | `0x05` | symb/plot/num/view/cas/menu | `0x91/0xB2/0xB3/0xB4/0xB5/0x93` |

Letter keys are the alpha layer of the keypad (the firmware reports the key, e.g. `0x51` for
7/Q, not the letter), so the letter shortcuts match **both** the alpha key and the plain ASCII
code; the raw code of every press is written to `fm.log` (`key code 0xNN`) so the remaining
letters can be pinned down from hardware in one run.

In the viewer: up/down scroll one line, left/right scroll the code horizontally by 32 px
(in a hex dump they load the previous/next 4 KB chunk), enter or space page down, esc/back
returns to the list.  Dragging is the primary interface and needs no keys.

## Not verified on hardware

Built and (font/pure logic) unit tested on the host; the syscall calls themselves need a
real G1 to confirm.  The points to check first on the device:

1. Key table: press esc, arrows, Enter; if the arrows do not navigate, rebuild with
   `-DFM_KEYMAP_GETKEY`. Every list action also has a letter alias, so the app stays usable.
2. `_wfindfirst` attribute masks: exactly the masks the Python version used; if entries go
   missing, add another mask to `Fs::list_dir()`.
3. `_wgetcurdir(NULL, buf)` argument order (the SDK documents `(void *unk, UTF16 *buf)`,
   the Python version passed a disk id first).  If the initial path looks wrong, the app
   falls back to `"C:\\"` and path entry works regardless.
4. `_wfcopy` (0x10276) -- an assembly stub, because the SDK ships the syscall in
   `libsyscalls.a` but never declares it in a header.
5. `SetFontType` is deliberately never called (the readme warns it crashes on the G1); the
   app draws its own bitmap font, so no font syscall is involved.
6. Direct framebuffer: `fb_init()` uses the surface returned by `GetActiveLCD()` when it
   reports 32-bit pixels (the layout Doom/Nofrendo write to).  If the screen stays blank or
   the colours are wrong on a particular firmware, rebuild with `-DFM_NO_FB` to force the
   `FillRect` path; the viewer keeps the same scrolling logic, only slower.

## Licensing

* GNU Unifont is dual licensed (GPLv2+ with the font embedding exception, and SIL OFL 1.1);
  check the terms of the Unifont distribution before redistributing a binary that embeds
  its glyphs.
* `src/fm.cpp` is a port of the workspace's `fm.py`; carry over whatever licence that file
  has.  `src/besta_fixes.cc`, `src/syscalls.s` and the headers come from the G1 SDK /
  Project Muteki.
