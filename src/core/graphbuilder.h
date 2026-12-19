// SPDX-FileCopyrightText: 2026 Karten contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "pbfreader.h"
#include "roadgraph.h"
#include "turnrules.h"

#include <QHash>

/// A named thing that can be found by the offline search.
struct Place {
    enum Kind : quint8 {
        City,
        Town,
        Village,
        Suburb,
        Locality,
        Street,
        Poi,
    };
    QString name;
    QString type; ///< raw OSM value for points of interest, e.g. "cafe"
    /// What else is worth showing about a point of interest, such as opening
    /// hours: a JSON object of OSM tags, or empty.
    QByteArray tags;
    Kind kind = Poi;
    double lat = 0;
    double lon = 0;
};

/// Turns OSM data into a RoadGraph and a list of searchable places.
///
/// Feed all ways and relations first, call prepareNodes(), feed all nodes, then
/// finish(). With a PBF file that means two passes, because files list nodes
/// before ways.
class GraphBuilder : public Osm::Handler
{
public:
    void way(qint64 id, const std::vector<qint64> &refs, const Osm::Tags &tags) override;
    void relation(qint64 id, const std::vector<Osm::Member> &members, const Osm::Tags &tags) override;
    void prepareNodes();
    void node(qint64 id, double lat, double lon, const Osm::Tags &tags) override;
    void finish(RoadGraph *graph, std::vector<Place> *places);

private:
    struct RawWay {
        size_t firstRef;
        quint32 refCount;
        quint8 forward; ///< mode bits allowed along the way direction
        quint8 backward;
    };
    /// A point of interest drawn as an outline, such as a building. Two of
    /// its corners, one from each half, give its position.
    struct PlaceWay {
        Place place;
        qint64 refs[2];
        double lat[2];
        double lon[2];
        quint8 found = 0;
    };
    struct PlaceRef {
        qint64 node;
        quint32 way;
        quint8 corner;
    };
    /// A node that some modes cannot pass, such as a bollard.
    struct Barrier {
        quint32 node; ///< index into m_nodeIds
        quint8 closed; ///< mode bits
    };
    /// A way that is part of a restriction, with its nodes as indices into
    /// m_nodeIds.
    struct RestrictedWay {
        quint32 way = 0;
        std::vector<quint32> nodes;
    };
    using RestrictedWays = QHash<qint64, RestrictedWay>;
    quint32 nameIndex(QByteArrayView name);
    /// Fills in everything but the position; false when the tags do not
    /// describe a place worth finding.
    static bool describePlace(const Osm::Tags &tags, Place *place);

    RestrictedWays restrictedWays() const;
    /// The nodes passed on the "via" ways from the end of @p from to the
    /// beginning of @p to, empty when the ways do not connect.
    static std::vector<quint32> viaNodes(const TurnRestriction &restriction, qint64 from, qint64 to, const RestrictedWays &ways);
    void addRestrictions(const RoadGraph &graph, const std::vector<quint32> &newIndex, const RestrictedWays &ways, TurnRuleBuilder *rules) const;
    void addBarriers(const RoadGraph &graph, const std::vector<quint32> &newIndex, TurnRuleBuilder *rules) const;

    std::vector<RawWay> m_ways;
    std::vector<qint64> m_wayIds;
    std::vector<WayInfo> m_wayInfo;
    std::vector<qint64> m_refs;
    std::vector<qint64> m_nodeIds; ///< sorted ids of all nodes used by roads
    std::vector<qint32> m_lat;
    std::vector<qint32> m_lon;
    std::vector<TurnRestriction> m_restrictions;
    std::vector<Barrier> m_barriers;
    QHash<QByteArray, quint32> m_nameIndex;
    std::vector<quint32> m_nameOffsets{0, 0};
    QByteArray m_nameData;
    std::vector<Place> m_places;
    std::vector<PlaceWay> m_placeWays;
    std::vector<PlaceRef> m_placeRefs; ///< sorted by node once all ways are known
};
