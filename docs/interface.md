<!--
SPDX-FileCopyrightText: 2026 Karten contributors
SPDX-License-Identifier: CC0-1.0
-->

# Interface

Files: `src/qml/`, `src/appearance.*`, `src/desktopcolors.*`,
`src/windowdecoration.*`, `src/icons/`.

The interface follows the Kirigami design guide the project uses
(<https://n4n0gh.github.io/Doku/>): colours from `Kirigami.Theme` only,
spacing from `Kirigami.Units`, icon names from the freedesktop naming
specification, verbs as dialog titles, placeholders for empty views.

## Layout

The map fills the window; everything else floats on it as cards with the same
background (`CardBackground.qml`), which also keeps clicks and scrolling from
reaching the map.

```
┌──────────────────────────────────────────────────────────────┐
│ ┌ SidePanel ──────┐                                  ┌ menu ┐ │
│ │ search / directions                                └──────┘ │
│ └─────────────────┘                                           │
│ ┌ PlacePanel ─────┐                                           │
│ │ selected place  │               map                         │
│ └─────────────────┘                                           │
│                                                  MapControls  │
│                                             ┌ ZoomControl ──┐ │
│                                             └───────────────┘ │
│                                                   attribution │
└──────────────────────────────────────────────────────────────┘
```

## Files

| File | What it is |
| --- | --- |
| `Main.qml` | The window. Opens Offline Maps, Settings and About as dialog layers; shows notifications from `OfflineManager`. |
| `MapPage.qml` | The page: actions and shortcuts, the map view and its items, zooming, clicks and drags on the map, and the floating cards. The largest file. |
| `MapSurface.qml` | The map with its dragging, flinging, pinching, turning and tilting; see below. |
| `SidePanel.qml` | The card at the top left: search field and results, or `DirectionsView`. |
| `SearchResults.qml` | The result list, shared by search and directions. |
| `DirectionsView.qml` | Travel mode, stops, when to travel and the connections to choose from (public transport), totals with the button to print the route, and the legs with their steps. |
| `StopList.qml` | The stops as text fields that can be dragged into another order. |
| `PlacePanel.qml` | The selected place: title, buttons, article, details, reviews. Scrolls when the window is short. |
| `ZoomControl.qml` | Zoom out, slider, zoom in, percentage. |
| `MapControls.qml` | Round buttons for a list of actions (north up, my location). |
| `DownloadDialog.qml` | What to store for the visible area. |
| `OfflinePage.qml` | What is stored, with progress and delete. |
| `SettingsPage.qml` | Colours, map source, zoom bar, Google. |
| `Preferences.qml` | Singleton with the options chosen in the settings. |
| `CardBackground.qml` | Background of the floating cards. |
| `TitleBar.qml` | The title bar Karten draws itself, over the map; see below. |

Printing has the only windows that are not QML: Qt's `QPrintPreviewDialog`
and the file dialog for saving a roadbook, both opened by `Roadbook`. See
[Printing](printing.md).

## Karten's own title bar

With *Show the map behind the title bar* in the settings, the main window is
frameless and draws its title bar itself, so that the map reaches up behind
it. Dialog windows keep the system's.

- `Main.qml` sets `Qt.FramelessWindowHint`, loads `TitleBar` over the page,
  and puts strips along the window's edges that start a resize through the
  window manager (`startSystemResize`). `MapPage.titleBarHeight` moves the
  cards below the bar and makes `showRoute` keep the route clear of it.
- `TitleBar.qml` is the bar: the strip of map under it blurred
  (`ShaderEffectSource` of the map, `MultiEffect`), the colour scheme's title
  bar colour over it at 65 %, the window title, and the buttons. Dragging
  moves the window (`startSystemMove`), a double click does what is chosen
  in Plasma's settings, a right click opens a window menu. A `MouseArea`
  under the buttons takes these presses (and the wheel) so that they do not
  reach the map as well. Pointer handlers would let them through, and even
  so the map's `DragHandler` sees the press and would take the drag over:
  `preventStealing` keeps it from doing so.
- `WindowDecoration` (C++) loads the window decoration chosen in Plasma's
  settings (`kwinrc`, group `org.kde.kdecoration2`) as KWin does, through
  KDecoration's private bridge API: it gives the decoration a stand-in for
  the window and settings like KWin's. Of what the decoration would draw it
  paints only the buttons, and passes the pointer on to it, so the buttons
  look, sit, hover and animate as on other windows. Buttons for what a
  Wayland client cannot ask for (keep above, all desktops, shading, context
  help, application menu) are left out. The title bar's height and the room
  for the title come from the decoration too; the title is drawn by QML, in
  the middle where there is room. The frameless window gets the decoration's
  shadow through `KWindowShadow`.

  The Flatpak cannot load the desktop's decoration plugins: they are built
  against the host's Qt and KDecoration, which the sandbox neither has nor
  can see. So it brings KDecoration and the decorations Breeze and Hello
  along, and loads the one `kwinrc` names if it is among them. What they
  read is the host's: `main()` links `kwinrc`, `breezerc` and `hellorc`
  (which the manifest lets be read) into a folder it puts first in
  `XDG_CONFIG_DIRS`. Flatpak mounts single files as they are when the
  sandbox starts, so there a change in Plasma's settings applies at the
  next start of Karten. Another decoration needs a module in the manifest,
  its settings file in `finish-args` and in `hostSettingsInFlatpak`.

  For a decoration that cannot be loaded, and without KDecoration at build
  time, `themed` is false and `TitleBar` draws tool buttons with the icon
  theme's `window-*` icons, in the order from `kwinrc`. The shadow is then a
  plain one.

  Because the private API can change with every Plasma release, Karten has
  to be rebuilt after KDecoration is updated, as KWin's own plugins do.

On Wayland, who draws the title bar is settled when a window is shown: a
change of the flag on a shown window is ignored. So
`Preferences.clientSideDecorationsInEffect` keeps the value Karten started
with and the settings page says that the change comes with the next start.
On X11 the flag takes effect at once, and so does the setting. (Hiding the
window and showing it again would apply it on Wayland too, but the window
would lose its place on the screen and its dialogs their parent.)

## State in MapPage

- `place`, `placeDetails`, `placeArticle`, `placeReviews`: the selected place
  and what was looked up about it. Answers are matched by position.
- `directionsMode`: whether the side panel shows directions.
- Zooming: `zoomTo`, `zoomAround`, `zoomBySteps` animate `map.zoomLevel`
  through the proxy property `animatedZoom`. `pendingZoom` is where a running
  animation will end. One step is `zoomStepPercent` (5 %) of the range between
  the map's minimum and maximum zoom, which is also what the percentage in the
  zoom bar counts.
- The map is fitted to a route only when the stops change, not for detours or
  another travel mode (`fittedStops` in the `RouteController` connection).

## Pointer handling on the map

Order matters, because several things want the same events. An `Item` on top
of the map holds:

- a `WheelHandler` that zooms with the animation described above (Shift
  rotates, Ctrl tilts);
- a `MouseArea` (`routeDrag`) that is only interested in presses near the
  route line or on a detour pin. It rejects every other press, which then
  reaches the pan and pinch handling of `MapSurface`. Once it has a press it
  keeps it (`preventStealing`).

Below that, on the map view: a left tap selects the place under it
(`selectPlaceAt`), a right tap or long press opens the context menu.

`MapSurface.qml` is Karten's own stand-in for Qt's `MapView`: a `Map` with
handlers for dragging, flinging, pinching, turning and tilting. Qt's moves
the map with `Map.pan()`, which takes whole pixels and measures them from a
rounded-down middle of the view. With fractional scaling that drops part of
every movement, and in a view of odd width or height the map creeps sideways
by half a pixel per event. `MapSurface` instead keeps the coordinate that was
pressed under the pointer (`alignCoordinateToPoint`), and a fling moves the
centre by fractions of pixels (`panBy`).

Whether a press is "near the route" is asked of `RouteController.distanceToRoute`
and compared with a reach in pixels converted to metres at that spot.

## Two QML conventions that bite

- **`pragma ComponentBehavior: Bound`** is used in most files. It removes the
  context properties `index` and `model` from delegates, which
  `Kirigami.ListItemDragHandle` reads. `StopList.qml` therefore does without
  the pragma, and wraps each row in a delegate item because the handle lifts
  the row out of the list while dragging.
- **A property that should remember an old value must be assigned, not
  bound.** `shownStyle` in `MapPage` is set in `Component.onCompleted`; as a
  binding it would already have the new value when the change handler runs.

## Settings

`Preferences.qml` is a QML singleton backed by `Settings`; it calls `sync()` on
every change so that quitting right afterwards does not lose it. Options with
their own logic live in C++:

- `Appearance.scheme`: follow the system, light or dark. Implemented with
  `KColorSchemeManager`, which activates Breeze Light or Breeze Dark for this
  application and remembers the choice itself.

  In a Flatpak, following the system needs help when the desktop's colours
  change while Karten runs (a switch between a light and a dark theme): the
  sandbox keeps the `kdeglobals` it started with, and Kirigami's style reads
  its colours from that file. `DesktopColors` listens to the settings portal,
  writes the colours it has as a colour scheme file in the cache directory
  and names it to the application in place of `kdeglobals`. While light or
  dark is chosen the file is only kept, and `Appearance` has it applied when
  the setting goes back to following the system.
- `TileServer.source`: the map, see [The map](map.md).
- `KeyStore`: see [Places](places.md).

## Icons

Icons come from the icon theme by name. For pictograms no theme has, Karten
ships its own in `src/icons/`: `travel-{drive,cycle,walk}-symbolic` and
`turn-*-symbolic`. They are compiled in under
`:/icons/hicolor/scalable/actions/`, where the icon loader finds them by name
like any other, and they carry Breeze's `ColorScheme-Text` style sheet so that
they take on the colour of the colour scheme.

In a Flatpak the icon theme of Plasma's global theme would not be found: it
is named in `~/.config/kdedefaults/kdeglobals`, which Plasma lists in
`XDG_CONFIG_DIRS`, and Flatpak sets that variable anew. The manifest lets the
folder be read, and `main()` (`hostSettingsInFlatpak`) puts it into
`XDG_CONFIG_DIRS` before the application object exists.

The left-turn icons are the right-turn ones mirrored by a transform in the
SVG; draw a new turn icon for a right turn, stem at the bottom.
