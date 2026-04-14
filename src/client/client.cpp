#include "flexql.h"
#include "net.h"
#include "protocol.h"

#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>

// ── Internal handle ───────────────────────────────────────────────────────────
struct FlexQL {
    int fd = -1;
};

// ── Helpers ───────────────────────────────────────────────────────────────────
namespace {

// Decode one RESULT_ROW payload and invoke callback.
// Returns true = continue, false = abort.
bool decodeRow(const std::vector<uint8_t>& payload,
               int (*cb)(void*, int, char**, char**), void* arg) {
    const uint8_t* p = payload.data();

    auto readU32 = [&]() -> uint32_t {
        uint32_t v; memcpy(&v, p, 4); p += 4; return fromBE32(v);
    };

    uint32_t col_count = readU32();

    std::vector<std::string> names(col_count), vals(col_count);
    std::vector<bool>        is_null(col_count, false);

    for (uint32_t i = 0; i < col_count; i++) {
        uint32_t nl = readU32();
        names[i].assign(reinterpret_cast<const char*>(p), nl); p += nl;

        uint32_t vl = readU32();
        if (vl == 0xFFFFFFFFu) {
            is_null[i] = true;
        } else {
            vals[i].assign(reinterpret_cast<const char*>(p), vl); p += vl;
        }
    }

    std::vector<char*> c_vals(col_count), c_names(col_count);
    for (uint32_t i = 0; i < col_count; i++) {
        c_names[i] = const_cast<char*>(names[i].c_str());
        c_vals[i]  = is_null[i] ? nullptr : const_cast<char*>(vals[i].c_str());
    }

    if (cb)
        return cb(arg, static_cast<int>(col_count),
                  c_vals.data(), c_names.data()) == 0;
    return true;
}

// Receive all response messages until DONE or ERROR.
int recvResults(int fd,
                int (*cb)(void*, int, char**, char**),
                void* arg,
                char** errmsg) {
    while (true) {
        std::vector<uint8_t> payload;
        MsgType type;
        try {
            type = netRecvMsg(fd, payload);
        } catch (const std::exception& e) {
            if (errmsg) *errmsg = strdup(e.what());
            return FLEXQL_ERROR;
        }

        if (type == MsgType::OK || type == MsgType::DONE)
            return FLEXQL_OK;

        if (type == MsgType::ERROR) {
            std::string msg(payload.begin(), payload.end());
            if (errmsg) *errmsg = strdup(msg.c_str());
            return FLEXQL_ERROR;
        }

        if (type == MsgType::RESULT_ROW) {
            bool cont = decodeRow(payload, cb, arg);
            if (!cont) {
                // Drain remaining messages
                while (type != MsgType::DONE && type != MsgType::ERROR) {
                    try { type = netRecvMsg(fd, payload); }
                    catch (...) { break; }
                }
                return FLEXQL_OK;
            }
        }
    }
}

} // anonymous namespace

// ── Public API ────────────────────────────────────────────────────────────────
extern "C" {

int flexql_open(const char* host, int port, FlexQL** db) {
    if (!host || !db) return FLEXQL_ERROR;

    addrinfo hints{}, *res = nullptr;
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    std::string port_str = std::to_string(port);

    if (getaddrinfo(host, port_str.c_str(), &hints, &res) != 0)
        return FLEXQL_ERROR;

    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { freeaddrinfo(res); return FLEXQL_ERROR; }

    if (::connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        ::close(fd); freeaddrinfo(res); return FLEXQL_ERROR;
    }
    freeaddrinfo(res);

    *db = new FlexQL{fd};
    return FLEXQL_OK;
}

int flexql_close(FlexQL* db) {
    if (!db) return FLEXQL_ERROR;
    ::close(db->fd);
    delete db;
    return FLEXQL_OK;
}

int flexql_exec(FlexQL* db, const char* sql,
                int (*callback)(void*, int, char**, char**),
                void* arg, char** errmsg) {
    if (!db || !sql) return FLEXQL_ERROR;
    try {
        netSendStr(db->fd, MsgType::QUERY, sql);
    } catch (const std::exception& e) {
        if (errmsg) *errmsg = strdup(e.what());
        return FLEXQL_ERROR;
    }
    return recvResults(db->fd, callback, arg, errmsg);
}

void flexql_free(void* ptr) { free(ptr); }

} // extern "C"