# VPX MediaLoop

A plugin for Visual Pinball X 10.9 that loops a table's own media (videos or pictures) on the
**Backglass**, **ScoreView** (DMD / FullDMD) and **Topper** windows while you play, with the
live DMD drawn on top of the ScoreView media. It works for every table, with or without a ROM,
and needs no PuP pack.

The typical use: Popper's FullDMD video around the DMD while you play, whether the table was
started from Popper or straight from VPX.

**The gap it fills:** in 10.8, Popper showed each table's FullDMD video or image on the DMD screen and
the DMD sat on top of it. VPX 10.9 draws the DMD screen itself, so that media is gone unless the table
has a PuP pack (the PuP plugin draws it) or B2S backglass art. MediaLoop brings it back for every other
table.

**[⬇️ Download the plugin ZIP](https://github.com/Ltek/vpx-medialoop/raw/release-files/vpx-medialoop-latest.zip)** (always the newest build; every file is on the
[release-files branch](https://github.com/Ltek/vpx-medialoop/tree/release-files)). The
[VPX Migration Wizard](https://github.com/Ltek/vpx-migration-wizard) installs and sets it up for you
(Health Check, *DMD & FullDMD: tables without a PuP pack*).

Built for VPX 10.9 RC2 (build 7468) and works on RC1 (build 7447); it uses VPX's media service for plugins. A later VPX build may change the plugin interface and need a rebuild.

## Install

1. Close VPX.
2. Unzip the [plugin ZIP](https://github.com/Ltek/vpx-medialoop/raw/release-files/vpx-medialoop-latest.zip) and copy its `medialoop` folder into VPX's `plugins` folder, so you have
   `...\VPinballX\plugins\medialoop\plugin.cfg` and `plugin-medialoop64.dll`.
3. Switch the plugin on in `VPinballX.ini` (or in VPX's plugin settings):

   ```ini
   [Plugin.MediaLoop]
   Enable = 1
   ```

4. Choose where MediaLoop should win. VPX asks each renderer of a window from the highest
   `Priority.<name>` down and shows the first one that has something to draw. For the DMD
   screen, above Nixie (30) and below the tables set up for a PuP pack or backglass art (40):

   ```ini
   [ScoreView]
   Priority.MediaLoop = 35
   ```

   Leave `[Backglass]` and `[Topper]` as they are (MediaLoop's priority is then 0): MediaLoop only
   fills those windows when nothing else (B2S, PuP) draws there. Give it a higher number to make it
   win there too; a backglass video then replaces the B2S backglass and its lights.

   The same lines in a table's own `.ini` apply to that table only.

## What plays where

Without any setup, MediaLoop uses the table's `medias` folder, with the file names VPX's own
table menu uses:

```
Tables\Medieval Madness\medias\
  (ScoreView) Medieval Madness.mp4    -> ScoreView (DMD / FullDMD screen)
  (Backglass) Medieval Madness.mp4    -> Backglass
  (Topper) Medieval Madness.mp4       -> Topper
```

Several files for one window play one after another, then start over. A picture (`.png`,
`.jpg`, `.webp`, ...) works too: alone it stays on screen; in a list it shows for 10 seconds.

To choose other files, add a `[Plugin.MediaLoop]` section to the table's `.ini` (the file next to
the `.vpx`, named like it):

```ini
[Plugin.MediaLoop]
ScoreView = medias\(ScoreView) Medieval Madness.mp4
Backglass = C:\vPinball\PinUPSystem\POPMedia\Visual Pinball X\Backglass\Medieval Madness.mp4
Topper =                                   ; empty: nothing from MediaLoop on the topper
ScoreView.DMD = 218,500,1512,496           ; where the live DMD sits on the ScoreView media
```

| Key | Value |
|---|---|
| `ScoreView`, `Backglass`, `Topper` | Files, separated by `|`, relative to the table folder or full paths. `*` and `?` work in a file name. Empty or `none`: nothing on that window. |
| `ScoreView.DMD` (or `DMD`) | `auto` (centered, 80% of the width), `none` (no live DMD), or `x,y,w,h` in pixels of the ScoreView window from its top left. A number can end in `%` (of the window's width or height). |
| `DMDBackground` | `1` (default): a black box behind the DMD so the media does not show through its dark dots. `0`: no box. |
| `Fit` (or `ScoreView.Fit`, `Backglass.Fit`, `Topper.Fit`) | `stretch` (default, fills the window) or `contain` (keeps the media's shape). |
| `ImageSeconds` | Seconds a picture shows in a list (default 10). |
| `Seconds` (or `ScoreView.Seconds`, `Backglass.Seconds`, `Topper.Seconds`) | How long each file plays, in play order, separated by commas. See [Run times](#run-times). |
| `Order` (or `<Window>.Order`) | `shuffle`: a new random order each round. Default: by file name (or as listed). |
| `Fade` (or `<Window>.Fade`) | Seconds of crossfade between two files (up to 10). Default 0: a cut. |
| `Enable` | `0` switches MediaLoop off for this table. |
| `FlipY` | `1` if the media shows upside down. |

The same keys without a table name, in `VPinballX.ini` under `[Plugin.MediaLoop]`, set the
defaults for every table (`ScoreView`, `Backglass`, `Topper`, `DMD`, `Fit`, `ImageSeconds`), plus:

| Key | Value |
|---|---|
| `MaxVideoWidth` | Videos are decoded at most this wide (default 1280). Lower uses less CPU. |
| `Notify` | `0` (default): no message on screen. `1`: a short message at game start says which files MediaLoop found. Also works in a table's own `.ini`. `vpinball.log` lists the files either way. |

These also show in VPX's plugin settings (F12).

### Run times

`Seconds` gives each file its own time, one value per file in the order they play (by file name for a
`*` pattern, or as listed with `|`). More values than files: the extras are ignored. Fewer: the rest
play as by default.

| Value | Meaning |
|---|---|
| `7` | 7 seconds. A shorter video loops until then, a longer one is cut. `2.5` works too. |
| empty or `0` | The default: a video plays to its end, a picture shows `ImageSeconds`. |
| `E` | A video plays once to its end. (A picture: the default.) |
| `S` | Stays until the table ends: a video loops, a picture stays. Nothing after it plays. |
| `R4-10` | A random time between 4 and 10 seconds, picked again each time the file comes up. |
| `L3` | A video plays 3 times. (A picture: 3 × `ImageSeconds`.) |
| `O` | Once: only in the first round, then skipped. Alone (`O`) or before any value: `O5`, `OE`, `OR3-6`, `OL2`. |

Letters may be upper or lower case; spaces are ignored. A value that cannot be read plays as the
default, and `vpinball.log` says so. One file alone always loops (a picture stays).

```ini
[Plugin.MediaLoop]
Backglass = medias\(ScoreView)*
Backglass.Seconds = OE, 8, R4-10, L2, S     ; an intro once, 8 s, 4 to 10 s, twice, then stays
Backglass.Order = shuffle
Backglass.Fade = 0.5
```

With `Order = shuffle`, the `O` files still play first, in their order.

[VPX Screen Manager](https://github.com/Ltek/vpx-screen-manager) edits all of this per table (Screens, *MediaLoop:
what plays on each window*), and checks each run time as it is typed.

## What it leaves to others

- The ScoreView of a table that brings its own screen for it: a `.nix` named like the table with a ScoreView
  layout (a VPMU game's LCD, for one). To play MediaLoop's files there anyway, name them under `ScoreView` in the
  table's own `.ini`.
- A B2S backglass, unless you raise MediaLoop above it: on the Backglass, B2S has priority 20 and MediaLoop 0 when
  nothing sets it. `[Backglass] Priority.MediaLoop = 25` in a table's `.ini` plays MediaLoop's media there instead,
  for that table only.
- A window with no media for the table: MediaLoop draws nothing there, so the next renderer shows.
- A ScoreView where the table has only segment (alphanumeric) displays and no DMD: left to Nixie,
  which draws the segments. EM tables without any display get the media alone.
- Sound: the videos are muted.

## When something does not work

MediaLoop writes to VPX's own log, `vpinball.log`, like the other plugins. Its lines show as
`[MediaLoop:...]`, at INFO, WARN or ERROR. `vpinball.log` is in VPX's settings folder
(`Settings\10.9` for the Unified layout started with `VPinballX.cmd` or Popper,
`%APPDATA%\VPinballX\10.9` for `VPinballX_BGFX64.exe` started on its own).

For each table it logs the files found for each window, the live DMD it found, and each media it
plays, naming the window and the table:

```
ScoreView | Medieval Madness | playing (ScoreView) Medieval Madness.mp4 (1920x1080, decoded at 1280x720)
ScoreView | Medieval Madness | MediaLoop is now drawing this window
```

When the table closes, it says for each window with media whether MediaLoop drew it, or another
renderer with a higher priority won it.

To also get these lines in a file of their own, set `LogFile = 1` under `[Plugin.MediaLoop]` in
`VPinballX.ini`: MediaLoop then writes `medialoop.log` next to its DLL. That file keeps growing across
VPX starts (VPX reloads its plugins after each table) and starts over once it passes 512 KB.

## Build

Cross-compiled with Zig (`pip install ziglang`):

```
tools/build.sh      # -> dist/medialoop/
```

## License

GPLv3 or later, because it is built on VPX's plugin headers (`include/plugins`, from the
`v10.9.0-7468` release of [vpinball/vpinball](https://github.com/vpinball/vpinball)), which are GPLv3+.
