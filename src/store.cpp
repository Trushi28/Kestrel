#include "kestrel/store.hpp"
#include <algorithm>
#include <charconv>
#include <format>
#include <limits>
#include <sstream>

namespace kestrel {

// ── Internal helpers ──────────────────────────────────────────────────────────

StoreEntry* Store::getEntryW(const std::string& key) {
    auto it = _map.find(key);
    if (it == _map.end()) return nullptr;
    if (it->second.isExpired()) {
        _map.erase(it);
        return nullptr;
    }
    return &it->second;
}

const StoreEntry* Store::getEntryR(const std::string& key) const {
    auto it = _map.find(key);
    if (it == _map.end()) return nullptr;
    if (it->second.isExpired()) return nullptr;
    return &it->second;
}

// ── String commands ───────────────────────────────────────────────────────────

std::optional<std::string> Store::get(const std::string& key) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::shared_lock lk(_mu);
    const auto* e = getEntryR(key);
    if (!e || !e->isString()) {
        _misses.fetch_add(1, std::memory_order_relaxed);
        return std::nullopt;
    }
    _hits.fetch_add(1, std::memory_order_relaxed);
    return std::get<StringVal>(e->value);
}

bool Store::set(const std::string& key, std::string value,
                std::optional<Millis> px, bool nx, bool xx) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);

    bool exists = (_map.count(key) && !_map.at(key).isExpired());
    if (nx && exists)  return false;  // NX: set only if NOT exists
    if (xx && !exists) return false;  // XX: set only if exists

    StoreEntry e;
    e.value = std::move(value);
    if (px) e.expiry = Clock::now() + *px;
    _map[key] = std::move(e);
    return true;
}

std::optional<std::string> Store::getset(const std::string& key, std::string value) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);
    std::optional<std::string> old;
    if (auto it = _map.find(key); it != _map.end() && !it->second.isExpired()) {
        if (it->second.isString())
            old = std::get<StringVal>(it->second.value);
    }
    StoreEntry e;
    e.value = std::move(value);
    _map[key] = std::move(e);
    return old;
}

int64_t Store::del(const std::vector<std::string>& keys) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);
    int64_t removed = 0;
    for (const auto& k : keys) removed += _map.erase(k);
    return removed;
}

int64_t Store::exists(const std::vector<std::string>& keys) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::shared_lock lk(_mu);
    int64_t count = 0;
    for (const auto& k : keys) {
        const auto* e = getEntryR(k);
        if (e) ++count;
    }
    return count;
}

std::variant<int64_t, TypeError, NotFound>
Store::incrby_impl(
                   const std::string& key, int64_t by) {
    auto it = _map.find(key);
    int64_t current = 0;
    if (it != _map.end() && !it->second.isExpired()) {
        if (!it->second.isString()) return TypeError{};
        const auto& sv = std::get<StringVal>(it->second.value);
        auto [p, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), current);
        if (ec != std::errc{}) return TypeError{};
    }
    // overflow check
    if ((by > 0 && current > std::numeric_limits<int64_t>::max() - by) ||
        (by < 0 && current < std::numeric_limits<int64_t>::min() - by))
        return TypeError{};
    current += by;
    _map[key].value = std::to_string(current);
    _map[key].expiry.reset();
    return current;
}

std::variant<int64_t, TypeError, NotFound> Store::incr(const std::string& key, int64_t by) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);
    return incrby_impl(key, by);
}

std::variant<int64_t, TypeError, NotFound> Store::decr(const std::string& key, int64_t by) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);
    return incrby_impl(key, -by);
}

std::variant<int64_t, TypeError> Store::append(const std::string& key,
                                                const std::string& val) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);
    auto& e = _map[key];
    if (!e.isString() && _map.count(key)) return TypeError{};
    if (!e.isString()) e.value = StringVal{};
    auto& s = std::get<StringVal>(e.value);
    s += val;
    return static_cast<int64_t>(s.size());
}

std::variant<int64_t, TypeError> Store::strlen(const std::string& key) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::shared_lock lk(_mu);
    const auto* e = getEntryR(key);
    if (!e) return int64_t{0};
    if (!e->isString()) return TypeError{};
    return static_cast<int64_t>(std::get<StringVal>(e->value).size());
}

std::vector<std::optional<std::string>>
Store::mget(const std::vector<std::string>& keys) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::shared_lock lk(_mu);
    std::vector<std::optional<std::string>> out;
    out.reserve(keys.size());
    for (const auto& k : keys) {
        const auto* e = getEntryR(k);
        if (e && e->isString())
            out.emplace_back(std::get<StringVal>(e->value));
        else
            out.emplace_back(std::nullopt);
    }
    return out;
}

int64_t Store::mset(const std::vector<std::pair<std::string, std::string>>& pairs) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);
    for (const auto& [k, v] : pairs) {
        _map[k].value = v;
        _map[k].expiry.reset();
    }
    return static_cast<int64_t>(pairs.size());
}

// ── TTL commands ──────────────────────────────────────────────────────────────

int Store::expire(const std::string& key, Millis ms) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);
    auto* e = getEntryW(key);
    if (!e) return 0;
    e->expiry = Clock::now() + ms;
    return 1;
}

int Store::persist(const std::string& key) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);
    auto* e = getEntryW(key);
    if (!e || !e->expiry) return 0;
    e->expiry.reset();
    return 1;
}

int64_t Store::pttl(const std::string& key) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::shared_lock lk(_mu);
    const auto* e = getEntryR(key);
    if (!e) return -2;
    if (!e->expiry) return -1;
    auto remaining = std::chrono::duration_cast<Millis>(*e->expiry - Clock::now());
    return remaining.count() > 0 ? remaining.count() : 0;
}

int64_t Store::ttl(const std::string& key) {
    int64_t ms = pttl(key);
    if (ms < 0) return ms;
    return ms / 1000;
}

// ── List commands ─────────────────────────────────────────────────────────────

std::variant<int64_t, TypeError>
Store::lpush(const std::string& key, const std::vector<std::string>& vals) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);
    auto& e = _map[key];
    if (_map.count(key) > 1 && !e.isList()) return TypeError{};
    if (!e.isList()) e.value = ListVal{};
    auto& lst = std::get<ListVal>(e.value);
    for (const auto& v : vals) lst.push_front(v);
    return static_cast<int64_t>(lst.size());
}

std::variant<int64_t, TypeError>
Store::rpush(const std::string& key, const std::vector<std::string>& vals) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);
    auto& e = _map[key];
    if (_map.count(key) > 1 && !e.isList()) return TypeError{};
    if (!e.isList()) e.value = ListVal{};
    auto& lst = std::get<ListVal>(e.value);
    for (const auto& v : vals) lst.push_back(v);
    return static_cast<int64_t>(lst.size());
}

std::variant<std::optional<std::string>, TypeError> Store::lpop(const std::string& key) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);
    auto* e = getEntryW(key);
    if (!e) return std::optional<std::string>{std::nullopt};
    if (!e->isList()) return TypeError{};
    auto& lst = std::get<ListVal>(e->value);
    if (lst.empty()) return std::optional<std::string>{std::nullopt};
    auto val = std::move(lst.front()); lst.pop_front();
    if (lst.empty()) _map.erase(key);
    return std::optional<std::string>{std::move(val)};
}

std::variant<std::optional<std::string>, TypeError> Store::rpop(const std::string& key) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lk(_mu);
    auto* e = getEntryW(key);
    if (!e) return std::optional<std::string>{std::nullopt};
    if (!e->isList()) return TypeError{};
    auto& lst = std::get<ListVal>(e->value);
    if (lst.empty()) return std::optional<std::string>{std::nullopt};
    auto val = std::move(lst.back()); lst.pop_back();
    if (lst.empty()) _map.erase(key);
    return std::optional<std::string>{std::move(val)};
}

std::variant<std::vector<std::string>, TypeError>
Store::lrange(const std::string& key, int64_t start, int64_t stop) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::shared_lock lk(_mu);
    const auto* e = getEntryR(key);
    if (!e) return std::vector<std::string>{};
    if (!e->isList()) return TypeError{};
    const auto& lst = std::get<ListVal>(e->value);
    int64_t len = static_cast<int64_t>(lst.size());
    if (start < 0) start = std::max(len + start, int64_t{0});
    if (stop  < 0) stop  = len + stop;
    stop = std::min(stop, len - 1);
    if (start > stop) return std::vector<std::string>{};
    return std::vector<std::string>(lst.begin() + start, lst.begin() + stop + 1);
}

std::variant<int64_t, TypeError> Store::llen(const std::string& key) {
    _total_ops.fetch_add(1, std::memory_order_relaxed);
    std::shared_lock lk(_mu);
    const auto* e = getEntryR(key);
    if (!e) return int64_t{0};
    if (!e->isList()) return TypeError{};
    return static_cast<int64_t>(std::get<ListVal>(e->value).size());
}

// ── Utility ───────────────────────────────────────────────────────────────────

size_t Store::dbsize() {
    std::shared_lock lk(_mu);
    return _map.size();
}

void Store::flushall() {
    std::unique_lock lk(_mu);
    _map.clear();
    _hits.store(0);
    _misses.store(0);
    _total_ops.store(0);
}

size_t Store::cleanupExpired() {
    std::unique_lock lk(_mu);
    size_t removed = 0;
    for (auto it = _map.begin(); it != _map.end(); ) {
        if (it->second.isExpired()) { it = _map.erase(it); ++removed; }
        else ++it;
    }
    return removed;
}

std::string Store::info() {
    std::shared_lock lk(_mu);
    size_t keys = _map.size();
    lk.unlock();
    int64_t ops    = _total_ops.load(std::memory_order_relaxed);
    int64_t hits   = _hits.load(std::memory_order_relaxed);
    int64_t misses = _misses.load(std::memory_order_relaxed);
    double  ratio  = ops > 0 ? (double)hits / ops * 100.0 : 0.0;

    return std::format(
        "# Server\r\n"
        "kestrel_version:0.1.0\r\n"
        "# Stats\r\n"
        "total_commands_processed:{}\r\n"
        "keyspace_hits:{}\r\n"
        "keyspace_misses:{}\r\n"
        "hit_rate:{:.2f}%\r\n"
        "# Keyspace\r\n"
        "keys:{}\r\n",
        ops, hits, misses, ratio, keys
    );
}

} // namespace kestrel
