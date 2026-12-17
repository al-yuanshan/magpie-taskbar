#pragma once
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace magpie {
using Json = nlohmann::json;

inline std::string Text(const Json& object, const char* key)
{
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : "";
}

struct Route {
    std::string agent, provider, model, requested, served, upstream, time, phase;
    int status = 0;
    bool fallback = false;
    bool failed = false;
    long long ms = 0;
    long long ttftMs = 0;
    double outputSpeed = 0;
    double speedTokens = 0;
    double speedWindowMs = 0;
    std::string speedReason = "尚无已完成请求";
};

constexpr double SPEED_MIN_WINDOW_MS = 1000;
constexpr double SPEED_MIN_TOKENS = 64;
constexpr double SPEED_MAX_TPS = 1000;
constexpr int SPEED_SAMPLES = 5;
constexpr int SPEED_STABLE_SAMPLES = 3;

inline bool Bool(const Json& object, const char* key)
{
    const auto found = object.find(key);
    return found != object.end() && found->is_boolean() && found->get<bool>();
}

inline double Number(const Json& object, const char* key)
{
    const auto found = object.find(key);
    return found != object.end() && found->is_number() ? found->get<double>() : 0.0;
}

inline Route ParseRoute(const Json& value, bool history)
{
    Route route;
    route.agent = Text(value, "agent");
    route.provider = Text(value, "provider");
    route.model = Text(value, "model");
    route.requested = Text(value, "req");
    route.served = Text(value, "served");
    route.upstream = Text(value, "upstream");
    route.time = Text(value, history ? "t" : "time");
    route.phase = Text(value, "phase");
    if (value.contains("status") && value["status"].is_number_integer())
        route.status = value["status"].get<int>();
    if (value.contains("fallback") && value["fallback"].is_boolean())
        route.fallback = value["fallback"].get<bool>();
    route.failed = Bool(value, "failed");
    route.ms = static_cast<long long>(Number(value, "ms"));
    route.ttftMs = static_cast<long long>(Number(value, "ttft_ms"));
    const double output = Number(value, "out");
    const double flow = Number(value, "flow_ms");
    const bool measured = !Bool(value, "reasoning_hidden") ||
        (value.contains("reasoning") && value["reasoning"].is_number());
    const double window = static_cast<double>(route.ms - route.ttftMs);
    if (!history) route.speedReason = "请求尚未完成";
    else if (route.failed || route.status >= 400 || !Text(value, "err").empty()) route.speedReason = "请求失败";
    else if (!measured) route.speedReason = "思考令牌数量或对应计时不明";
    else if (route.ttftMs <= 0) route.speedReason = "缺少首字计时";
    else if (output <= 0 || !std::isfinite(output)) route.speedReason = "没有可测速的输出令牌";
    else if (window < SPEED_MIN_WINDOW_MS || output < SPEED_MIN_TOKENS) route.speedReason = "样本过小（输出不足 64 令牌或计时不足 1 秒）";
    else if (flow > 0 && flow * 4 < window) route.speedReason = "疑似集中返回（流式时长不足输出时长的 25%）";
    else if (output * 1000 > SPEED_MAX_TPS * window) route.speedReason = "速度超过 1000 T/S，数据异常";
    else {
        route.outputSpeed = output * 1000 / window;
        route.speedTokens = output;
        route.speedWindowMs = window;
        route.speedReason = "有效样本";
    }
    return route;
}

inline std::string FormatSpeed(double speed, bool estimated)
{
    if (speed <= 0 || !std::isfinite(speed)) return "-";
    char text[64];
    std::snprintf(text, sizeof(text), "%s%.1fT/S", estimated ? "~" : "", speed);
    return text;
}

inline std::string FormatOutputSpeed(const Route& route)
{
    return FormatSpeed(route.outputSpeed, false);
}

inline std::vector<Route> ParseRoutes(const std::string& body, const std::string& agent, bool history)
{
    const auto document = Json::parse(body);
    const char* key = history ? "rows" : "routes";
    if (!document.is_object() || !document.contains(key) || !document[key].is_array())
        throw std::runtime_error("Magpie 响应结构不符合预期");
    std::vector<Route> routes;
    for (const auto& value : document[key]) {
        if (!value.is_object())
            throw std::runtime_error("Magpie 路由数据结构不符合预期");
        Route route = ParseRoute(value, history);
        if (!agent.empty() && route.agent != agent)
            continue;
        if (history && (Text(value, "source") == "log" || Text(value, "source") == "reported"))
            continue;
        if (!history && (route.phase == "done" || route.phase == "dropped"))
            continue;
        routes.push_back(std::move(route));
    }
    return routes;
}

inline std::string ModelKey(const Route& route)
{
    return route.served.empty() ? route.model : route.served;
}

struct SpeedSummary {
    double speed = 0;
    double minSpeed = 0;
    double maxSpeed = 0;
    int samples = 0;
    int excluded = 0;
    bool estimated = false;
    const Route* latest = nullptr;
    std::vector<std::pair<std::string, int>> reasons;
};

inline SpeedSummary SummarizeSpeed(const std::vector<Route>& history, const std::string& model)
{
    SpeedSummary summary;
    double tokens = 0, window = 0;
    for (const auto& route : history) {
        if (summary.samples >= SPEED_SAMPLES) break;
        if (model.empty() || ModelKey(route) != model) continue;
        if (route.outputSpeed <= 0 || !std::isfinite(route.outputSpeed)) {
            ++summary.excluded;
            auto found = std::find_if(summary.reasons.begin(), summary.reasons.end(),
                [&](const auto& item) { return item.first == route.speedReason; });
            if (found == summary.reasons.end()) summary.reasons.emplace_back(route.speedReason, 1);
            else ++found->second;
            continue;
        }
        if (!summary.latest) summary.latest = &route;
        summary.minSpeed = summary.samples ? std::min(summary.minSpeed, route.outputSpeed) : route.outputSpeed;
        summary.maxSpeed = std::max(summary.maxSpeed, route.outputSpeed);
        tokens += route.speedTokens;
        window += route.speedWindowMs;
        ++summary.samples;
    }
    if (summary.samples) {
        summary.speed = tokens * 1000 / window;
        summary.estimated = summary.samples < SPEED_STABLE_SAMPLES;
    }
    return summary;
}

inline std::string ToUpper(std::string s)
{
    for (char& c : s) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    return s;
}

inline std::string ExtractGroupName(const std::string& requested)
{
    if (requested.rfind("group/", 0) == 0)
        return requested.size() > 6 ? ToUpper(requested.substr(6)) : "-";
    return requested.empty() ? "-" : "DIRECT";
}

inline std::string TraceRequestedModel(const Json& route)
{
    const auto group = route.find("group");
    if (group != route.end() && group->is_object()) {
        const std::string ref = Text(*group, "ref");
        if (!ref.empty()) return ref;
        const std::string id = Text(*group, "id");
        if (!id.empty()) return "group/" + id;
    }
    return Text(route, "model");
}

inline std::string ResolveLiveRequested(const Route& live, const std::string& traceRequested, const std::vector<Route>& history)
{
    if (!live.requested.empty()) return live.requested;
    if (!traceRequested.empty()) return traceRequested;
    if (!live.agent.empty()) {
        for (const auto& entry : history) {
            if (!entry.requested.empty() && entry.agent == live.agent &&
                (live.provider.empty() || entry.provider == live.provider)) {
                return entry.requested;
            }
        }
        for (const auto& entry : history) {
            if (!entry.requested.empty() && entry.agent == live.agent)
                return entry.requested;
        }
    }
    return "";
}

inline std::string FormatProvider(const std::string& provider)
{
    if (provider.empty()) return "-";
    return ToUpper(provider);
}

inline std::string FormatModelName(std::string model)
{
    if (model.rfind("claude-", 0) == 0)
        model = model.substr(7);
    else if (model.rfind("deepseek-", 0) == 0)
        model = model.substr(9);

    // 替换点号形式: sonnet-5-5 -> sonnet-5.5
    size_t lastDash = model.rfind('-');
    if (lastDash != std::string::npos && lastDash > 0) {
        size_t prevDash = model.rfind('-', lastDash - 1);
        if (prevDash != std::string::npos) {
            bool isNum = true;
            for (size_t i = prevDash + 1; i < lastDash; ++i) if (!isdigit(model[i])) isNum = false;
            for (size_t i = lastDash + 1; i < model.size(); ++i) if (!isdigit(model[i])) isNum = false;
            if (isNum) {
                model[lastDash] = '.';
            }
        }
    }

    // 去除冗余后缀
    const std::vector<std::string> suffixes = {"-high", "-low", "-medium", "-thinking", "-preview", "-latest", "-0806", "-2024", "-2025", "-2026"};
    for (const auto& s : suffixes) {
        if (model.size() > s.size() && model.rfind(s) == model.size() - s.size()) {
            model.erase(model.size() - s.size());
        }
    }

    // 针对 gemini-3.8-flash 去掉 flash 保留核心
    if (model.rfind("-flash") != std::string::npos) {
        size_t pos = model.rfind("-flash");
        model.erase(pos, 6);
    }

    return ToUpper(model);
}

inline std::string RouteText(const Route& route, bool compact = true)
{
    const auto model = route.served.empty() ? route.model : route.served;
    if (route.provider.empty() && model.empty())
        return "...";
    if (compact)
        return FormatModelName(model);
    return ToUpper(model);
}

inline std::string PercentEncode(const std::string& value)
{
    const char* digits = "0123456789ABCDEF";
    std::string encoded;
    for (unsigned char character : value) {
        if ((character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
            (character >= '0' && character <= '9') || character == '-' || character == '_' || character == '.')
            encoded += static_cast<char>(character);
        else {
            encoded += '%';
            encoded += digits[character >> 4];
            encoded += digits[character & 15];
        }
    }
    return encoded;
}

inline std::string HistoryPath(const std::string& agent)
{
    std::string path = "/v1/magpie/usage/requests?period=month&via=through&computer=this&limit=20&offset=0";
    if (!agent.empty())
        path += "&agent=" + PercentEncode(agent);
    return path;
}

struct Concurrency {
    int requests = 0, waiting = 0, tools = 0;
};

inline Concurrency ParseConcurrency(const std::string& body)
{
    const auto document = Json::parse(body);
    if (!document.is_object() || !document.contains("requests"))
        throw std::runtime_error("Magpie 并发数据结构不符合预期");
    Concurrency result;
    result.requests = static_cast<int>(Number(document, "requests"));
    result.waiting = static_cast<int>(Number(document, "waiting"));
    result.tools = static_cast<int>(Number(document, "tools"));
    return result;
}

struct Quota {
    std::string text = "-";
    std::string detail;
    bool hasSpent = false;
    double spentAmount = 0.0;
    std::string spentUnit;
    std::string spentLabel;
};

inline std::string Percent(double value)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.0f%%", std::round(value));
    return buffer;
}

inline std::string FormatQuotaAmount(double value, const std::string& unit, bool trimWhole = false)
{
    if (!std::isfinite(value))
        return "-";
    const double amount = value < 0 ? 0.0 : value;
    char buffer[32];
    if (amount >= 1000 || (trimWhole && std::abs(amount - std::round(amount)) < 1e-6))
        std::snprintf(buffer, sizeof(buffer), "%.0f", amount);
    else
        std::snprintf(buffer, sizeof(buffer), "%.2f", amount);
    const std::string upper = ToUpper(unit);
    if (upper == "USD" || unit == "$")
        return std::string("$") + buffer;
    if (upper == "CNY" || upper == "RMB" || unit == "\xC2\xA5")
        return std::string("\xC2\xA5") + buffer;
    if (unit.empty())
        return std::string(buffer);
    return std::string(buffer) + " " + unit;
}

inline Quota ParseQuota(const std::string& body)
{
    const auto document = Json::parse(body);
    if (!document.is_object() || !document.contains("data") || !document["data"].is_array())
        throw std::runtime_error("Magpie 额度数据结构不符合预期");
    const Json* chosen = nullptr;
    for (const auto& card : document["data"])
        if (card.is_object() && Bool(card, "last")) { chosen = &card; break; }
    if (!chosen)
        for (const auto& card : document["data"])
            if (card.is_object()) { chosen = &card; break; }
    Quota quota;
    if (!chosen)
        return quota;
    const std::string provider = Text(*chosen, "provider");
    const std::string kind = Text(*chosen, "kind");
    const bool isBalance = (kind == "balance");
    quota.detail = "额度所属供应商：" + provider;
    const auto balance = Text(*chosen, "balance");
    const auto windows = chosen->find("windows");

    if (isBalance) {
        const Json* primary = nullptr;
        double primaryUsed = -1.0;
        bool primaryHasUsed = false;
        auto finiteNumber = [](const Json& object, const char* key, double& out) {
            const auto found = object.find(key);
            if (found == object.end() || !found->is_number()) return false;
            const double val = found->get<double>();
            if (!std::isfinite(val)) return false;
            out = val;
            return true;
        };
        if (windows != chosen->end() && windows->is_array()) {
            for (const auto& window : *windows) {
                if (!window.is_object() || Bool(window, "unlimited"))
                    continue;
                double amountVal = 0.0, limitVal = 0.0, winBalanceVal = 0.0, usedVal = 0.0;
                const bool hasAmount = finiteNumber(window, "amount", amountVal) && amountVal >= 0;
                const bool hasLimit = finiteNumber(window, "limit", limitVal) && limitVal > 0;
                const bool hasWinBalance = finiteNumber(window, "balance", winBalanceVal);
                const bool hasUsed = finiteNumber(window, "used", usedVal);
                const std::string wname = Text(window, "name");
                const std::string unit = Text(window, "unit");
                const std::string display = Text(window, "display");

                if (hasAmount && hasLimit) {
                    const double rem = std::max(0.0, limitVal - amountVal);
                    quota.detail += "\n  " + wname + "：剩余 " + FormatQuotaAmount(rem, unit) + " / " +
                        FormatQuotaAmount(limitVal, unit, true) + "（已用 " + FormatQuotaAmount(amountVal, unit) +
                        (hasUsed ? "，" + Percent(usedVal) : "") + "）";
                } else if (hasWinBalance) {
                    quota.detail += "\n  " + wname + "：剩余 " + FormatQuotaAmount(winBalanceVal, unit);
                } else if (!display.empty()) {
                    quota.detail += "\n  " + wname + "：" + display;
                } else if (hasUsed) {
                    quota.detail += "\n  " + wname + "：已用 " + Percent(usedVal);
                }

                if (hasUsed) {
                    if (!primary || !primaryHasUsed || usedVal > primaryUsed) {
                        primary = &window;
                        primaryUsed = usedVal;
                        primaryHasUsed = true;
                    }
                } else if (!primary && ((hasAmount && hasLimit) || hasWinBalance || !display.empty())) {
                    primary = &window;
                }
            }
        }
        if (!balance.empty())
            quota.detail += "\n  余额：" + balance;
        if (primary) {
            double amountVal = 0.0, limitVal = 0.0, winBalanceVal = 0.0;
            const bool hasAmount = finiteNumber(*primary, "amount", amountVal) && amountVal >= 0;
            const bool hasLimit = finiteNumber(*primary, "limit", limitVal) && limitVal > 0;
            const bool hasWinBalance = finiteNumber(*primary, "balance", winBalanceVal);
            const std::string wname = Text(*primary, "name");
            const std::string unit = Text(*primary, "unit");
            const std::string display = Text(*primary, "display");
            if (hasAmount) {
                quota.hasSpent = true;
                quota.spentAmount = amountVal;
                quota.spentUnit = unit;
                quota.spentLabel = provider + (wname.empty() ? "" : " · " + wname);
            }
            if (hasAmount && hasLimit) {
                quota.text = FormatQuotaAmount(std::max(0.0, limitVal - amountVal), unit);
            } else if (hasWinBalance) {
                quota.text = FormatQuotaAmount(winBalanceVal, unit);
            } else if (!display.empty()) {
                quota.text = display;
            } else if (!balance.empty()) {
                quota.text = balance;
            }
        } else if (!balance.empty()) {
            quota.text = balance;
        }
        return quota;
    }

    const Json* worst = nullptr;
    if (windows != chosen->end() && windows->is_array()) {
        for (const auto& window : *windows) {
            if (!window.is_object() || Bool(window, "unlimited") || Bool(window, "text"))
                continue;
            const auto used = window.find("used");
            if (used == window.end() || !used->is_number())
                continue;
            const double usedVal = used->get<double>();
            if (!std::isfinite(usedVal))
                continue;
            quota.detail += "\n  " + Text(window, "name") + "：已用 " + Percent(usedVal);
            if (!worst || usedVal > Number(*worst, "used"))
                worst = &window;
        }
    }
    if (!balance.empty())
        quota.detail += "\n  余额：" + balance;
    if (worst) {
        const auto name = ToUpper(Text(*worst, "name"));
        quota.text = (name.empty() ? "" : name + " ") + Percent(Number(*worst, "used"));
    } else if (!balance.empty()) {
        quota.text = balance;
    }
    return quota;
}

struct UsageSummary {
    long long calls = 0, errors = 0, input = 0, output = 0;
    double cost = 0.0;
};

inline UsageSummary ParseUsage(const std::string& body)
{
    const auto document = Json::parse(body);
    if (!document.is_object() || !document.contains("calls") || !document.contains("cost"))
        throw std::runtime_error("Magpie 用量数据结构不符合预期");
    UsageSummary usage;
    usage.calls = static_cast<long long>(Number(document, "calls"));
    usage.errors = static_cast<long long>(Number(document, "errors"));
    usage.input = static_cast<long long>(Number(document, "input"));
    usage.output = static_cast<long long>(Number(document, "output"));
    usage.cost = Number(document, "cost");
    return usage;
}

inline double UsageCnyRate(const Json& settings, const Json& exchangeRate)
{
    auto currency = Text(settings, "currency");
    if (currency == "provider") currency = Text(settings, "totalCurrency");
    const double rate = Number(exchangeRate, "rate");
    return currency == "cny" && std::isfinite(rate) && rate > 0 ? rate : 0.0;
}

inline std::string FormatCost(double cost, double cnyRate = 0.0)
{
    const double converted = cost * cnyRate;
    const bool inYuan = cnyRate > 0 && std::isfinite(converted);
    const double amount = inYuan ? converted : cost;
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), amount >= 1000 ? "%.0f" : "%.2f", amount);
    return std::string(inYuan ? "\xC2\xA5" : "$") + buffer;
}

inline std::string FormatQuotaCost(double amount, const std::string& unit, double cnyRate = 0.0)
{
    const std::string upper = ToUpper(unit);
    if (upper == "USD" || unit == "$" || unit.empty())
        return FormatCost(amount, cnyRate);
    return FormatQuotaAmount(amount, unit, false);
}

inline std::string FormatCount(long long count)
{
    char buffer[32];
    if (count >= 1000000)
        std::snprintf(buffer, sizeof(buffer), "%.1fM", count / 1000000.0);
    else if (count >= 1000)
        std::snprintf(buffer, sizeof(buffer), "%.1fK", count / 1000.0);
    else
        std::snprintf(buffer, sizeof(buffer), "%lld", count);
    return buffer;
}

inline std::string FormatLatency(long long milliseconds)
{
    if (milliseconds <= 0)
        return "-";
    char buffer[32];
    if (milliseconds < 1000)
        std::snprintf(buffer, sizeof(buffer), "%lldMS", milliseconds);
    else
        std::snprintf(buffer, sizeof(buffer), "%.1fS", milliseconds / 1000.0);
    return buffer;
}

inline std::string PhaseText(const std::string& phase)
{
    if (phase == "started") return "已开始";
    if (phase == "attempt") return "正在连接上游";
    if (phase == "responding") return "正在输出";
    if (phase == "done") return "已完成";
    if (phase == "dropped") return "已中断";
    return phase;
}

inline std::string StatusDescription(const std::string& status)
{
    if (status == "OK") return "正常";
    if (status == "FALLBACK") return "已降级";
    if (status == "OFFLINE") return "无法连接网关";
    if (status.rfind("ERR ", 0) == 0) return "请求失败（HTTP " + status.substr(4) + "）";
    return status;
}

inline std::string StatusText(const std::vector<Route>& live)
{
    for (const auto& route : live)
        if (route.failed || route.status >= 400)
            return "ERR " + (route.status ? std::to_string(route.status) : std::string("?"));
    for (const auto& route : live)
        if (route.fallback)
            return "FALLBACK";
    return "OK";
}
}
