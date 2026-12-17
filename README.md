# Tes

A small tray app for zone snapping on Windows. **Win+Arrow** moves a window through zone *combinations* (single zones, pairs, and 2x2 blocks), not just one zone at a time, and drag + right-click snaps with the mouse. It started as a lighter replacement for PowerToys FancyZones, uses the same layout file format, and doesn't need PowerToys installed. See [PLAN.md](PLAN.md) for the original design.

## Layouts folder

Layouts are stored in `%LOCALAPPDATA%\Tes\layouts` (`custom-layouts.json`, `applied-layouts.json`).
- **First run:** Tes copies in any existing FancyZones layouts, once. After that it never touches PowerToys' folder, so you can uninstall PowerToys.
- **Sharing with FancyZones:** set `layouts_dir` in `tes.ini` to `%LOCALAPPDATA%\Microsoft\PowerToys\FancyZones` to keep using the same files as FancyZones.

## Keys

| Keys | Action |
|---|---|
| Win+Left / Win+Right | Move half a zone sideways: zone → pair → next zone. At the edge, go to the monitor placed there in Windows display settings. |
| Win+Up / Win+Down | Move half a zone vertically. At the top/bottom edge, go to the monitor placed above/below; with none there, Win+Up maximizes and Win+Down minimizes. |
| Win+Alt+Arrow | Jump one whole zone, skipping the pair in between |
| Ctrl+Win+O, or **Organize all windows** in the tray menu | Put every open window into the zones at once, spread across all monitors |
| Win+Shift+Arrow, Win+Ctrl+Arrow | Left to Windows (Windows only moves left/right; Tes handles up/down too) |
| Middle-click on a title bar | Close the window; on a browser tab, closes just the tab |

On a 2x2 layout (zones `0 2 / 1 3`), the window moves around this map:

```
          L        L+R          R
T        [0]      [0,2]        [2]
T+B     [0,1]   [0,1,2,3]     [2,3]
B        [1]      [1,3]        [3]
```

Monitor hops follow the **Windows display arrangement**: a monitor counts as being to the left, right, above or below only when it lies on that side and overlaps the current monitor on the other axis. Dragging a display in Windows to a new place (including below, or offset) is picked up straight away, and a monitor that only touches a corner is not chosen. A maximized window counts as touching every edge, so it moves to the neighbouring monitor too. If that monitor has no layout, the window moves there as a normal window, keeping its share of the screen.

If the foreground window isn't snappable, the keys go to Windows' normal Snap. That covers tool windows, windows that can't be resized, fullscreen windows, excluded apps, elevated windows (unless Tes itself runs elevated), and windows on a monitor with no layout.

## Changing layouts and the gap

Press **Win+Shift+Z**, or click **Edit layout & gap** in Settings. This opens a full-screen editor on the monitor under the mouse:

| Action | How |
|---|---|
| Resize rows/columns | Drag the white handles. Hold Shift to snap to 5% steps. |
| Gap between zones | The − / + buttons, the +/− keys, or the mouse wheel (Shift = 5 px steps). 0 turns spacing off. |
| Add / remove a column or row | The buttons, or C / R (Shift+C / Shift+R removes). Adding splits the widest one; removing folds the last one into its neighbor. |
| Even out sizes | Equalize, or E |
| Zone color | The Color swatch, or K. The color is used for the editor and the snap highlight. |
| Save / cancel | Enter or Save / Esc, Cancel, or right-click |

Each zone shows its size in pixels and percent while you edit.

**Windows follow the layout.** When a layout changes (from this editor, the Settings gallery, an edit to the layout files, or a work-area change such as a taskbar resize), windows that were in a zone or combination move into the matching zones of the new layout:
- If only sizes or the gap changed, each window keeps the same zones.
- If rows or columns were added or removed, each window goes to the zones closest to where it was.

Maximized and minimized windows are left alone. Turn this off with `reflow_windows=0` in `tes.ini`.

## Snapping with the mouse

1. Drag a window by its title bar.
2. While holding the left button, click the **right** button. The zones of the monitor under the pointer appear. The zone you'll snap to is filled in; the others are outlines.
3. Let go of the left button to snap there. Right-click again during the drag to hide the zones and drop the window normally, or press Esc to drop without snapping.

What you point at decides the target:
- **Inside a zone:** that zone.
- **In the gap between two zones:** both zones.
- **Where four zones meet:** all four.

**Zone snapping** (Settings → Mouse) extends that two- and four-zone area the given number of pixels into the zones, so you don't have to hit the thin gap exactly. Default: 20 px at 100% scaling, so it feels the same on every monitor. With it off, only the gap itself counts. The ini keys are `drag_snap`, `snap_area` and `snap_area_px`.

**Snap on release** (Settings → Mouse, `snap_on_release`) skips the right-click: when you let go of a dragged window, it moves into the zone under the pointer — where you dragged the title bar — rather than the zone the window body happens to overlap most, so it always lands where you pointed it, however much of it hangs over a neighbour. A gap or corner still takes both / all four zones, and the zone flashes its colour briefly to confirm the snap. It is off by default. If you do use the right button, its choice wins, and Esc or a second right-click still drops the window without snapping.

## Resizing windows by dragging the gap

When windows are snapped side by side, press in the empty gap between them and drag. If the layout's spacing is off (0), the zones touch: the seam between two zones works as the handle too, with a few pixels on each side counting as the grab area:
- **Vertical gap:** left or right.
- **Horizontal gap:** up or down.
- **Where four zones meet:** any direction, moving both lines at once.

When the pointer is over a gap you can drag, a faint bar in your zone color appears there; it turns solid while you drag and follows the pointer from wherever you grabbed the line. Every affected window's new edge is right at the bar. The windows themselves resize once, when you let go. Resizing them live made the pointer stutter and showed half-drawn windows, because every app redraws at its own speed. Letting go resizes the windows and saves the new position into the layout, the same as moving a divider in the editor, so Win+Arrow, new windows and the editor all use the new sizes. Esc or a right-click during the drag puts everything back.

Rules:
- **A window beside the gap:** at least one side must be a snapped window; the other side can be another snapped window or an empty zone. With no snapped window next to the gap, there's no bar.
- **The divider only:** with a gap, a click that lands on a window is never taken. That includes a window spanning the line, and a floating or maximized window in front of the tiles. A window behind the tiles that shows through the gap doesn't block it. With spacing off, the press lands on one of the two snapped windows whose edges meet at the seam, and only within a few pixels of it; a window spanning the line or floating in front still blocks it.
- **When it works:** grid layouts, with or without a gap.
- **Limits:** every row and column stays at least 5% wide. Apps with a minimum size stop shrinking at that size.

Turn it off in Settings → Mouse, or with `gap_drag=0`.

## Resizing a snapped window by its edge

Dragging the edge of a snapped window works with whole zones. Settings → Mouse → "Dragging a window edge" picks how (`edge_resize` in `tes.ini`):

- **Snap** (default): the window grows or shrinks by whole zones. Drag an edge past the middle of the next zone and the window takes that zone too; pull it back short of the middle and it gives it back. So a two-zone window becomes one zone and the other way round. This works for every edge, including the screen side. While you drag, an outline shows the zone(s) the window will snap to; the layout itself doesn't change.
- **Lines:** the zone line under the edge follows it, so the neighboring windows resize too. The bar shows where the line will be, and on release every window snaps to the new sizes and the layout is saved, just like dragging the gap. An outer (screen-side) edge has no line, so the window goes back into its zone.
- **Off:** snapped windows resize freely, like any other window.

Hold **Shift** while dragging an edge to use the other of Snap and Lines for that drag.

## Closing with the middle mouse button

Middle-click a window's title bar to close it. A normal title bar is the strip between the top of the window and its client area. A browser draws its own title bar — the tab strip is client area — so the settings row **Middle-click title bar** decides what happens there: **Normal** only closes windows with a real title bar and a browser keeps closing just the tab you middle-click; **All** (the default) closes the window from anywhere on the strip too, except on a tab: Tes holds the press, asks Windows UI Automation where it landed, and sends the click back to the app when it was a browser or terminal tab, which then closes just that tab — any other spot on the strip closes the window (with no UI Automation answer, the click goes back to the app rather than risking the window); **Off** disables the gesture. Excluded apps, the desktop, the taskbar and windows at another elevation level are always left alone. In `tes.ini` the same three values are `middle_click_close=0`, `1` or `2`.

## Moving a window with Alt+drag

Hold **Alt** and drag anywhere on a window — title bar, body or border — and the window follows the pointer. Any mouse button can start the move (Alt + left, right or middle), so swapped mouse buttons behave the same. The window is not activated, so a background window can be repositioned without giving it focus. Press **Esc** to drop it where it is.

Tes leaves its own windows, the desktop and taskbar, minimized windows, tool windows, fixed-size popups, fullscreen apps, excluded apps and windows at another elevation level alone. A maximized window can be dragged too: the first movement restores it to its normal size under the pointer — the pointer keeps its relative place on the restored window, exactly like dragging a maximized window's title bar — and from there it moves like any other window, so a maximized window can be dragged straight to another monitor (a press and release with no movement leaves it maximized). The window tracks the pointer one-to-one while it moves: each position is applied before the next one is taken, so the window is always at the newest position the app could take — no queue of older moves builds up behind a busy app, and the window never trails the cursor and jumps to catch up. During an Alt+drag the other button picks zones — the button that is not holding the drag, so the right button as in a normal title-bar drag, and the left button when the drag was started with the right one (swapped mouse buttons) — the zones come up exactly as in a normal title-bar drag, and dropping snaps the window into the zone (or gap or corner) under the cursor; the snap is placed last, after the drop position, so it always sticks. **Esc** drops without snapping. While another button is already held, Alt+press does nothing, so the gestures never fight. The ini key is `alt_drag_move` (Settings → Mouse: **Alt + drag moves any window**, on by default).

## New windows

When a window opens, Tes moves it into the grid about a quarter of a second later, after the app has placed it:
- **The app's last zone:** if the app was last in a zone or combination on that monitor's current layout and that place is still empty, the new window goes back there. Snapping with Win+Arrow and dragging a window into a zone with the mouse both count.
- **Empty zone:** otherwise it takes the empty zone or combination that fits its size best, so new windows spread over the free zones instead of landing on top of each other.
- **No empty zone:** when every zone on the monitor already holds a window, the new window cascades over the combination it would have taken: the same size, stepped down-right by a title bar so the window underneath keeps its title bar visible, the new window in front.

A window that already sits in a zone of its own stays where the app put it (or goes back into the zone exactly, if it opened a title bar off it). Most apps open their next window cascaded down-right from the last one, which lands it on the zone that window is in: sitting on top of another window is not being in a zone, so the new window takes an empty zone instead of cascading there.

Only a window Tes could snap counts as taking up a zone. The desktop, the taskbar and other shell surfaces cover the whole monitor and would make every zone look taken, and tool windows, fixed-size popups and fullscreen games are not what the zones are for.

Dialogs, maximized windows, tool windows and excluded apps are left alone, and each window is adjusted only once, so moving it afterwards sticks. Both behaviors can be turned off in Settings (`snap_new_windows`, `remember_app_zones`). The per-app history is kept in `%LOCALAPPDATA%\Tes\history.ini`.

## Organizing all windows at once

Press **Ctrl+Win+O**, or right-click the tray icon and choose **Organize all windows**. Every open window ends up in a zone, and no two windows ever share one:

- **Spans two or more zones:** it keeps its size when the desktop has room for it. Only when a window that sits in a single zone needs the space does it shrink into the single zone it sits in most, which frees the zones it covered.
- **Already in a single zone:** it stays there.
- **Not in a zone:** the window takes the free single zone that matches its size and position best. The largest windows are matched first.
- **Fewer windows than zones:** the windows grow into the zones that are still empty, so the layout fills the desktop instead of leaving holes. A monitor with a layout but no window at all takes the smallest window of the busiest one. When growing cannot reach every zone (the max span is too small for the shape that is left), the zones are split between the windows instead.
- **Fits nowhere:** the wide windows yield to it. A window that ends up without a zone — every free combination is taken, or none of them fits its size — is placed by shrinking the windows that span several zones into the single zone they sit in most, which frees the zones they covered for it. Only as much yields as is needed: the shrinking stops as soon as every window without a zone has one.
- **More windows than zones:** every window shrinks into a single zone, which frees the zones the wide ones covered, and those freed zones take the windows that did not fit before. Whatever is still left over after the wide windows have yielded — a monitor with more windows than zones, or a window wider than any single zone anywhere (a browser with a minimum window width, for instance) that no free combination can hold — is cascaded over the top-left zone of the main monitor: each one is that zone's size, stepped down-right by a title bar so that every title bar stays visible (the zone window's too), the active window in front. Nothing ever floats in the middle of the screen.
- **Minimized:** every minimized window is restored (unminimized) first — even a UWP window, which DWM cloaks while minimized — and only then placed like any other window. With every window minimized, one press brings them all out and fills the zones just the same. Right after **Win+D** the press also works: the shell minimizes the windows in an animated wave, and the organizer waits for that wave to finish before restoring, so a quick Win+D → Ctrl+Win+O never races the minimize and leaves windows stuck down.
- **Maximized:** it is restored into a zone, like a floating window.
- **Left alone:** dialogs, excluded apps, and elevated windows (unless Tes runs elevated). Windows sitting on a monitor with no layout are moved to a monitor that has one.

The hotkey is configurable: set `organize_hotkey` in `tes.ini`. Empty turns it off; the tray menu item always works.

## Administrator windows

Windows does not let an ordinary program move a window that runs as administrator (Task Manager, an elevated terminal, or an editor started with **Run as administrator**). To snap those too:

1. Right-click the tray icon and choose **Run as administrator...**, or turn on **Run as administrator** in Settings → Behavior.
2. Windows asks for permission once. Tes restarts with administrator rights and registers a logon task named **Tes** in Task Scheduler, so it also starts elevated at every logon without a UAC prompt.

While Tes runs normally, the first Win+Arrow on an elevated window shows a tray notification with the same option. **Restart without administrator rights** in the tray menu (or turning the setting off) removes the task and restarts Tes normally.

While Tes runs elevated, **Start with Windows** is kept by the Task Scheduler entry instead of the registry Run entry. Turning it off removes the task as well; Tes keeps running elevated until you exit it. If `tes.exe` is moved, turn administrator mode off and on again so the task points at the new path.

## Settings

Left-click the tray icon, or right-click it and choose **Settings**. The tray menu has **Settings**, **Organize all windows**, **Run as administrator** / **Restart without administrator rights**, and **Exit**.

- **Layout gallery:** shows your layouts and ready-made templates (2 or 3 columns, 2 × 2, 2 × 3, wide center, main + stack, center + corners, 2 rows). Click one to use it on the monitor; with several monitors, pick the monitor with the tabs above the gallery.
  - Choosing a template saves it as one of your layouts, so you can edit it.
  - Right-click one of your layouts to use, edit or delete it.
  - Scroll the gallery with the mouse wheel.
- **Edit layout & gap / New layout** open the editor.
- **Show zones** lays a see-through view of every monitor's zones over the desktop, with zone numbers and sizes. Click or press any key to close it.
- **Appearance:** zone color, and the highlight while snapping.
- **Behavior:**
  - Turn Win+Arrow snapping on or off.
  - Start with Windows.
  - Run as administrator, for snapping elevated windows (see **Administrator windows**).
  - Move windows when the layout changes.
  - Win+Alt+Arrow jumps.
  - What happens at the left/right edge (monitor, wrap, stop) and at the top/bottom edge (monitor, maximize/minimize, nothing).
  - The largest combination.
- **Mouse:** Alt + drag moves any window, drag + right-click zone snapping, snap a dragged window on release (off by default), drag between windows to resize, how a snapped window's edge drag behaves, middle-click on a title bar (off, normal title bars only, or all windows — a middle-clicked tab closes just the tab), and the zone snapping reach.

The window follows the Windows light/dark theme. The tray icon is black on a light taskbar and white on a dark one.

Changes are saved to the layout files in the layouts folder (above). The first save keeps the original files as `*.tes-backup` in the same folder. If a layout is used on several monitors, changing its gap changes it on all of them. Adding or removing a row or column turns merged cells back into a plain grid. Free-form (canvas) layouts imported from FancyZones can be switched to, but only grid layouts can be edited here.

## Build

```bash
build.cmd
```

`build.cmd` creates `bin\tes.exe` (about 530 KB, no runtime needed) and runs the unit tests. Use `build.cmd debug` for a debug build.

## Install

The WiX installer is built from `installer\tes.wxs`; the exact `wix build` command is at the top of that file. It installs per user into `%LOCALAPPDATA%\Programs\Tes` and needs no admin rights.

Upgrading from the 1.0.0 release (built with Inno Setup) needs **one** elevated run: right-click the MSI and choose **Run as administrator**. That removes the old installer's dead "Programs and Features" entry, so only one Tes entry remains. Later installs and upgrades run normally.

## Use

1. **If PowerToys is installed, don't run FancyZones alongside Tes.** Turn FancyZones off in PowerToys, or uninstall PowerToys. Both handle Win+Arrow and window drags, and whichever started last gets the keys first.
2. Run `bin\tes.exe`. Click its tray icon to open Settings.
3. To edit layouts, use the built-in editor (below). Tes also reloads automatically when the layout files change on disk.

Settings are in `bin\tes.ini`, which is created on first run and reloaded when saved. They cover edge behavior, the largest combination size (`max_span`), the Win+Alt jump, the overlay, and excluded apps.

`tes.exe --dump` writes `bin\tes-dump.txt` with each monitor's matched layout, zone rectangles, and combinations.

## Limits

- Supported layout types: custom grid, custom canvas, and the `columns` / `rows` templates. Other templates (`grid`, `priority-grid`, `focus`) fall back to Windows Snap.
- Elevated windows (Task Manager, admin terminals) need Tes to run with administrator rights. Use **Run as administrator** in the tray menu or Settings → Behavior; a one-time permission prompt registers a logon task so later logons start elevated without a prompt. See **Administrator windows**.
