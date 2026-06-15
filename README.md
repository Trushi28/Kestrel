# Kestrel 🦅

> A Redis-compatible in-memory key-value store written from scratch in C++20.

No Boost. No libuv. No shortcuts — raw Linux `epoll`, a thread pool built on `EPOLLONESHOT`, and a SWMR-locked store.

![C++20](https://img.shields.io/badge/C%2B%2B-20-blue?logo=cplusplus&logoColor=white)
![Platform](https://img.shields.io/badge/platform-Linux-lightgrey?logo=linux&logoColor=white)
![Build](https://img.shields.io/badge/build-CMake%203.22%2B-064F8C?logo=cmake&logoColor=white)
![License](https://img.shields.io/badge/license-MIT-green)

```
$ redis-benchmark -p 6380 -t set,get -n 100000 -q
SET: 89,432 req/sec
GET: 112,847 req/sec
```

Kestrel speaks RESP — the Redis Serialization Protocol — so any Redis client (`redis-cli`, redis-py, Jedis, ioredis) works against it without modification.

---

## Architecture

```
Client (redis-cli / any RESP client)
        │  RESP protocol over TCP
        ▼
  ┌──────────────────────────────────────┐
  │  Listener  (epoll, edge-triggered)   │  ← main thread
  └────────────┬─────────────────────────┘
               │ EPOLLONESHOT → dispatch
               ▼
  ┌──────────────────────────────────────┐
  │   ThreadPool  (N = nproc workers)    │  ← parallel command execution
  └────────────┬─────────────────────────┘
               │
       ┌───────┴────────┐
       ▼                ▼
  RespParser       CommandDispatcher
  (per-conn,       (table-driven,
   incremental)     30+ commands)
       │                │
       └───────┬────────┘
               ▼
  ┌──────────────────────────────────────┐
  │  Store  (std::shared_mutex SWMR)     │
  │  ├─ StringVal  (std::string)         │
  │  ├─ ListVal    (std::deque<string>)  │
  │  └─ TTL heap  (lazy + GC sweep)      │
  └──────────────────────────────────────┘
```

**I/O model:** The main thread runs a single `epoll` loop with `EPOLLET` (edge-triggered), draining each fd completely on wake. `EPOLLONESHOT` auto-disables the fd after it fires — exactly one worker thread handles a given connection at a time, no per-connection mutex needed. The worker re-arms via `epoll_ctl(MOD)` when done.

**Store:** `std::shared_mutex` SWMR — concurrent readers share a read lock, writers take exclusive. Hit/miss/ops counters are `std::atomic`, so `INFO` is always lock-free.

**TTL:** Lazy expiry on read (expired keys become invisible immediately) plus a background GC thread that sweeps on a fixed interval to reclaim memory.

---

## Features

- **RESP protocol** — compatible with `redis-cli` and any Redis client library
- **epoll edge-triggered I/O** — single loop, non-blocking, scales to thousands of connections
- **Thread pool dispatch** — `EPOLLONESHOT` pattern, no per-connection locking
- **String and List types** — `std::string` and `std::deque<string>` backed
- **TTL engine** — `EXPIRE`/`PEXPIRE` with lazy expiry and periodic background GC
- **Live stats** — hit rate, total ops, keyspace info via `INFO`, all lock-free
- **Graceful shutdown** — `SIGINT`/`SIGTERM` drain in-flight commands cleanly

---

## Supported Commands

| Category   | Commands |
|------------|----------|
| Connection | `PING`, `ECHO`, `QUIT`, `SELECT` |
| Strings    | `GET`, `SET` (EX/PX/NX/XX), `GETSET`, `MGET`, `MSET`, `DEL`, `EXISTS` |
| Arithmetic | `INCR`, `INCRBY`, `DECR`, `DECRBY`, `APPEND`, `STRLEN` |
| TTL        | `EXPIRE`, `PEXPIRE`, `TTL`, `PTTL`, `PERSIST` |
| Lists      | `LPUSH`, `RPUSH`, `LPOP`, `RPOP`, `LRANGE`, `LLEN` |
| Server     | `INFO`, `DBSIZE`, `FLUSHALL`, `COMMAND COUNT` |

---

## Project Structure

```
kestrel/
├── include/kestrel/
│   ├── store.hpp          # Value types, StoreEntry, SWMR locking contract
│   ├── command.hpp        # Table-driven dispatcher — 30+ commands
│   ├── server.hpp         # Server + ServerConfig: epoll loop, accept path
│   ├── thread_pool.hpp    # MPSC work queue, EPOLLONESHOT dispatch
│   ├── connection.hpp     # Per-fd read buffer and write queue
│   └── resp.hpp           # Incremental RESP parser
├── src/                   # Implementations
└── tests/
    └── test_kestrel.cpp   # GTest suite
```

---

## Build

**Requirements:** Linux, GCC 13+ or Clang 17+, CMake 3.22+

```bash
git clone https://github.com/Trushi28/Kestrel.git
cd kestrel && mkdir build && cd build

# Release — benchmarks and production
cmake .. -DCMAKE_BUILD_TYPE=Release
make -j$(nproc)

# Debug — AddressSanitizer + UBSan
cmake .. -DCMAKE_BUILD_TYPE=Debug
make -j$(nproc)
```

**Tests** (requires GTest):

```bash
cd build && ctest --output-on-failure
```

---

## Run

```bash
./build/kestrel                        # default: 127.0.0.1:6380
./build/kestrel --port 6381
./build/kestrel --host 0.0.0.0        # bind all interfaces
./build/kestrel --threads 8
./build/kestrel --maxconn 50000
```

Connect with any Redis client:

```bash
redis-cli -p 6380 SET foo bar
redis-cli -p 6380 GET foo

redis-cli -p 6380 RPUSH mylist a b c
redis-cli -p 6380 LRANGE mylist 0 -1

redis-cli -p 6380 SET session:123 "data" EX 3600
redis-cli -p 6380 TTL session:123
```

---

## Benchmarking

```bash
# Optional: run Redis on 6379 for a side-by-side baseline
redis-server --daemonize yes

# Kestrel
redis-benchmark -p 6380 -t set,get,incr,lpush,lrange -n 500000 -c 50 -q

# Redis baseline
redis-benchmark -p 6379 -t set,get,incr,lpush,lrange -n 500000 -c 50 -q
```

Target: ≥70% of Redis throughput on a single node.

---

## Roadmap

- [ ] Phase 2: Lock-free hash table (open addressing + `std::atomic` CAS)
- [ ] Phase 2: Dmitry Vyukov MPMC ring buffer to replace condvar in ThreadPool
- [ ] Phase 3: Hash type (`HSET`, `HGET`, `HMGET`, `HDEL`, `HGETALL`)
- [ ] Phase 4: Set type (`SADD`, `SMEMBERS`, `SINTER`, `SUNION`)
- [ ] Phase 5: AOF persistence (Append-Only File) + `BGSAVE`
- [ ] Phase 6: Pub/Sub (`SUBSCRIBE`, `PUBLISH`, `UNSUBSCRIBE`)
- [ ] Phase 7: Sorted Sets (`ZADD`, `ZRANGE`, `ZRANK`) — skip list backed

---

## Implementation Notes

**Why `EPOLLONESHOT`?**
Without it, two worker threads could both receive events for the same fd if the kernel delivers a second event before the first worker finishes reading. `EPOLLONESHOT` makes the fd invisible to epoll after it fires — exactly one thread owns it. The owning thread re-arms it explicitly when done. No per-connection locking, no false sharing on connection state.

**RESP parser design:**
The parser is incremental — it holds partial-parse state across `recv()` calls. A single `GET foo` that arrives in two TCP segments reassembles transparently. A pipeline burst of 50 commands in one segment dispatches each command the moment it completes. No intermediate per-message allocation.

**Store SWMR:**
`GET`s vastly outnumber `SET`s in typical workloads. `shared_lock` lets concurrent reads proceed in parallel without blocking each other. Writers (`SET`, `DEL`, `LPUSH`, etc.) take exclusive. Hit/miss/ops counters are `std::atomic` so `INFO` never touches the store mutex.

**Phase 2 upgrade path:**
Replace `std::unordered_map + shared_mutex` with a lock-free open-addressing hash table using `std::atomic` CAS operations. Replace the ThreadPool work queue with a Dmitry Vyukov MPMC ring buffer to eliminate condvar overhead under high load.

---

## License

MIT
