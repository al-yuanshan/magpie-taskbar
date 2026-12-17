#pragma once
#include <ctime>
#include <map>
#include <optional>
#include "route_model.h"

namespace magpie {

class Throughput {
public:
    long long Sequence() const { return sequence_; }

    std::string ActiveRequested(const std::string& agent, const std::string& provider) const
    {
        const ActiveRoute* agentMatch = nullptr;
        const ActiveRoute* exactMatch = nullptr;
        for (const auto& [id, route] : activeRoutes_) {
            (void)id;
            if (route.requested.empty()) continue;
            if (!agent.empty() && route.agent != agent) continue;
            if (!agentMatch || route.seq > agentMatch->seq) agentMatch = &route;
            if (!provider.empty() && route.provider == provider) {
                if (!exactMatch || route.seq > exactMatch->seq) exactMatch = &route;
            }
        }
        if (exactMatch) return exactMatch->requested;
        if (agentMatch) return agentMatch->requested;
        return "";
    }

    std::optional<double> Sample(const std::string& body, unsigned long long tick, unsigned interval)
    {
        const auto trace = Json::parse(body, nullptr, false);
        const auto process = Integer(trace, "pid");
        const auto sequence = Integer(trace, "seq");
        const auto now = EpochMs(Text(trace, "now"));
        if (Text(trace, "object") != "trace" || process <= 0 || sequence < 0 || now <= 0 ||
            !trace.contains("routes") || !trace["routes"].is_array() ||
            !trace.contains("ids") || !trace["ids"].is_array())
            return Reset();

        if (process_ != 0 && process != process_ && sequence_ > 0 && sequence >= sequence_)
            return Reset();
        const bool sameTrace = process == process_ && sequence >= sequence_;
        if (!sameTrace) {
            counters_.clear();
            activeRoutes_.clear();
        }

        const auto elapsed = tick > tick_ ? tick - tick_ : 0;
        const bool recent = elapsed > 0 && elapsed <= 2ull * interval + 5000;
        const bool ready = sameTrace && recent && now > wallMs_ &&
            std::abs(now - wallMs_ - static_cast<long long>(elapsed)) <= 2000;
        const auto windowStart = wallMs_;
        double tokens = 0;
        bool unmeasured = false;
        for (const auto& route : trace["routes"]) {
            const auto id = Integer(route, "id");
            const auto done = route.find("done");
            if (id <= 0 || done == route.end() || !done->is_boolean()) return Reset();

            const auto current = Counter{Integer(route, "estTok"), Integer(route, "contentAt")};
            const auto previous = counters_.find(id);
            const bool finished = done->get<bool>();
            const bool fresh = ready && current.contentAt > windowStart && current.contentAt <= now &&
                (previous == counters_.end() || current.contentAt > previous->second.contentAt);
            if (fresh) {
                if (current.tokens <= 0) {
                    unmeasured = true;
                } else if (previous == counters_.end()) {
                    const auto startedAt = EpochMs(Text(route, "time"));
                    if (startedAt > windowStart && startedAt <= current.contentAt) tokens += current.tokens;
                    else unmeasured = true;
                } else if (previous->second.contentAt <= 0 && previous->second.tokens <= 0) {
                    tokens += current.tokens;
                } else if (!finished && previous->second.tokens > 0 && current.tokens >= previous->second.tokens) {
                    tokens += current.tokens - previous->second.tokens;
                } else {
                    unmeasured = true;
                }
            }
            if (finished) {
                counters_.erase(id);
                activeRoutes_.erase(id);
            } else {
                counters_[id] = current;
                const auto req = TraceRequestedModel(route);
                if (!req.empty() || activeRoutes_.find(id) == activeRoutes_.end()) {
                    activeRoutes_[id] = ActiveRoute{Text(route, "agent"), Text(route, "provider"), req, Integer(route, "seq")};
                }
            }
        }

        std::map<long long, Counter> retained;
        std::map<long long, ActiveRoute> retainedRoutes;
        if (!counters_.empty() || !activeRoutes_.empty()) {
            for (const auto& id : trace["ids"]) {
                if (!id.is_number_integer()) return Reset();
                const auto key = id.get<long long>();
                const auto found = counters_.find(key);
                if (found != counters_.end()) {
                    retained.insert(*found);
                    if (found->second.tokens <= 0 || found->second.contentAt <= 0) unmeasured = true;
                }
                const auto foundRoute = activeRoutes_.find(key);
                if (foundRoute != activeRoutes_.end()) retainedRoutes.insert(*foundRoute);
            }
        }
        counters_.swap(retained);
        activeRoutes_.swap(retainedRoutes);
        tick_ = tick;
        wallMs_ = now;
        process_ = process;
        sequence_ = sequence;
        if (!ready) {
            lastReading_.reset();
            return {};
        }
        if (tokens > 0) lastReading_ = Reading{tokens * 1000 / static_cast<double>(elapsed), tick};
        if (lastReading_ && tick - lastReading_->tick < holdMs) return lastReading_->rate;
        if (unmeasured) return {};
        return 0.0;
    }

private:
    static constexpr unsigned long long holdMs = 8000;

    struct Counter {
        long long tokens;
        long long contentAt;
    };

    struct Reading {
        double rate;
        unsigned long long tick;
    };

    struct ActiveRoute {
        std::string agent;
        std::string provider;
        std::string requested;
        long long seq = 0;
    };

    static long long Integer(const Json& object, const char* key)
    {
        const auto found = object.find(key);
        return found != object.end() && found->is_number_integer() ? found->get<long long>() : -1;
    }

    static long long EpochMs(const std::string& text)
    {
        if (text.size() < 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
            text[13] != ':' || text[16] != ':') return 0;
        const auto digits = [&](size_t start, size_t count) {
            int value = 0;
            for (size_t index = start; index < start + count; ++index) {
                if (text[index] < '0' || text[index] > '9') return -1;
                value = value * 10 + text[index] - '0';
            }
            return value;
        };
        const int year = digits(0, 4), month = digits(5, 2), day = digits(8, 2);
        const int hour = digits(11, 2), minute = digits(14, 2), second = digits(17, 2);
        if (year < 1970 || month < 1 || month > 12 || day < 1 || day > 31 ||
            hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) return 0;

        size_t zone = 19;
        int fraction = 0;
        if (text[zone] == '.') {
            const auto start = ++zone;
            while (zone < text.size() && text[zone] >= '0' && text[zone] <= '9') {
                if (zone - start < 3) fraction = fraction * 10 + text[zone] - '0';
                ++zone;
            }
            if (zone == start) return 0;
            for (auto count = zone - start; count < 3; ++count) fraction *= 10;
        }
        int offset = 0;
        if (zone + 6 == text.size() && (text[zone] == '+' || text[zone] == '-') && text[zone + 3] == ':') {
            const int hours = digits(zone + 1, 2), minutes = digits(zone + 4, 2);
            if (hours < 0 || hours > 23 || minutes < 0 || minutes > 59) return 0;
            offset = (hours * 60 + minutes) * 60 * (text[zone] == '+' ? 1 : -1);
        } else if (zone + 1 != text.size() || text[zone] != 'Z') {
            return 0;
        }

        std::tm date{};
        date.tm_year = year - 1900;
        date.tm_mon = month - 1;
        date.tm_mday = day;
        date.tm_hour = hour;
        date.tm_min = minute;
        date.tm_sec = second;
#ifdef _WIN32
        const auto seconds = _mkgmtime64(&date);
#else
        const auto seconds = timegm(&date);
#endif
        if (seconds < 0 || date.tm_mday != day) return 0;
        return (static_cast<long long>(seconds) - offset) * 1000 + fraction;
    }

    std::optional<double> Reset()
    {
        *this = Throughput{};
        return {};
    }

    std::map<long long, Counter> counters_;
    std::map<long long, ActiveRoute> activeRoutes_;
    std::optional<Reading> lastReading_;
    long long process_ = 0;
    long long sequence_ = 0;
    long long wallMs_ = 0;
    unsigned long long tick_ = 0;
};

}
