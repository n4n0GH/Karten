// SPDX-FileCopyrightText: 2026 Karten contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "geo.h"

#include <QByteArray>
#include <QString>

#include <limits>
#include <span>
#include <vector>

/// Travel modes, usable as bit flags.
enum Mode : quint8 {
    Car = 1,
    Bike = 2,
    Foot = 4,
};

enum class HighwayClass : quint8 {
    Motorway,
    MotorwayLink,
    Trunk,
    TrunkLink,
    Primary,
    PrimaryLink,
    Secondary,
    SecondaryLink,
    Tertiary,
    TertiaryLink,
    Unclassified,
    Residential,
    LivingStreet,
    Service,
    Track,
    Pedestrian,
    Footway,
    Cycleway,
    Path,
    Steps,
};

struct WayInfo {
    enum Flag : quint8 {
        Roundabout = 1,
        CycleFriendly = 2,
        Unpaved = 4,
        /// Open only to those who have business there, not to through traffic.
        DestinationCar = 8,
        DestinationBike = 16,
    };
    quint32 name = 0; ///< index into the name table, 0 is the empty name
    HighwayClass cls = HighwayClass::Unclassified;
    quint8 speed = 0; ///< km/h for motor traffic
    quint8 flags = 0;
    quint8 reserved = 0;

    /// Whether traffic of @p mode may use this way only to get somewhere on it.
    bool destinationOnly(quint8 mode) const
    {
        return (mode == Car && (flags & DestinationCar)) || (mode == Bike && (flags & DestinationBike));
    }
};

/// A directed edge. Every road segment is stored once per direction, even when
/// a direction is closed to all modes, so that junction shapes stay intact.
struct Edge {
    quint32 target = 0;
    quint32 wayAccess = 0; ///< way index << 6 | reverse access << 3 | access
    float length = 0; ///< metres

    quint32 way() const
    {
        return wayAccess >> 6;
    }
    quint8 access() const
    {
        return wayAccess & 7;
    }
    quint8 reverseAccess() const
    {
        return (wayAccess >> 3) & 7;
    }
    bool touches(quint8 mode) const
    {
        return ((wayAccess | (wayAccess >> 3)) & mode) != 0;
    }
};

/// What is special about going from one edge on to another.
///
/// Where a traveller may go next depends on where they come from, so the
/// router does not search from node to node but from state to state. A state is
/// normally the edge just travelled, and its number is the index of that edge.
/// Restrictions that span several ways ("after A and B, not into C") need to
/// remember more: for being part of the way through one of those there are
/// further states, numbered from edges.size() up (RoadGraph::viaEdges).
struct TurnRule {
    quint32 from = 0; ///< the state before the turn
    quint32 to = 0; ///< the edge turned into
    quint32 next = 0; ///< the state after the turn: mostly the same as @c to
    quint32 closed = 0; ///< the modes that must not make this turn
};

/// A routable road network in compressed sparse row form. Every OSM node on a
/// road is a graph node.
class RoadGraph
{
public:
    static constexpr quint32 NoState = std::numeric_limits<quint32>::max();

    std::vector<qint32> lat; ///< 1e-7 degrees
    std::vector<qint32> lon;
    std::vector<quint32> first; ///< edges of node n are [first[n], first[n + 1])
    std::vector<Edge> edges;
    std::vector<WayInfo> ways;
    std::vector<quint32> nameOffsets; ///< nameOffsets[i]..nameOffsets[i + 1] in nameData
    QByteArray nameData; ///< UTF-8
    std::vector<TurnRule> turnRules; ///< sorted by from, then to; turns without a rule are open
    std::vector<quint32> viaEdges; ///< the edge of each state from edges.size() up

    double minLat = 0;
    double minLon = 0;
    double maxLat = 0;
    double maxLon = 0;

    quint32 nodeCount() const
    {
        return quint32(lat.size());
    }
    GeoPoint point(quint32 node) const
    {
        return {lat[node] * 1e-7, lon[node] * 1e-7};
    }
    QString wayName(quint32 way) const;

    quint32 stateCount() const
    {
        return quint32(edges.size() + viaEdges.size());
    }
    /// The edge that was travelled last in @p state.
    quint32 edgeOf(quint32 state) const
    {
        return state < edges.size() ? state : viaEdges[state - edges.size()];
    }
    /// The node @p edge leaves from. Takes a search.
    quint32 sourceOf(quint32 edge) const;
    /// The rules for going on from @p state, sorted by the edge they lead to.
    std::span<const TurnRule> rulesFrom(quint32 state) const;

    bool save(const QString &path, QString *error = nullptr) const;
    bool load(const QString &path, QString *error = nullptr);
    /// Whether the file at @p path has the format this version reads.
    static bool isCurrentFormat(const QString &path);

    /// Computes the bounding box, the spatial index and what rulesFrom() needs.
    /// Called by load().
    void buildIndex();

    /// Nearest node that has a segment usable by @p mode, or -1 when there is
    /// none within @p maxMetres.
    qint64 nearestNode(GeoPoint p, quint8 mode, double maxMetres) const;

private:
    double m_cell = 0.005;
    int m_cols = 0;
    int m_rows = 0;
    std::vector<quint32> m_cellFirst;
    std::vector<quint32> m_cellNodes;
    std::vector<bool> m_hasRules; ///< by edge, as most have none
};
