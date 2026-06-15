#include "kestrel/resp.hpp"
#include <charconv>
#include <format>
#include <sstream>
#include <stdexcept>

namespace kestrel {

// ── RespParser ────────────────────────────────────────────────────────────────

void RespParser::feed(const char* data, size_t len) {
    _buf.append(data, len);
}

std::optional<RespValue> RespParser::next() {
    if (_pos >= _buf.size()) return std::nullopt;
    auto result = tryParse();
    if (result) {
        // Compact consumed bytes
        _buf.erase(0, _pos);
        _pos = 0;
    }
    return result;
}

std::optional<RespValue> RespParser::tryParse() {
    size_t saved = _pos;
    auto   val   = parseOne();
    if (!val) _pos = saved;     // rewind on incomplete
    return val;
}

std::optional<RespValue> RespParser::parseOne() {
    if (_pos >= _buf.size()) return std::nullopt;
    switch (_buf[_pos]) {
        case '+': ++_pos; return parseSimple();
        case '-': ++_pos; return parseError();
        case ':': ++_pos; return parseInt();
        case '$': ++_pos; return parseBulk();
        case '*': ++_pos; return parseArray();
        default:
            throw ProtocolError(
                std::format("Unknown RESP type byte: {:02X}", (uint8_t)_buf[_pos])
            );
    }
}

std::optional<std::string_view> RespParser::readLine() {
    size_t i = _buf.find("\r\n", _pos);
    if (i == std::string::npos) return std::nullopt;
    std::string_view line(_buf.data() + _pos, i - _pos);
    _pos = i + 2;
    return line;
}

bool RespParser::parseInt64(std::string_view sv, int64_t& out) noexcept {
    auto [p, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), out);
    return ec == std::errc{} && p == sv.data() + sv.size();
}

std::optional<RespValue> RespParser::parseSimple() {
    auto line = readLine();
    if (!line) return std::nullopt;
    return RespValue::simple(std::string(*line));
}

std::optional<RespValue> RespParser::parseError() {
    auto line = readLine();
    if (!line) return std::nullopt;
    return RespValue::error(std::string(*line));
}

std::optional<RespValue> RespParser::parseInt() {
    auto line = readLine();
    if (!line) return std::nullopt;
    int64_t n{};
    if (!parseInt64(*line, n))
        throw ProtocolError("Invalid integer in RESP stream");
    return RespValue::integer_val(n);
}

std::optional<RespValue> RespParser::parseBulk() {
    auto lenLine = readLine();
    if (!lenLine) return std::nullopt;

    int64_t len{};
    if (!parseInt64(*lenLine, len))
        throw ProtocolError("Invalid bulk string length");

    if (len == -1) return RespValue::null();   // $-1\r\n → null bulk
    if (len < 0)   throw ProtocolError("Negative bulk string length");

    size_t need = _pos + static_cast<size_t>(len) + 2; // +2 for \r\n
    if (_buf.size() < need) return std::nullopt;        // incomplete

    std::string payload(_buf.data() + _pos, static_cast<size_t>(len));
    _pos += static_cast<size_t>(len) + 2;
    return RespValue::bulk(std::move(payload));
}

std::optional<RespValue> RespParser::parseArray() {
    auto lenLine = readLine();
    if (!lenLine) return std::nullopt;

    int64_t count{};
    if (!parseInt64(*lenLine, count))
        throw ProtocolError("Invalid array length");

    if (count == -1) return RespValue::null();  // *-1\r\n → null array
    if (count < 0)   throw ProtocolError("Negative array length");

    std::vector<RespValue> arr;
    arr.reserve(static_cast<size_t>(count));
    for (int64_t i = 0; i < count; ++i) {
        auto elem = parseOne();
        if (!elem) return std::nullopt;  // element incomplete → whole array incomplete
        arr.push_back(std::move(*elem));
    }
    return RespValue::arr(std::move(arr));
}

// ── Encoder ───────────────────────────────────────────────────────────────────

namespace resp {

std::string ok()         { return "+OK\r\n"; }
std::string null_bulk()  { return "$-1\r\n"; }
std::string null_array() { return "*-1\r\n"; }
std::string pong()       { return "+PONG\r\n"; }

std::string error(std::string_view msg) {
    std::string out;
    out.reserve(msg.size() + 6);
    out += '-';
    out += msg;
    out += "\r\n";
    return out;
}

std::string simple(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 3);
    out += '+';
    out += s;
    out += "\r\n";
    return out;
}

std::string bulk(std::string_view s) {
    // $<len>\r\n<data>\r\n
    std::string out;
    out.reserve(s.size() + 20);
    out += '$';
    out += std::to_string(s.size());
    out += "\r\n";
    out += s;
    out += "\r\n";
    return out;
}

std::string integer(int64_t n) {
    return ':' + std::to_string(n) + "\r\n";
}

std::string array_of_bulk(const std::vector<std::string>& items) {
    std::string out;
    out += '*';
    out += std::to_string(items.size());
    out += "\r\n";
    for (const auto& s : items) out += bulk(s);
    return out;
}

std::string array_of_opt(const std::vector<std::optional<std::string>>& items) {
    std::string out;
    out += '*';
    out += std::to_string(items.size());
    out += "\r\n";
    for (const auto& opt : items)
        out += opt ? bulk(*opt) : null_bulk();
    return out;
}

} // namespace resp
} // namespace kestrel
