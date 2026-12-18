#pragma once
#include <cstdint>

// Wire protocol shared with the Android app (see android/.../Protocol.java)
// Every message: [u8 type][u32 length BE][payload]
namespace proto {

constexpr uint16_t VERSION = 8;
constexpr uint16_t LOCAL_PORT = 27183;
constexpr const char* SOCKET_NAME = "phonemonitor"; // Android localabstract socket

// phone -> pc
constexpr uint8_t MSG_HELLO = 0x01;   // u16 version, u32 w, u32 h, u32 refresh_mHz, u32 dpi
constexpr uint8_t MSG_TOUCH = 0x02;   // u8 n, n * {u8 id, u8 state, u16 x, u16 y}  (x,y normalized 0..65535)
constexpr uint8_t MSG_REQ_IDR = 0x03; // empty
constexpr uint8_t MSG_FRAME_ACK = 0x04; // u64 pts_us of a frame the phone just rendered (latency + flow control)

// pc -> phone
constexpr uint8_t MSG_VIDEO_CONFIG = 0x10; // u8 codec (0=h264,1=hevc), u32 w, u32 h, u8 orient (0=land,1=port,2=port180)
constexpr uint8_t MSG_VIDEO_FRAME = 0x11;  // u64 pts_us, u8 flags (1=key), data (Annex-B)
constexpr uint8_t MSG_PC_HELLO = 0x12;     // empty: PC (re)started on an open AOA stream, phone replies with HELLO

constexpr uint8_t TOUCH_DOWN = 0;
constexpr uint8_t TOUCH_MOVE = 1;
constexpr uint8_t TOUCH_UP = 2;

inline void put16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
inline void put32(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v); }
inline void put64(uint8_t* p, uint64_t v) { put32(p, uint32_t(v >> 32)); put32(p + 4, uint32_t(v)); }
inline uint16_t get16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }
inline uint32_t get32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }

} // namespace proto
