#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ReceiverProtocol {

constexpr size_t packetCapacity = 64;
// Xbox 360 wireless frame format documented by Linux xpad.
constexpr uint8_t presenceInquiry[12] = {0x08, 0x00, 0x0f, 0xc0};

constexpr uint8_t powerOff[12] = {0x00, 0x00, 0x08, 0xc0};

enum class OutputKind : uint8_t { None, Presence, PowerOff, Rumble, LED, BatteryStatus, WakeCommand1, WakeCommand2, WakeCommand3 };

enum class BatterySource { None, Announcement, Status, CombinedStatus };

inline bool hasCombinedBatteryHeader(const uint8_t *packet, size_t length)
{
    return length >= 4 && packet[0] == 0x00 && packet[1] == 0x01 &&
           packet[2] == 0x00 && packet[3] == 0x13;
}

inline BatterySource decodeBatteryStatus(const uint8_t *packet, size_t length, uint8_t &rawBattery)
{
    if (length < 5 || packet[0] != 0 || packet[2] != 0) {
        return BatterySource::None;
    }
    if (packet[1] == 0x00 && packet[3] == 0x13) {
        rawBattery = packet[4];
        return BatterySource::Status;
    }
    if (length == 29 && hasCombinedBatteryHeader(packet, length)) {
        rawBattery = packet[4];
        return BatterySource::CombinedStatus;
    }
    // The connection announcement embeds a controller status record at byte 16.
    if (length >= 18 && packet[1] == 0x0f && packet[3] == 0xf0 && packet[16] == 0x13) {
        rawBattery = packet[17];
        return BatterySource::Announcement;
    }
    return BatterySource::None;
}

inline void makeOutput(OutputKind kind, uint8_t first, uint8_t second, uint8_t (&packet)[12])
{
    for (auto &byte : packet) byte = 0;
    switch (kind) {
        case OutputKind::Presence:
            for (size_t i = 0; i < sizeof(packet); ++i) packet[i] = presenceInquiry[i];
            break;
        case OutputKind::PowerOff:
            for (size_t i = 0; i < sizeof(packet); ++i) packet[i] = powerOff[i];
            break;
        case OutputKind::Rumble:
            packet[1] = 0x01;
            packet[2] = 0x0f;
            packet[3] = 0xc0;
            packet[5] = first;
            packet[6] = second;
            break;
        case OutputKind::LED:
            packet[2] = 0x08;
            packet[3] = 0x40 + (first & 0x0f);
            break;
        case OutputKind::BatteryStatus:
            packet[3] = 0x40;
            break;
        case OutputKind::WakeCommand1:
        case OutputKind::WakeCommand2:
        case OutputKind::WakeCommand3:
            // Commands observed on each slot after Windows 11 resumes from S3.
            packet[0] = 0x01;
            packet[1] = 0x03;
            packet[2] = kind == OutputKind::WakeCommand2 ? 0x08 : 0x09;
            packet[3] = kind == OutputKind::WakeCommand1 ? 0x01 : 0x00;
            break;
        case OutputKind::None:
            break;
    }
}

enum class PacketKind { Ignore, Connected, Disconnected, Input };

struct InputReport {
    uint8_t reportID;
    uint8_t buttons[2];
    uint8_t reserved;
    uint8_t sticks[8];
    uint8_t triggers[2];
};
static_assert(sizeof(InputReport) == 14);

inline int32_t calibratedAxis(int32_t raw, int32_t minimum, int32_t neutralLow,
                              int32_t neutralHigh, int32_t maximum)
{
    if (raw <= minimum) return -32768;
    if (raw >= maximum) return 32767;
    if (raw < neutralLow) return (raw - neutralLow) * 32768 / (neutralLow - minimum);
    if (raw > neutralHigh) return (raw - neutralHigh) * 32767 / (maximum - neutralHigh);
    return 0;
}

inline PacketKind decode(const uint8_t *packet, size_t length, InputReport &report)
{
    if (length < 2) {
        return PacketKind::Ignore;
    }
    if (packet[0] & 0x08) {
        return (packet[1] & 0x80) ? PacketKind::Connected : PacketKind::Disconnected;
    }
    if (length < 18 || packet[1] != 0x01 || packet[4] != 0x00 ||
        hasCombinedBatteryHeader(packet, length)) {
        return PacketKind::Ignore;
    }

    const uint8_t *data = packet + 4;
    report.reportID = 1;
    // The macOS Xbox 360 preset expects A/B/X/Y, shoulders and stick clicks on 1-8.
    report.buttons[0] = (data[3] >> 4) | ((data[3] & 0x03) << 4) | (data[2] & 0xc0);
    // Start, Back, Guide, then D-pad Up/Down/Left/Right on usages 9-15.
    report.buttons[1] = ((data[2] >> 4) & 0x03) | (data[3] & 0x04) | ((data[2] & 0x0f) << 3);
    report.reserved = 0;
    for (size_t i = 0; i < sizeof(report.sticks); ++i) {
        report.sticks[i] = data[6 + i];
    }
    // XUSB Y increases upward. HID Y increases downward. Invert each
    // signed little-endian 16-bit axis without overflowing at -32768.
    report.sticks[2] ^= 0xff;
    report.sticks[3] ^= 0xff;
    report.sticks[6] ^= 0xff;
    report.sticks[7] ^= 0xff;
    report.triggers[0] = data[4];
    report.triggers[1] = data[5];
    return PacketKind::Input;
}

}
