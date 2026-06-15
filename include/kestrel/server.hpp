#pragma once
#include "command.hpp"
#include "connection.hpp"
#include "store.hpp"
#include "thread_pool.hpp"
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace kestrel {

struct ServerConfig {
    std::string host            = "127.0.0.1";
    uint16_t    port            = 6380;      // 6380 avoids clashing with running Redis
    size_t      io_threads      = 0;         // 0 = hardware_concurrency()
    size_t      max_connections = 10'000;
    int         backlog         = 512;
    int         cleanup_interval_sec = 30;   // expired-key sweep period
};

// ── Server ────────────────────────────────────────────────────────────────────
// Single epoll loop + thread pool.
// Event loop runs on the calling thread (main).
// Command processing happens on the thread-pool workers.
//
// epoll mode:  EPOLLET (edge-triggered) + EPOLLONESHOT
//   • EPOLLET  : we drain the fd completely on each event → no thundering herd
//   • EPOLLONESHOT : after firing, the fd is auto-disabled → exactly one worker
//                    handles a given connection at a time → no locking on
//                    Connection internals
//   After a worker finishes it calls rearm(fd) to re-enable monitoring.
class Server {
  public:
    explicit Server(ServerConfig cfg = {});
    ~Server();

    Server(const Server&)            = delete;
    Server& operator=(const Server&) = delete;

    void run();    // blocks until stop() is called
    void stop();

  private:
    ServerConfig              _cfg;
    Store                     _store;
    ThreadPool                _pool;
    CommandDispatcher         _dispatcher;
    int                       _epfd{-1};
    int                       _listenfd{-1};
    std::atomic<bool>         _running{false};

    // Connection table — guarded by _connsMu (only the event loop modifies it,
    // but workers read it when calling rearm; the mutex is uncontended in
    // practice since EPOLLONESHOT prevents concurrent access to the same fd).
    mutable std::mutex                                  _connsMu;
    std::unordered_map<int, std::unique_ptr<Connection>> _conns;

    // ── Setup ─────────────────────────────────────────────────────────────────
    void createListenSocket();
    void createEpoll();

    // ── Event loop ────────────────────────────────────────────────────────────
    void eventLoop();
    void processEvent(uint32_t events, int fd);

    // ── Connection lifecycle ──────────────────────────────────────────────────
    void acceptConnections();
    void scheduleRead(int fd);
    void rearm(int fd, bool want_write = false);
    void removeConnection(int fd);

    // ── Background tasks ──────────────────────────────────────────────────────
    void startBackgroundTasks();
};

} // namespace kestrel
