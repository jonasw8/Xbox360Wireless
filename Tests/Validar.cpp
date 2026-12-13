// Offline checks for the candidate descriptor and translation. No IOKit calls.
#include "XboxWirelessReports.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

#ifdef NDEBUG
#error Run with assertions enabled.
#endif

namespace X = XboxWirelessReports;
namespace R = ReceiverProtocol;

static unsigned le(const uint8_t *p, unsigned size = 2)
{
    unsigned n = 0;
    for (unsigned i = 0; i < size; ++i) n |= unsigned(p[i]) << (8 * i);
    return n;
}

// Check the short items used by this descriptor. Not a general HID parser.
static void checkDescriptor()
{
    unsigned id = 0, size = 0, count = 0, depth = 0, bits[2][5]{};
    unsigned page = 0, low = 0, high = 0, usageMin = 0;
    std::vector<unsigned> usages;
    struct Field { unsigned bit, page, usage, width, min, max; };
    // Payload offsets without the ID. Check the layout independently of encode().
    const Field expectedFields[] = {
        {0,1,48,16,0,65535}, {16,1,49,16,0,65535}, {32,1,50,16,0,65535}, {48,1,53,16,0,65535},
        {64,2,197,16,0,1023}, {80,2,196,16,0,1023}, {96,1,57,4,1,8},
        {104,9,1,1,0,1}, {105,9,2,1,0,1}, {107,9,4,1,0,1}, {108,9,5,1,0,1},
        {110,9,7,1,0,1}, {111,9,8,1,0,1}, {115,9,12,1,0,1}, {116,12,547,1,0,1},
        {117,9,14,1,0,1}, {118,9,15,1,0,1}, {120,12,548,1,0,1}
    };
    constexpr unsigned total = sizeof(expectedFields) / sizeof(expectedFields[0]);
    unsigned checked = 0;
    for (size_t pos = 0; pos < sizeof(X::descriptor);) {
        const uint8_t prefix = X::descriptor[pos++];
        const unsigned n = (prefix & 3) == 3 ? 4 : prefix & 3;
        assert(prefix != 0xfe && pos + n <= sizeof(X::descriptor));
        const unsigned value = le(X::descriptor + pos, n);
        pos += n;
        switch (prefix & 0xfc) {
            case 0x04: page = value; break;
            case 0x08: usages.push_back(value); break;
            case 0x14: low = value; break;
            case 0x24: high = value; break;
            case 0x18: usageMin = value; break;
            case 0x28:
                assert(value >= usageMin && value < 65536);
                for (unsigned i = usageMin; i <= value; ++i) usages.push_back(i);
                break;
            case 0xa0:
                assert(page == 1 && usages.size() == 1 && usages[0] == 5 && value == 1);
                ++depth;
                usages.clear();
                break;
            case 0xc0: assert(depth); --depth; break;
            case 0x84: id = value; break;
            case 0x74: size = value; break;
            case 0x94: count = value; break;
            case 0x80: case 0x90:
                assert(depth && id && id <= 4 && size && count);
                if ((value & 1) == 0 && id == 1) {
                    assert(usages.size() == count && (prefix & 0xfc) == 0x80);
                    for (unsigned i = 0; i < count; ++i) {
                        assert(checked < total);
                        const auto &f = expectedFields[checked++];
                        assert(bits[0][id]+i*size == f.bit && page == f.page && usages[i] == f.usage);
                        assert(size == f.width && low == f.min && high == f.max);
                        if (f.usage == 57) assert(value & 0x40);
                    }
                }
                usages.clear();
                bits[(prefix & 0x10) != 0][id] += size * count;
                break;
            case 0xb0: assert(false);
        }
    }
    const unsigned expected[2][5] = {{0,128,0,0,8}, {0,0,0,64,0}};
    assert(!depth && checked == total && !std::memcmp(bits, expected, sizeof(bits)));
    std::puts("Descriptor incl. ID: IN 01=17 04=2, OUT 03=9, 18 HID fields PASS");
}

static void checkInput(const R::InputReport &src)
{
    const auto out = X::encode(src);
    const auto *b = out.main;
    assert(b[0] == 1 && sizeof(out.main) == 17);
    assert((b[14] & 0x24) == 0 && (b[15] & 0x87) == 0 && (b[16] & 0xfe) == 0);
    const unsigned bits[] = {0,1,3,4,6,7,13,14,11,16,12};
    for (unsigned i = 0; i < 11; ++i) {
        unsigned v = (b[14 + bits[i]/8] >> (bits[i]%8)) & 1;
        assert(v == ((src.buttons[i/8] >> (i%8)) & 1u));
    }
    constexpr unsigned directions[] = {0,1,9,8,10,2,6,4,5};
    const unsigned d = (src.buttons[1] >> 3) & 15;
    const bool opposite = (d & 3) == 3 || (d & 12) == 12;
    assert(b[13] <= 8 && directions[b[13]] == (opposite ? 0 : d));
    for (unsigned i = 0; i < 8; i += 2) {
        const int value = int(le(src.sticks + i));
        assert(int(le(b + i + 1)) - 32768 == (value < 32768 ? value : value - 65536));
    }
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned v = le(b + 9 + 2*i);
        assert(v <= 1023 && (v * 255 + 511) / 1023 == src.triggers[i]);
    }
}

static void checkSamples()
{
    for (unsigned i = 0; i < 65536; ++i) {
        R::InputReport in{};
        in.buttons[0] = i & 255;
        in.buttons[1] = (i >> 8) & 127;
        in.triggers[0] = i & 255;
        in.triggers[1] = i >> 8;
        for (unsigned j = 0; j < 8; j += 2) {
            in.sticks[j] = i & 255;
            in.sticks[j+1] = i >> 8;
        }
        checkInput(in);
    }
    uint8_t b[2]{}, raw[29]{0,1,0,0x13};
    assert(!X::battery(nullptr, 0, b));
    for (unsigned len = 0; len < 29; ++len) assert(!X::battery(raw, len, b));
    for (unsigned level = 0; level < 4; ++level) {
        raw[4] = (level << 6) | 0x22;
        assert(X::battery(raw, sizeof(raw), b) && b[0] == 4 && b[1] == level);
    }
    raw[1] = 0;
    assert(X::battery(raw, 5, b) && b[1] == 3);
    uint8_t output[9]{3,15,0,0,50,25,10,0,0}, strong = 0, weak = 0;
    for (unsigned len = 0; len < 9; ++len) assert(!X::rumble(output, len, strong, weak));
    assert(X::rumble(output, 9, strong, weak) && strong == 128 && weak == 64);
    assert(X::rumble(output, 9, strong, weak, 3) && strong == 128 && weak == 64);
    assert(X::rumble(output + 1, 8, strong, weak, 3) && strong == 128 && weak == 64);
    assert(!X::rumble(output + 1, 8, strong, weak));
    assert(!X::rumble(output, 9, strong, weak, 2));
    assert(!X::rumble(nullptr, 9, strong, weak, 3));
    uint8_t truncated[29] = {0,1,0,0x13,0};
    R::InputReport phantom{};
    for (unsigned n = 0; n <= 29; ++n) {
        assert(R::decode(truncated, n, phantom) == R::PacketKind::Ignore);
        assert(X::battery(truncated, n, b) == (n == 29));
    }
    uint8_t announcement[29] = {0,0x0f,0,0xf0};
    announcement[16] = 0x13;
    announcement[17] = 0x63;
    assert(!X::battery(announcement, 29, b));
    output[1] = 0x03;
    assert(!X::rumble(output, 9, strong, weak));
    uint8_t stop[9]{3,255};
    assert(X::rumble(stop, 9, strong, weak) && !strong && !weak);
    assert(X::rumble(stop + 1, 8, strong, weak, 3) && !strong && !weak);
    uint8_t triggerOnly[9]{3,15,100,100,0,0,10,0,0};
    assert(X::rumble(triggerOnly, 9, strong, weak) && !strong && !weak);
    uint8_t sdl[9]{3,15,0,0,100,50,255,0,235};
    assert(X::rumble(sdl,9,strong,weak,3) && strong == 255 && weak == 128);
    uint8_t ack[13]{1,0x20,0x69,9,0,1,0x20,0x0c,0};
    assert(!X::rumble(ack,sizeof(ack),strong,weak,1));
    auto lx = [](int raw) { return R::calibratedAxis(raw,-30500,-13000,-3700,12300); };
    assert(lx(-30500) == -32768 && lx(12300) == 32767);
    assert(lx(-13000) == 0 && lx(-3700) == 0);
    assert(lx(-14938) == -3628 && lx(-9701) == 0 && lx(-4952) == 0);
    int previous = -32768;
    for (int raw = -32768; raw <= 32767; ++raw) {
        const auto value = lx(raw);
        assert(value >= previous && value <= 32767);
        if (raw >= -3700)
            assert(value == R::calibratedAxis(raw,-30500,-6000,-3700,12300));
        // Interval observed with OpenEmuSystem 2.4.1 for 045E:02FD.
        assert((value >= -4096 && value < 4096) == (raw >= -15188 && raw <= -1700));
        previous = value;
    }
    std::puts("LX monotonic, full range and right side preserved PASS");
    std::puts("Synthetic cases PASS");
}

static void checkDelivery()
{
    X::BatteryDelivery delivery{};
    uint8_t report[2]{};
    using Source = R::BatterySource;
    delivery.observe(Source::Announcement, 0x63, 0);
    assert(!delivery.takeDue(10, report));
    delivery.observe(Source::CombinedStatus, 0xe2, 20);
    for (unsigned t : {20u, 270u, 1020u, 3020u}) {
        assert(!delivery.takeDue(t-1, report));
        assert(delivery.takeDue(t, report) && report[0] == 4 && report[1] == 3);
        assert(!delivery.takeDue(t, report));
    }
    delivery.observe(Source::CombinedStatus, 0xe2, 5020);
    assert(!delivery.takeDue(10019, report));
    delivery.observe(Source::CombinedStatus, 0xe2, 10020);
    assert(delivery.takeDue(10020, report) && !delivery.remaining);
    delivery.observe(Source::Status, 0x62, 10021);
    assert(delivery.takeDue(10021, report) && report[1] == 1);
    delivery.observe(Source::CombinedStatus, 0x22, 10022);
    assert(delivery.takeDue(10022, report) && report[1] == 0);
    assert(!delivery.takeDue(10271, report));
    assert(delivery.takeDue(10272, report) && report[1] == 0);
    X::BatteryDelivery reconnected{};
    assert(!reconnected.takeDue(50000, report));
    reconnected.observe(Source::Status, 0x22, 50001);
    assert(reconnected.takeDue(50001, report) && report[1] == 0);
    std::puts("Delivery, refresh, no stale battery on reconnect PASS");
}

// USBPcap, bus 1. Address 2 in the battery captures, address 1 in the sleep capture.
static void replay(const char *path)
{
    FILE *f = std::fopen(path, "rb");
    if (!f) { std::perror(path); }
    assert(f);
    uint8_t h[24];
    assert(std::fread(h,1,24,f) == 24 && le(h,4) == 0xa1b2c3d4 && le(h+20,4) == 249);
    unsigned input = 0, status = 0, announcement = 0, other = 0, before = 0, after = 0;
    while (const auto n = std::fread(h,1,16,f)) {
        assert(n == 16);
        const unsigned size = le(h+8,4);
        assert(size <= 65535);
        std::vector<uint8_t> packet(size);
        assert(std::fread(packet.data(),1,size,f) == size);
        const auto *p = packet.data();
        if (size < 27 || le(p) < 27 || le(p)+29 != size || le(p+10,4) ||
            le(p+17) != 1 || (le(p+19) != 2 && le(p+19) != 1) ||
            p[21] != 0x81 || p[22] != 1 || le(p+23,4) != 29) continue;
        const auto *raw = p + le(p);
        R::InputReport src{};
        const auto kind = R::decode(raw,29,src);
        uint8_t battery[2]{};
        if (X::battery(raw,29,battery)) {
            assert(kind != R::PacketKind::Input && raw[4] == 0xe2);
            assert(battery[0] == 4 && battery[1] == 3);
            ++status;
        } else if (kind == R::PacketKind::Input) {
            checkInput(src);
            const auto x = static_cast<int16_t>(le(src.sticks));
            for (int low : {-6000, -13000}) {
                auto simulated = src;
                const int y = R::calibratedAxis(x, -30500, low, -3700, 12300);
                simulated.sticks[0] = static_cast<uint8_t>(y);
                simulated.sticks[1] = static_cast<uint8_t>(static_cast<uint16_t>(y) >> 8);
                const auto hid = X::encode(simulated);
                const auto lx = le(hid.main + 1);
                if (lx < 28672 || lx >= 36864) ++(low == -6000 ? before : after);
            }
            ++input;
        } else if (raw[1] == 0x0f) ++announcement;
        else ++other;
    }
    assert(std::feof(f) && !std::ferror(f) && input);
    std::fclose(f);
    std::printf("%s  input=%u E2=%u announcement=%u other=%u LX active=%u -> %u\n",
                path,input,status,announcement,other,before,after);
}

int main(int argc, char **argv)
{
    checkDescriptor();
    checkSamples();
    checkDelivery();
    for (int i = 1; i < argc; ++i) replay(argv[i]);
}
