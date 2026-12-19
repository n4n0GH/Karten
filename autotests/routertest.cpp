// SPDX-FileCopyrightText: 2026 Karten contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "router.h"
#include "graphbuilder.h"

#include <QBuffer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <map>

using namespace Qt::StringLiterals;

namespace
{
constexpr double BaseLat = 48.0;
constexpr double BaseLon = 11.0;
constexpr double Step = 0.001; // about 111 m north-south, 74 m east-west
constexpr int Size = 15;

qint64 nodeId(int row, int col)
{
    return 1000 + row * Size + col;
}

GeoPoint nodePoint(int row, int col)
{
    return {BaseLat + row * Step, BaseLon + col * Step};
}

Osm::Tags tags(std::initializer_list<std::pair<const char *, const char *>> list)
{
    Osm::Tags result;
    for (const auto &[key, value] : list) {
        result.push_back({key, value});
    }
    return result;
}

/// Ids of the ways of the grid, when its rows and columns are cut into one way
/// per block, as restrictions need it. Each goes east or north from (row, col).
qint64 rowWay(int row, int col)
{
    return 10000 + row * Size + col;
}

qint64 columnWay(int row, int col)
{
    return 20000 + row * Size + col;
}

/// The grid again, with a way per block. @p blockTags replaces the tags of
/// single blocks, @p nodeTags gives tags to crossings.
void buildBlocks(RoadGraph *graph,
                 const std::function<void(GraphBuilder &)> &extra = {},
                 const std::map<qint64, Osm::Tags> &blockTags = {},
                 const std::map<qint64, Osm::Tags> &nodeTags = {},
                 const std::function<void(GraphBuilder &)> &extraNodes = {})
{
    GraphBuilder builder;
    const Osm::Tags street = tags({{"highway", "residential"}});
    const auto tagsOf = [](const std::map<qint64, Osm::Tags> &all, qint64 id, const Osm::Tags &otherwise) {
        const auto it = all.find(id);
        return it == all.end() ? otherwise : it->second;
    };
    for (int row = 0; row < Size; ++row) {
        for (int col = 0; col < Size; ++col) {
            if (col + 1 < Size) {
                builder.way(rowWay(row, col), {nodeId(row, col), nodeId(row, col + 1)}, tagsOf(blockTags, rowWay(row, col), street));
            }
            if (row + 1 < Size) {
                builder.way(columnWay(row, col), {nodeId(row, col), nodeId(row + 1, col)}, tagsOf(blockTags, columnWay(row, col), street));
            }
        }
    }
    if (extra) {
        extra(builder);
    }
    builder.prepareNodes();
    for (int row = 0; row < Size; ++row) {
        for (int col = 0; col < Size; ++col) {
            const GeoPoint p = nodePoint(row, col);
            builder.node(nodeId(row, col), p.lat, p.lon, tagsOf(nodeTags, nodeId(row, col), {}));
        }
    }
    if (extraNodes) {
        extraNodes(builder);
    }
    std::vector<Place> places;
    builder.finish(graph, &places);
}

using Members = std::vector<Osm::Member>;
constexpr auto WayMember = Osm::Member::Way;
constexpr auto NodeMember = Osm::Member::Node;

/// Whether @p route passes the crossings @p places one directly after the other.
bool passes(const Route &route, const std::vector<GeoPoint> &places)
{
    const auto found = std::search(route.path.begin(), route.path.end(), places.begin(), places.end(), [](GeoPoint a, GeoPoint b) {
        return Geo::distance(a, b) < 1;
    });
    return found != route.path.end();
}

/// A 15×15 grid of residential streets. Rows are named "Row N", columns
/// "Column N". The callbacks can add further ways and their nodes.
void buildGrid(RoadGraph *graph,
               std::vector<Place> *places,
               const std::function<void(GraphBuilder &)> &extraWays = {},
               const std::function<void(GraphBuilder &)> &extraNodes = {})
{
    GraphBuilder builder;
    qint64 wayId = 1;
    std::vector<QByteArray> names;
    for (int i = 0; i < Size; ++i) {
        std::vector<qint64> row;
        std::vector<qint64> column;
        for (int j = 0; j < Size; ++j) {
            row.push_back(nodeId(i, j));
            column.push_back(nodeId(j, i));
        }
        names.push_back("Row " + QByteArray::number(i));
        builder.way(wayId++, row, tags({{"highway", "residential"}, {"name", names.back().constData()}}));
        names.push_back("Column " + QByteArray::number(i));
        builder.way(wayId++, column, tags({{"highway", "residential"}, {"name", names.back().constData()}}));
    }
    if (extraWays) {
        extraWays(builder);
    }
    builder.prepareNodes();
    for (int i = 0; i < Size; ++i) {
        for (int j = 0; j < Size; ++j) {
            const GeoPoint p = nodePoint(i, j);
            builder.node(nodeId(i, j), p.lat, p.lon, {});
        }
    }
    if (extraNodes) {
        extraNodes(builder);
    }
    builder.node(1, BaseLat + 0.0005, BaseLon + 0.0005, tags({{"place", "village"}, {"name", "Gridville"}}));
    builder.node(2, BaseLat + 0.0007, BaseLon + 0.0007, tags({{"amenity", "cafe"}, {"name", "Corner Café"}}));
    builder.finish(graph, places);
}
}

class RouterTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testGeo()
    {
        QCOMPARE(qRound(Geo::bearing({48, 11}, {49, 11})), 0);
        QCOMPARE(qRound(Geo::bearing({48, 11}, {48, 12})), 90);
        QCOMPARE(Geo::turnAngle(350, 10), 20.0);
        QCOMPARE(Geo::turnAngle(10, 350), -20.0);
        // One degree of latitude is about 111.2 km.
        QVERIFY(std::abs(Geo::distance({48, 11}, {49, 11}) - 111195) < 50);
    }

    void testGraph()
    {
        RoadGraph graph;
        std::vector<Place> places;
        buildGrid(&graph, &places);
        QCOMPARE(graph.nodeCount(), quint32(Size * Size));
        QCOMPARE(graph.edges.size(), size_t(2 * 2 * Size * (Size - 1)));

        const qint64 nearest = graph.nearestNode({BaseLat + 3 * Step + 0.0001, BaseLon + 4 * Step - 0.0001}, Car, 500);
        QVERIFY(nearest >= 0);
        const GeoPoint p = graph.point(quint32(nearest));
        QVERIFY(Geo::distance(p, nodePoint(3, 4)) < 1);
        QCOMPARE(graph.nearestNode({BaseLat + 1, BaseLon}, Car, 500), -1);

        // Place search data: the village, the café and one entry per street.
        int streets = 0;
        bool village = false;
        bool cafe = false;
        for (const Place &place : places) {
            streets += place.kind == Place::Street;
            village = village || (place.kind == Place::Village && place.name == u"Gridville");
            cafe = cafe || (place.kind == Place::Poi && place.type == u"cafe" && place.name == u"Corner Café");
        }
        QVERIFY(village);
        QVERIFY(cafe);
        QCOMPARE(streets, 2 * Size);
    }

    void testPlaceDetails()
    {
        // A library drawn as the outline of its building, and a bakery as a point.
        RoadGraph graph;
        std::vector<Place> places;
        buildGrid(
            &graph,
            &places,
            [](GraphBuilder &builder) {
                builder.way(900,
                            {5001, 5002, 5003, 5004, 5001},
                            tags({{"building", "yes"},
                                  {"amenity", "library"},
                                  {"name", "Town Library"},
                                  {"opening_hours", "Mo-Fr 09:00-18:00"},
                                  {"wikidata", "Q42"},
                                  {"roof:shape", "flat"}}));
                // An outline without a name is not a place.
                builder.way(901, {5001, 5002, 5003}, tags({{"building", "yes"}, {"amenity", "library"}}));
            },
            [](GraphBuilder &builder) {
                builder.node(5001, BaseLat + 0.0010, BaseLon + 0.0010, {});
                builder.node(5002, BaseLat + 0.0010, BaseLon + 0.0014, {});
                builder.node(5003, BaseLat + 0.0012, BaseLon + 0.0014, {});
                builder.node(5004, BaseLat + 0.0012, BaseLon + 0.0010, {});
                builder.node(5010, BaseLat + 0.002, BaseLon + 0.002, tags({{"shop", "bakery"}, {"name", "Bakery"}, {"phone", "+423 000 00 00"}}));
            });

        int libraries = 0;
        bool bakery = false;
        for (const Place &place : places) {
            if (place.name == u"Town Library") {
                ++libraries;
                QCOMPARE(place.type, u"library"_s);
                // Halfway between two opposite corners.
                QVERIFY(std::abs(place.lat - (BaseLat + 0.0011)) < 1e-9);
                QVERIFY(std::abs(place.lon - (BaseLon + 0.0012)) < 1e-9);
                const QJsonObject details = QJsonDocument::fromJson(place.tags).object();
                QCOMPARE(details.value("opening_hours"_L1).toString(), u"Mo-Fr 09:00-18:00"_s);
                QCOMPARE(details.value("wikidata"_L1).toString(), u"Q42"_s);
                QVERIFY(!details.contains("roof:shape"_L1));
                QVERIFY(!details.contains("name"_L1));
            } else if (place.name == u"Bakery") {
                bakery = QJsonDocument::fromJson(place.tags).object().value("phone"_L1).toString() == u"+423 000 00 00";
            } else if (place.name == u"Corner Café") {
                QVERIFY(place.tags.isEmpty());
            }
        }
        QCOMPARE(libraries, 1);
        QVERIFY(bakery);
    }

    void testRoute()
    {
        RoadGraph graph;
        std::vector<Place> places;
        buildGrid(&graph, &places);
        const Router router(graph);

        // East along row 0, then north along the last column: one right-angle turn.
        const Route route = router.route(nodePoint(0, 0), nodePoint(Size - 1, Size - 1), Car);
        QVERIFY(route.isValid());
        const double expected = Geo::distance(nodePoint(0, 0), nodePoint(0, Size - 1)) + Geo::distance(nodePoint(0, Size - 1), nodePoint(Size - 1, Size - 1));
        QVERIFY(std::abs(route.distance - expected) < 5);
        QCOMPARE(route.path.size(), size_t(2 * Size - 1));
        QCOMPARE(route.maneuvers.front().type, Maneuver::Depart);
        QCOMPARE(route.maneuvers.back().type, Maneuver::Arrive);
        QVERIFY(route.duration > 0);

        // A straight line down one street has no turns at all.
        const Route straight = router.route(nodePoint(5, 0), nodePoint(5, Size - 1), Foot);
        QVERIFY(straight.isValid());
        QCOMPARE(straight.maneuvers.size(), size_t(2));
        QCOMPARE(straight.maneuvers.front().street, u"Row 5"_s);
        QCOMPARE(qRound(straight.maneuvers.front().bearing), 90);
        // Walking pace is 5 km/h.
        QVERIFY(std::abs(straight.duration - straight.distance / (5.0 / 3.6)) < 1);

        // Start equals destination.
        const Route nowhere = router.route(nodePoint(2, 2), nodePoint(2, 2), Bike);
        QVERIFY(nowhere.isValid());
        QCOMPARE(nowhere.distance, 0.0);
    }

    void testTurnDirection()
    {
        QCOMPARE(Maneuver::turnType(90), Maneuver::Right);
        QCOMPARE(Maneuver::turnType(-90), Maneuver::Left);
        QCOMPARE(Maneuver::turnType(5), Maneuver::Continue);
        QCOMPARE(Maneuver::turnType(-40), Maneuver::SlightLeft);
        QCOMPARE(Maneuver::turnType(150), Maneuver::SharpRight);
        QCOMPARE(Maneuver::turnType(179), Maneuver::UTurn);

        // A dead-end street leaving the east edge of the grid at row 7.
        const GeoPoint spurEnd{BaseLat + 7 * Step, BaseLon + (Size + 1) * Step};
        RoadGraph graph;
        std::vector<Place> places;
        buildGrid(
            &graph,
            &places,
            [](GraphBuilder &builder) {
                builder.way(900, {nodeId(7, Size - 1), 5000, 5001}, tags({{"highway", "residential"}, {"name", "Spur"}}));
            },
            [spurEnd](GraphBuilder &builder) {
                builder.node(5000, spurEnd.lat, spurEnd.lon - Step, {});
                builder.node(5001, spurEnd.lat, spurEnd.lon, {});
            });
        const Router router(graph);

        // Northbound on the last column, the spur is a right turn.
        Route route = router.route(nodePoint(0, Size - 1), spurEnd, Car);
        QVERIFY(route.isValid());
        QCOMPARE(route.maneuvers.size(), size_t(3));
        QCOMPARE(route.maneuvers[1].type, Maneuver::Right);
        QCOMPARE(route.maneuvers[1].street, u"Spur"_s);
        QCOMPARE(route.maneuvers[1].pathIndex, quint32(7));
        QVERIFY(std::abs(route.maneuvers[1].distance - Geo::distance(nodePoint(7, Size - 1), spurEnd)) < 1);

        // Southbound it is a left turn.
        route = router.route(nodePoint(Size - 1, Size - 1), spurEnd, Bike);
        QVERIFY(route.isValid());
        QCOMPARE(route.maneuvers.size(), size_t(3));
        QCOMPARE(route.maneuvers[1].type, Maneuver::Left);
    }

    void testOneWayAndAccess()
    {
        // West of the grid: a fast one-way road from the north-west corner to
        // the south-west corner. East of it: stairs joining the two east corners.
        const GeoPoint fastMiddle{BaseLat + 7 * Step, BaseLon - Step};
        const GeoPoint stairsMiddle{BaseLat + 7 * Step, BaseLon + Size * Step};
        RoadGraph graph;
        std::vector<Place> places;
        buildGrid(
            &graph,
            &places,
            [](GraphBuilder &builder) {
                builder.way(900,
                            {nodeId(Size - 1, 0), 5000, nodeId(0, 0)},
                            tags({{"highway", "primary"}, {"oneway", "yes"}, {"name", "Fast Lane"}, {"maxspeed", "100"}}));
                builder.way(901, {nodeId(0, Size - 1), 5001, nodeId(Size - 1, Size - 1)}, tags({{"highway", "steps"}, {"name", "Stairs"}}));
            },
            [=](GraphBuilder &builder) {
                builder.node(5000, fastMiddle.lat, fastMiddle.lon, {});
                builder.node(5001, stairsMiddle.lat, stairsMiddle.lon, {});
            });
        const Router router(graph);

        // Southbound, a car takes the fast one-way road.
        const Route south = router.route(nodePoint(Size - 1, 0), nodePoint(0, 0), Car);
        QVERIFY(south.isValid());
        QCOMPARE(south.maneuvers.front().street, u"Fast Lane"_s);
        QCOMPARE(south.path.size(), size_t(3));

        // Northbound it must not, so it follows column 0 instead.
        const Route north = router.route(nodePoint(0, 0), nodePoint(Size - 1, 0), Car);
        QVERIFY(north.isValid());
        QCOMPARE(north.maneuvers.front().street, u"Column 0"_s);
        QCOMPARE(north.path.size(), size_t(Size));

        // Pedestrians may walk the one-way road against the traffic.
        const Route walk = router.route(fastMiddle, nodePoint(Size - 1, 0), Foot);
        QVERIFY(walk.isValid());
        QCOMPARE(walk.path.size(), size_t(2));

        // The stairs are for pedestrians only: a car starting there snaps to
        // the nearest road it can drive on.
        const Route onFoot = router.route(stairsMiddle, nodePoint(Size - 1, Size - 1), Foot);
        QCOMPARE(onFoot.path.size(), size_t(2));
        const Route byCar = router.route(stairsMiddle, nodePoint(Size - 1, Size - 1), Car);
        QVERIFY(byCar.isValid());
        QCOMPARE(byCar.maneuvers.front().street, u"Column 14"_s);
    }

    void testTurnRestriction_data()
    {
        QTest::addColumn<QByteArray>("key");
        QTest::addColumn<QByteArray>("value");
        QTest::addColumn<QByteArray>("except");
        QTest::addColumn<bool>("car"); // whether a car may turn left
        QTest::addColumn<bool>("bike");

        const auto row = [](const char *name, const char *key, const char *value, const char *except, bool car, bool bike) {
            QTest::newRow(name) << QByteArray(key) << QByteArray(value) << QByteArray(except) << car << bike;
        };
        row("no left turn", "restriction", "no_left_turn", "", false, false);
        row("only straight on", "restriction", "only_straight_on", "", false, false);
        row("except bicycles", "restriction", "no_left_turn", "psv;bicycle", false, true);
        row("except cars", "restriction", "no_left_turn", "motorcar", true, false);
        row("for lorries", "restriction:hgv", "no_left_turn", "", true, true);
        row("for motor vehicles", "restriction:motor_vehicle", "no_left_turn", "", false, true);
        row("at times", "restriction:conditional", "no_left_turn @ (Mo-Fr 07:00-09:00,16:00-18:00; PH off)", "", false, false);
        row("by weight", "restriction:conditional", "no_left_turn @ (weight>7.5)", "", true, true);
        row("unknown", "restriction", "give_way", "", true, true);
    }

    void testTurnRestriction()
    {
        QFETCH(QByteArray, key);
        QFETCH(QByteArray, value);
        QFETCH(QByteArray, except);
        QFETCH(bool, car);
        QFETCH(bool, bike);

        // Coming from the south at the crossing (7, 7), and going west. For
        // "only", going on north is what is mandatory.
        const bool only = value.startsWith("only_");
        RoadGraph graph;
        buildBlocks(&graph, [&](GraphBuilder &builder) {
            const Members members{{WayMember, columnWay(6, 7), "from"},
                                  {NodeMember, nodeId(7, 7), "via"},
                                  {WayMember, only ? columnWay(7, 7) : rowWay(7, 6), "to"}};
            builder.relation(1, members, {{"type", "restriction"}, {key, value}, {"except", except}});
        });
        const Router router(graph);
        const std::vector<GeoPoint> turn{nodePoint(6, 7), nodePoint(7, 7), nodePoint(7, 6)};
        const double direct = Geo::distance(turn[0], turn[1]) + Geo::distance(turn[1], turn[2]);
        for (const auto &[mode, allowed] : {std::pair(Car, car), std::pair(Bike, bike)}) {
            // With a stop on the crossing, the route to it and the one from it.
            const Route before = router.route(nodePoint(5, 7), nodePoint(7, 7), mode);
            QVERIFY(before.isValid());
            QVERIFY(passes(before, {nodePoint(6, 7), nodePoint(7, 7)}));
            const Route after = router.route(nodePoint(7, 7), nodePoint(7, 6), mode, nullptr, before.endState);
            QVERIFY(after.isValid());
            QCOMPARE(after.path.size() == 2, allowed);
            // In one go there is the other way around the block, just as long.
            const Route whole = router.route(nodePoint(6, 7), nodePoint(7, 6), mode);
            QVERIFY(whole.isValid());
            QVERIFY(allowed || !passes(whole, turn));
            QVERIFY(std::abs(whole.distance - direct) < 2);
        }
        // Nobody on foot is concerned.
        const Route before = router.route(nodePoint(5, 7), nodePoint(7, 7), Foot);
        QCOMPARE(router.route(nodePoint(7, 7), nodePoint(7, 6), Foot, nullptr, before.endState).path.size(), size_t(2));
    }

    /// A street that leaves the grid at its south-west corner, and the ways on
    /// from there: north is wanted, and east leads around the block.
    static void addApproach(GraphBuilder &builder)
    {
        builder.way(900, {5000, nodeId(0, 0)}, tags({{"highway", "residential"}}));
    }
    static void addApproachNodes(GraphBuilder &builder)
    {
        builder.node(5000, BaseLat, BaseLon - Step, {});
    }

    void testDetourAroundRestriction()
    {
        const GeoPoint start{BaseLat, BaseLon - Step};
        const auto restriction = [](const char *value) {
            return [value](GraphBuilder &builder) {
                addApproach(builder);
                builder.relation(1,
                                 {{WayMember, 900, "from"}, {NodeMember, nodeId(0, 0), "via"}, {WayMember, columnWay(0, 0), "to"}},
                                 tags({{"type", "restriction"}, {"restriction", value}}));
            };
        };
        RoadGraph open;
        buildBlocks(&open, addApproach, {}, {}, addApproachNodes);
        QCOMPARE(Router(open).route(start, nodePoint(1, 0), Car).path.size(), size_t(3));

        // Around the block, and not up to the next crossing and back, though
        // that would be shorter.
        RoadGraph closed;
        buildBlocks(&closed, restriction("no_left_turn"), {}, {}, addApproachNodes);
        const Route around = Router(closed).route(start, nodePoint(1, 0), Car);
        QVERIFY(around.isValid());
        QVERIFY(passes(around, {start, nodePoint(0, 0), nodePoint(0, 1), nodePoint(1, 1), nodePoint(1, 0)}));
        // The other way the same turn is open.
        QCOMPARE(Router(closed).route(nodePoint(1, 0), start, Car).path.size(), size_t(3));

        // A mandatory turn leaves the others closed.
        RoadGraph mandatory;
        buildBlocks(&mandatory, restriction("only_left_turn"), {}, {}, addApproachNodes);
        const Route east = Router(mandatory).route(start, nodePoint(0, 1), Car);
        QVERIFY(east.isValid());
        QVERIFY(passes(east, {start, nodePoint(0, 0), nodePoint(1, 0), nodePoint(1, 1), nodePoint(0, 1)}));
    }

    void testRestrictionOverWays()
    {
        // From the approach along one block east, and then not north: the turn
        // at (0, 1) is closed only to those who come from the approach.
        const GeoPoint start{BaseLat, BaseLon - Step};
        const std::vector<GeoPoint> closedTurn{start, nodePoint(0, 0), nodePoint(0, 1), nodePoint(1, 1)};
        RoadGraph graph;
        buildBlocks(
            &graph,
            [](GraphBuilder &builder) {
                addApproach(builder);
                builder.relation(1,
                                 {{WayMember, 900, "from"}, {WayMember, rowWay(0, 0), "via"}, {WayMember, columnWay(0, 1), "to"}},
                                 tags({{"type", "restriction"}, {"restriction", "no_left_turn"}}));
                // Shares the beginning with the first one and goes on from it.
                builder.relation(2,
                                 {{WayMember, 900, "from"},
                                  {WayMember, rowWay(0, 1), "via"}, // listed in the wrong order
                                  {WayMember, rowWay(0, 0), "via"},
                                  {WayMember, columnWay(0, 2), "to"}},
                                 tags({{"type", "restriction"}, {"restriction", "no_left_turn"}}));
                // Begins in the middle of the second one.
                builder.relation(3,
                                 {{WayMember, rowWay(0, 1), "from"}, {NodeMember, nodeId(0, 2), "via"}, {WayMember, rowWay(0, 2), "to"}},
                                 tags({{"type", "restriction"}, {"restriction", "no_straight_on"}}));
                // Keep the way north from the approach closed, too.
                builder.relation(4,
                                 {{WayMember, 900, "from"}, {NodeMember, nodeId(0, 0), "via"}, {WayMember, columnWay(0, 0), "to"}},
                                 tags({{"type", "restriction"}, {"restriction", "no_left_turn"}}));
            },
            {},
            {},
            addApproachNodes);
        QCOMPARE(graph.viaEdges.size(), size_t(2));
        const Router router(graph);

        // Every turn out of the first blocks is closed to those coming in by
        // the approach, so there is no way but to the crossing (0, 2).
        QVERIFY(router.route(start, nodePoint(0, 2), Car).isValid());
        QVERIFY(!passes(router.route(start, nodePoint(1, 1), Car), closedTurn));
        QVERIFY(!passes(router.route(start, nodePoint(1, 2), Car), {nodePoint(0, 0), nodePoint(0, 1), nodePoint(0, 2), nodePoint(1, 2)}));

        // Those who come from the north may turn there.
        const Route other = router.route(nodePoint(0, 0), nodePoint(1, 1), Car);
        QCOMPARE(other.path.size(), size_t(3));
        // On foot nothing is closed.
        QCOMPARE(router.route(start, nodePoint(1, 1), Foot).path.size(), size_t(4));

        // All of that survives being stored.
        QTemporaryDir dir;
        const QString path = dir.filePath(u"graph.bin"_s);
        QVERIFY(graph.save(path));
        QVERIFY(RoadGraph::isCurrentFormat(path));
        RoadGraph loaded;
        QVERIFY(loaded.load(path));
        QCOMPARE(loaded.turnRules.size(), graph.turnRules.size());
        QCOMPARE(loaded.viaEdges, graph.viaEdges);
        QCOMPARE(Router(loaded).route(start, nodePoint(1, 1), Car).distance, router.route(start, nodePoint(1, 1), Car).distance);
    }

    void testBarrier()
    {
        // A street out of the grid and back in, with something in the middle.
        const GeoPoint west{BaseLat + 7 * Step, BaseLon - Step};
        const auto build = [&](RoadGraph *graph, const Osm::Tags &middle) {
            buildBlocks(
                graph,
                [](GraphBuilder &builder) {
                    builder.way(900, {nodeId(8, 0), 5000, nodeId(6, 0)}, tags({{"highway", "primary"}, {"maxspeed", "100"}}));
                },
                {},
                {},
                [&](GraphBuilder &builder) {
                    builder.node(5000, west.lat, west.lon, middle);
                });
        };
        const std::vector<GeoPoint> through{nodePoint(8, 0), west, nodePoint(6, 0)};
        const auto isOpen = [&](const Osm::Tags &middle, Mode mode) {
            RoadGraph graph;
            build(&graph, middle);
            // Coming to the barrier from one side and going on to the other.
            const Router router(graph);
            const Route to = router.route(nodePoint(8, 0), west, mode);
            const Route on = router.route(west, nodePoint(6, 0), mode, nullptr, to.endState);
            return to.path.size() == 2 && on.path.size() == 2;
        };
        QVERIFY(isOpen({}, Car));
        QVERIFY(!isOpen(tags({{"barrier", "bollard"}}), Car));
        QVERIFY(isOpen(tags({{"barrier", "bollard"}}), Bike));
        QVERIFY(isOpen(tags({{"barrier", "bollard"}}), Foot));
        QVERIFY(isOpen(tags({{"barrier", "bollard"}, {"motor_vehicle", "yes"}}), Car));
        QVERIFY(isOpen(tags({{"barrier", "gate"}}), Car));
        QVERIFY(!isOpen(tags({{"barrier", "gate"}, {"access", "private"}}), Car));
        QVERIFY(!isOpen(tags({{"barrier", "gate"}, {"access", "private"}}), Foot));
        QVERIFY(isOpen(tags({{"barrier", "gate"}, {"access", "no"}, {"foot", "yes"}}), Foot));
        QVERIFY(!isOpen(tags({{"barrier", "gate"}, {"locked", "yes"}}), Bike));
        QVERIFY(isOpen(tags({{"barrier", "cycle_barrier"}, {"bicycle", "dismount"}}), Bike));

        // In one go the fast street is used only when it is open.
        RoadGraph open;
        build(&open, {});
        QVERIFY(passes(Router(open).route(nodePoint(8, 0), nodePoint(6, 0), Car), through));
        RoadGraph closed;
        build(&closed, tags({{"barrier", "bollard"}}));
        const Route around = Router(closed).route(nodePoint(8, 0), nodePoint(6, 0), Car);
        QVERIFY(around.isValid());
        QVERIFY(!passes(around, through));

        // A barrier drawn onto a crossing belongs to the street that ends
        // there, not to the one that goes past.
        RoadGraph crossing;
        std::vector<Place> places;
        buildGrid(
            &crossing,
            &places,
            [](GraphBuilder &builder) {
                builder.way(900, {nodeId(0, 5), 5000}, tags({{"highway", "service"}}));
            },
            [](GraphBuilder &builder) {
                builder.node(5000, BaseLat - Step, BaseLon + 5 * Step, {});
                builder.node(nodeId(0, 5), nodePoint(0, 5).lat, nodePoint(0, 5).lon, tags({{"barrier", "gate"}, {"access", "private"}}));
            });
        const Route past = Router(crossing).route(nodePoint(0, 4), nodePoint(0, 6), Car);
        QCOMPARE(past.path.size(), size_t(3));
    }

    void testDestinationTraffic()
    {
        // A fast street along the west side that is closed to through traffic.
        const GeoPoint middle{BaseLat + 7 * Step, BaseLon - Step};
        const GeoPoint driveway{BaseLat + 7 * Step, BaseLon - 2 * Step};
        const std::vector<GeoPoint> through{nodePoint(0, 0), middle, nodePoint(Size - 1, 0)};
        const auto build = [&](RoadGraph *graph, const char *key, const char *value) {
            buildBlocks(
                graph,
                [&](GraphBuilder &builder) {
                    builder.way(900, {nodeId(0, 0), 5000, nodeId(Size - 1, 0)}, tags({{"highway", "primary"}, {"maxspeed", "100"}, {key, value}}));
                    builder.way(901, {5000, 5001}, tags({{"highway", "service"}}));
                },
                {},
                {},
                [&](GraphBuilder &builder) {
                    builder.node(5000, middle.lat, middle.lon, {});
                    builder.node(5001, driveway.lat, driveway.lon, {});
                });
        };
        const auto usesIt = [&](const char *key, const char *value, Mode mode) {
            RoadGraph graph;
            build(&graph, key, value);
            return passes(Router(graph).route(nodePoint(0, 0), nodePoint(Size - 1, 0), mode), through);
        };
        QVERIFY(usesIt("note", "", Car));
        QVERIFY(!usesIt("access", "destination", Car));
        QVERIFY(!usesIt("motor_vehicle", "delivery", Car));
        QVERIFY(!usesIt("motor_vehicle", "psv", Car));
        QVERIFY(!usesIt("motor_vehicle:conditional", "no @ (Mo-Fr 07:00-08:30)", Car));
        QVERIFY(usesIt("motor_vehicle:conditional", "no @ (Nov-Apr)", Car));
        QVERIFY(usesIt("motor_vehicle:conditional", "no @ (weight>7.5)", Car));

        // Getting to a place there, or to one that can only be reached over
        // it, and away again is fine, by the shortest way.
        RoadGraph graph;
        build(&graph, "vehicle", "destination");
        const Router router(graph);
        for (const GeoPoint place : {middle, driveway}) {
            const size_t points = place.lon == middle.lon ? 2 : 3;
            QCOMPARE(router.route(nodePoint(0, 0), place, Car).path.size(), points);
            QCOMPARE(router.route(place, nodePoint(Size - 1, 0), Car).path.size(), points);
            QCOMPARE(router.route(nodePoint(0, 0), place, Bike).path.size(), points);
        }
        QVERIFY(!passes(router.route(nodePoint(0, 0), nodePoint(Size - 1, 0), Bike), through));
    }

    void testTurningAround()
    {
        // Only to the right at the end of the approach, which leads into a dead
        // end: there is no other way than to turn around in it.
        const GeoPoint start{BaseLat, BaseLon - Step};
        const GeoPoint deadEnd{BaseLat - Step, BaseLon};
        RoadGraph graph;
        buildBlocks(
            &graph,
            [](GraphBuilder &builder) {
                addApproach(builder);
                builder.way(901, {nodeId(0, 0), 5001}, tags({{"highway", "residential"}}));
                builder.relation(1,
                                 {{WayMember, 900, "from"}, {NodeMember, nodeId(0, 0), "via"}, {WayMember, 901, "to"}},
                                 tags({{"type", "restriction"}, {"restriction", "only_right_turn"}}));
            },
            {},
            {},
            [=](GraphBuilder &builder) {
                addApproachNodes(builder);
                builder.node(5001, deadEnd.lat, deadEnd.lon, {});
            });
        const Route route = Router(graph).route(start, nodePoint(1, 0), Car);
        QVERIFY(passes(route, {start, nodePoint(0, 0), deadEnd, nodePoint(0, 0), nodePoint(1, 0)}));
        const bool told = std::ranges::any_of(route.maneuvers, [](const Maneuver &m) {
            return m.type == Maneuver::UTurn;
        });
        QVERIFY(told);
    }

    void testReadRelations()
    {
        // A file with one restriction, written by hand.
        const auto varint = [](quint64 value) {
            QByteArray out;
            while (value > 0x7f) {
                out.append(char(value | 0x80));
                value >>= 7;
            }
            return out.append(char(value));
        };
        const auto number = [&](int field, quint64 value) {
            return varint(quint64(field) << 3) + varint(value);
        };
        const auto bytes = [&](int field, const QByteArray &value) {
            return varint(quint64(field) << 3 | 2) + varint(quint64(value.size())) + value;
        };
        const auto zigzag = [&](qint64 value) {
            return varint((quint64(value) << 1) ^ quint64(value >> 63));
        };
        QByteArray strings;
        for (const char *string : {"", "type", "restriction", "no_u_turn", "from", "via", "to"}) {
            strings += bytes(1, string);
        }
        const QByteArray relation = number(1, 77) + bytes(2, varint(1) + varint(2)) + bytes(3, varint(2) + varint(3))
            + bytes(8, varint(4) + varint(5) + varint(6)) + bytes(9, zigzag(500) + zigzag(-100) + zigzag(5000000000))
            + bytes(10, varint(1) + varint(0) + varint(1));
        const QByteArray blob = bytes(1, bytes(1, strings) + bytes(2, bytes(4, relation)));
        const QByteArray header = bytes(1, "OSMData") + number(3, quint64(blob.size()));
        QByteArray length(4, Qt::Uninitialized);
        qToBigEndian<quint32>(quint32(header.size()), length.data());
        QByteArray file = length + header + blob;

        struct : Osm::Handler {
            void relation(qint64 id, const std::vector<Osm::Member> &members, const Osm::Tags &tags) override
            {
                ++count;
                QCOMPARE(id, 77);
                QCOMPARE(members.size(), size_t(3));
                QVERIFY(members[0].type == WayMember && members[0].ref == 500 && members[0].role == "from");
                QVERIFY(members[1].type == NodeMember && members[1].ref == 400 && members[1].role == "via");
                QVERIFY(members[2].type == WayMember && members[2].ref == 5000000400 && members[2].role == "to");
                QVERIFY(Osm::tagValue(tags, "restriction") == "no_u_turn");
            }
            int count = 0;
        } handler;
        QBuffer buffer(&file);
        QVERIFY(buffer.open(QIODevice::ReadOnly));
        Osm::PbfReader reader;
        QVERIFY2(reader.read(&buffer, &handler, Osm::PbfReader::Relations), qPrintable(reader.errorString()));
        QCOMPARE(handler.count, 1);
    }

    void testSaveLoad()
    {
        RoadGraph graph;
        std::vector<Place> places;
        buildGrid(&graph, &places);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(u"graph.bin"_s);
        QVERIFY(graph.save(path));

        RoadGraph loaded;
        QString error;
        QVERIFY2(loaded.load(path, &error), qPrintable(error));
        QCOMPARE(loaded.nodeCount(), graph.nodeCount());
        QCOMPARE(loaded.edges.size(), graph.edges.size());
        const Route a = Router(graph).route(nodePoint(1, 1), nodePoint(9, 12), Bike);
        const Route b = Router(loaded).route(nodePoint(1, 1), nodePoint(9, 12), Bike);
        QVERIFY(a.isValid());
        QCOMPARE(a.distance, b.distance);
        QCOMPARE(a.maneuvers.size(), b.maneuvers.size());

        // A truncated file is rejected rather than read out of bounds.
        QFile file(path);
        QVERIFY(file.resize(file.size() - 10));
        QVERIFY(!loaded.load(path, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(loaded.nodeCount(), quint32(0));

        // So is one from an earlier version.
        QVERIFY(file.open(QIODevice::ReadWrite));
        file.write("KRTGRPH2");
        file.close();
        QVERIFY(!RoadGraph::isCurrentFormat(path));
        QVERIFY(!loaded.load(path));
    }

    void testPbfRejectsGarbage()
    {
        QByteArray garbage(1000, 'x');
        QBuffer buffer(&garbage);
        QVERIFY(buffer.open(QIODevice::ReadOnly));
        Osm::Handler handler;
        Osm::PbfReader reader;
        QVERIFY(!reader.read(&buffer, &handler, Osm::PbfReader::Nodes | Osm::PbfReader::Ways));
        QVERIFY(!reader.errorString().isEmpty());
    }
};

QTEST_GUILESS_MAIN(RouterTest)

#include "routertest.moc"
