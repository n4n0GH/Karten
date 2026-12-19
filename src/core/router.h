// SPDX-FileCopyrightText: 2026 Karten contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "roadgraph.h"

#include <atomic>
#include <unordered_set>

struct Maneuver {
    enum Type {
        Depart,
        Continue,
        SlightRight,
        Right,
        SharpRight,
        UTurn,
        SharpLeft,
        Left,
        SlightLeft,
        Roundabout,
        Arrive,
    };
    Type type = Continue;
    int exit = 0; ///< roundabout exit number, counted from 1
    QString street; ///< the road this manoeuvre leads onto, may be empty
    double bearing = 0; ///< direction of travel after the manoeuvre, degrees from north
    double distance = 0; ///< metres until the next manoeuvre
    double duration = 0; ///< seconds until the next manoeuvre
    quint32 pathIndex = 0; ///< where on Route::path the manoeuvre happens

    /// Classifies a change of direction in degrees, positive to the right.
    static Type turnType(double angle);
};

struct Route {
    std::vector<GeoPoint> path;
    std::vector<Maneuver> maneuvers;
    double distance = 0; ///< metres
    double duration = 0; ///< seconds
    /// The state of the graph it ends in, for going on from there.
    quint32 endState = RoadGraph::NoState;

    bool isValid() const
    {
        return !path.empty();
    }
};

/// Shortest-time routing on a RoadGraph using A*. Keeps to turn restrictions,
/// barriers and roads for destination traffic, and turns around on the road
/// only where there is no other way on.
class Router
{
public:
    explicit Router(const RoadGraph &graph);

    /// How far a start or destination may be from the nearest usable road.
    static constexpr double SnapRadius = 1000.0;

    /// Returns an invalid route when an end point is not near a road, when
    /// there is no connection, or when @p cancel becomes true.
    ///
    /// @p arrival is Route::endState of the route that led to @p from, if any.
    /// What may not be done after coming along that one is then respected at
    /// the place in between as well, but turning around there is fine.
    Route route(GeoPoint from, GeoPoint to, Mode mode, const std::atomic_bool *cancel = nullptr, quint32 arrival = RoadGraph::NoState) const;

private:
    /// The nodes around @p node that destination traffic to it may pass.
    std::unordered_set<quint32> destinationArea(quint32 node, Mode mode) const;
    Route buildRoute(const std::vector<quint32> &edgePath, quint32 start, Mode mode) const;
    const RoadGraph &m_graph;
};
