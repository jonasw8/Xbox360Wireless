#pragma once
// Experimental HID child for the 02FD profile.
// Pass the calibrated output from ReceiverProtocol::decode into encode().
#include "ReceiverProtocol.h"

namespace XboxWirelessReports {
// The USB receiver and its interrupt packets stay unchanged.
// Byte offsets and report lengths below include the report ID.
// Xbox One S 02FD. Brake + Accelerator select the matching Apple report
// decoder. The Consumer AC Back element selects View in byte 16.
// Unused buttons are padding, so they never appear as bindable controls.
constexpr uint8_t descriptor[] = {
    0x05,0x01, 0x09,0x05, 0xa1,0x01,              // Generic Desktop, Game Pad
    0x85,0x01,                                    // 01 IN, 17 bytes
    0x09,0x30, 0x09,0x31, 0x09,0x32, 0x09,0x35,   // X Y Z Rz
    0x15,0x00, 0x27,0xff,0xff,0x00,0x00,
    0x75,0x10, 0x95,0x04, 0x81,0x02,
    0x05,0x02, 0x09,0xc5, 0x09,0xc4,              // Brake, Accelerator
    0x26,0xff,0x03, 0x95,0x02, 0x81,0x02,         // 0..1023 in LE16
    0x05,0x01, 0x09,0x39, 0x15,0x01, 0x25,0x08,   // Hat, 0 is null
    0x75,0x04, 0x95,0x01, 0x81,0x42, 0x81,0x03,
    0x05,0x09, 0x15,0x00, 0x25,0x01, 0x75,0x01,
    0x19,0x01, 0x29,0x02, 0x95,0x02, 0x81,0x02,   // A, B
    0x95,0x01, 0x81,0x03,
    0x19,0x04, 0x29,0x05, 0x95,0x02, 0x81,0x02,   // X, Y
    0x95,0x01, 0x81,0x03,
    0x19,0x07, 0x29,0x08, 0x95,0x02, 0x81,0x02,   // LB, RB
    0x95,0x03, 0x81,0x03,
    0x09,0x0c, 0x95,0x01, 0x81,0x02,              // Menu
    0x05,0x0c, 0x0a,0x23,0x02, 0x81,0x02,         // Guide (AC Home)
    0x05,0x09, 0x19,0x0e, 0x29,0x0f,
    0x95,0x02, 0x81,0x02,                         // L3, R3
    0x95,0x01, 0x81,0x03,
    0x05,0x0c, 0x0a,0x24,0x02, 0x81,0x02,         // View (AC Back)
    0x95,0x07, 0x81,0x03,
    0x06,0x00,0xff, 0x15,0x00, 0x26,0xff,0x00,
    0x85,0x03, 0x19,0x01, 0x29,0x08,
    0x75,0x08, 0x95,0x08, 0x91,0x02,              // 03 OUT, 9 bytes
    0x85,0x04, 0x09,0x09, 0x95,0x01, 0x81,0x02,   // 04 IN, 2 bytes
    0xc0
};

struct Input {
    uint8_t main[17];
};
static_assert(sizeof(Input) == 17);

inline Input encode(const ReceiverProtocol::InputReport &src)
{
    Input out{};
    out.main[0] = 1;
    for (unsigned i = 0; i < 8; i += 2) {
        out.main[1 + i] = src.sticks[i];
        out.main[2 + i] = src.sticks[i + 1] ^ 0x80;
    }
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned value = (src.triggers[i] * 1023u + 127u) / 255u;
        out.main[9 + 2*i] = static_cast<uint8_t>(value);
        out.main[10 + 2*i] = static_cast<uint8_t>(value >> 8);
    }
    // Index bits: up, down, left, right. Contradictory directions map to neutral.
    constexpr uint8_t hat[16] = {0, 1, 5, 0, 7, 8, 6, 0, 3, 2, 4, 0, 0, 0, 0, 0};
    const uint8_t first = src.buttons[0];
    const uint8_t second = src.buttons[1];
    out.main[13] = hat[(second >> 3) & 15];
    out.main[14] = (first & 0x03) | ((first & 0x0c) << 1) | ((first & 0x30) << 2);
    out.main[15] = ((first & 0xc0) >> 1) | ((second & 1) << 3) | ((second & 4) << 2);
    out.main[16] = (second >> 1) & 1;
    return out;
}

inline bool battery(ReceiverProtocol::BatterySource source, uint8_t raw, uint8_t (&out)[2])
{
    if (source != ReceiverProtocol::BatterySource::Status &&
        source != ReceiverProtocol::BatterySource::CombinedStatus) return false;
    out[0] = 4;
    out[1] = raw >> 6;
    return true;
}

inline bool battery(const uint8_t *packet, size_t size, uint8_t (&out)[2])
{
    if (!packet) return false;
    uint8_t raw = 0;
    const auto source = ReceiverProtocol::decodeBatteryStatus(packet, size, raw);
    return battery(source, raw, out);
}

// One instance per connected HID child, driven exclusively on the slot work loop.
// A HID listener can attach after the first measurement, even if handleReport succeeded.
struct BatteryDelivery {
    uint64_t dueMS = 0;
    uint64_t lastSentMS = 0;
    uint8_t level = 0xff;
    uint8_t remaining = 0;

    void observe(ReceiverProtocol::BatterySource source, uint8_t raw, uint64_t nowMS)
    {
        uint8_t report[2];
        if (!battery(source, raw, report)) return;
        if (level != report[1]) {
            level = report[1];
            remaining = 4;
            dueMS = nowMS;
        } else if (!remaining && nowMS - lastSentMS >= 4000) {
            // Only a fresh receiver sample can re-arm after the initial retries.
            remaining = 1;
            dueMS = nowMS;
        }
    }

    bool takeDue(uint64_t nowMS, uint8_t (&report)[2])
    {
        if (!remaining || nowMS < dueMS) return false;
        report[0] = 4;
        report[1] = level;
        lastSentMS = nowMS;
        --remaining;
        // First reading, then 250, 1000 and 3000 ms after it.
        dueMS = nowMS + (remaining == 3 ? 250 : remaining == 2 ? 750 : 2000);
        return true;
    }
};

inline uint8_t motor(unsigned percent)
{
    return percent >= 100 ? 255 : static_cast<uint8_t>((percent * 255 + 50) / 100);
}

// A caller may pass the ID in the first byte, in options, or in both.
inline bool rumble(const uint8_t *bytes, size_t size, uint8_t &strong, uint8_t &weak,
                   uint8_t reportID = 0)
{
    if (!bytes || (reportID && reportID != 3)) return false;
    if (size == 9 && bytes[0] == 3) ++bytes;
    else if (size != 8 || reportID != 3) return false;
    if (bytes[0] != 0x0f && bytes[0] != 0xff) return false;
    // Payload bytes 1 and 2 drive trigger motors that the 360 does not have.
    strong = motor(bytes[3]);
    weak = motor(bytes[4]);
    return true;
}
}
