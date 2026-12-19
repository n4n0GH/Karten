// SPDX-FileCopyrightText: 2026 Karten contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "turnrules.h"

#include <algorithm>
#include <array>

namespace
{
constexpr std::array<QByteArrayView, 12> Months{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

/// Calls @p use with the parts of @p text between separators that are not
/// inside parentheses.
template<typename Use>
void splitOutsideParentheses(QByteArrayView text, char separator, Use use)
{
    int depth = 0;
    qsizetype begin = 0;
    for (qsizetype i = 0; i <= text.size(); ++i) {
        if (i == text.size() || (text[i] == separator && depth == 0)) {
            use(text.sliced(begin, i - begin).trimmed());
            begin = i + 1;
        } else if (text[i] == '(') {
            ++depth;
        } else if (text[i] == ')') {
            --depth;
        }
    }
}

bool isLetter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

/// Whether a list such as "bicycle;psv" names one of @p names.
bool names(QByteArrayView list, std::initializer_list<QByteArrayView> names)
{
    bool found = false;
    splitOutsideParentheses(list, ';', [&](QByteArrayView entry) {
        found = found || std::find(names.begin(), names.end(), entry) != names.end();
    });
    return found;
}
}

bool isTimeCondition(QByteArrayView condition)
{
    static constexpr std::array<QByteArrayView, 18> Words{
        "Mo",
        "Tu",
        "We",
        "Th",
        "Fr",
        "Sa",
        "Su",
        "PH",
        "SH",
        "AND",
        "and",
        "off",
        "week",
        "easter",
        "sunrise",
        "sunset",
        "dawn",
        "dusk",
    };
    bool any = false;
    for (qsizetype i = 0; i < condition.size();) {
        if (condition[i] == '<' || condition[i] == '>' || condition[i] == '=') {
            return false; // compares a measure of the vehicle
        }
        if (condition[i] == '"') {
            // A comment, such as "on school days".
            const qsizetype end = condition.indexOf('"', i + 1);
            i = end < 0 ? condition.size() : end + 1;
            continue;
        }
        if (!isLetter(condition[i])) {
            any = any || (condition[i] >= '0' && condition[i] <= '9');
            ++i;
            continue;
        }
        const qsizetype begin = i;
        while (i < condition.size() && isLetter(condition[i])) {
            ++i;
        }
        const QByteArrayView word = condition.sliced(begin, i - begin);
        if (std::find(Words.begin(), Words.end(), word) == Words.end() && std::find(Months.begin(), Months.end(), word) == Months.end()) {
            return false;
        }
        any = true;
    }
    return any;
}

QByteArrayView valueAtTimes(QByteArrayView conditional, bool daily)
{
    const auto isSeason = [](QByteArrayView condition) {
        return std::any_of(Months.begin(), Months.end(), [condition](QByteArrayView month) {
            return condition.contains(month);
        });
    };
    QByteArrayView result;
    splitOutsideParentheses(conditional, ';', [&](QByteArrayView entry) {
        const qsizetype at = entry.indexOf('@');
        if (result.isEmpty() && at > 0 && isTimeCondition(entry.sliced(at + 1)) && !(daily && isSeason(entry.sliced(at + 1)))) {
            result = entry.first(at).trimmed();
        }
    });
    return result;
}

std::vector<TurnRestriction> TurnRestriction::parse(const std::vector<Osm::Member> &members, const Osm::Tags &tags)
{
    if (Osm::tagValue(tags, "type") != "restriction") {
        return {};
    }
    TurnRestriction base;
    bool viaNode = false;
    for (const Osm::Member &member : members) {
        if (member.type == Osm::Member::Way && member.role == "from") {
            base.from.push_back(member.ref);
        } else if (member.type == Osm::Member::Way && member.role == "to") {
            base.to.push_back(member.ref);
        } else if (member.type == Osm::Member::Way && member.role == "via") {
            base.viaWays.push_back(member.ref);
        } else if (member.type == Osm::Member::Node && member.role == "via") {
            base.viaNode = member.ref;
            viaNode = true;
        }
    }
    if (base.from.empty() || base.to.empty() || viaNode == !base.viaWays.empty()) {
        return {};
    }

    std::vector<TurnRestriction> result;
    const auto add = [&](Mode mode, bool general, QByteArrayView value) {
        TurnRestriction restriction = base;
        restriction.mode = mode;
        restriction.general = general;
        if (value.startsWith("only_")) {
            restriction.kind = Only;
        } else if (!value.startsWith("no_")) {
            return;
        }
        result.push_back(std::move(restriction));
    };
    // The most specific key that is there counts, with and without times.
    const auto evaluate = [&](Mode mode, std::initializer_list<const char *> specific, bool excepted) {
        for (const QByteArrayView suffix : {QByteArrayView(), QByteArrayView(":conditional")}) {
            const auto read = [&](QByteArrayView key) {
                const QByteArray full = key.toByteArray() + suffix.toByteArray();
                const QByteArrayView value = Osm::tagValue(tags, full);
                return suffix.isEmpty() ? value : valueAtTimes(value);
            };
            QByteArrayView value;
            for (const char *key : specific) {
                if (value.isEmpty()) {
                    value = read(key);
                }
            }
            if (!value.isEmpty()) {
                add(mode, false, value);
            } else if (!excepted) {
                add(mode, true, read("restriction"));
            }
        }
    };
    const QByteArrayView except = Osm::tagValue(tags, "except");
    evaluate(Car, {"restriction:motorcar", "restriction:motor_vehicle", "restriction:vehicle"}, names(except, {"motorcar", "motor_vehicle", "vehicle"}));
    evaluate(Bike, {"restriction:bicycle", "restriction:vehicle"}, names(except, {"bicycle", "vehicle"}));
    return result;
}

TurnRuleBuilder::TurnRuleBuilder()
    : m_places(1)
{
}

void TurnRuleBuilder::forbid(const std::vector<quint32> &path, quint8 modes)
{
    quint32 place = 0;
    for (const quint32 edge : path) {
        const auto [it, added] = m_places[place].next.try_emplace(edge, quint32(m_places.size()));
        const quint32 next = it->second;
        if (added) {
            Place deeper;
            deeper.edge = edge;
            deeper.depth = m_places[place].depth + 1;
            m_places.push_back(std::move(deeper));
        }
        place = next;
    }
    m_places[place].closed |= modes;
}

void TurnRuleBuilder::build(RoadGraph *graph) const
{
    // For each place the one that matches the next shorter part of the way
    // there. Goes by depth, as a place needs those of the places above it.
    std::vector<quint32> shorter(m_places.size(), 0);
    std::vector<quint32> order{0};
    order.reserve(m_places.size());
    for (size_t i = 0; i < order.size(); ++i) {
        const quint32 place = order[i];
        for (const auto &[edge, next] : m_places[place].next) {
            order.push_back(next);
            for (quint32 p = place; p != 0;) {
                p = shorter[p];
                const auto it = m_places[p].next.find(edge);
                if (it != m_places[p].next.end()) {
                    shorter[next] = it->second;
                    break;
                }
            }
        }
    }

    // Deeper places that something can still follow get a state of their own.
    graph->viaEdges.clear();
    graph->turnRules.clear();
    std::vector<quint32> state(m_places.size(), 0);
    for (const quint32 place : order) {
        if (m_places[place].depth == 1) {
            state[place] = m_places[place].edge;
        } else if (m_places[place].depth > 1 && !m_places[place].next.empty()) {
            state[place] = quint32(graph->edges.size() + graph->viaEdges.size());
            graph->viaEdges.push_back(m_places[place].edge);
        }
    }

    for (const quint32 place : order) {
        if (place == 0 || m_places[place].next.empty()) {
            continue;
        }
        // What follows here, and what follows the shorter parts of the way here.
        std::map<quint32, TurnRule> rules;
        for (quint32 p = place; p != 0; p = shorter[p]) {
            for (const auto &[edge, next] : m_places[p].next) {
                const auto [it, added] = rules.try_emplace(edge, TurnRule{state[place], edge, edge, 0});
                it->second.closed |= m_places[next].closed;
                if (added) {
                    quint32 after = next;
                    while (after != 0 && m_places[after].next.empty()) {
                        after = shorter[after];
                    }
                    it->second.next = after != 0 ? state[after] : edge;
                }
            }
        }
        for (const auto &[edge, rule] : rules) {
            graph->turnRules.push_back(rule);
        }
    }
    std::ranges::sort(graph->turnRules, {}, [](const TurnRule &rule) {
        return std::pair(rule.from, rule.to);
    });
}
