#pragma once
#include <mutex>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace kestrel {

using Clock     = std::chrono::steady_clock;
using TimePoint = std::chrono::time_point<Clock>;
using Millis    = std::chrono::milliseconds;

// ── Value types supported by the store ───────────────────────────────────────
using StringVal = std::string;
using ListVal   = std::deque<std::string>;

struct StoreEntry {
    std::variant<StringVal, ListVal> value;
    std::optional<TimePoint>         expiry;

    bool isExpired() const noexcept {
        return expiry.has_value() && Clock::now() >= *expiry;
    }
    bool isString() const noexcept { return std::holds_alternative<StringVal>(value); }
    bool isList()   const noexcept { return std::holds_alternative<ListVal>(value);   }
};

// ── Error tag returned by type-mismatch commands ──────────────────────────────
struct TypeError {};
// ── Tag for "key did not exist" paths ─────────────────────────────────────────
struct NotFound {};

// ── Main store ────────────────────────────────────────────────────────────────
// Thread-safe via std::shared_mutex (SWMR).
// Phase 2 upgrade path: replace _map + _mu with a lock-free concurrent
// hash table (e.g. libcuckoo or a custom open-addressing CAS table).
class Store {
  public:
    Store()  = default;
    ~Store() = default;

    // Non-copyable
    Store(const Store&)            = delete;
    Store& operator=(const Store&) = delete;

    // ── String commands ───────────────────────────────────────────────────────
    std::optional<std::string>                 get(const std::string& key);
    bool                                       set(const std::string& key, std::string value,
                                                   std::optional<Millis> px = {},
                                                   bool nx = false, bool xx = false);
    std::optional<std::string>                 getset(const std::string& key, std::string value);
    int64_t                                    del(const std::vector<std::string>& keys);
    int64_t                                    exists(const std::vector<std::string>& keys);
    std::variant<int64_t, TypeError, NotFound> incr(const std::string& key, int64_t by = 1);
    std::variant<int64_t, TypeError, NotFound> decr(const std::string& key, int64_t by = 1);
    std::variant<int64_t, TypeError>           append(const std::string& key, const std::string& val);
    std::variant<int64_t, TypeError>           strlen(const std::string& key);
    std::vector<std::optional<std::string>>    mget(const std::vector<std::string>& keys);
    int64_t                                    mset(const std::vector<std::pair<std::string,std::string>>& pairs);

    // ── TTL commands ──────────────────────────────────────────────────────────
    int  expire(const std::string& key, Millis ms);  // 1=ok 0=no key
    int  persist(const std::string& key);
    // Returns ms remaining, -1=no expiry, -2=not found
    int64_t pttl(const std::string& key);
    int64_t ttl(const std::string& key);

    // ── List commands ─────────────────────────────────────────────────────────
    std::variant<int64_t, TypeError>                lpush(const std::string& key,
                                                          const std::vector<std::string>& vals);
    std::variant<int64_t, TypeError>                rpush(const std::string& key,
                                                          const std::vector<std::string>& vals);
    std::variant<std::optional<std::string>, TypeError> lpop(const std::string& key);
    std::variant<std::optional<std::string>, TypeError> rpop(const std::string& key);
    std::variant<std::vector<std::string>, TypeError>   lrange(const std::string& key,
                                                               int64_t start, int64_t stop);
    std::variant<int64_t, TypeError>                llen(const std::string& key);

    // ── Utility ───────────────────────────────────────────────────────────────
    size_t      dbsize();
    void        flushall();
    std::string info();

    // Background expiry sweep — call from a dedicated thread
    size_t cleanupExpired();

    // ── Stats (lock-free) ─────────────────────────────────────────────────────
    int64_t totalOps()    const noexcept { return _total_ops.load(std::memory_order_relaxed); }
    int64_t totalHits()   const noexcept { return _hits.load(std::memory_order_relaxed); }
    int64_t totalMisses() const noexcept { return _misses.load(std::memory_order_relaxed); }

  private:
    std::unordered_map<std::string, StoreEntry> _map;
    mutable std::shared_mutex                   _mu;

    // Lockless stats (written from many threads)
    std::atomic<int64_t> _total_ops{0};
    std::atomic<int64_t> _hits{0};
    std::atomic<int64_t> _misses{0};

    // ── Internals (caller must hold appropriate lock) ─────────────────────────
    StoreEntry*       getEntryW(const std::string& key); // unique lock
    const StoreEntry* getEntryR(const std::string& key) const; // shared lock

    std::variant<int64_t, TypeError, NotFound>
        incrby_impl(
                    const std::string& key, int64_t by);
};

} // namespace kestrel
