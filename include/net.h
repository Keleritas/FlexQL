#pragma once

#include "protocol.h"
#include <string>
#include <vector>
#include <cstdint>

// Low-level helpers (throw std::runtime_error on failure)
void netWriteAll(int fd, const void* buf, size_t len);
void netReadAll (int fd, void*       buf, size_t len);

// Framed message send/receive
void    netSendMsg(int fd, MsgType type, const void* payload, uint32_t len);
MsgType netRecvMsg(int fd, std::vector<uint8_t>& payload_out);

// Convenience: send a string payload
inline void netSendStr(int fd, MsgType type, const std::string& s) {
    netSendMsg(fd, type,
               s.empty() ? nullptr : s.data(),
               static_cast<uint32_t>(s.size()));
}

// Big-endian helpers
uint32_t toBE32(uint32_t v);
uint32_t fromBE32(uint32_t v);