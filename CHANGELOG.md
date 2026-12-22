# Changelog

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
