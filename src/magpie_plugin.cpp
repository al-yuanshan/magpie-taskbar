#include <windows.h>
#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include "TrafficMonitor/PluginInterface.h"
#include "route_model.h"
#include "http.h"
#include "options_dialog.h"
#include "throughput.h"

#ifndef MAGPIE_TASKBAR_VERSION
#define MAGPIE_TASKBAR_VERSION "0.0.0-dev"
#endif
#define MAGPIE_WIDE_IMPL(x) L##x
#define MAGPIE_WIDE(x) MAGPIE_WIDE_IMPL(x)

namespace {
HMODULE moduleHandle = nullptr;
constexpr size_t PLUGIN_TOOLTIP_LIMIT = 768;
constexpr std::uintmax_t MAX_LOCAL_JSON_BYTES = 64 * 1024;

using namespace magpie;

std::filesystem::path EnvironmentPath(const wchar_t* name)
{
    const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
    if (size == 0) return {};
    std::wstring value(size, L'\0');
    const DWORD length = GetEnvironmentVariableW(name, value.data(), size);
    if (length == 0 || length >= size) return {};
    value.resize(length);
    return value;
}

std::optional<Json> ReadMagpieJson(const wchar_t* rootVariable, const wchar_t* homeDirectory, const wchar_t* filename)
{
    auto root = EnvironmentPath(rootVariable);
    if (!root.has_root_directory()) {
        root = EnvironmentPath(L"USERPROFILE");
        if (!root.has_root_directory()) return Json::object();
        root /= homeDirectory;
    }
    const auto filePath = root / L"magpie" / filename;
    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec)) {
        if (!ec) return Json::object();
        return std::nullopt;
    }
    const auto size = std::filesystem::file_size(filePath, ec);
    if (ec || size > MAX_LOCAL_JSON_BYTES) return std::nullopt;
    std::ifstream file(filePath, std::ios::binary);
    if (!file) return std::nullopt;
    auto parsed = Json::parse(file, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return std::nullopt;
    return parsed;
}

struct Config {
    unsigned short port = 3425;
    unsigned interval = 2000;
    bool compactName = true;
    std::array<unsigned, ITEM_COUNT> characters{};
    std::string agent;
};

struct Display {
    std::array<std::wstring, ITEM_COUNT> values;
    std::wstring tooltip = L"Magpie：等待首次刷新";
    Display() { values.fill(L"-"); }
};

class Plugin;

class Item : public IPluginItem {
public:
    Item(Plugin& plugin, ItemType type) : plugin_(plugin), type_(type) {}
    const wchar_t* GetItemName() const override { return specs[type_].name; }
    const wchar_t* GetItemId() const override { return specs[type_].id; }
    const wchar_t* GetItemLableText() const override { return specs[type_].label; }
    const wchar_t* GetItemValueText() const override;
    const wchar_t* GetItemValueSampleText() const override;
private:
    Plugin& plugin_;
    ItemType type_;
};

class Plugin : public ITMPlugin {
public:
    Plugin()
        : items_{Item(*this, ITEM_MODEL), Item(*this, ITEM_PROVIDER), Item(*this, ITEM_GROUP), Item(*this, ITEM_ACTIVE),
                 Item(*this, ITEM_QUOTA), Item(*this, ITEM_STATUS), Item(*this, ITEM_WAITING), Item(*this, ITEM_LATENCY),
                 Item(*this, ITEM_COST), Item(*this, ITEM_TOKENS), Item(*this, ITEM_AGENT), Item(*this, ITEM_SPEED),
                 Item(*this, ITEM_THROUGHPUT)}
    {
        for (int index = 0; index < ITEM_COUNT; ++index)
            characters_[index] = specs[index].defaultCharacters;
    }
    IPluginItem* GetItem(int index) override {
        return index >= 0 && index < ITEM_COUNT ? &items_[index] : nullptr;
    }
    void DataRequired() override {
        const auto now = GetTickCount64();
        if (now < nextPoll_.load() || busy_.exchange(true)) return;
        HMODULE reference = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(&moduleHandle), &reference)) {
            busy_ = false;
            return;
        }
        if (!TrySubmitThreadpoolCallback(RefreshCallback, this, nullptr)) {
            FreeLibrary(reference);
            nextPoll_ = now + 2000;
            busy_ = false;
        }
    }
    const wchar_t* GetInfo(PluginInfoIndex index) override {
        switch (index) {
        case TMI_NAME: return L"magpie-taskbar";
        case TMI_DESCRIPTION: return L"Magpie 网关路由、额度、状态、延迟和用量监控";
        case TMI_VERSION: return MAGPIE_WIDE(MAGPIE_TASKBAR_VERSION);
        case TMI_URL: return L"https://github.com/yetone/magpie";
        default: return L"";
        }
    }
    const wchar_t* GetTooltipInfo() override {
        thread_local std::wstring text;
        text = ReadDisplay().tooltip;
        if (text.size() > PLUGIN_TOOLTIP_LIMIT) {
            size_t retained = PLUGIN_TOOLTIP_LIMIT - 1;
            if (text[retained - 1] >= 0xD800 && text[retained - 1] <= 0xDBFF) --retained;
            text.resize(retained);
            text += L'…';
        }
        return text.c_str();
    }
    void OnExtenedInfo(ExtendedInfoIndex index, const wchar_t* data) override {
        if (index != EI_CONFIG_DIR || !data) return;
        std::lock_guard<std::mutex> lock(mutex_);
        configPath_ = data;
        if (!configPath_.empty() && configPath_.back() != L'\\' && configPath_.back() != L'/')
            configPath_ += L'\\';
        const std::wstring legacyPath = configPath_ + L"MagpieRoute.ini";
        configPath_ += L"magpie-taskbar.ini";
        if (GetFileAttributesW(configPath_.c_str()) == INVALID_FILE_ATTRIBUTES && GetFileAttributesW(legacyPath.c_str()) != INVALID_FILE_ATTRIBUTES)
            CopyFileW(legacyPath.c_str(), configPath_.c_str(), TRUE);
        nextPoll_ = 0;
    }
    OptionReturn ShowOptionsDialog(void* parent) override {
        std::wstring path;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            path = configPath_;
        }
        if (path.empty()) return OR_OPTION_NOT_PROVIDED;
        if (!ShowSettingsDialog(static_cast<HWND>(parent), moduleHandle, path)) return OR_OPTION_UNCHANGED;
        const Settings settings = LoadSettings(path);
        for (int index = 0; index < ITEM_COUNT; ++index)
            characters_[index] = settings.characters[index];
        reload_ = true;
        nextPoll_ = 0;
        return OR_OPTION_CHANGED;
    }
    Display ReadDisplay() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return display_;
    }
    unsigned MaxCharacters(ItemType type) const { return characters_[type].load(); }
private:
    static void CALLBACK RefreshCallback(PTP_CALLBACK_INSTANCE instance, void* context) {
        FreeLibraryWhenCallbackReturns(instance, moduleHandle);
        static_cast<Plugin*>(context)->Refresh();
    }
    static void CALLBACK QuotaCallback(PTP_CALLBACK_INSTANCE instance, void* context) {
        FreeLibraryWhenCallbackReturns(instance, moduleHandle);
        static_cast<Plugin*>(context)->RefreshQuota();
    }
    struct QuotaSnapshot {
        std::wstring text = L"-";
        std::wstring detail;
        std::wstring error;
        bool hasSpent = false;
        double spentAmount = 0.0;
        std::string spentUnit;
        std::wstring spentLabel;
    };
    static QuotaSnapshot ToQuotaSnapshot(const magpie::Quota& quota) {
        QuotaSnapshot snapshot;
        snapshot.text = magpie::Wide(quota.text);
        snapshot.detail = magpie::Wide(quota.detail);
        snapshot.hasSpent = quota.hasSpent;
        snapshot.spentAmount = quota.spentAmount;
        snapshot.spentUnit = quota.spentUnit;
        snapshot.spentLabel = magpie::Wide(quota.spentLabel);
        return snapshot;
    }
    void ResetQuota() {
        ++quotaEpoch_;
        std::lock_guard<std::mutex> lock(mutex_);
        quota_ = QuotaSnapshot{};
    }
    void ScheduleQuotaRefresh(unsigned short port) {
        if (quotaBusy_.exchange(true)) return;
        quotaPort_ = port;
        HMODULE reference = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(&moduleHandle), &reference)) {
            quotaBusy_ = false;
            return;
        }
        if (!TrySubmitThreadpoolCallback(QuotaCallback, this, nullptr)) {
            FreeLibrary(reference);
            quotaBusy_ = false;
        }
    }
    void RefreshQuota() noexcept {
        const unsigned epoch = quotaEpoch_.load();
        const unsigned short port = quotaPort_.load();
        try {
            const auto quota = magpie::ParseQuota(magpie::Get(port, "/v1/magpie/quotas", 12000));
            QuotaSnapshot snapshot = ToQuotaSnapshot(quota);
            std::lock_guard<std::mutex> lock(mutex_);
            if (quotaEpoch_.load() == epoch) quota_ = std::move(snapshot);
        } catch (const std::exception& error) {
            try {
                const std::wstring message = magpie::Wide(error.what());
                std::lock_guard<std::mutex> lock(mutex_);
                if (quotaEpoch_.load() == epoch) quota_.error = message;
            } catch (...) {}
        } catch (...) {
            try {
                std::lock_guard<std::mutex> lock(mutex_);
                if (quotaEpoch_.load() == epoch) quota_.error = L"未知错误";
            } catch (...) {}
        }
        quotaBusy_ = false;
    }
    Config ReadConfig() {
        std::wstring path;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            path = configPath_;
        }
        if (path.empty()) return Config{};
        WIN32_FILE_ATTRIBUTE_DATA info{};
        const bool exists = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) != 0;
        const FILETIME mtime = exists ? info.ftLastWriteTime : FILETIME{};
        if (configLoaded_ && configLoadedPath_ == path &&
            mtime.dwLowDateTime == configMtime_.dwLowDateTime &&
            mtime.dwHighDateTime == configMtime_.dwHighDateTime) {
            return cachedConfig_;
        }
        Config config;
        const Settings settings = exists ? LoadSettings(path) : Settings();
        config.characters = settings.characters;
        if (settings.port < 1 || settings.port > 65535) throw std::runtime_error("端口必须在 1–65535 之间");
        config.port = static_cast<unsigned short>(settings.port);
        config.interval = settings.refreshMs;
        config.compactName = settings.compactName;
        config.agent = magpie::Utf8(settings.agent);
        cachedConfig_ = config;
        configLoadedPath_ = std::move(path);
        configMtime_ = mtime;
        configLoaded_ = true;
        return cachedConfig_;
    }
    static std::wstring RouteSummaryLine(const magpie::Route& route) {
        std::string text = (route.agent.empty() ? "-" : route.agent) + " · " + magpie::RouteText(route, true);
        if (!route.provider.empty()) text += " · " + route.provider;
        if (!route.phase.empty()) text += "（" + magpie::PhaseText(route.phase) + "）";
        return magpie::Wide(text);
    }
    static std::wstring CompactQuotaDetail(const std::wstring& detail) {
        const std::wstring prefix = L"额度所属供应商：";
        if (detail.rfind(prefix, 0) != 0) return detail;
        const size_t newline = detail.find(L'\n');
        const std::wstring provider = newline == std::wstring::npos
            ? detail.substr(prefix.size())
            : detail.substr(prefix.size(), newline - prefix.size());
        std::wstring result = L"额度（" + provider + L"）";
        if (newline == std::wstring::npos) return result;
        std::wstring body;
        size_t pos = newline + 1;
        while (pos < detail.size()) {
            const size_t nextLine = detail.find(L'\n', pos);
            std::wstring line = nextLine == std::wstring::npos
                ? detail.substr(pos)
                : detail.substr(pos, nextLine - pos);
            size_t start = 0;
            while (start < line.size() && line[start] == L' ') ++start;
            line.erase(0, start);
            const size_t colon = line.find(L'：');
            if (colon != std::wstring::npos) line[colon] = L' ';
            if (!line.empty()) {
                if (!body.empty()) body += L"；";
                body += line;
            }
            if (nextLine == std::wstring::npos) break;
            pos = nextLine + 1;
        }
        return body.empty() ? result : result + L"：" + body;
    }
    void Refresh() noexcept {
        unsigned interval = 2000;
        Display next;
        std::wstring concurrencyError;
        try {
            if (reload_.exchange(false)) {
                historyAt_ = quotaAt_ = usageAt_ = 0;
                history_.clear();
                throughput_ = {};
                configLoaded_ = false;
                ResetQuota();
            }
            const Config config = ReadConfig();
            interval = config.interval;
            for (int index = 0; index < ITEM_COUNT; ++index)
                characters_[index] = config.characters[index];
            const ULONGLONG now = GetTickCount64();
            const auto live = magpie::ParseRoutes(magpie::Get(config.port, "/v1/magpie/route-events/snapshot"), config.agent, false);
            next.values[ITEM_ACTIVE] = std::to_wstring(live.size());

            try {
                const auto trace = magpie::Get(config.port, "/v1/magpie/trace?after=" + std::to_string(throughput_.Sequence()));
                const auto rate = throughput_.Sample(trace, GetTickCount64(), interval);
                if (rate) next.values[ITEM_THROUGHPUT] = *rate > 0 ? magpie::Wide(magpie::FormatSpeed(*rate, false)) : L"0T/S";
            } catch (const std::exception&) {
                throughput_ = {};
            }

            try {
                const auto concurrency = magpie::ParseConcurrency(magpie::Get(config.port, "/v1/magpie/concurrency"));
                next.values[ITEM_WAITING] = std::to_wstring(concurrency.waiting);
            } catch (const std::exception& error) {
                concurrencyError = magpie::Wide(error.what());
            }

            if (live.empty() || now - historyAt_ >= 15000 || history_.empty()) {
                try {
                    history_ = magpie::ParseRoutes(magpie::Get(config.port, magpie::HistoryPath(config.agent)), config.agent, true);
                    historyAt_ = now;
                    historyError_.clear();
                } catch (const std::exception& error) {
                    historyError_ = magpie::Wide(error.what());
                }
            }

            std::string currentModel;
            if (!live.empty()) {
                const auto newest = std::max_element(live.begin(), live.end(), [](const auto& left, const auto& right) { return left.time < right.time; });
                currentModel = magpie::ModelKey(*newest);
                next.values[ITEM_MODEL] = magpie::Wide(magpie::RouteText(*newest, config.compactName));
                next.values[ITEM_PROVIDER] = magpie::Wide(magpie::FormatProvider(newest->provider));
                const std::string requested = magpie::ResolveLiveRequested(
                    *newest, throughput_.ActiveRequested(newest->agent, newest->provider), history_);
                next.values[ITEM_GROUP] = magpie::Wide(magpie::ExtractGroupName(requested));
                next.values[ITEM_AGENT] = magpie::Wide(magpie::FormatProvider(newest->agent));
            } else if (!history_.empty()) {
                currentModel = magpie::ModelKey(history_.front());
                next.values[ITEM_MODEL] = magpie::Wide(magpie::RouteText(history_.front(), config.compactName));
                next.values[ITEM_PROVIDER] = magpie::Wide(magpie::FormatProvider(history_.front().provider));
                next.values[ITEM_GROUP] = magpie::Wide(magpie::ExtractGroupName(history_.front().requested));
                next.values[ITEM_AGENT] = magpie::Wide(magpie::FormatProvider(history_.front().agent));
            }

            if (!history_.empty()) {
                next.values[ITEM_LATENCY] = magpie::Wide(magpie::FormatLatency(history_.front().ttftMs));
            }
            const auto speed = magpie::SummarizeSpeed(history_, currentModel);
            if (speed.samples) {
                next.values[ITEM_SPEED] = magpie::Wide(magpie::FormatSpeed(speed.speed, speed.estimated));
            }
            next.values[ITEM_STATUS] = magpie::Wide(magpie::StatusText(live));

            if (quotaAt_ == 0) {
                try {
                    const auto cached = magpie::ParseQuota(magpie::Get(config.port, "/v1/magpie/quotas?kept=1"));
                    QuotaSnapshot snapshot = ToQuotaSnapshot(cached);
                    std::lock_guard<std::mutex> lock(mutex_);
                    quota_ = std::move(snapshot);
                } catch (...) {}
                ScheduleQuotaRefresh(config.port);
                quotaAt_ = now;
            } else if (now - quotaAt_ >= 60000) {
                ScheduleQuotaRefresh(config.port);
                quotaAt_ = now;
            }
            QuotaSnapshot quota;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                quota = quota_;
            }
            next.values[ITEM_QUOTA] = quota.text;

            if (now - usageAt_ >= 30000 || usageAt_ == 0) {
                try {
                    const auto usage = magpie::ParseUsage(magpie::Get(config.port, "/v1/magpie/usage?period=today"));
                    const auto currencySettings = ReadMagpieJson(L"XDG_CONFIG_HOME", L".config", L"settings.json");
                    const auto exchangeRate = ReadMagpieJson(L"XDG_CACHE_HOME", L".cache", L"fxrate.json");
                    if (currencySettings && exchangeRate)
                        cnyRate_ = magpie::UsageCnyRate(*currencySettings, *exchangeRate);
                    usageCost_ = magpie::Wide(magpie::FormatCost(usage.cost, cnyRate_));
                    usageTokens_ = magpie::Wide(magpie::FormatCount(usage.input + usage.output));
                    usageDetail_ = usageCost_ + L"（" + std::to_wstring(usage.calls) + L" 次" +
                        (usage.errors ? L"，错 " + std::to_wstring(usage.errors) : L"") +
                        L"，TOK " + usageTokens_ + L"）";
                    usageError_.clear();
                } catch (const std::exception& error) {
                    usageCost_ = usageTokens_ = L"-";
                    usageDetail_.clear();
                    usageError_ = magpie::Wide(error.what());
                }
                usageAt_ = now;
            }
            std::wstring upstreamCost;
            if (quota.hasSpent) {
                upstreamCost = magpie::Wide(magpie::FormatQuotaCost(quota.spentAmount, quota.spentUnit, cnyRate_));
                next.values[ITEM_COST] = upstreamCost;
            } else {
                next.values[ITEM_COST] = usageCost_;
            }
            next.values[ITEM_TOKENS] = usageTokens_;

            next.tooltip = L"Magpie :" + std::to_wstring(config.port) + L" · " + next.values[ITEM_STATUS] +
                L" · 活动 " + next.values[ITEM_ACTIVE] + L" / 排队 " + next.values[ITEM_WAITING];
            if (!config.agent.empty()) next.tooltip += L" · 筛选 " + magpie::Wide(config.agent);
            if (!live.empty()) {
                next.tooltip += L"\n当前：" + next.values[ITEM_MODEL] + L" · " + next.values[ITEM_PROVIDER] +
                    L" · " + next.values[ITEM_GROUP] + L" · " + next.values[ITEM_AGENT];
            } else if (!history_.empty()) {
                next.tooltip += L"\n最近：" + next.values[ITEM_MODEL] + L" · " + next.values[ITEM_PROVIDER] +
                    L" · " + next.values[ITEM_GROUP] + L" · " + next.values[ITEM_AGENT];
            } else {
                next.tooltip += L"\n暂无网关请求";
            }
            next.tooltip += L"\n速度：TPS " + next.values[ITEM_SPEED] +
                (speed.samples ? L"（" + std::to_wstring(speed.samples) + L" 条）" : L"") +
                L" · TOTAL " + next.values[ITEM_THROUGHPUT] + L" · 首字 " + next.values[ITEM_LATENCY];
            if (!quota.detail.empty()) next.tooltip += L"\n" + CompactQuotaDetail(quota.detail);
            if (quota.hasSpent || !usageDetail_.empty()) {
                next.tooltip += L"\n用量：";
                if (quota.hasSpent) next.tooltip += L"上游 " + upstreamCost;
                if (quota.hasSpent && !usageDetail_.empty()) next.tooltip += L" · ";
                if (!usageDetail_.empty()) next.tooltip += L"今日 " + usageDetail_;
            }
            if (!live.empty()) {
                next.tooltip += L"\n进行中：";
                for (size_t index = 0; index < live.size() && index < 3; ++index)
                    next.tooltip += L"\n  - " + RouteSummaryLine(live[index]);
                if (live.size() > 3)
                    next.tooltip += L"\n  … 等共 " + std::to_wstring(live.size()) + L" 条";
            }
            if (!concurrencyError.empty()) next.tooltip += L"\n并发失败：" + concurrencyError;
            if (!historyError_.empty()) next.tooltip += L"\n历史失败：" + historyError_;
            if (!quota.error.empty()) next.tooltip += L"\n额度失败：" + quota.error;
            if (!usageError_.empty()) next.tooltip += L"\n用量失败：" + usageError_;
        } catch (const std::exception& error) {
            next = Display();
            next.values.fill(L"-");
            next.values[ITEM_STATUS] = L"OFFLINE";
            next.tooltip = L"Magpie 连接失败：" + magpie::Wide(error.what()) + L"\n请检查 Magpie 是否运行、端口是否正确，以及版本是否支持路由事件接口。";
            historyAt_ = quotaAt_ = usageAt_ = 0;
            throughput_ = {};
            ResetQuota();
        } catch (...) {
            next.values.fill(L"-");
            next.values[ITEM_STATUS] = L"OFFLINE";
            throughput_ = {};
            ResetQuota();
        }
        try {
            std::lock_guard<std::mutex> lock(mutex_);
            display_ = std::move(next);
        } catch (...) {}
        nextPoll_ = GetTickCount64() + interval;
        busy_ = false;
    }
    std::array<Item, ITEM_COUNT> items_;
    mutable std::mutex mutex_;
    std::wstring configPath_;
    Config cachedConfig_;
    bool configLoaded_ = false;
    std::wstring configLoadedPath_;
    FILETIME configMtime_{};
    Display display_;
    std::vector<magpie::Route> history_;
    magpie::Throughput throughput_;
    std::wstring historyError_, usageCost_ = L"-", usageTokens_ = L"-", usageDetail_, usageError_;
    QuotaSnapshot quota_;
    double cnyRate_ = 0.0;
    ULONGLONG historyAt_ = 0, quotaAt_ = 0, usageAt_ = 0;
    std::atomic<bool> busy_{false};
    std::atomic<bool> quotaBusy_{false};
    std::atomic<unsigned short> quotaPort_{3425};
    std::atomic<unsigned> quotaEpoch_{0};
    std::atomic<bool> reload_{false};
    std::atomic<ULONGLONG> nextPoll_{0};
    std::array<std::atomic<unsigned>, ITEM_COUNT> characters_;
};

const wchar_t* Item::GetItemValueText() const
{
    thread_local std::wstring buffer;
    buffer = plugin_.ReadDisplay().values[type_];
    const size_t maximum = plugin_.MaxCharacters(type_);
    if (buffer.size() > maximum) {
        size_t keep = maximum > 1 ? maximum - 1 : 1;
        if (keep > 1 && buffer[keep - 1] >= 0xD800 && buffer[keep - 1] <= 0xDBFF) --keep;
        buffer.resize(keep);
        if (maximum > 1) buffer += L'…';
    }
    return buffer.c_str();
}

const wchar_t* Item::GetItemValueSampleText() const
{
    thread_local std::wstring sample;
    sample.assign(plugin_.MaxCharacters(type_), specs[type_].sample);
    return sample.c_str();
}
}

extern "C" __declspec(dllexport) ITMPlugin* TMPluginGetInstance()
{
    static Plugin plugin;
    return &plugin;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) moduleHandle = instance;
    return TRUE;
}
