// SPDX-FileCopyrightText: 2026 Karten contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "pbfreader.h"
#include "roadgraph.h"

#include <map>

/// Whether the part of an OSM condition after the "@", such as
/// "(Mo-Fr 07:00-09:00)", is about times only, and not for example about the
/// weight of the vehicle.
bool isTimeCondition(QByteArrayView condition);

/// The value that @p conditional ("no @ (Mo-Fr 07:00-09:00); yes @ (weight<3.5)")
/// has at some times, empty when there is none. Routes are planned without
/// knowing when they will be driven, so what holds at times has to be taken
/// as holding always. With @p daily, values for a season are left out, such as
/// those of mountain passes that are closed in winter.
QByteArrayView valueAtTimes(QByteArrayView conditional, bool daily = false);

/// A turn restriction as OSM has it, for one mode of travel.
struct TurnRestriction {
    enum Kind {
        No, ///< the turn must not be made
        Only, ///< no other turn may be made
    };
    Kind kind = No;
    Mode mode = Car;
    /// Not made for this mode in particular.
    bool general = true;
    std::vector<qint64> from; ///< way ids
    std::vector<qint64> viaWays;
    qint64 viaNode = 0; ///< when there are no viaWays
    std::vector<qint64> to;

    /// What the relation forbids cars and bicycles; empty when it is not a
    /// restriction, or one for others only.
    static std::vector<TurnRestriction> parse(const std::vector<Osm::Member> &members, const Osm::Tags &tags);
};

/// Collects sequences of edges that must not be travelled one after the other,
/// and turns them into RoadGraph::turnRules.
///
/// The sequences go into a tree that shares their beginnings. While travelling,
/// one is at the place in the tree that matches the longest part of the way
/// just travelled (this is the Aho-Corasick algorithm). Places after a single
/// edge are the ordinary states of the graph; deeper ones become further states.
class TurnRuleBuilder
{
public:
    TurnRuleBuilder();
    /// Closes the last turn of @p path, which has at least two edges, to
    /// @p modes when they have come along all of it.
    void forbid(const std::vector<quint32> &path, quint8 modes);
    /// Writes the rules into @p graph, whose edges have to be complete.
    void build(RoadGraph *graph) const;

private:
    struct Place {
        quint32 edge = 0; ///< the last edge of the way here
        quint32 depth = 0;
        quint8 closed = 0; ///< modes for which the way here is forbidden
        std::map<quint32, quint32> next; ///< edge to place
    };
    std::vector<Place> m_places; ///< the first one is the root
};
