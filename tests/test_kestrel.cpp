#include "kestrel/resp.hpp"
#include "kestrel/store.hpp"
#include <gtest/gtest.h>
#include <thread>
#include <chrono>

using namespace kestrel;
using namespace std::chrono_literals;

// ═══════════════════════════════════════════════════════════════════════════════
// RESP Encoder
// ═══════════════════════════════════════════════════════════════════════════════

TEST(RespEncoder, Ok)        { EXPECT_EQ(resp::ok(),        "+OK\r\n"); }
TEST(RespEncoder, NullBulk)  { EXPECT_EQ(resp::null_bulk(), "$-1\r\n"); }
TEST(RespEncoder, Pong)      { EXPECT_EQ(resp::pong(),      "+PONG\r\n"); }

TEST(RespEncoder, Error) {
    EXPECT_EQ(resp::error("ERR bad"), "-ERR bad\r\n");
}
TEST(RespEncoder, Simple) {
    EXPECT_EQ(resp::simple("hello"), "+hello\r\n");
}
TEST(RespEncoder, Bulk) {
    EXPECT_EQ(resp::bulk("foo"), "$3\r\nfoo\r\n");
    EXPECT_EQ(resp::bulk(""),    "$0\r\n\r\n");
}
TEST(RespEncoder, Integer) {
    EXPECT_EQ(resp::integer(0),    ":0\r\n");
    EXPECT_EQ(resp::integer(42),   ":42\r\n");
    EXPECT_EQ(resp::integer(-1),   ":-1\r\n");
    EXPECT_EQ(resp::integer(9999), ":9999\r\n");
}
TEST(RespEncoder, ArrayOfBulk) {
    std::vector<std::string> items = {"foo", "bar", "baz"};
    std::string expected = "*3\r\n$3\r\nfoo\r\n$3\r\nbar\r\n$3\r\nbaz\r\n";
    EXPECT_EQ(resp::array_of_bulk(items), expected);
}
TEST(RespEncoder, ArrayOfOpt) {
    std::vector<std::optional<std::string>> items = {"hello", std::nullopt, "world"};
    std::string expected = "*3\r\n$5\r\nhello\r\n$-1\r\n$5\r\nworld\r\n";
    EXPECT_EQ(resp::array_of_opt(items), expected);
}

// ═══════════════════════════════════════════════════════════════════════════════
// RESP Parser — single messages
// ═══════════════════════════════════════════════════════════════════════════════

class RespParserTest : public ::testing::Test {
protected:
    RespParser parser;

    std::optional<RespValue> feed(const std::string& s) {
        parser.feed(s);
        return parser.next();
    }
};

TEST_F(RespParserTest, SimpleString) {
    auto v = feed("+OK\r\n");
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(v->type, RespValue::Type::Simple);
    EXPECT_EQ(v->str,  "OK");
}

TEST_F(RespParserTest, ErrorString) {
    auto v = feed("-ERR something\r\n");
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(v->type, RespValue::Type::Error);
    EXPECT_EQ(v->str,  "ERR something");
}

TEST_F(RespParserTest, Integer) {
    auto v = feed(":1234\r\n");
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(v->type,    RespValue::Type::Integer);
    EXPECT_EQ(v->integer, 1234);
}

TEST_F(RespParserTest, NegativeInteger) {
    auto v = feed(":-99\r\n");
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(v->integer, -99);
}

TEST_F(RespParserTest, BulkString) {
    auto v = feed("$5\r\nhello\r\n");
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(v->type, RespValue::Type::Bulk);
    EXPECT_EQ(v->str,  "hello");
}

TEST_F(RespParserTest, EmptyBulk) {
    auto v = feed("$0\r\n\r\n");
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(v->type, RespValue::Type::Bulk);
    EXPECT_EQ(v->str,  "");
}

TEST_F(RespParserTest, NullBulk) {
    auto v = feed("$-1\r\n");
    ASSERT_TRUE(v.has_value());
    EXPECT_TRUE(v->isNull());
}

TEST_F(RespParserTest, Array) {
    auto v = feed("*3\r\n$3\r\nSET\r\n$3\r\nfoo\r\n$3\r\nbar\r\n");
    ASSERT_TRUE(v.has_value());
    ASSERT_TRUE(v->isArray());
    ASSERT_EQ(v->array.size(), 3u);
    EXPECT_EQ(v->array[0].str, "SET");
    EXPECT_EQ(v->array[1].str, "foo");
    EXPECT_EQ(v->array[2].str, "bar");
}

TEST_F(RespParserTest, NullArray) {
    auto v = feed("*-1\r\n");
    ASSERT_TRUE(v.has_value());
    EXPECT_TRUE(v->isNull());
}

TEST_F(RespParserTest, EmptyArray) {
    auto v = feed("*0\r\n");
    ASSERT_TRUE(v.has_value());
    ASSERT_TRUE(v->isArray());
    EXPECT_EQ(v->array.size(), 0u);
}

// ── Incremental / pipelining ──────────────────────────────────────────────────

TEST_F(RespParserTest, IncompleteReturnsNullopt) {
    parser.feed("$5\r\nhel");     // only 3 of 5 bytes
    EXPECT_FALSE(parser.next().has_value());
    parser.feed("lo\r\n");        // complete it
    auto v = parser.next();
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(v->str, "hello");
}

TEST_F(RespParserTest, Pipeline_TwoMessages) {
    // Two commands in one TCP segment — common in redis-benchmark
    parser.feed("+OK\r\n:42\r\n");
    auto v1 = parser.next();
    ASSERT_TRUE(v1.has_value());
    EXPECT_EQ(v1->type, RespValue::Type::Simple);
    auto v2 = parser.next();
    ASSERT_TRUE(v2.has_value());
    EXPECT_EQ(v2->integer, 42);
    EXPECT_FALSE(parser.next().has_value());  // buffer drained
}

TEST_F(RespParserTest, ByteByByte) {
    // Simulate extreme fragmentation
    std::string msg = "*2\r\n$4\r\nPING\r\n$5\r\nworld\r\n";
    for (size_t i = 0; i + 1 < msg.size(); ++i) {
        parser.feed(std::string(1, msg[i]));
        EXPECT_FALSE(parser.next().has_value()) << "Unexpected value at byte " << i;
    }
    parser.feed(std::string(1, msg.back()));
    auto v = parser.next();
    ASSERT_TRUE(v.has_value());
    ASSERT_TRUE(v->isArray());
    EXPECT_EQ(v->array[0].str, "PING");
    EXPECT_EQ(v->array[1].str, "world");
}

TEST_F(RespParserTest, BinaryPayload) {
    // Bulk strings may contain \r\n — length must be honoured
    std::string payload = "foo\r\nbar";
    std::string msg = "$8\r\n" + payload + "\r\n";
    auto v = feed(msg);
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(v->str, payload);
}

// ═══════════════════════════════════════════════════════════════════════════════
// Store — String commands
// ═══════════════════════════════════════════════════════════════════════════════

class StoreTest : public ::testing::Test {
protected:
    Store store;
};

TEST_F(StoreTest, SetAndGet) {
    EXPECT_TRUE(store.set("k", "v"));
    auto v = store.get("k");
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(*v, "v");
}

TEST_F(StoreTest, GetMissing) {
    EXPECT_FALSE(store.get("nonexistent").has_value());
}

TEST_F(StoreTest, Overwrite) {
    store.set("k", "first");
    store.set("k", "second");
    EXPECT_EQ(*store.get("k"), "second");
}

TEST_F(StoreTest, Del_Single) {
    store.set("a", "1");
    store.set("b", "2");
    EXPECT_EQ(store.del({"a"}), 1);
    EXPECT_FALSE(store.get("a").has_value());
    EXPECT_TRUE(store.get("b").has_value());
}

TEST_F(StoreTest, Del_Multiple) {
    store.set("x", "1"); store.set("y", "2"); store.set("z", "3");
    EXPECT_EQ(store.del({"x", "y", "z", "missing"}), 3);
}

TEST_F(StoreTest, Exists_Present)  { store.set("k","v"); EXPECT_EQ(store.exists({"k"}), 1); }
TEST_F(StoreTest, Exists_Missing)  { EXPECT_EQ(store.exists({"nope"}), 0); }
TEST_F(StoreTest, Exists_Multiple) {
    store.set("a","1"); store.set("b","2");
    EXPECT_EQ(store.exists({"a","b","c"}), 2);
}

TEST_F(StoreTest, Incr_NewKey) {
    auto r = store.incr("counter");
    ASSERT_TRUE(std::holds_alternative<int64_t>(r));
    EXPECT_EQ(std::get<int64_t>(r), 1);
}

TEST_F(StoreTest, IncrBy) {
    store.set("n", "10");
    auto r = store.incr("n", 5);
    EXPECT_EQ(std::get<int64_t>(r), 15);
}

TEST_F(StoreTest, Incr_TypeError) {
    store.set("s", "notanumber");
    EXPECT_TRUE(std::holds_alternative<TypeError>(store.incr("s")));
}

TEST_F(StoreTest, Decr) {
    store.set("n", "10");
    EXPECT_EQ(std::get<int64_t>(store.decr("n")), 9);
}

TEST_F(StoreTest, Append) {
    store.set("s", "hello");
    auto r = store.append("s", " world");
    EXPECT_EQ(std::get<int64_t>(r), 11);
    EXPECT_EQ(*store.get("s"), "hello world");
}

TEST_F(StoreTest, Strlen) {
    store.set("s", "hello");
    EXPECT_EQ(std::get<int64_t>(store.strlen("s")), 5);
}

TEST_F(StoreTest, Mget) {
    store.set("a", "1"); store.set("b", "2");
    auto r = store.mget({"a", "missing", "b"});
    ASSERT_EQ(r.size(), 3u);
    EXPECT_EQ(*r[0], "1");
    EXPECT_FALSE(r[1].has_value());
    EXPECT_EQ(*r[2], "2");
}

TEST_F(StoreTest, Mset) {
    store.mset({{"a","1"}, {"b","2"}, {"c","3"}});
    EXPECT_EQ(*store.get("a"), "1");
    EXPECT_EQ(*store.get("b"), "2");
    EXPECT_EQ(*store.get("c"), "3");
}

TEST_F(StoreTest, SetNX_NewKey) {
    EXPECT_TRUE(store.set("k", "v", {}, /*nx=*/true, /*xx=*/false));
    EXPECT_EQ(*store.get("k"), "v");
}

TEST_F(StoreTest, SetNX_ExistingKey) {
    store.set("k", "original");
    EXPECT_FALSE(store.set("k", "new", {}, /*nx=*/true));
    EXPECT_EQ(*store.get("k"), "original");
}

TEST_F(StoreTest, SetXX_ExistingKey) {
    store.set("k", "old");
    EXPECT_TRUE(store.set("k", "new", {}, false, /*xx=*/true));
    EXPECT_EQ(*store.get("k"), "new");
}

TEST_F(StoreTest, SetXX_MissingKey) {
    EXPECT_FALSE(store.set("k", "v", {}, false, /*xx=*/true));
    EXPECT_FALSE(store.get("k").has_value());
}

// ═══════════════════════════════════════════════════════════════════════════════
// Store — TTL
// ═══════════════════════════════════════════════════════════════════════════════

TEST_F(StoreTest, TTL_NoExpiry) {
    store.set("k", "v");
    EXPECT_EQ(store.ttl("k"),  -1);
    EXPECT_EQ(store.pttl("k"), -1);
}

TEST_F(StoreTest, TTL_Missing) {
    EXPECT_EQ(store.ttl("missing"),  -2);
    EXPECT_EQ(store.pttl("missing"), -2);
}

TEST_F(StoreTest, Expire_And_TTL) {
    store.set("k", "v");
    EXPECT_EQ(store.expire("k", 10s), 1);
    int64_t remaining = store.ttl("k");
    EXPECT_GT(remaining, 0);
    EXPECT_LE(remaining, 10);
}

TEST_F(StoreTest, Persist) {
    store.set("k", "v");
    store.expire("k", 60s);
    EXPECT_EQ(store.persist("k"), 1);
    EXPECT_EQ(store.ttl("k"), -1);  // no expiry
}

TEST_F(StoreTest, ExpiredKey_ReturnsNullopt) {
    store.set("k", "v");
    store.expire("k", 1ms);    // expire after 1 ms
    std::this_thread::sleep_for(10ms);
    EXPECT_FALSE(store.get("k").has_value());  // lazy expiry kicks in
}

TEST_F(StoreTest, SetWithPX) {
    store.set("k", "v", 50ms);
    EXPECT_TRUE(store.get("k").has_value());
    std::this_thread::sleep_for(100ms);
    EXPECT_FALSE(store.get("k").has_value());
}

TEST_F(StoreTest, CleanupExpired) {
    for (int i = 0; i < 10; ++i)
        store.set("k" + std::to_string(i), "v", 1ms);
    std::this_thread::sleep_for(20ms);
    size_t removed = store.cleanupExpired();
    EXPECT_EQ(removed, 10u);
    EXPECT_EQ(store.dbsize(), 0u);
}

// ═══════════════════════════════════════════════════════════════════════════════
// Store — Lists
// ═══════════════════════════════════════════════════════════════════════════════

TEST_F(StoreTest, Rpush_And_Lrange) {
    store.rpush("lst", {"a","b","c"});
    auto r = store.lrange("lst", 0, -1);
    auto& items = std::get<std::vector<std::string>>(r);
    ASSERT_EQ(items.size(), 3u);
    EXPECT_EQ(items[0], "a");
    EXPECT_EQ(items[2], "c");
}

TEST_F(StoreTest, Lpush_Prepends) {
    store.rpush("lst", {"b","c"});
    store.lpush("lst", {"a"});
    auto r = std::get<std::vector<std::string>>(store.lrange("lst", 0, -1));
    EXPECT_EQ(r[0], "a");
}

TEST_F(StoreTest, Lpop_Rpop) {
    store.rpush("lst", {"x","y","z"});
    auto lp = std::get<std::optional<std::string>>(store.lpop("lst"));
    ASSERT_TRUE(lp.has_value()); EXPECT_EQ(*lp, "x");
    auto rp = std::get<std::optional<std::string>>(store.rpop("lst"));
    ASSERT_TRUE(rp.has_value()); EXPECT_EQ(*rp, "z");
}

TEST_F(StoreTest, Lpop_Empty) {
    auto r = std::get<std::optional<std::string>>(store.lpop("empty"));
    EXPECT_FALSE(r.has_value());
}

TEST_F(StoreTest, Llen) {
    store.rpush("lst", {"a","b","c"});
    EXPECT_EQ(std::get<int64_t>(store.llen("lst")), 3);
}

TEST_F(StoreTest, Lrange_NegativeIndices) {
    store.rpush("lst", {"a","b","c","d"});
    auto r = std::get<std::vector<std::string>>(store.lrange("lst", -2, -1));
    ASSERT_EQ(r.size(), 2u);
    EXPECT_EQ(r[0], "c");
    EXPECT_EQ(r[1], "d");
}

TEST_F(StoreTest, TypeMismatch_ListOnString) {
    store.set("s", "hello");
    EXPECT_TRUE(std::holds_alternative<TypeError>(store.lpush("s", {"x"})));
    EXPECT_TRUE(std::holds_alternative<TypeError>(store.llen("s")));
}

TEST_F(StoreTest, TypeMismatch_StringOnList) {
    store.rpush("lst", {"a"});
    EXPECT_TRUE(std::holds_alternative<TypeError>(store.strlen("lst")));
}

// ═══════════════════════════════════════════════════════════════════════════════
// Store — Utility
// ═══════════════════════════════════════════════════════════════════════════════

TEST_F(StoreTest, Dbsize) {
    EXPECT_EQ(store.dbsize(), 0u);
    store.set("a", "1"); store.set("b", "2");
    EXPECT_EQ(store.dbsize(), 2u);
}

TEST_F(StoreTest, Flushall) {
    store.set("a","1"); store.set("b","2");
    store.flushall();
    EXPECT_EQ(store.dbsize(), 0u);
    EXPECT_EQ(store.totalOps(), 0);
}

TEST_F(StoreTest, Stats_HitsAndMisses) {
    store.set("k", "v");
    store.get("k");       // hit
    store.get("missing"); // miss
    EXPECT_EQ(store.totalHits(),   1);
    EXPECT_EQ(store.totalMisses(), 1);
}

TEST_F(StoreTest, Info_ContainsVersion) {
    auto info = store.info();
    EXPECT_NE(info.find("kestrel_version"), std::string::npos);
}

// ── Concurrent access sanity check ────────────────────────────────────────────
TEST_F(StoreTest, Concurrent_NoDataRace) {
    constexpr int N = 500;
    auto writer = [&] {
        for (int i = 0; i < N; ++i)
            store.set("key" + std::to_string(i % 10), std::to_string(i));
    };
    auto reader = [&] {
        for (int i = 0; i < N; ++i)
            store.get("key" + std::to_string(i % 10));
    };
    std::thread t1(writer), t2(writer), t3(reader), t4(reader);
    t1.join(); t2.join(); t3.join(); t4.join();
    // No crash = no data race (run with ThreadSanitizer for full verification)
    SUCCEED();
}
