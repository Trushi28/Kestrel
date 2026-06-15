#include "kestrel/server.hpp"
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <format>
#include <iostream>
#include <string>

// ── Graceful shutdown via signal ──────────────────────────────────────────────
static kestrel::Server* g_server = nullptr;

static void onSignal(int /*sig*/) {
    if (g_server) g_server->stop();
}

// ── CLI parsing ───────────────────────────────────────────────────────────────
static void printUsage(const char* prog) {
    std::cerr << std::format(
        "Usage: {} [options]\n"
        "  --host <addr>    Bind address          (default: 127.0.0.1)\n"
        "  --port <n>       Port                  (default: 6380)\n"
        "  --threads <n>    Worker threads         (default: nproc)\n"
        "  --maxconn <n>    Max connections        (default: 10000)\n"
        "  --help           Show this help\n",
        prog
    );
}

int main(int argc, char* argv[]) {
    kestrel::ServerConfig cfg;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") { printUsage(argv[0]); return 0; }
        else if (arg == "--host"    && i + 1 < argc) cfg.host       = argv[++i];
        else if (arg == "--port"    && i + 1 < argc) cfg.port       = static_cast<uint16_t>(std::stoi(argv[++i]));
        else if (arg == "--threads" && i + 1 < argc) cfg.io_threads = static_cast<size_t>(std::stoi(argv[++i]));
        else if (arg == "--maxconn" && i + 1 < argc) cfg.max_connections = static_cast<size_t>(std::stoi(argv[++i]));
        else { std::cerr << "Unknown argument: " << arg << "\n"; printUsage(argv[0]); return 1; }
    }

    try {
        kestrel::Server server(cfg);
        g_server = &server;

        std::signal(SIGINT,  onSignal);
        std::signal(SIGTERM, onSignal);

        server.run();  // blocks
        std::cout << "\nShutting down...\n";
    } catch (const std::exception& ex) {
        std::cerr << "Fatal: " << ex.what() << "\n";
        return 1;
    }
    return 0;
}
