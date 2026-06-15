#include "kestrel/server.hpp"
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <format>
#include <iostream>
#include <netinet/tcp.h>
#include <stdexcept>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <fcntl.h>

namespace kestrel {

// ── Utilities ─────────────────────────────────────────────────────────────────

static void setNonblocking(int fd) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) throw std::runtime_error("fcntl F_GETFL failed");
    if (::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
        throw std::runtime_error("fcntl F_SETFL O_NONBLOCK failed");
}

static void setSocketOpts(int fd) {
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY,  &one, sizeof(one));  // disable Nagle
}

// ── Server lifecycle ──────────────────────────────────────────────────────────

Server::Server(ServerConfig cfg)
    : _cfg(std::move(cfg)),
      _pool(_cfg.io_threads ? _cfg.io_threads : std::thread::hardware_concurrency())
{
    // Ignore SIGPIPE — we use MSG_NOSIGNAL on send() instead
    ::signal(SIGPIPE, SIG_IGN);

    createListenSocket();
    createEpoll();
}

Server::~Server() {
    if (_epfd    >= 0) ::close(_epfd);
    if (_listenfd >= 0) ::close(_listenfd);
}

void Server::createListenSocket() {
    _listenfd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (_listenfd < 0) throw std::runtime_error("socket() failed");

    setSocketOpts(_listenfd);
    setNonblocking(_listenfd);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(_cfg.port);
    if (::inet_pton(AF_INET, _cfg.host.c_str(), &addr.sin_addr) != 1)
        throw std::runtime_error("Invalid bind address: " + _cfg.host);

    if (::bind(_listenfd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0)
        throw std::runtime_error(std::format("bind() failed: {}", ::strerror(errno)));

    if (::listen(_listenfd, _cfg.backlog) < 0)
        throw std::runtime_error("listen() failed");
}

void Server::createEpoll() {
    _epfd = ::epoll_create1(EPOLL_CLOEXEC);
    if (_epfd < 0) throw std::runtime_error("epoll_create1() failed");

    // Register the listen socket — level-triggered (no EPOLLET, we always drain)
    epoll_event ev{};
    ev.events  = EPOLLIN;
    ev.data.fd = _listenfd;
    if (::epoll_ctl(_epfd, EPOLL_CTL_ADD, _listenfd, &ev) < 0)
        throw std::runtime_error("epoll_ctl ADD listen failed");
}

void Server::run() {
    _running.store(true, std::memory_order_release);
    startBackgroundTasks();

    std::cout << std::format(
        "Kestrel {} listening on {}:{} with {} worker threads\n",
        "0.1.0", _cfg.host, _cfg.port, _pool.size()
    );

    eventLoop();
}

void Server::stop() {
    _running.store(false, std::memory_order_release);
}

// ── Background tasks ──────────────────────────────────────────────────────────

void Server::startBackgroundTasks() {
    std::thread([this] {
        while (_running.load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(
                std::chrono::seconds(_cfg.cleanup_interval_sec));
            size_t removed = _store.cleanupExpired();
            if (removed > 0)
                std::cout << std::format("[gc] swept {} expired keys\n", removed);
        }
    }).detach();
}

// ── Event loop ────────────────────────────────────────────────────────────────

void Server::eventLoop() {
    constexpr int MAX_EVENTS = 256;
    epoll_event   events[MAX_EVENTS];

    while (_running.load(std::memory_order_acquire)) {
        int n = ::epoll_wait(_epfd, events, MAX_EVENTS, 100 /*ms timeout*/);
        if (n < 0) {
            if (errno == EINTR) continue;
            std::cerr << "epoll_wait error: " << ::strerror(errno) << "\n";
            break;
        }
        for (int i = 0; i < n; ++i)
            processEvent(events[i].events, events[i].data.fd);
    }
}

void Server::processEvent(uint32_t events, int fd) {
    if (fd == _listenfd) {
        acceptConnections();
        return;
    }

    bool want_write = false;

    if (events & (EPOLLERR | EPOLLHUP)) {
        removeConnection(fd);
        return;
    }

    if (events & EPOLLIN)  scheduleRead(fd);
    if (events & EPOLLOUT) {
        // Drain buffered writes
        std::lock_guard lk(_connsMu);
        auto it = _conns.find(fd);
        if (it == _conns.end()) return;
        Connection* conn = it->second.get();
        if (!conn->handleWritable()) { removeConnection(fd); return; }
        want_write = conn->hasPendingWrites();
        rearm(fd, want_write);
    }
}

void Server::acceptConnections() {
    while (true) {
        sockaddr_in  peer{};
        socklen_t    peerLen = sizeof(peer);
        int cfd = ::accept4(_listenfd,
                            reinterpret_cast<sockaddr*>(&peer), &peerLen,
                            SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;  // drained
            if (errno == EINTR) continue;
            std::cerr << "accept4() error: " << ::strerror(errno) << "\n";
            break;
        }

        setSocketOpts(cfd);

        {
            std::lock_guard lk(_connsMu);
            if (_conns.size() >= _cfg.max_connections) {
                ::close(cfd); // backpressure
                continue;
            }
            _conns.emplace(cfd, std::make_unique<Connection>(cfd, &_dispatcher));
        }

        // Register with edge-triggered + EPOLLONESHOT
        epoll_event ev{};
        ev.events  = EPOLLIN | EPOLLET | EPOLLONESHOT;
        ev.data.fd = cfd;
        if (::epoll_ctl(_epfd, EPOLL_CTL_ADD, cfd, &ev) < 0) {
            removeConnection(cfd);
        }
    }
}

void Server::scheduleRead(int fd) {
    // Dispatch to thread pool — EPOLLONESHOT ensures at most one task
    // per fd is in flight simultaneously
    _pool.submit([this, fd] {
        Connection* conn = nullptr;
        {
            std::lock_guard lk(_connsMu);
            auto it = _conns.find(fd);
            if (it == _conns.end()) return;
            conn = it->second.get();
        }

        bool alive = conn->handleReadable(_store);

        if (!alive || conn->isDead()) {
            removeConnection(fd);
        } else {
            rearm(fd, conn->hasPendingWrites());
        }
    });
}

void Server::rearm(int fd, bool want_write) {
    epoll_event ev{};
    ev.events  = EPOLLIN | EPOLLET | EPOLLONESHOT;
    if (want_write) ev.events |= EPOLLOUT;
    ev.data.fd = fd;
    ::epoll_ctl(_epfd, EPOLL_CTL_MOD, fd, &ev);
}

void Server::removeConnection(int fd) {
    std::lock_guard lk(_connsMu);
    _conns.erase(fd);  // unique_ptr destructor closes the fd
    ::epoll_ctl(_epfd, EPOLL_CTL_DEL, fd, nullptr);
}

} // namespace kestrel
