#pragma once
#include <cstdint>

// Message type tags
enum class MsgType : uint8_t {
    QUERY      = 0x01,   // client → server : SQL string
    RESULT_ROW = 0x02,   // server → client : one result row
    OK         = 0x03,   // server → client : success / no rows
    ERROR      = 0x04,   // server → client : error string
    DONE       = 0x05,   // server → client : end of result set
};

// Wire frame:
//   uint8_t  msg_type
//   uint32_t payload_len  (big-endian)
//   uint8_t  payload[payload_len]
//
// MSG_RESULT_ROW payload:
//   uint32_t col_count
//   for each column:
//     uint32_t name_len  + name bytes
//     uint32_t value_len + value bytes   (0xFFFFFFFF = SQL NULL)