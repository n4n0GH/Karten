<!--
SPDX-FileCopyrightText: 2026 Karten contributors
SPDX-License-Identifier: CC0-1.0
-->

# Routing

Files: `src/core/{pbfreader,graphbuilder,turnrules,roadgraph,router}.*`,
`src/extractimporter.*`, `src/routecontroller.*`, `src/tools/karten-route.cpp`.

## From extract to graph

A routing region starts as an `.osm.pbf` extract from Geofabrik.
`ExtractImporter::run` reads it **twice**, because the file lists nodes before
ways but only the ways tell which nodes matter:

1. **Ways and relations**: `GraphBuilder::way` keeps every way with a
   known `highway` value: its node ids, per-direction access bits and a
   `WayInfo`. Other named ways that describe a place are remembered as
   outlines of points of interest. `GraphBuilder::relation` keeps the turn
   restrictions; other relations are not used.
2. `prepareNodes()` sorts the node ids that roads use.
3. **Nodes** (`PbfReader::Nodes`): `GraphBuilder::node` records the position
   of road nodes (binary search in the sorted ids), notes those that are
   barriers, and collects named places.
4. `finish()` builds the graph and the place list.

`PbfReader` is a minimal streaming reader: it walks the blobs of the file,
inflates them and decodes nodes, ways and relations with its own protobuf
cursor.

### Access and speed

`graphbuilder.cpp` has a table of `highway` values with class, default speed
and default modes. On top of that it evaluates `access`, `vehicle`,
`motor_vehicle`, `motorcar`, `bicycle`, `foot`, `motorroad`, `oneway`
(including `-1`), `junction` (roundabouts), `oneway:bicycle` and the
`cycleway` keys (contraflow and cycle lanes), `maxspeed`, `surface` and
`tracktype`. The result per way is two sets of mode bits, forward and
backward, and flags for roundabouts, cycle-friendly ways and unpaved surfaces.

**Destination traffic.** `destination`, `customers` and `delivery` do not
close a way but mark it (`WayInfo::DestinationCar`, `DestinationBike`), and so
does a way that is closed at certain times of the day or week
(`motor_vehicle:conditional=no @ (Mo-Fr 07:00-09:00)`), as nobody knows when
the route will be driven. Closures for a season or by weight are left out.
`finish()` extends the mark to small pieces of road that can only be reached
over marked ones, such as the driveways along them.

Not evaluated: `oneway:conditional`, access that differs by direction, ferries.

### Turn restrictions and barriers

`TurnRestriction::parse` (`turnrules.*`) reads `type=restriction` relations
for cars and bicycles: `no_*` and `only_*`, over a node or over one or more
ways, with `except`, with keys for one mode (`restriction:motorcar`), and with
conditions. What holds at certain times is taken as holding always.
Pedestrians are not bound by any. A general `only_*` does not keep bicycles
from turning into a cycleway.

`GraphBuilder::addRestrictions` finds the edges meant. A restriction is
dropped when that is not possible: when a way goes on past the node where it
should end, or leads the wrong way. When an `only_*` leads into a road that is
closed, the other turns are closed nevertheless.

`closedByBarrier` says which modes cannot pass a node with a `barrier` tag.
Gates are open unless tagged otherwise, bollards and most other things close
the road to cars, and access tags on the node override both. Where a barrier
is drawn onto a junction, the road going past stays open.

Both come down to sequences of edges that must not follow one another.
`TurnRuleBuilder` collects those and makes the table the router looks at: see
`TurnRule` for what it says and why the router searches *states* instead of
nodes.

### The graph

`RoadGraph` is a compressed-sparse-row graph in which **every OSM node on a
road is a vertex**. That keeps the geometry in the graph (no separate shape
storage) at the price of more vertices.

- `lat`, `lon`: positions in 1e-7 degrees.
- `first[n]..first[n+1]`: the edges leaving vertex `n`.
- `Edge`: target vertex, length in metres and `wayAccess`, which packs the way
  index with the mode bits of this direction and of the opposite one. Every
  segment is stored in both directions even when one is closed, so that the
  shape of a junction stays known for turn instructions.
- `turnRules`: what is special about going from one edge to the next, sorted
  by the state before it; `viaEdges`: the states in the middle of a
  restriction over several ways. Turns without a rule are open.
- `ways`: one `WayInfo` per OSM way; `nameOffsets`/`nameData`: a string table.

`finish()` also removes, per mode, connected components of fewer than 150
vertices. Otherwise a start point could snap onto a car park that is cut off
from the rest for that mode.

A grid of 0.005° cells (`buildIndex`) answers `nearestNode(point, mode,
radius)`: the nearest vertex that has an edge usable by the mode.

### File format

`graph.bin` is a header followed by the arrays as they are in memory:

```
magic "KRTGRPH3" | byte order mark 0x01020304 | counts: nodes, edges, ways, names, name bytes, turn rules, via edges
lat[] | lon[] | first[] | edges[] | ways[] | nameOffsets[] | turnRules[] | viaEdges[] | nameData
```

`load()` checks the magic, the byte order, that the counts match the file size
and that all indices are in range. The format is tied to the
machine's byte order; a file from elsewhere is rejected and the region has to
be downloaded again. Change the magic when the layout changes: regions with an
older one are shown as outdated under *Offline Maps*, with a button to update
them (`OfflineManager::updateRegion`). Until then their places are still found
and routes there are planned online.

## The router

`Router::route(from, to, mode)` snaps both ends to the nearest usable vertex
within 1 km and runs **A\*** over the graph. The search goes from edge to edge
rather than from node to node, because where one may go next depends on where
one came from.

- **Cost** (`edgeCost`): travel time, multiplied by a factor that makes
  unpleasant roads look longer. Cars drive at 90 % of the speed limit and
  avoid service roads; bicycles ride at 18 km/h, are slowed on footways, paths
  and unpaved surfaces, avoid big roads and prefer cycle-friendly ways;
  pedestrians walk at 5 km/h and avoid big roads. The route's duration is the
  real time, without the factors.
- **Turns**: those closed by a `TurnRule` are not made. Turning around on the
  road is possible only where there is no other way on, at a cost of two
  minutes, so that a closed left turn is not answered with a U-turn behind the
  junction.
- **Destination traffic**: entering a road that is marked as such costs an
  hour, which keeps through traffic out unless there is no other way. It is
  free for the roads connected with the destination (`destinationArea`), and
  leaving them costs nothing, so start and destination may both be in one.
- **Heuristic**: straight-line distance times the lowest possible cost per
  metre for the mode (`minWeightPerMetre`), which keeps the search optimal.
- **Cancelling**: an `atomic_bool` is checked every 4,096 settled vertices.

`buildRoute` turns the edge path into a line and **maneuvers**. A new one
starts at a junction where the direction changes by 20° or more, where the
road changes its name with a bend of more than 35°, or where it changes to
another named road at a junction. Turn angles map to
slight (under 55°), normal (under 130°), sharp (under 170°) and U-turn.
Roundabouts become one maneuver with the number of the exit, counted from the
exits passed.

## Trying it without the application

```sh
./build/bin/karten-route extract.osm.pbf 52.5163,13.3777 52.5200,13.4050 bike
```

builds the graph in memory, plans one route and prints the maneuvers with
timings.

## RouteController

Holds what the user asked for and what came out of it.

### Stops and detours

`m_stops` is a list of at least two `Stop`s: coordinate, name and `detours`,
the places to pass on the way to the *next* stop. A stop without a coordinate
has not been chosen yet; a route is planned once all are chosen.

- **Stops** are destinations. They appear in the list, start a new leg, and
  can be reordered (`reorderStops`), reversed (`swap`), added and removed.
- **Detours** only bend the route. They are created by dragging the route line
  on the map (`addDetour`), have a pin, and do not split the leg list.
  Changing, removing or reordering stops drops the detours of the stretches
  involved; reversing keeps them.

`addDetour(onRoute, through)` has to find which stretch was dragged. After
each planning `m_waypointPositions` records where on the route line every stop
and detour lies; the stretch is the last of those at or before the point of
the line nearest to `onRoute`.

### Planning

`plan(places, cancel, done)` is the one path for the real route and for
previews:

1. Downloaded regions whose bounding box covers **all** places are candidates.
   On a worker thread each candidate's graph is loaded and the legs are routed
   one after the other and joined. Each leg is told how the one before it
   arrived (`Route::endState`), so that a stop on a junction does not open a
   turn that is closed. Turning around at a stop is allowed.
2. If there is no candidate or no route, `planOnline` asks the OSRM server
   with all places in one request and converts the answer (`parseOsrm`).

The result is a `Journey`: the line and one `Leg` per pair of consecutive
places. `setRoute` joins the legs between two stops into one (dropping the
arrival at a detour and turning the following departure into "continue") and
fills the properties the interface reads: `path`, `bounds`, `legs` with their
`steps`, and the totals.

### Public transport

The fourth travel mode, `Transit`, does not go through `plan()`.
`TransitPlanner` asks KPublicTransport for journeys from the first stop to
the last at `transitTime` (now, when that is not valid; `arriveBy` says which
end the time is for) and keeps the answers.

- Only the **Transitous** backend is enabled on the `Manager`
  (`setBackendsEnabledByDefault(false)`), for the reasons in the README.
  The library is given a network access manager of Karten's own
  (`Network::identifyingManager`) so that its requests carry Karten's
  User-Agent.
- `connections()` lists what was found, sorted by departure, for the user to
  choose from. Answers without any ride (walking all the way) are dropped.
- `details(connection)` turns one journey into what a route is made of:
  the line (each section's path, or straight lines from stop to stop when the
  service gives none), bounds, totals and one leg per section. A ride's
  steps are its stops with times; walks, changes and waits have none.
  Expected times are used where the service reports them, with the delay
  noted.
- `RouteController::showConnection` puts those into the same properties a
  road route uses, so the map and the directions panel need no second code
  path. It leaves `m_routePoints` empty, which is what keeps a connection
  from being dragged: there is nothing near the pointer to take hold of.

The legs of a connection carry two optional keys that road legs do not have:
`icon` (from KPublicTransport: a theme icon name or a `qrc:` address) and
`detail`, a line of text shown in place of duration and distance.

### Previews

While a detour is dragged, `previewDetour` / `previewMovedDetour` plan the
route that would result, without touching the stops, and publish it as
`previewPath`. Only one preview runs at a time and always for the latest
position (`m_previewWanted`), since the pointer moves faster than routes can
be planned — online at least, where the rate limit allows one per second.

When the detour is dropped where the last preview was computed for,
`recalculate` uses that result instead of planning again.
