#pragma once
#include "resp.hpp"
#include "command.hpp"
#include <atomic>
#include <string>

namespace kestrel {

class Store;

// ── Connection ────────────────────────────────────────────────────────────────
// One instance per accepted client fd.
// Created on the heap; stored in Server::_conns (fd -> unique_ptr<Connection>).
//
// Threading model:
//   With EPOLLONESHOT each fd fires AT MOST once before being re-armed,
//   so handleReadable() is called by exactly one worker thread at a time —
//   no per-connection mutex needed.
class Connection {
  public:
    explicit Connection(int fd, CommandDispatcher* dispatcher);
    ~Connection();

    Connection(const Connection&)            = delete;
    Connection& operator=(const Connection&) = delete;

    int  fd()     const noexcept { return _fd; }
    bool isDead() const noexcept { return _dead.load(std::memory_order_acquire); }
    void markDead()      noexcept { _dead.store(true, std::memory_order_release); }

    // Called by the event loop when EPOLLIN fires.
    // Returns false if the connection must be closed.
    bool handleReadable(Store& store);

    // Returns true if there's pending data in the write buffer
    // (caller should re-register EPOLLOUT).
    bool hasPendingWrites() const noexcept { return !_wbuf.empty(); }

    // Called when EPOLLOUT fires — drains _wbuf.
    // Returns false if the socket is gone.
    bool handleWritable();

  private:
    int                  _fd;
    std::atomic<bool>    _dead{false};
    std::string          _rbuf;          // accumulates bytes from recv()
    std::string          _wbuf;          // bytes queued for send()
    RespParser           _parser;
    CommandDispatcher*   _dispatcher;    // shared, not owned

    // Read from fd into _rbuf.  Returns false on EOF/error.
    bool doRecv();
    // Write _wbuf to fd as much as possible without blocking.
    // Returns false on fatal error.
    bool doSend();
};

} // namespace kestrel
