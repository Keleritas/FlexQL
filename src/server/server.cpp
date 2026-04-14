#include <iostream>
#include <string>
#include <vector>
#include <memory>
#include <thread>
#include <mutex>
#include <shared_mutex>
#include <atomic>
#include <stdexcept>
#include <csignal>
#include <cstring>

#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "flexql.h"
#include "protocol.h"
#include "net.h"
#include "parser.h"
#include "storage.h"
#include "cache.h"
#include "expiration.h"

// ─── Globals ──────────────────────────────────────────────────────────────────
static std::atomic<bool>  g_running{true};
static Database           g_db;
static LRUCache           g_cache{512};
static std::shared_mutex  g_schema_mutex;   // guards g_db schema (CREATE TABLE)
static std::mutex         g_cache_mutex;    // guards g_cache

// Per-table lock map: table_name → shared_mutex
static std::unordered_map<std::string, std::shared_ptr<std::shared_mutex>> g_table_locks;
static std::mutex g_table_locks_mutex;

static std::shared_ptr<std::shared_mutex> getTableLock(const std::string& name) {
    std::lock_guard<std::mutex> lk(g_table_locks_mutex);
    auto& ptr = g_table_locks[name];
    if (!ptr) ptr = std::make_shared<std::shared_mutex>();
    return ptr;
}

// ─── Row serialisation helpers ────────────────────────────────────────────────
namespace {

void appendU32(std::vector<uint8_t>& buf, uint32_t v) {
    v = toBE32(v);
    uint8_t b[4]; memcpy(b, &v, 4);
    buf.insert(buf.end(), b, b + 4);
}

void appendStr(std::vector<uint8_t>& buf, const char* s, uint32_t len) {
    appendU32(buf, len);
    buf.insert(buf.end(), s, s + len);
}

// Encode one result row into wire format and send it
void sendRow(int fd, int col_count,
             const std::vector<const char*>& values,
             const std::vector<const char*>& col_names) {
    std::vector<uint8_t> payload;
    appendU32(payload, static_cast<uint32_t>(col_count));
    for (int i = 0; i < col_count; i++) {
        const char* nm = col_names[i];
        appendStr(payload, nm, static_cast<uint32_t>(strlen(nm)));
        if (!values[i]) {
            appendU32(payload, 0xFFFFFFFFu);
        } else {
            const char* v = values[i];
            appendStr(payload, v, static_cast<uint32_t>(strlen(v)));
        }
    }
    netSendMsg(fd, MsgType::RESULT_ROW,
               payload.data(), static_cast<uint32_t>(payload.size()));
}

} // anonymous namespace

// ─── Query execution ──────────────────────────────────────────────────────────
static void handleQuery(int fd, const std::string& sql) {
    Statement stmt;
    try {
        stmt = parseSQL(sql);
    } catch (const ParseError& e) {
        netSendStr(fd, MsgType::ERROR, e.what());
        return;
    }

    switch (stmt.kind) {

    // ── CREATE TABLE ──────────────────────────────────────────────────────────
    case StmtKind::CREATE_TABLE: {
        try {
            std::unique_lock<std::shared_mutex> lk(g_schema_mutex);
            g_db.createTable(stmt.create.cols, stmt.create.table);
        } catch (const std::exception& e) {
            netSendStr(fd, MsgType::ERROR, e.what());
            return;
        }
        {
            std::lock_guard<std::mutex> lk(g_cache_mutex);
            g_cache.invalidate(stmt.create.table);
        }
        netSendMsg(fd, MsgType::OK, nullptr, 0);
        break;
    }

    // ── INSERT ────────────────────────────────────────────────────────────────
    case StmtKind::INSERT: {
        auto tbl_lock = getTableLock(stmt.insert.table);
        try {
            std::shared_lock<std::shared_mutex> schema_lk(g_schema_mutex);
            std::unique_lock<std::shared_mutex> row_lk(*tbl_lock);
            g_db.insert(stmt.insert.table,
                        stmt.insert.values,
                        stmt.insert.expires_at);
        } catch (const std::exception& e) {
            netSendStr(fd, MsgType::ERROR, e.what());
            return;
        }
        {
            std::lock_guard<std::mutex> lk(g_cache_mutex);
            g_cache.invalidate(stmt.insert.table);
        }
        netSendMsg(fd, MsgType::OK, nullptr, 0);
        break;
    }

    // ── SELECT ────────────────────────────────────────────────────────────────
    case StmtKind::SELECT: {
        // Check cache
        {
            std::lock_guard<std::mutex> lk(g_cache_mutex);
            const CachedResult* cr = g_cache.get(sql);
            if (cr) {
                for (size_t r = 0; r < cr->rows.size(); r++) {
                    std::vector<const char*> vals(cr->col_names.size());
                    std::vector<const char*> names(cr->col_names.size());
                    for (size_t c = 0; c < cr->col_names.size(); c++) {
                        names[c] = cr->col_names[c].c_str();
                        vals[c]  = cr->is_null[r][c]
                                   ? nullptr
                                   : cr->rows[r][c].c_str();
                    }
                    sendRow(fd, (int)cr->col_names.size(), vals, names);
                }
                netSendMsg(fd, MsgType::DONE, nullptr, 0);
                return;
            }
        }

        // Execute and stream + collect for caching
        CachedResult collected;
        bool         first_row = true;

        auto cb = [&](int col_count,
                      const std::vector<const char*>& values,
                      const std::vector<const char*>& col_names) -> bool {
            // First row: capture column names
            if (first_row) {
                for (int i = 0; i < col_count; i++)
                    collected.col_names.push_back(col_names[i]);
                first_row = false;
            }
            // Stream to client
            sendRow(fd, col_count, values, col_names);

            // Collect for cache
            std::vector<std::string> row_vals(col_count);
            std::vector<bool>        row_null(col_count);
            for (int i = 0; i < col_count; i++) {
                row_null[i] = (values[i] == nullptr);
                row_vals[i] = values[i] ? values[i] : "";
            }
            collected.rows.push_back(std::move(row_vals));
            collected.is_null.push_back(std::move(row_null));
            return true; // continue
        };

        try {
            std::shared_lock<std::shared_mutex> schema_lk(g_schema_mutex);
            // Acquire read locks on involved tables
            auto lkA = getTableLock(stmt.select.table);
            std::shared_lock<std::shared_mutex> row_lkA(*lkA);

            std::shared_ptr<std::shared_mutex> lkB_ptr;
            std::shared_lock<std::shared_mutex> row_lkB;
            if (stmt.select.join.present) {
                lkB_ptr = getTableLock(stmt.select.join.table);
                row_lkB = std::shared_lock<std::shared_mutex>(*lkB_ptr);
            }

            g_db.select(stmt.select.table,
                        stmt.select.columns,
                        stmt.select.where,
                        stmt.select.join,
                        cb);
        } catch (const std::exception& e) {
            netSendStr(fd, MsgType::ERROR, e.what());
            return;
        }

        netSendMsg(fd, MsgType::DONE, nullptr, 0);

        // Store in cache
        if (!collected.col_names.empty()) {
            std::lock_guard<std::mutex> lk(g_cache_mutex);
            g_cache.put(sql, std::move(collected));
        }
        break;
    }

    default:
        netSendStr(fd, MsgType::ERROR, "Unknown statement");
        break;
    }
}

// ─── Per-client handler (runs in its own thread) ──────────────────────────────
static void clientHandler(int fd) {
    std::cout << "[server] Client connected fd=" << fd << "\n";
    try {
        while (true) {
            std::vector<uint8_t> payload;
            MsgType type = netRecvMsg(fd, payload);
            if (type != MsgType::QUERY) break;
            std::string sql(payload.begin(), payload.end());
            handleQuery(fd, sql);
        }
    } catch (...) {
        // client disconnected
    }
    std::cout << "[server] Client disconnected fd=" << fd << "\n";
    ::close(fd);
}

// ─── Signal handler ───────────────────────────────────────────────────────────
static void onSignal(int) { g_running = false; }

// ─── main ─────────────────────────────────────────────────────────────────────
int main(int argc, char* argv[]) {
    int port = 9000;
    if (argc >= 2) port = std::stoi(argv[1]);

    std::signal(SIGINT,  onSignal);
    std::signal(SIGTERM, onSignal);
    std::signal(SIGPIPE, SIG_IGN);

    // Start expiration background thread
    ExpirationManager expMgr(g_db, 1);
    expMgr.start();

    int srv = ::socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) { perror("socket"); return 1; }

    int opt = 1;
    ::setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port        = htons(static_cast<uint16_t>(port));

    if (::bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        perror("bind"); return 1;
    }
    ::listen(srv, 128);
    std::cout << "[server] FlexQL listening on port " << port << "\n";

    while (g_running) {
        sockaddr_in cli{};
        socklen_t   cli_len = sizeof(cli);
        int cfd = ::accept(srv, reinterpret_cast<sockaddr*>(&cli), &cli_len);
        if (cfd < 0) { if (errno == EINTR) continue; break; }

        std::thread(clientHandler, cfd).detach();
    }

    std::cout << "[server] Shutting down...\n";
    expMgr.stop();
    ::close(srv);
    return 0;
}