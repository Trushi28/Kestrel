#include "kestrel/command.hpp"
#include "kestrel/resp.hpp"
#include "kestrel/store.hpp"
#include <algorithm>
#include <charconv>
#include <format>
#include <ranges>
#include <stdexcept>

namespace kestrel {

// ── Helpers ───────────────────────────────────────────────────────────────────

static std::string toUpper(std::string s) {
    std::ranges::transform(s, s.begin(), ::toupper);
    return s;
}

static bool parseInt64(const std::string& s, int64_t& out) {
    auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && p == s.data() + s.size();
}

static std::string wrongArity(const std::string& cmd) {
    return resp::error("ERR wrong number of arguments for '" + cmd + "' command");
}

// ── Constructor ───────────────────────────────────────────────────────────────

CommandDispatcher::CommandDispatcher() { registerAll(); }

// ── Dispatch ──────────────────────────────────────────────────────────────────

std::string CommandDispatcher::dispatch(const std::vector<std::string>& argv,
                                        Store& store) {
    if (argv.empty()) return resp::error("ERR empty command");

    const std::string cmdName = toUpper(argv[0]);
    auto it = _table.find(cmdName);
    if (it == _table.end())
        return resp::error(std::format("ERR unknown command '{}', try COMMAND COUNT", argv[0]));

    const Cmd& cmd = it->second;
    int argc = static_cast<int>(argv.size());
    bool arityOk = (cmd.arity > 0)
                   ? (argc == cmd.arity)
                   : (argc >= -cmd.arity);
    if (!arityOk) return wrongArity(argv[0]);

    try {
        return cmd.fn(argv, store);
    } catch (const std::exception& ex) {
        return resp::error(std::string("ERR ") + ex.what());
    }
}

// ── Registration ─────────────────────────────────────────────────────────────

void CommandDispatcher::registerAll() {
    //         name          handler           arity  usage
    _table["PING"]     = {cmdPing,    -1, "PING [message]"};
    _table["ECHO"]     = {cmdEcho,     2, "ECHO message"};
    _table["GET"]      = {cmdGet,      2, "GET key"};
    _table["SET"]      = {cmdSet,     -3, "SET key value [EX s] [PX ms] [NX|XX]"};
    _table["GETSET"]   = {cmdGetset,   3, "GETSET key value"};
    _table["MGET"]     = {cmdMget,    -2, "MGET key [key ...]"};
    _table["MSET"]     = {cmdMset,    -3, "MSET key value [key value ...]"};
    _table["DEL"]      = {cmdDel,     -2, "DEL key [key ...]"};
    _table["EXISTS"]   = {cmdExists,  -2, "EXISTS key [key ...]"};
    _table["INCR"]     = {cmdIncr,     2, "INCR key"};
    _table["INCRBY"]   = {cmdIncrby,   3, "INCRBY key increment"};
    _table["DECR"]     = {cmdDecr,     2, "DECR key"};
    _table["DECRBY"]   = {cmdDecrby,   3, "DECRBY key decrement"};
    _table["APPEND"]   = {cmdAppend,   3, "APPEND key value"};
    _table["STRLEN"]   = {cmdStrlen,   2, "STRLEN key"};
    _table["EXPIRE"]   = {cmdExpire,   3, "EXPIRE key seconds"};
    _table["PEXPIRE"]  = {cmdPexpire,  3, "PEXPIRE key milliseconds"};
    _table["TTL"]      = {cmdTtl,      2, "TTL key"};
    _table["PTTL"]     = {cmdPttl,     2, "PTTL key"};
    _table["PERSIST"]  = {cmdPersist,  2, "PERSIST key"};
    _table["LPUSH"]    = {cmdLpush,   -3, "LPUSH key value [value ...]"};
    _table["RPUSH"]    = {cmdRpush,   -3, "RPUSH key value [value ...]"};
    _table["LPOP"]     = {cmdLpop,     2, "LPOP key"};
    _table["RPOP"]     = {cmdRpop,     2, "RPOP key"};
    _table["LRANGE"]   = {cmdLrange,   4, "LRANGE key start stop"};
    _table["LLEN"]     = {cmdLlen,     2, "LLEN key"};
    _table["DBSIZE"]   = {cmdDbsize,   1, "DBSIZE"};
    _table["FLUSHALL"] = {cmdFlushall,-1, "FLUSHALL"};
    _table["INFO"]     = {cmdInfo,    -1, "INFO [section]"};
    _table["SELECT"]   = {cmdSelect,   2, "SELECT index"};
    _table["COMMAND"]  = {cmdCommand, -1, "COMMAND [COUNT]"};
    _table["QUIT"]     = {[](auto&, auto&){ return resp::simple("OK"); }, 1, "QUIT"};
}

// ── Handlers ─────────────────────────────────────────────────────────────────

std::string CommandDispatcher::cmdPing(const std::vector<std::string>& a, Store&) {
    return a.size() == 1 ? resp::pong() : resp::bulk(a[1]);
}

std::string CommandDispatcher::cmdEcho(const std::vector<std::string>& a, Store&) {
    return resp::bulk(a[1]);
}

std::string CommandDispatcher::cmdGet(const std::vector<std::string>& a, Store& s) {
    auto val = s.get(a[1]);
    return val ? resp::bulk(*val) : resp::null_bulk();
}

std::string CommandDispatcher::cmdSet(const std::vector<std::string>& a, Store& s) {
    std::optional<Millis> px;
    bool nx = false, xx = false;
    for (size_t i = 3; i < a.size(); ++i) {
        std::string opt = toUpper(a[i]);
        if (opt == "NX") { nx = true; }
        else if (opt == "XX") { xx = true; }
        else if (opt == "EX" && i + 1 < a.size()) {
            int64_t secs{}; if (!parseInt64(a[++i], secs)) return resp::error("ERR invalid expire time");
            px = std::chrono::seconds(secs);
        }
        else if (opt == "PX" && i + 1 < a.size()) {
            int64_t ms{}; if (!parseInt64(a[++i], ms)) return resp::error("ERR invalid expire time");
            px = Millis(ms);
        }
    }
    return s.set(a[1], a[2], px, nx, xx) ? resp::ok() : resp::null_bulk();
}

std::string CommandDispatcher::cmdGetset(const std::vector<std::string>& a, Store& s) {
    auto old = s.getset(a[1], a[2]);
    return old ? resp::bulk(*old) : resp::null_bulk();
}

std::string CommandDispatcher::cmdMget(const std::vector<std::string>& a, Store& s) {
    std::vector<std::string> keys(a.begin() + 1, a.end());
    return resp::array_of_opt(s.mget(keys));
}

std::string CommandDispatcher::cmdMset(const std::vector<std::string>& a, Store& s) {
    if (a.size() % 2 == 0) return resp::error("ERR wrong number of arguments for MSET");
    std::vector<std::pair<std::string, std::string>> pairs;
    for (size_t i = 1; i < a.size(); i += 2)
        pairs.emplace_back(a[i], a[i + 1]);
    s.mset(pairs);
    return resp::ok();
}

std::string CommandDispatcher::cmdDel(const std::vector<std::string>& a, Store& s) {
    std::vector<std::string> keys(a.begin() + 1, a.end());
    return resp::integer(s.del(keys));
}

std::string CommandDispatcher::cmdExists(const std::vector<std::string>& a, Store& s) {
    std::vector<std::string> keys(a.begin() + 1, a.end());
    return resp::integer(s.exists(keys));
}

std::string CommandDispatcher::cmdIncr(const std::vector<std::string>& a, Store& s) {
    return std::visit([](auto&& r) -> std::string {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, int64_t>)   return resp::integer(r);
        if constexpr (std::is_same_v<T, TypeError>)  return resp::error("ERR value is not an integer or out of range");
        if constexpr (std::is_same_v<T, NotFound>)   return resp::integer(1);
        return resp::error("ERR");
    }, s.incr(a[1]));
}

std::string CommandDispatcher::cmdIncrby(const std::vector<std::string>& a, Store& s) {
    int64_t by{};
    if (!parseInt64(a[2], by)) return resp::error("ERR value is not an integer");
    return std::visit([](auto&& r) -> std::string {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, int64_t>)  return resp::integer(r);
        return resp::error("ERR value is not an integer or out of range");
    }, s.incr(a[1], by));
}

std::string CommandDispatcher::cmdDecr(const std::vector<std::string>& a, Store& s) {
    return std::visit([](auto&& r) -> std::string {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, int64_t>)   return resp::integer(r);
        if constexpr (std::is_same_v<T, TypeError>)  return resp::error("ERR value is not an integer or out of range");
        if constexpr (std::is_same_v<T, NotFound>)   return resp::integer(-1);
        return resp::error("ERR");
    }, s.decr(a[1]));
}

std::string CommandDispatcher::cmdDecrby(const std::vector<std::string>& a, Store& s) {
    int64_t by{};
    if (!parseInt64(a[2], by)) return resp::error("ERR value is not an integer");
    return std::visit([](auto&& r) -> std::string {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, int64_t>)  return resp::integer(r);
        return resp::error("ERR value is not an integer or out of range");
    }, s.decr(a[1], by));
}

std::string CommandDispatcher::cmdAppend(const std::vector<std::string>& a, Store& s) {
    return std::visit([](auto&& r) -> std::string {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, int64_t>) return resp::integer(r);
        return resp::error("WRONGTYPE Operation against a key holding the wrong kind of value");
    }, s.append(a[1], a[2]));
}

std::string CommandDispatcher::cmdStrlen(const std::vector<std::string>& a, Store& s) {
    return std::visit([](auto&& r) -> std::string {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, int64_t>) return resp::integer(r);
        return resp::error("WRONGTYPE Operation against a key holding the wrong kind of value");
    }, s.strlen(a[1]));
}

std::string CommandDispatcher::cmdExpire(const std::vector<std::string>& a, Store& s) {
    int64_t secs{};
    if (!parseInt64(a[2], secs)) return resp::error("ERR value is not an integer");
    return resp::integer(s.expire(a[1], std::chrono::seconds(secs)));
}

std::string CommandDispatcher::cmdPexpire(const std::vector<std::string>& a, Store& s) {
    int64_t ms{};
    if (!parseInt64(a[2], ms)) return resp::error("ERR value is not an integer");
    return resp::integer(s.expire(a[1], Millis(ms)));
}

std::string CommandDispatcher::cmdTtl(const std::vector<std::string>& a, Store& s) {
    return resp::integer(s.ttl(a[1]));
}

std::string CommandDispatcher::cmdPttl(const std::vector<std::string>& a, Store& s) {
    return resp::integer(s.pttl(a[1]));
}

std::string CommandDispatcher::cmdPersist(const std::vector<std::string>& a, Store& s) {
    return resp::integer(s.persist(a[1]));
}

std::string CommandDispatcher::cmdLpush(const std::vector<std::string>& a, Store& s) {
    std::vector<std::string> vals(a.begin() + 2, a.end());
    return std::visit([](auto&& r) -> std::string {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, int64_t>) return resp::integer(r);
        return resp::error("WRONGTYPE Operation against a key holding the wrong kind of value");
    }, s.lpush(a[1], vals));
}

std::string CommandDispatcher::cmdRpush(const std::vector<std::string>& a, Store& s) {
    std::vector<std::string> vals(a.begin() + 2, a.end());
    return std::visit([](auto&& r) -> std::string {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, int64_t>) return resp::integer(r);
        return resp::error("WRONGTYPE Operation against a key holding the wrong kind of value");
    }, s.rpush(a[1], vals));
}

std::string CommandDispatcher::cmdLpop(const std::vector<std::string>& a, Store& s) {
    return std::visit([](auto&& r) -> std::string {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, std::optional<std::string>>)
            return r ? resp::bulk(*r) : resp::null_bulk();
        return resp::error("WRONGTYPE Operation against a key holding the wrong kind of value");
    }, s.lpop(a[1]));
}

std::string CommandDispatcher::cmdRpop(const std::vector<std::string>& a, Store& s) {
    return std::visit([](auto&& r) -> std::string {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, std::optional<std::string>>)
            return r ? resp::bulk(*r) : resp::null_bulk();
        return resp::error("WRONGTYPE Operation against a key holding the wrong kind of value");
    }, s.rpop(a[1]));
}

std::string CommandDispatcher::cmdLrange(const std::vector<std::string>& a, Store& s) {
    int64_t start{}, stop{};
    if (!parseInt64(a[2], start) || !parseInt64(a[3], stop))
        return resp::error("ERR value is not an integer");
    return std::visit([](auto&& r) -> std::string {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, std::vector<std::string>>)
            return resp::array_of_bulk(r);
        return resp::error("WRONGTYPE Operation against a key holding the wrong kind of value");
    }, s.lrange(a[1], start, stop));
}

std::string CommandDispatcher::cmdLlen(const std::vector<std::string>& a, Store& s) {
    return std::visit([](auto&& r) -> std::string {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, int64_t>) return resp::integer(r);
        return resp::error("WRONGTYPE Operation against a key holding the wrong kind of value");
    }, s.llen(a[1]));
}

std::string CommandDispatcher::cmdDbsize(const std::vector<std::string>&, Store& s) {
    return resp::integer(static_cast<int64_t>(s.dbsize()));
}

std::string CommandDispatcher::cmdFlushall(const std::vector<std::string>&, Store& s) {
    s.flushall();
    return resp::ok();
}

std::string CommandDispatcher::cmdInfo(const std::vector<std::string>&, Store& s) {
    return resp::bulk(s.info());
}

std::string CommandDispatcher::cmdSelect(const std::vector<std::string>& a, Store&) {
    // Only db 0 supported — match Redis behaviour for compatibility
    int64_t db{};
    if (!parseInt64(a[1], db)) return resp::error("ERR value is not an integer");
    if (db != 0) return resp::error("ERR DB index is out of range");
    return resp::ok();
}

std::string CommandDispatcher::cmdCommand(const std::vector<std::string>& a, Store&) {
    if (a.size() >= 2 && toUpper(a[1]) == "COUNT")
        return resp::integer(31);
    return resp::ok(); // Minimal COMMAND response — extend as needed
}

} // namespace kestrel
