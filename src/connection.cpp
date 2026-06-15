#include "kestrel/connection.hpp"
#include "kestrel/store.hpp"
#include <cerrno>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>

namespace kestrel {

Connection::Connection(int fd, CommandDispatcher* dispatcher)
    : _fd(fd), _dispatcher(dispatcher) {}

Connection::~Connection() {
    if (_fd >= 0) ::close(_fd);
}

bool Connection::doRecv() {
    char buf[16384];
    while (true) {
        ssize_t n = ::recv(_fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (n > 0) {
            _parser.feed(buf, static_cast<size_t>(n));
        } else if (n == 0) {
            return false;  // EOF — client disconnected cleanly
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) return true; // drained
            if (errno == EINTR) continue;
            return false;  // hard error
        }
    }
}

bool Connection::doSend() {
    while (!_wbuf.empty()) {
        ssize_t n = ::send(_fd, _wbuf.data(), _wbuf.size(), MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n > 0) {
            _wbuf.erase(0, static_cast<size_t>(n));
        } else if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) return true; // socket full
            if (errno == EINTR) continue;
            return false; // pipe broken
        }
    }
    return true;
}

bool Connection::handleReadable(Store& store) {
    if (!doRecv()) return false;

    // Drain all complete commands from the parser
    while (true) {
        auto val = _parser.next();
        if (!val) break;

        // Commands arrive as RESP arrays: *N\r\n$len\r\nCMD\r\n...
        if (!val->isArray() || val->array.empty()) {
            _wbuf += resp::error("ERR protocol error: expected array");
            continue;
        }

        std::vector<std::string> argv;
        argv.reserve(val->array.size());
        for (const auto& elem : val->array) {
            if (!elem.isBulk() && elem.type != RespValue::Type::Simple) {
                argv.clear(); break;
            }
            argv.push_back(elem.str);
        }
        if (argv.empty()) {
            _wbuf += resp::error("ERR protocol error: invalid command encoding");
            continue;
        }

        // Check for QUIT here — server loop will close after flush
        if (argv.size() == 1) {
            std::string up;
            for (char c : argv[0]) up += static_cast<char>(::toupper(c));
            if (up == "QUIT") {
                _wbuf += resp::ok();
                markDead(); // flush, then close
            }
        }

        _wbuf += _dispatcher->dispatch(argv, store);
    }

    // Try to flush writes inline (avoids EPOLLOUT re-registration in most cases)
    return doSend();
}

bool Connection::handleWritable() {
    return doSend();
}

} // namespace kestrel
