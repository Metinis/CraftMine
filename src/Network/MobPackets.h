#pragma once
// Payloads of the mob packets (PacketType::*_MOB_*), big endian like the others.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <glm/glm.hpp>

namespace MobPackets {
    constexpr size_t STATE_SIZE = 27; // u32 id, u8 type, f32 x y z yaw pitch, u8 health, u8 flags
    constexpr size_t MAX_COUNT = 256;

    class Writer {
    public:
        std::vector<uint8_t> bytes;
        void u8(const uint8_t v) { bytes.push_back(v); }
        void u16(const uint16_t v) { bytes.push_back(static_cast<uint8_t>(v >> 8)); bytes.push_back(static_cast<uint8_t>(v)); }
        void u32(const uint32_t v) { for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(v >> s)); }
        void f32(const float v) { uint32_t raw; std::memcpy(&raw, &v, 4); u32(raw); }
        void vec3(const glm::vec3& v) { f32(v.x); f32(v.y); f32(v.z); }
    };

    class Reader {
    public:
        explicit Reader(const std::vector<uint8_t>& data) : data(data) {}
        bool ok() const { return good; }
        size_t left() const { return good ? data.size() - at : 0; }
        uint8_t u8() { return need(1) ? data[at++] : 0; }
        uint16_t u16() {
            if (!need(2)) return 0;
            const uint16_t v = static_cast<uint16_t>(data[at] << 8 | data[at + 1]);
            at += 2;
            return v;
        }
        uint32_t u32() {
            if (!need(4)) return 0;
            uint32_t v = 0;
            for (int i = 0; i < 4; ++i) v = v << 8 | data[at++];
            return v;
        }
        float f32() {
            const uint32_t raw = u32();
            float v;
            std::memcpy(&v, &raw, 4);
            if (!std::isfinite(v)) good = false;
            return v;
        }
        glm::vec3 vec3() { const float x = f32(), y = f32(), z = f32(); return {x, y, z}; }

    private:
        const std::vector<uint8_t>& data;
        size_t at = 0;
        bool good = true;
        bool need(const size_t n) {
            if (!good || data.size() - at < n) good = false;
            return good;
        }
    };

    // The owner of a mob: its id's top 12 bits are the owning player's id.
    inline uint32_t ownerOf(const uint32_t mobId) { return mobId >> 20; }
}
