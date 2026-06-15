#pragma once
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace kestrel {

class Store;

// ── CommandDispatcher ─────────────────────────────────────────────────────────
// Parses the command name from a RESP array, looks it up in a static
// dispatch table, validates arity, and executes.
// Returns a serialised RESP response string ready to write to the socket.
class CommandDispatcher {
  public:
    CommandDispatcher();

    // argv[0] = command name (uppercase), argv[1..n] = args
    std::string dispatch(const std::vector<std::string>& argv, Store& store);

  private:
    struct Cmd {
        std::function<std::string(const std::vector<std::string>&, Store&)> fn;
        int  arity;   // exact argc required; negative = minimum (e.g. -3 means >= 3)
        const char* usage;
    };

    std::unordered_map<std::string, Cmd> _table;

    void registerAll();

    // ── Handlers ─────────────────────────────────────────────────────────────
    // (static so they can be registered as plain lambdas without capturing `this`)
    static std::string cmdPing   (const std::vector<std::string>& a, Store& s);
    static std::string cmdEcho   (const std::vector<std::string>& a, Store& s);
    static std::string cmdGet    (const std::vector<std::string>& a, Store& s);
    static std::string cmdSet    (const std::vector<std::string>& a, Store& s);
    static std::string cmdGetset (const std::vector<std::string>& a, Store& s);
    static std::string cmdMget   (const std::vector<std::string>& a, Store& s);
    static std::string cmdMset   (const std::vector<std::string>& a, Store& s);
    static std::string cmdDel    (const std::vector<std::string>& a, Store& s);
    static std::string cmdExists (const std::vector<std::string>& a, Store& s);
    static std::string cmdIncr   (const std::vector<std::string>& a, Store& s);
    static std::string cmdIncrby (const std::vector<std::string>& a, Store& s);
    static std::string cmdDecr   (const std::vector<std::string>& a, Store& s);
    static std::string cmdDecrby (const std::vector<std::string>& a, Store& s);
    static std::string cmdAppend (const std::vector<std::string>& a, Store& s);
    static std::string cmdStrlen (const std::vector<std::string>& a, Store& s);
    static std::string cmdExpire (const std::vector<std::string>& a, Store& s);
    static std::string cmdPexpire(const std::vector<std::string>& a, Store& s);
    static std::string cmdTtl    (const std::vector<std::string>& a, Store& s);
    static std::string cmdPttl   (const std::vector<std::string>& a, Store& s);
    static std::string cmdPersist(const std::vector<std::string>& a, Store& s);
    static std::string cmdLpush  (const std::vector<std::string>& a, Store& s);
    static std::string cmdRpush  (const std::vector<std::string>& a, Store& s);
    static std::string cmdLpop   (const std::vector<std::string>& a, Store& s);
    static std::string cmdRpop   (const std::vector<std::string>& a, Store& s);
    static std::string cmdLrange (const std::vector<std::string>& a, Store& s);
    static std::string cmdLlen   (const std::vector<std::string>& a, Store& s);
    static std::string cmdDbsize (const std::vector<std::string>& a, Store& s);
    static std::string cmdFlushall(const std::vector<std::string>& a, Store& s);
    static std::string cmdInfo   (const std::vector<std::string>& a, Store& s);
    static std::string cmdSelect (const std::vector<std::string>& a, Store& s);
    static std::string cmdCommand(const std::vector<std::string>& a, Store& s);
};

} // namespace kestrel
