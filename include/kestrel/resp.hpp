#pragma once
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace kestrel {

// ── Exception ────────────────────────────────────────────────────────────────
class ProtocolError : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

// ── Value ─────────────────────────────────────────────────────────────────────
// Represents any parsed RESP value.  Nested arrays are supported via the
// recursive `array` field — no heap-allocated variant magic needed.
struct RespValue {
    enum class Type { Null, Error, Integer, Simple, Bulk, Array };

    Type                   type{Type::Null};
    std::string            str;
    int64_t                integer{0};
    std::vector<RespValue> array;

    // ── Factory helpers ───────────────────────────────────────────────────────
    static RespValue null()                         { RespValue v; v.type = Type::Null;    return v; }
    static RespValue error(std::string s)           { RespValue v; v.type = Type::Error;   v.str = std::move(s); return v; }
    static RespValue simple(std::string s)          { RespValue v; v.type = Type::Simple;  v.str = std::move(s); return v; }
    static RespValue bulk(std::string s)            { RespValue v; v.type = Type::Bulk;    v.str = std::move(s); return v; }
    static RespValue integer_val(int64_t i)         { RespValue v; v.type = Type::Integer; v.integer = i;        return v; }
    static RespValue arr(std::vector<RespValue> a)  { RespValue v; v.type = Type::Array;   v.array = std::move(a); return v; }

    bool isNull()    const noexcept { return type == Type::Null;    }
    bool isError()   const noexcept { return type == Type::Error;   }
    bool isArray()   const noexcept { return type == Type::Array;   }
    bool isBulk()    const noexcept { return type == Type::Bulk;    }
};

// ── Incremental parser ────────────────────────────────────────────────────────
// feed() accumulates bytes from the network.
// next() returns a fully-parsed value when one is available, or nullopt if
// more bytes are needed.  Throws ProtocolError on malformed input.
class RespParser {
  public:
    void feed(const char* data, size_t len);
    void feed(std::string_view sv) { feed(sv.data(), sv.size()); }

    std::optional<RespValue> next();

  private:
    std::string _buf;
    size_t      _pos{0};

    std::optional<RespValue> tryParse();
    std::optional<RespValue> parseOne();
    std::optional<RespValue> parseSimple();
    std::optional<RespValue> parseError();
    std::optional<RespValue> parseInt();
    std::optional<RespValue> parseBulk();
    std::optional<RespValue> parseArray();

    // Returns the CRLF-terminated line starting at _pos (not including \r\n),
    // advances _pos past the \r\n.  Returns nullopt if incomplete.
    std::optional<std::string_view> readLine();

    static bool parseInt64(std::string_view sv, int64_t& out) noexcept;
};

// ── Encoder helpers ───────────────────────────────────────────────────────────
// All functions return a fully serialised RESP wire string.
namespace resp {
    std::string ok();
    std::string null_bulk();
    std::string null_array();
    std::string pong();
    std::string error(std::string_view msg);
    std::string simple(std::string_view s);
    std::string bulk(std::string_view s);
    std::string integer(int64_t n);
    std::string array_of_bulk(const std::vector<std::string>& items);
    std::string array_of_opt(const std::vector<std::optional<std::string>>& items);
}

} // namespace kestrel
