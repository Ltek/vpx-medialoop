# Changelog

## v2027.01.01.10

- **A run time for each file:** `Seconds` (or `ScoreView.Seconds`, `Backglass.Seconds`, `Topper.Seconds`) takes one
  value per file, in play order: seconds (`7`, `2.5`), empty or `0` for the default, `E` (a video to its end), `S`
  (stays until the table ends), `R4-10` (a random time), `L3` (a video 3 times) and `O` before any of them (once:
  only in the first round). Extra values are ignored; missing ones are the default. See the README's Run times.
- **`Order = shuffle`:** a new random order each round; the once files still play first.
- **`Fade = 0.5`:** a crossfade between two files, in seconds (0, the default, is a cut).
- **A B2S backglass is covered only when you raise MediaLoop above it.** 2027.01.01.9 left the Backglass to a
  table's `.directb2s` whatever the priorities; now VPX's priorities decide there (B2S 20, MediaLoop 0 unless set),
  so `[Backglass] Priority.MediaLoop = 25` in a table's `.ini` plays MediaLoop's media over that table's B2S. A
  table's own ScoreView `.nix` still keeps the DMD screen.
- `vpinball.log` lists each file with its run time, and says when a value could not be read or when the files
  after an `S` never play.

## v2027.01.01.9

- **A table that brings its own screen for a window keeps it.** A `.directb2s` named like the table leaves the
  Backglass to B2S, and a `.nix` named like the table with a ScoreView layout (a VPMU game's LCD, for one) leaves the
  ScoreView to it. MediaLoop played the table's FullDMD video there instead, with the game's screen drawn small in
  its DMD box (Batman 66 SLE). To play MediaLoop's files on such a window anyway, name them under that window in the
  table's own `.ini` (`ScoreView = ...`). `vpinball.log` says which windows were left to the table.

## v2026.12.26.8

- A game with a small video screen beside its DMD (Stern Ghostbusters' Ecto-Goggles) shows the DMD on the media again.
  MediaLoop took the largest display, which was the video screen, so the DMD looked blank.

## v2026.12.23.7

- The message at game start that names the files MediaLoop found is off by default. `Notify = 1` under `[Plugin.MediaLoop]` switches it on, in `VPinballX.ini` (every table), in a table's own `.ini` (that table only), or in VPX's plugin settings. `vpinball.log` lists the files either way.

## v2026.12.23.6

- The black box behind the live DMD (`DMDBackground = 1`, the default) is drawn where the DMD is. It was flipped top to bottom (at 720 − y − height on a 720-pixel screen), so it sat above or below the DMD unless the DMD was in the middle of the screen. Tables that set `DMDBackground = 0` to hide it can take that line out again.

## v2026.12.22.5

- Built against the plugin headers of VPX 10.9 RC2 (build 7468). Draws live DMDs in the 32-bit BGRA frame format RC2 added (`CTLPI_DISPLAY_FORMAT_SBGRA8888`); earlier builds read them as RGB and drew them wrong. A format this build does not know is logged once and the DMD is not drawn. Still works on RC1 (build 7447).

## v2026.12.22.4

- MediaLoop logs to VPX's own `vpinball.log`, through VPX's logging service like the other plugins (`[MediaLoop:...]`, INFO, WARN or ERROR), so its lines sit in order with VPX's and the PuP plugin's. `medialoop.log` is now optional: `LogFile = 1` under `[Plugin.MediaLoop]` (off by default).

## v2026.12.22.3

- `medialoop.log` names the window and the table on every media line (`ScoreView | Medieval Madness | playing (ScoreView) Medieval Madness.mp4 ...`), says when MediaLoop starts drawing a window, and at the end of the table, for each window with media: shown by MediaLoop (frames drawn), not used because another renderer has a higher priority there, or started but nothing decoded.

## v2026.12.22.2

- `medialoop.log` is kept across plugin loads: VPX unloads and loads the plugins again when it goes back to its menu after a table, which wiped the table's lines. It starts over once it passes 512 KB.

## v2026.12.22.1

- First build: loops the table's media on the Backglass, ScoreView and Topper windows (videos through VPX's media service, pictures, lists that play in turn), with the live DMD on the ScoreView media at `auto`, `none` or `x,y,w,h`. Per-table setup in the table's `.ini`, defaults in `VPinballX.ini` and VPX's plugin settings. Writes `medialoop.log` next to the DLL.
