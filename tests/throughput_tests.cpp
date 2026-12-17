#include "throughput.h"
#include <cstdlib>
#include <iostream>

using magpie::Json;
using magpie::Throughput;

constexpr long long epoch = 1735689600000;

void Require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

Json Route(int id, const char* time, int contentMs, int tokens, bool done = false)
{
    Json route{{"id", id}, {"time", time}, {"done", done}};
    if (contentMs > 0) route["contentAt"] = epoch + contentMs;
    if (tokens > 0) route["estTok"] = tokens;
    return route;
}

std::optional<double> Poll(Throughput& meter, unsigned second, int sequence,
    std::initializer_list<Json> routes, std::initializer_list<int> ids, int process = 10, const char* wallTime = nullptr)
{
    char now[32];
    std::snprintf(now, sizeof(now), "2025-01-01T00:00:%02uZ", second);
    const Json trace{{"object", "trace"}, {"now", wallTime ? wallTime : now}, {"seq", sequence}, {"pid", process},
        {"routes", std::vector<Json>(routes)}, {"ids", std::vector<int>(ids)}};
    return meter.Sample(trace.dump(), second * 1000ull, 2000);
}

void AggregatesCurrentOutput()
{
    Throughput meter;
    const auto first = Route(1, "2024-12-31T23:59:58Z", 900, 50);
    const auto second = Route(2, "2024-12-31T23:59:59Z", 950, 100);
    Require(!Poll(meter, 1, 2, {first, second}, {1, 2}), "Initial trace is a baseline");
    auto firstNext = Route(1, "2024-12-31T23:59:58Z", 2500, 80);
    auto secondNext = Route(2, "2024-12-31T23:59:59Z", 2850, 145);
    firstNext["agent"] = "codex";
    secondNext["agent"] = "claude";
    Require(Poll(meter, 4, 4, {firstNext, secondNext}, {1, 2}) == 25.0,
        "Add output across agents and divide by the actual three-second interval");
    Require(meter.Sequence() == 4 && Poll(meter, 6, 4, {}, {1, 2}) == 25.0, "Keep the latest speed through a silent interval");
    Require(Poll(meter, 8, 5, {}, {}) == 25.0, "The latest speed survives route eviction during the hold");
    Require(Poll(meter, 10, 6, {Route(1, "2024-12-31T23:59:58Z", 9000, 100)}, {1}) == 25.0,
        "An evicted counter cannot be used as a baseline if the old route reappears");
    Require(Poll(meter, 12, 6, {}, {1}) == 0.0, "The hold expires eight seconds after the latest measurement");
}

void CountsNewShortRequests()
{
    Throughput meter;
    Require(!Poll(meter, 0, 0, {}, {}), "An empty trace at sequence zero is a valid first sample");
    const auto shortDone = Route(1, "2025-01-01T08:00:00.200123456+08:00", 800, 32, true);
    const auto shortLive = Route(2, "2024-12-31T19:00:00.25-05:00", 900, 18);
    const auto oldDone = Route(3, "2024-12-31T23:59:59.9Z", 950, 900, true);
    const auto noStart = Route(4, "", 900, 700, true);
    const auto futureContent = Route(5, "2025-01-01T00:00:00.5Z", 2500, 500, true);
    Require(Poll(meter, 2, 5, {shortDone, shortLive, oldDone, noStart, futureContent}, {1, 2, 3, 4, 5}) == 25.0,
        "Count the full estimate only for requests known to start and write inside the window");
    Require(Poll(meter, 5, 6, {shortDone}, {1, 2}) == 25.0, "A repeated finished request does not update the held speed");
}

void CountsFirstOutputAndHoldsLatestSpeed()
{
    Throughput meter;
    const char* started = "2024-12-31T23:59:57Z";
    auto heartbeat = Route(1, started, 0, 0);
    heartbeat["bytes"] = 12;
    Require(!Poll(meter, 1, 2, {heartbeat, Route(2, started, 0, 0)}, {1, 2}), "Baseline two requests waiting for first output");
    const auto first = Route(1, started, 2400, 120);
    const auto shortDone = Route(2, started, 2600, 60, true);
    Require(Poll(meter, 3, 4, {first, shortDone}, {1, 2}) == 90.0,
        "Count first output after a heartbeat, including a stream that finishes before the poll");
    const auto uncalibrated = Route(3, "2025-01-01T00:00:03.1Z", 4200, 0);
    Require(Poll(meter, 5, 5, {uncalibrated}, {1, 2, 3}) == 90.0,
        "An unmeasured interval does not immediately suppress measured output");
    Require(Poll(meter, 7, 5, {}, {1, 2, 3}) == 90.0, "A short pause leaves the speed unchanged");
    const auto faster = Route(1, started, 8400, 420);
    Require(Poll(meter, 9, 6, {faster}, {1, 2, 3}) == 150.0,
        "New output six seconds later shows its full rate without averaging in the pause");
    Require(Poll(meter, 13, 6, {}, {1, 2, 3}) == 150.0, "Keep the new rate during the next pause");
    Require(Poll(meter, 15, 6, {}, {1, 2, 3}) == 150.0, "Repeated polls do not renew the hold");
    Require(!Poll(meter, 17, 6, {}, {1, 2, 3}), "Only unmeasurable output remains when the hold expires");
    Require(Poll(meter, 19, 7, {}, {}) == 0.0, "An idle gateway returns to zero");
}

void RejectsCalibrationJumps()
{
    Throughput meter;
    const char* old = "2024-12-31T23:59:57Z";
    Require(!Poll(meter, 1, 1, {Route(1, old, 500, 50)}, {1}), "Prime the old stream");
    Require(Poll(meter, 3, 2, {Route(1, old, 500, 180)}, {1}) == 0.0,
        "An estimate jump without fresh content only replaces the baseline");
    Require(Poll(meter, 5, 3, {Route(1, old, 4500, 220)}, {1}) == 20.0, "Measure against the new baseline");
    Require(Poll(meter, 7, 4, {Route(1, old, 6500, 100)}, {1}) == 20.0, "A downward recalibration does not add output");
    Require(Poll(meter, 9, 5, {Route(1, old, 8500, 120)}, {1}) == 10.0, "Resume measurement after a downward correction");
    Require(Poll(meter, 11, 6, {Route(1, old, 10500, 600, true)}, {1}) == 10.0,
        "An older stream can recalibrate on completion even if a final write moved the timestamp");
    Require(Poll(meter, 13, 6, {}, {1}) == 10.0, "The completed request adds nothing during the hold");

    meter = {};
    Require(!Poll(meter, 1, 1, {Route(1, old, 500, 0)}, {1}), "Prime a stream with no learned estimate");
    Require(!Poll(meter, 3, 2, {Route(1, old, 2500, 900)}, {1}), "A late first estimate may include older output");
    Require(Poll(meter, 5, 3, {Route(1, old, 4500, 920)}, {1}) == 10.0, "A subsequent observed increment is usable");
}

void ResetsOnLossAndRestart()
{
    Throughput meter;
    const char* recent = "2025-01-01T00:00:04.1Z";
    Require(!Poll(meter, 1, 0, {}, {}), "Baseline an idle gateway");
    Require(!Poll(meter, 3, 0, {}, {}, 11), "PID change also resets when the old cursor is zero");
    Require(Poll(meter, 5, 2, {Route(1, recent, 4500, 40, true)}, {1}, 11) == 20.0, "Resume from the new idle baseline");
    Require(!Poll(meter, 7, 4, {}, {}, 12) && meter.Sequence() == 0, "A new PID can pass the old cursor and requires a full trace");
    Require(!Poll(meter, 9, 5, {Route(1, recent, 8500, 90)}, {1}, 12), "Full trace after PID change only primes counters");
    Require(!Poll(meter, 11, 1, {Route(1, recent, 10500, 120)}, {1}, 12) && meter.Sequence() == 1,
        "A sequence rollback in the same PID supplies a new baseline");
    Require(Poll(meter, 13, 2, {Route(1, recent, 12500, 160)}, {1}, 12) == 20.0, "Measure from rolled back baseline");
    Require(!meter.Sample("invalid JSON", 15000, 2000) && meter.Sequence() == 0, "Invalid trace resets the cursor");
    Require(!meter.Sample(R"({"object":"trace","seq":3,"pid":12,"routes":null})", 17000, 2000), "Missing trace fields are unavailable");
    Require(!Poll(meter, 18, 4, {Route(1, recent, 17500, 0)}, {1}, 12), "Recover with a fresh baseline");
    Require(!Poll(meter, 20, 4, {}, {1}, 12), "An active route without an estimate is unavailable");
    Require(!Poll(meter, 35, 5, {Route(1, recent, 34500, 350)}, {1}, 12), "A long polling gap starts a new baseline");
    Require(Poll(meter, 37, 6, {Route(1, recent, 36500, 380)}, {1}, 12) == 15.0, "Measure only after the long gap");
    Require(!Poll(meter, 39, 7, {Route(1, recent, 39500, 540)}, {1}, 12, "2025-01-01T00:00:49Z"),
        "A gateway wall time jump invalidates the old sampling window");
    Require(Poll(meter, 41, 8, {Route(1, recent, 50500, 560)}, {1}, 12, "2025-01-01T00:00:51Z") == 10.0,
        "Resume measurement in the new wall time window");

    meter = {};
    Require(!Poll(meter, 1, 1, {Route(1, "", 0, 0)}, {1}), "Accept legacy routes as an initial baseline");
    Require(!Poll(meter, 3, 1, {}, {1}), "Without live counters a legacy active route cannot report speed");
}

void TracksActiveGroupMetadata()
{
    Throughput meter;
    const std::string first = R"({"object":"trace","pid":21,"seq":1,"now":"2025-01-01T00:00:01Z","ids":[1,2],"routes":[{"id":1,"seq":1,"agent":"codex","provider":"desktop","model":"group/task","group":{"id":"task","ref":"group/task","name":"任务复杂度"},"done":false},{"id":2,"seq":2,"agent":"claude","provider":"proxy","model":"group/fast","done":false}]})";
    meter.Sample(first, 1000, 2000);
    Require(meter.ActiveRequested("codex", "desktop") == "group/task", "Extract group ref from active trace route");
    Require(meter.ActiveRequested("claude", "proxy") == "group/fast", "Fallback to model field when group object is absent");

    const std::string second = R"({"object":"trace","pid":21,"seq":2,"now":"2025-01-01T00:00:03Z","ids":[2],"routes":[{"id":1,"seq":3,"agent":"codex","provider":"desktop","done":true}]})";
    meter.Sample(second, 3000, 2000);
    Require(meter.ActiveRequested("codex", "desktop").empty(), "Remove completed route from active group cache");
    Require(meter.ActiveRequested("claude", "proxy") == "group/fast", "Keep other active routes");

    const std::string third = R"({"object":"trace","pid":21,"seq":3,"now":"2025-01-01T00:00:05Z","ids":[],"routes":[]})";
    meter.Sample(third, 5000, 2000);
    Require(meter.ActiveRequested("claude", "proxy").empty(), "Evict routes no longer present in trace ids");
}

int main()
{
    CountsFirstOutputAndHoldsLatestSpeed();
    AggregatesCurrentOutput();
    CountsNewShortRequests();
    RejectsCalibrationJumps();
    ResetsOnLossAndRestart();
    TracksActiveGroupMetadata();
    std::cout << "All throughput tests passed\n";
}
