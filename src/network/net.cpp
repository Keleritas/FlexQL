#include "net.h"
#include <stdexcept>
#include <unistd.h>
#include <arpa/inet.h>
#include <errno.h>
#include <cstring>

uint32_t toBE32(uint32_t v)   { return htonl(v); }
uint32_t fromBE32(uint32_t v) { return ntohl(v); }

void netWriteAll(int fd, const void* buf, size_t len) {
    const char* p = static_cast<const char*>(buf);
    while (len > 0) {
        ssize_t n = ::write(fd, p, len);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            throw std::runtime_error("write failed: " + std::string(strerror(errno)));
        }
        p   += n;
        len -= static_cast<size_t>(n);
    }
}

void netReadAll(int fd, void* buf, size_t len) {
    char* p = static_cast<char*>(buf);
    while (len > 0) {
        ssize_t n = ::read(fd, p, len);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            throw std::runtime_error("read failed / connection closed");
        }
        p   += n;
        len -= static_cast<size_t>(n);
    }
}

void netSendMsg(int fd, MsgType type, const void* payload, uint32_t len) {
    uint8_t  hdr[5];
    hdr[0] = static_cast<uint8_t>(type);
    uint32_t be = toBE32(len);
    memcpy(hdr + 1, &be, 4);
    netWriteAll(fd, hdr, 5);
    if (len > 0 && payload) netWriteAll(fd, payload, len);
}

MsgType netRecvMsg(int fd, std::vector<uint8_t>& payload_out) {
    uint8_t hdr[5];
    netReadAll(fd, hdr, 5);
    MsgType type = static_cast<MsgType>(hdr[0]);
    uint32_t be;
    memcpy(&be, hdr + 1, 4);
    uint32_t len = fromBE32(be);
    payload_out.resize(len);
    if (len > 0) netReadAll(fd, payload_out.data(), len);
    return type;
}