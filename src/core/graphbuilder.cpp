// SPDX-FileCopyrightText: 2026 Karten contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "graphbuilder.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <limits>
#include <numeric>

namespace
{
constexpr qint32 NoCoordinate = std::numeric_limits<qint32>::min();
/// Road networks smaller than this that are cut off from everything else are
/// dropped per mode, so that a start point never snaps onto a dead island.
constexpr quint32 MinComponentSize = 150;
/// Roads cut off from the network by roads for destination traffic only, such
/// as the driveways along them, count as part of those up to this size.
constexpr quint32 MaxPocketSize = 1000;

struct ClassEntry {
    const char *tag;
    HighwayClass cls;
    quint8 speed; ///< default km/h when there is no usable maxspeed tag
    quint8 access; ///< default mode bits
};

constexpr ClassEntry Classes[] = {
    {"motorway", HighwayClass::Motorway, 110, Car},
    {"motorway_link", HighwayClass::MotorwayLink, 60, Car},
    {"trunk", HighwayClass::Trunk, 90, Car | Bike | Foot},
    {"trunk_link", HighwayClass::TrunkLink, 50, Car | Bike | Foot},
    {"primary", HighwayClass::Primary, 70, Car | Bike | Foot},
    {"primary_link", HighwayClass::PrimaryLink, 45, Car | Bike | Foot},
    {"secondary", HighwayClass::Secondary, 60, Car | Bike | Foot},
    {"secondary_link", HighwayClass::SecondaryLink, 40, Car | Bike | Foot},
    {"tertiary", HighwayClass::Tertiary, 50, Car | Bike | Foot},
    {"tertiary_link", HighwayClass::TertiaryLink, 35, Car | Bike | Foot},
    {"unclassified", HighwayClass::Unclassified, 45, Car | Bike | Foot},
    {"road", HighwayClass::Unclassified, 40, Car | Bike | Foot},
    {"residential", HighwayClass::Residential, 30, Car | Bike | Foot},
    {"living_street", HighwayClass::LivingStreet, 10, Car | Bike | Foot},
    {"service", HighwayClass::Service, 15, Car | Bike | Foot},
    {"track", HighwayClass::Track, 15, Bike | Foot},
    {"pedestrian", HighwayClass::Pedestrian, 5, Foot},
    {"footway", HighwayClass::Footway, 5, Foot},
    {"cycleway", HighwayClass::Cycleway, 15, Bike | Foot},
    {"path", HighwayClass::Path, 5, Bike | Foot},
    {"bridleway", HighwayClass::Path, 5, Foot},
    {"steps", HighwayClass::Steps, 3, Foot},
};

bool isAny(QByteArrayView value, std::initializer_list<const char *> options)
{
    for (const char *option : options) {
        if (value == option) {
            return true;
        }
    }
    return false;
}

enum class Access {
    No,
    Destination, ///< only for those who have business there
    Yes,
};

/// Applies an access tag value to @p access. Unknown values leave it alone.
void applyAccess(QByteArrayView value, Access &access)
{
    if (value.isEmpty()) {
        return;
    }
    if (isAny(value,
              {"no",
               "private",
               "agricultural",
               "forestry",
               "military",
               "emergency",
               "psv",
               "bus",
               "permit",
               "residents",
               "use_sidepath",
               "dismount",
               "discouraged"})) {
        access = Access::No;
    } else if (isAny(value, {"destination", "customers", "delivery"})) {
        access = Access::Destination;
    } else if (isAny(value, {"yes", "permissive", "designated", "official"})) {
        access = Access::Yes;
    }
}

/// Applies a value that holds at times only. Closing a road for good because
/// of that could make places on it unreachable, so it counts as open to
/// destination traffic.
void applyTimedAccess(QByteArrayView conditional, Access &access)
{
    Access atTimes = access;
    applyAccess(valueAtTimes(conditional, true), atTimes);
    if (atTimes < access) {
        access = Access::Destination;
    }
}

/// The modes that cannot pass a node with these tags.
quint8 closedByBarrier(const Osm::Tags &tags)
{
    const QByteArrayView barrier = Osm::tagValue(tags, "barrier");
    if (barrier.isEmpty()) {
        return 0;
    }
    // What a car gets through unless tagged otherwise. Gates are, as most on
    // roads that are open to cars are open as well.
    const bool passable = isAny(barrier,
                                {"no",
                                 "entrance",
                                 "gate",
                                 "lift_gate",
                                 "swing_gate",
                                 "sliding_gate",
                                 "sliding_beam",
                                 "hampshire_gate",
                                 "bump_gate",
                                 "cattle_grid",
                                 "border_control",
                                 "checkpoint",
                                 "toll_booth",
                                 "sally_port",
                                 "height_restrictor",
                                 "arch",
                                 "coupure",
                                 "kerb"});
    const bool stopsBikes = isAny(barrier, {"stile", "turnstile", "full-height_turnstile", "fence", "wall", "hedge", "guard_rail"});
    const bool locked = Osm::tagValue(tags, "locked") == "yes";
    Access car = passable && !locked ? Access::Yes : Access::No;
    Access bike = stopsBikes || locked ? Access::No : Access::Yes;
    Access foot = locked ? Access::No : Access::Yes;

    const QByteArrayView access = Osm::tagValue(tags, "access");
    applyAccess(access, car);
    applyAccess(access, bike);
    applyAccess(access, foot);
    const QByteArrayView vehicle = Osm::tagValue(tags, "vehicle");
    applyAccess(vehicle, car);
    applyAccess(vehicle, bike);
    applyAccess(Osm::tagValue(tags, "motor_vehicle"), car);
    applyAccess(Osm::tagValue(tags, "motorcar"), car);
    const QByteArrayView bicycle = Osm::tagValue(tags, "bicycle");
    if (bicycle == "dismount") {
        bike = Access::Yes; // a few steps on foot
    } else {
        applyAccess(bicycle, bike);
    }
    applyAccess(Osm::tagValue(tags, "foot"), foot);
    return quint8((car == Access::No ? Car : 0) | (bike == Access::No ? Bike : 0) | (foot == Access::No ? Foot : 0));
}

/// The edge that leads back over the road segment of @p edge, which leaves @p node.
quint32 oppositeEdge(const RoadGraph &graph, quint32 node, quint32 edge)
{
    const Edge &forth = graph.edges[edge];
    for (quint32 e = graph.first[forth.target]; e < graph.first[forth.target + 1]; ++e) {
        const Edge &back = graph.edges[e];
        if (back.target == node && back.way() == forth.way() && back.access() == forth.reverseAccess()) {
            return e;
        }
    }
    return RoadGraph::NoState;
}

quint8 parseMaxSpeed(QByteArrayView value)
{
    if (value.isEmpty()) {
        return 0;
    }
    if (value == "none") {
        return 130;
    }
    if (value == "walk") {
        return 7;
    }
    if (value.endsWith(":urban")) {
        return 50;
    }
    if (value.endsWith(":rural")) {
        return 90;
    }
    if (value.endsWith(":motorway")) {
        return 130;
    }
    if (value.endsWith(":living_street")) {
        return 10;
    }
    int digits = 0;
    while (digits < value.size() && value[digits] >= '0' && value[digits] <= '9') {
        ++digits;
    }
    if (digits == 0) {
        return 0;
    }
    double speed = value.first(digits).toInt();
    if (value.sliced(digits).trimmed() == "mph") {
        speed *= 1.609344;
    }
    return quint8(std::clamp(speed, 5.0, 130.0));
}

struct UnionFind {
    std::vector<quint32> parent;
    std::vector<quint32> size;

    explicit UnionFind(size_t n)
        : parent(n)
        , size(n, 1)
    {
        std::iota(parent.begin(), parent.end(), 0);
    }
    quint32 find(quint32 x)
    {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    }
    void unite(quint32 a, quint32 b)
    {
        a = find(a);
        b = find(b);
        if (a == b) {
            return;
        }
        if (size[a] < size[b]) {
            std::swap(a, b);
        }
        parent[b] = a;
        size[a] += size[b];
    }
};
}

quint32 GraphBuilder::nameIndex(QByteArrayView name)
{
    if (name.isEmpty()) {
        return 0;
    }
    const QByteArray key = name.toByteArray();
    const auto it = m_nameIndex.constFind(key);
    if (it != m_nameIndex.constEnd()) {
        return it.value();
    }
    const quint32 index = quint32(m_nameOffsets.size() - 1);
    m_nameData.append(key);
    m_nameOffsets.push_back(quint32(m_nameData.size()));
    m_nameIndex.insert(key, index);
    return index;
}

void GraphBuilder::way(qint64 id, const std::vector<qint64> &refs, const Osm::Tags &tags)
{
    const QByteArrayView highway = Osm::tagValue(tags, "highway");
    if (highway.isEmpty() || refs.size() < 2) {
        // Not a road, but possibly the outline of a point of interest.
        PlaceWay outline;
        if (refs.size() >= 2 && describePlace(tags, &outline.place) && outline.place.kind == Place::Poi) {
            outline.refs[0] = refs.front();
            outline.refs[1] = refs[refs.size() / 2];
            const quint32 index = quint32(m_placeWays.size());
            m_placeRefs.push_back({outline.refs[0], index, 0});
            m_placeRefs.push_back({outline.refs[1], index, 1});
            m_placeWays.push_back(std::move(outline));
        }
        return;
    }
    const ClassEntry *entry = nullptr;
    for (const ClassEntry &candidate : Classes) {
        if (highway == candidate.tag) {
            entry = &candidate;
            break;
        }
    }
    if (!entry) {
        return; // construction, proposed, platforms, …
    }

    Access carAccess = entry->access & Car ? Access::Yes : Access::No;
    Access bikeAccess = entry->access & Bike ? Access::Yes : Access::No;
    Access footAccess = entry->access & Foot ? Access::Yes : Access::No;

    if (Osm::tagValue(tags, "motorroad") == "yes") {
        bikeAccess = Access::No;
        footAccess = Access::No;
    }
    // More specific keys override more general ones, so apply general first.
    const QByteArrayView access = Osm::tagValue(tags, "access");
    applyAccess(access, carAccess);
    applyAccess(access, bikeAccess);
    applyAccess(access, footAccess);
    const QByteArrayView vehicle = Osm::tagValue(tags, "vehicle");
    applyAccess(vehicle, carAccess);
    applyAccess(vehicle, bikeAccess);
    applyAccess(Osm::tagValue(tags, "motor_vehicle"), carAccess);
    applyAccess(Osm::tagValue(tags, "motorcar"), carAccess);
    applyAccess(Osm::tagValue(tags, "bicycle"), bikeAccess);
    applyAccess(Osm::tagValue(tags, "foot"), footAccess);
    for (const char *key : {"access:conditional", "vehicle:conditional", "motor_vehicle:conditional", "motorcar:conditional"}) {
        applyTimedAccess(Osm::tagValue(tags, key), carAccess);
    }
    for (const char *key : {"access:conditional", "vehicle:conditional", "bicycle:conditional"}) {
        applyTimedAccess(Osm::tagValue(tags, key), bikeAccess);
    }
    if (entry->cls == HighwayClass::Steps) {
        bikeAccess = Access::No;
        carAccess = Access::No;
    }
    const bool car = carAccess != Access::No;
    const bool bike = bikeAccess != Access::No;
    const bool foot = footAccess != Access::No;
    if (!car && !bike && !foot) {
        return;
    }

    const QByteArrayView junction = Osm::tagValue(tags, "junction");
    const bool roundabout = junction == "roundabout" || junction == "circular";
    const QByteArrayView oneway = Osm::tagValue(tags, "oneway");
    bool forwardOnly = isAny(oneway, {"yes", "true", "1"});
    const bool backwardOnly = isAny(oneway, {"-1", "reverse"});
    if (oneway.isEmpty() && (roundabout || entry->cls == HighwayClass::Motorway || entry->cls == HighwayClass::MotorwayLink)) {
        forwardOnly = true;
    }
    const QByteArrayView cycleway = Osm::tagValue(tags, "cycleway");
    const bool bikeContraflow = Osm::tagValue(tags, "oneway:bicycle") == "no" || cycleway.startsWith("opposite")
        || Osm::tagValue(tags, "cycleway:left").startsWith("opposite") || Osm::tagValue(tags, "cycleway:right").startsWith("opposite")
        || Osm::tagValue(tags, "cycleway:both").startsWith("opposite");

    quint8 forward = 0;
    quint8 backward = 0;
    if (car) {
        forward |= backwardOnly ? 0 : Car;
        backward |= forwardOnly ? 0 : Car;
    }
    if (bike) {
        forward |= (backwardOnly && !bikeContraflow) ? 0 : Bike;
        backward |= (forwardOnly && !bikeContraflow) ? 0 : Bike;
    }
    if (foot) {
        forward |= Foot;
        backward |= Foot;
    }

    WayInfo info;
    QByteArrayView name = Osm::tagValue(tags, "name");
    if (name.isEmpty()) {
        name = Osm::tagValue(tags, "ref");
    }
    info.name = nameIndex(name);
    info.cls = entry->cls;
    const quint8 maxSpeed = parseMaxSpeed(Osm::tagValue(tags, "maxspeed"));
    info.speed = maxSpeed ? maxSpeed : entry->speed;
    if (roundabout) {
        info.flags |= WayInfo::Roundabout;
    }
    if (entry->cls == HighwayClass::Cycleway || Osm::tagValue(tags, "bicycle") == "designated" || isAny(cycleway, {"lane", "track", "shared_lane"})
        || !Osm::tagValue(tags, "cycleway:right").isEmpty() || !Osm::tagValue(tags, "cycleway:both").isEmpty()) {
        info.flags |= WayInfo::CycleFriendly;
    }
    if (carAccess == Access::Destination) {
        info.flags |= WayInfo::DestinationCar;
    }
    if (bikeAccess == Access::Destination) {
        info.flags |= WayInfo::DestinationBike;
    }
    const QByteArrayView surface = Osm::tagValue(tags, "surface");
    const QByteArrayView trackType = Osm::tagValue(tags, "tracktype");
    if (isAny(surface, {"unpaved", "gravel", "fine_gravel", "dirt", "ground", "earth", "grass", "sand", "mud", "pebblestone", "cobblestone", "sett"})
        || isAny(trackType, {"grade3", "grade4", "grade5"}) || (surface.isEmpty() && trackType.isEmpty() && entry->cls == HighwayClass::Track)) {
        info.flags |= WayInfo::Unpaved;
    }

    m_ways.push_back({m_refs.size(), quint32(refs.size()), forward, backward});
    m_wayIds.push_back(id);
    m_wayInfo.push_back(info);
    m_refs.insert(m_refs.end(), refs.begin(), refs.end());
}

void GraphBuilder::relation(qint64, const std::vector<Osm::Member> &members, const Osm::Tags &tags)
{
    for (TurnRestriction &restriction : TurnRestriction::parse(members, tags)) {
        m_restrictions.push_back(std::move(restriction));
    }
}

void GraphBuilder::prepareNodes()
{
    m_nodeIds = m_refs;
    std::sort(m_nodeIds.begin(), m_nodeIds.end());
    m_nodeIds.erase(std::unique(m_nodeIds.begin(), m_nodeIds.end()), m_nodeIds.end());
    m_nodeIds.shrink_to_fit();
    m_lat.assign(m_nodeIds.size(), NoCoordinate);
    m_lon.assign(m_nodeIds.size(), NoCoordinate);
    std::sort(m_placeRefs.begin(), m_placeRefs.end(), [](const PlaceRef &a, const PlaceRef &b) {
        return a.node < b.node;
    });
}

void GraphBuilder::node(qint64 id, double lat, double lon, const Osm::Tags &tags)
{
    const auto it = std::lower_bound(m_nodeIds.begin(), m_nodeIds.end(), id);
    if (it != m_nodeIds.end() && *it == id) {
        const size_t index = size_t(it - m_nodeIds.begin());
        m_lat[index] = qint32(std::lround(lat * 1e7));
        m_lon[index] = qint32(std::lround(lon * 1e7));
        if (const quint8 closed = closedByBarrier(tags)) {
            m_barriers.push_back({quint32(index), closed});
        }
    }

    // Corners of points of interest that are drawn as outlines.
    for (auto ref = std::lower_bound(m_placeRefs.begin(),
                                     m_placeRefs.end(),
                                     id,
                                     [](const PlaceRef &entry, qint64 node) {
                                         return entry.node < node;
                                     });
         ref != m_placeRefs.end() && ref->node == id;
         ++ref) {
        PlaceWay &way = m_placeWays[ref->way];
        way.lat[ref->corner] = lat;
        way.lon[ref->corner] = lon;
        way.found |= quint8(1 << ref->corner);
    }

    Place place;
    if (tags.empty() || !describePlace(tags, &place)) {
        return;
    }
    place.lat = lat;
    place.lon = lon;
    m_places.push_back(std::move(place));
}

bool GraphBuilder::describePlace(const Osm::Tags &tags, Place *place)
{
    const QByteArrayView name = Osm::tagValue(tags, "name");
    if (name.isEmpty()) {
        return false;
    }
    const QByteArrayView placeTag = Osm::tagValue(tags, "place");
    if (!placeTag.isEmpty()) {
        if (placeTag == "city") {
            place->kind = Place::City;
        } else if (placeTag == "town") {
            place->kind = Place::Town;
        } else if (placeTag == "village") {
            place->kind = Place::Village;
        } else if (isAny(placeTag, {"suburb", "borough", "quarter", "neighbourhood"})) {
            place->kind = Place::Suburb;
        } else if (isAny(placeTag, {"hamlet", "isolated_dwelling", "locality", "island", "islet", "square"})) {
            place->kind = Place::Locality;
        } else {
            return false;
        }
    } else {
        QByteArrayView type;
        for (const char *key : {"amenity",
                                "shop",
                                "tourism",
                                "leisure",
                                "historic",
                                "railway",
                                "aeroway",
                                "office",
                                "craft",
                                "healthcare",
                                "public_transport",
                                "sport",
                                "man_made"}) {
            type = Osm::tagValue(tags, key);
            if (!type.isEmpty()) {
                break;
            }
        }
        if (type.isEmpty()) {
            // Only some values of these keys are places.
            const QByteArrayView highway = Osm::tagValue(tags, "highway");
            const QByteArrayView natural = Osm::tagValue(tags, "natural");
            if (highway == "bus_stop") {
                type = highway;
            } else if (isAny(natural, {"peak", "volcano", "saddle", "spring", "cave_entrance", "beach", "waterfall"})) {
                type = natural;
            }
        }
        if (type.isEmpty() || type == "yes" || type == "no") {
            return false;
        }
        place->kind = Place::Poi;
        place->type = QString::fromUtf8(type);

        // What a person would want to know before going there.
        static const char *const Details[] = {
            "addr:street",
            "addr:housenumber",
            "addr:postcode",
            "addr:city",
            "opening_hours",
            "phone",
            "contact:phone",
            "website",
            "contact:website",
            "email",
            "contact:email",
            "cuisine",
            "wheelchair",
            "operator",
            "brand",
            "internet_access",
            "outdoor_seating",
            "takeaway",
            "diet:vegetarian",
            "diet:vegan",
            "fee",
            "stars",
            "ele",
            "wikidata",
            "wikipedia",
        };
        QJsonObject details;
        for (const char *key : Details) {
            const QByteArrayView value = Osm::tagValue(tags, key);
            if (!value.isEmpty()) {
                details.insert(QLatin1StringView(key), QString::fromUtf8(value));
            }
        }
        if (!details.isEmpty()) {
            place->tags = QJsonDocument(details).toJson(QJsonDocument::Compact);
        }
    }
    place->name = QString::fromUtf8(name);
    return true;
}

GraphBuilder::RestrictedWays GraphBuilder::restrictedWays() const
{
    RestrictedWays result;
    for (const TurnRestriction &restriction : m_restrictions) {
        for (const std::vector<qint64> *ids : {&restriction.from, &restriction.viaWays, &restriction.to}) {
            for (const qint64 id : *ids) {
                result.insert(id, {});
            }
        }
    }
    for (size_t w = 0; w < m_ways.size(); ++w) {
        const auto it = result.find(m_wayIds[w]);
        if (it != result.end()) {
            it->way = quint32(w);
            it->nodes.reserve(m_ways[w].refCount);
            for (quint32 i = 0; i < m_ways[w].refCount; ++i) {
                const auto node = std::lower_bound(m_nodeIds.begin(), m_nodeIds.end(), m_refs[m_ways[w].firstRef + i]);
                it->nodes.push_back(quint32(node - m_nodeIds.begin()));
            }
        }
    }
    // Those that are no roads, or are outside the extract.
    result.removeIf([](const RestrictedWays::iterator &it) {
        return it->nodes.empty();
    });
    return result;
}

std::vector<quint32> GraphBuilder::viaNodes(const TurnRestriction &restriction, qint64 from, qint64 to, const RestrictedWays &ways)
{
    const auto endsAt = [&ways](qint64 way, quint32 node) {
        const std::vector<quint32> &nodes = ways[way].nodes;
        return nodes.front() == node || nodes.back() == node;
    };
    for (const std::vector<quint32> &fromNodes = ways[from].nodes; const quint32 start : {fromNodes.back(), fromNodes.front()}) {
        // The ways are not always listed in the order they are travelled in.
        std::vector<qint64> left = restriction.viaWays;
        std::vector<quint32> nodes{start};
        while (!left.empty()) {
            const auto next = std::find_if(left.begin(), left.end(), [&](qint64 way) {
                return endsAt(way, nodes.back());
            });
            if (next == left.end()) {
                break;
            }
            std::vector<quint32> along = ways[*next].nodes;
            if (along.front() != nodes.back()) {
                std::reverse(along.begin(), along.end());
            }
            nodes.insert(nodes.end(), along.begin() + 1, along.end());
            left.erase(next);
        }
        if (left.empty() && (!ways.contains(to) || endsAt(to, nodes.back()))) {
            return nodes;
        }
    }
    return {};
}

void GraphBuilder::addRestrictions(const RoadGraph &graph, const std::vector<quint32> &newIndex, const RestrictedWays &ways, TurnRuleBuilder *rules) const
{
    constexpr quint32 None = RoadGraph::NoState;
    // The edge of a way that leads to or from a node. When there are two, the
    // way goes on past the node and it is not known which side is meant.
    const auto singleEdge = [&graph](quint32 node, quint32 way, Mode mode, bool arriving) {
        quint32 result = None;
        for (quint32 e = graph.first[node]; e < graph.first[node + 1]; ++e) {
            const Edge &edge = graph.edges[e];
            if (edge.way() == way && ((arriving ? edge.reverseAccess() : edge.access()) & mode)) {
                if (result != None) {
                    return None;
                }
                result = e;
            }
        }
        return result != None && arriving ? oppositeEdge(graph, node, result) : result;
    };

    // What one may only do after having come along a path.
    struct Mandatory {
        quint32 node = 0; ///< the one the path ends at
        std::vector<quint32> edges; ///< any of these may be taken, if there are any
        bool general = true;
    };
    std::map<std::pair<Mode, std::vector<quint32>>, Mandatory> mandatory;

    for (const TurnRestriction &restriction : m_restrictions) {
        const bool known = std::ranges::all_of(restriction.viaWays, [&ways](qint64 way) {
            return ways.contains(way);
        });
        if (!known) {
            continue;
        }
        for (const qint64 from : restriction.from) {
            for (const qint64 to : restriction.to) {
                // Having to go where nobody can drive, such as into a private
                // road that is not in the graph, still closes the other turns.
                const bool only = restriction.kind == TurnRestriction::Only;
                if (!ways.contains(from) || (!only && !ways.contains(to))) {
                    continue;
                }
                std::vector<quint32> nodes;
                if (!restriction.viaWays.empty()) {
                    nodes = viaNodes(restriction, from, to, ways);
                } else {
                    const auto via = std::lower_bound(m_nodeIds.begin(), m_nodeIds.end(), restriction.viaNode);
                    if (via != m_nodeIds.end() && *via == restriction.viaNode) {
                        nodes = {quint32(via - m_nodeIds.begin())};
                    }
                }
                for (quint32 &node : nodes) {
                    node = newIndex[node];
                }
                if (nodes.empty() || std::ranges::find(nodes, None) != nodes.end()) {
                    continue;
                }

                std::vector<quint32> path{singleEdge(nodes.front(), ways[from].way, restriction.mode, true)};
                for (size_t i = 0; i + 1 < nodes.size(); ++i) {
                    quint32 along = None;
                    for (quint32 e = graph.first[nodes[i]]; e < graph.first[nodes[i] + 1]; ++e) {
                        const Edge &edge = graph.edges[e];
                        const bool isVia = std::ranges::any_of(restriction.viaWays, [&](qint64 way) {
                            return ways[way].way == edge.way();
                        });
                        if (edge.target == nodes[i + 1] && isVia && (edge.access() & restriction.mode)) {
                            along = e;
                        }
                    }
                    path.push_back(along);
                }
                if (std::ranges::find(path, None) != path.end()) {
                    continue; // closed to this mode anyway
                }
                const quint32 last = ways.contains(to) ? singleEdge(nodes.back(), ways[to].way, restriction.mode, false) : None;
                if (only) {
                    // Against a one-way street, or not clear which way: a mistake.
                    const auto leaving = std::span(graph.edges).subspan(graph.first[nodes.back()], graph.first[nodes.back() + 1] - graph.first[nodes.back()]);
                    const bool mistake = last == None && ways.contains(to) && std::ranges::any_of(leaving, [&](const Edge &edge) {
                                             return edge.way() == ways[to].way && edge.touches(restriction.mode);
                                         });
                    if (mistake) {
                        continue;
                    }
                    Mandatory &entry = mandatory[{restriction.mode, path}];
                    entry.node = nodes.back();
                    if (last != None) {
                        entry.edges.push_back(last);
                    }
                    entry.general = entry.general && restriction.general;
                } else if (last != None) {
                    path.push_back(last);
                    rules->forbid(path, restriction.mode);
                }
            }
        }
    }

    for (const auto &[key, entry] : mandatory) {
        const auto &[mode, path] = key;
        for (quint32 e = graph.first[entry.node]; e < graph.first[entry.node + 1]; ++e) {
            const Edge &edge = graph.edges[e];
            if (!(edge.access() & mode) || std::ranges::find(entry.edges, e) != entry.edges.end()) {
                continue;
            }
            // Mandatory directions are mapped with the carriageway in mind.
            // They do not keep bicycles from a cycleway that starts there.
            if (mode == Bike && entry.general && !edge.touches(Car)) {
                continue;
            }
            std::vector<quint32> other = path;
            other.push_back(e);
            rules->forbid(other, mode);
        }
    }
}

void GraphBuilder::addBarriers(const RoadGraph &graph, const std::vector<quint32> &newIndex, TurnRuleBuilder *rules) const
{
    for (const Barrier &barrier : m_barriers) {
        const quint32 node = newIndex[barrier.node];
        if (node == RoadGraph::NoState) {
            continue;
        }
        const quint32 begin = graph.first[node];
        const quint32 end = graph.first[node + 1];
        for (const Mode mode : {Car, Bike, Foot}) {
            if (!(barrier.closed & mode)) {
                continue;
            }
            const auto branches = std::count_if(graph.edges.begin() + begin, graph.edges.begin() + end, [mode](const Edge &edge) {
                return edge.touches(mode);
            });
            for (quint32 i = begin; i < end; ++i) {
                if (!(graph.edges[i].reverseAccess() & mode)) {
                    continue;
                }
                const quint32 arriving = oppositeEdge(graph, node, i);
                for (quint32 leaving = begin; leaving < end; ++leaving) {
                    if (leaving == i || !(graph.edges[leaving].access() & mode)) {
                        continue;
                    }
                    // A barrier at a junction is one of the side road, put at
                    // its very end. The road going past is not closed by it.
                    if (branches > 2 && graph.edges[leaving].way() == graph.edges[i].way()) {
                        continue;
                    }
                    if (arriving != RoadGraph::NoState) {
                        rules->forbid({arriving, leaving}, mode);
                    }
                }
            }
        }
    }
}

void GraphBuilder::finish(RoadGraph *graph, std::vector<Place> *places)
{
    struct Segment {
        quint32 a;
        quint32 b;
        quint32 way;
        quint8 forward;
        quint8 backward;
    };
    std::vector<Segment> segments;
    segments.reserve(m_refs.size());

    const auto indexOf = [this](qint64 id) -> qint64 {
        const auto it = std::lower_bound(m_nodeIds.begin(), m_nodeIds.end(), id);
        const size_t index = size_t(it - m_nodeIds.begin());
        // Nodes outside the extract are referenced by ways but have no coordinates.
        return m_lat[index] == NoCoordinate ? -1 : qint64(index);
    };

    for (size_t w = 0; w < m_ways.size(); ++w) {
        const RawWay &way = m_ways[w];
        qint64 previous = indexOf(m_refs[way.firstRef]);
        for (quint32 i = 1; i < way.refCount; ++i) {
            const qint64 current = indexOf(m_refs[way.firstRef + i]);
            if (previous >= 0 && current >= 0 && previous != current) {
                segments.push_back({quint32(previous), quint32(current), quint32(w), way.forward, way.backward});
            }
            previous = current;
        }
    }
    const RestrictedWays restricted = restrictedWays();
    m_refs = {};
    m_wayIds = {};

    // Networks end at barriers: the node of one belongs to none of its sides.
    std::vector<quint8> closed(m_nodeIds.size(), 0);
    for (const Barrier &barrier : m_barriers) {
        closed[barrier.node] |= barrier.closed;
    }
    const auto unite = [&closed](UnionFind &components, const Segment &s, quint8 mode) {
        if (!((closed[s.a] | closed[s.b]) & mode)) {
            components.unite(s.a, s.b);
        }
    };
    const auto componentOf = [&closed](UnionFind &components, const Segment &s, quint8 mode) {
        return components.find((closed[s.a] & mode) ? s.b : s.a);
    };

    // Remove small disconnected networks, separately for each mode.
    for (const quint8 mode : {Car, Bike, Foot}) {
        UnionFind components(m_nodeIds.size());
        for (const Segment &s : segments) {
            if ((s.forward | s.backward) & mode) {
                unite(components, s, mode);
            }
        }
        for (Segment &s : segments) {
            if (((s.forward | s.backward) & mode) && components.size[componentOf(components, s, mode)] < MinComponentSize) {
                s.forward &= ~mode;
                s.backward &= ~mode;
            }
        }
    }

    // What can only be reached by roads for destination traffic is itself only
    // for destination traffic. Knowing that here, the router can tell whether a
    // destination is in such an area by looking at the roads next to it.
    for (const quint8 mode : {Car, Bike}) {
        const auto isOpen = [&](const Segment &s) {
            return ((s.forward | s.backward) & mode) && !m_wayInfo[s.way].destinationOnly(mode);
        };
        UnionFind components(m_nodeIds.size());
        for (const Segment &s : segments) {
            if (isOpen(s)) {
                unite(components, s, mode);
            }
        }
        const quint32 largest = components.size.empty() ? 0 : *std::max_element(components.size.begin(), components.size.end());
        std::vector<quint32> pockets;
        for (const Segment &s : segments) {
            const quint32 size = isOpen(s) ? components.size[componentOf(components, s, mode)] : largest;
            if (size < largest && size < MaxPocketSize) {
                pockets.push_back(s.way);
            }
        }
        for (const quint32 way : pockets) {
            m_wayInfo[way].flags |= mode == Car ? WayInfo::DestinationCar : WayInfo::DestinationBike;
        }
    }
    closed = {};
    std::erase_if(segments, [](const Segment &s) {
        return (s.forward | s.backward) == 0;
    });

    // Renumber the nodes that are still in use.
    constexpr quint32 Unused = std::numeric_limits<quint32>::max();
    std::vector<quint32> newIndex(m_nodeIds.size(), Unused);
    for (const Segment &s : segments) {
        newIndex[s.a] = 0;
        newIndex[s.b] = 0;
    }
    quint32 count = 0;
    for (quint32 &index : newIndex) {
        if (index != Unused) {
            index = count++;
        }
    }

    RoadGraph &g = *graph;
    g = RoadGraph();
    g.lat.resize(count);
    g.lon.resize(count);
    for (size_t i = 0; i < newIndex.size(); ++i) {
        if (newIndex[i] != Unused) {
            g.lat[newIndex[i]] = m_lat[i];
            g.lon[newIndex[i]] = m_lon[i];
        }
    }

    g.first.assign(size_t(count) + 1, 0);
    for (const Segment &s : segments) {
        ++g.first[newIndex[s.a] + 1];
        ++g.first[newIndex[s.b] + 1];
    }
    for (size_t i = 1; i < g.first.size(); ++i) {
        g.first[i] += g.first[i - 1];
    }
    g.edges.resize(segments.size() * 2);
    std::vector<quint32> cursor(g.first.begin(), g.first.end() - 1);
    for (const Segment &s : segments) {
        const quint32 a = newIndex[s.a];
        const quint32 b = newIndex[s.b];
        const float length = float(Geo::distance(g.point(a), g.point(b)));
        g.edges[cursor[a]++] = {b, s.way << 6 | quint32(s.backward) << 3 | s.forward, length};
        g.edges[cursor[b]++] = {a, s.way << 6 | quint32(s.forward) << 3 | s.backward, length};
    }

    TurnRuleBuilder rules;
    addRestrictions(g, newIndex, restricted, &rules);
    addBarriers(g, newIndex, &rules);
    rules.build(&g);

    g.ways = std::move(m_wayInfo);
    g.nameOffsets = std::move(m_nameOffsets);
    g.nameData = std::move(m_nameData);
    g.buildIndex();

    // One search entry per street name and neighbourhood, at the middle of a way.
    QSet<QByteArray> seenStreets;
    std::vector<quint32> wayMiddle(m_ways.size(), Unused);
    std::vector<quint32> waySegments(m_ways.size(), 0);
    for (const Segment &s : segments) {
        ++waySegments[s.way];
    }
    std::vector<quint32> wayProgress(m_ways.size(), 0);
    for (const Segment &s : segments) {
        if (wayProgress[s.way]++ == waySegments[s.way] / 2) {
            wayMiddle[s.way] = newIndex[s.a];
        }
    }
    for (size_t w = 0; w < m_ways.size(); ++w) {
        if (wayMiddle[w] == Unused || g.ways[w].name == 0) {
            continue;
        }
        const GeoPoint p = g.point(wayMiddle[w]);
        const QByteArray key = QByteArray::number(g.ways[w].name) + ':' + QByteArray::number(int(p.lat / 0.02)) + ':' + QByteArray::number(int(p.lon / 0.02));
        if (seenStreets.contains(key)) {
            continue;
        }
        seenStreets.insert(key);
        Place place;
        place.name = g.wayName(quint32(w));
        place.kind = Place::Street;
        place.lat = p.lat;
        place.lon = p.lon;
        m_places.push_back(std::move(place));
    }

    for (PlaceWay &outline : m_placeWays) {
        if (outline.found == 3) {
            outline.place.lat = (outline.lat[0] + outline.lat[1]) / 2;
            outline.place.lon = (outline.lon[0] + outline.lon[1]) / 2;
            m_places.push_back(std::move(outline.place));
        }
    }

    *places = std::move(m_places);
    *this = GraphBuilder();
}
