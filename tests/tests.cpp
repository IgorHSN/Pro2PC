#include <cmath>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <vector>

#include "mapping.h"
#include "protocol.h"

using namespace s2;

static int g_failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("FAILED %s:%d  %s\n", __FILE__, __LINE__, #cond);                          \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (0)

static bool Near(float a, float b, float tolerance = 0.01f) {
    return std::fabs(a - b) <= tolerance;
}

static std::vector<uint8_t> Hex(std::string_view text) {
    std::vector<uint8_t> out;
    int high = -1;
    for (char c : text) {
        const int v = c >= '0' && c <= '9'   ? c - '0'
                      : c >= 'a' && c <= 'f' ? c - 'a' + 10
                      : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                             : -1;
        if (v < 0) {
            continue;
        }
        if (high < 0) {
            high = v;
        } else {
            out.push_back(static_cast<uint8_t>(high * 16 + v));
            high = -1;
        }
    }
    return out;
}

static Key ToKey(std::string_view text) {
    Key key{};
    const auto bytes = Hex(text);
    std::copy_n(bytes.begin(), 16, key.begin());
    return key;
}

static void TestInput() {
    std::vector<uint8_t> d(63, 0);
    d[4] = 0x08;                            // A
    d[7] = 0x02;                            // GL
    d[10] = 0x34, d[11] = 0x12, d[12] = 0xAB; // x = 0x234, y = 0xAB1
    d[0x1F] = 0xA5, d[0x20] = 0x0E;         // gauge = 3749
    auto r = ParseInput05(d);
    CHECK(r && r->buttons == (BtnA | BtnGL));
    CHECK(r->lx == 0x234 && r->ly == 0xAB1);
    CHECK(r->batteryGauge == 3749);
    CHECK(!r->hasMotion); // sensors still off
    d[0x2A] = 1;
    d[0x34] = 0xFF, d[0x35] = 0x0F; // accel Z = 4095 -> 1 g
    d[0x36] = 0x00, d[0x37] = 0x80; // gyro X = -32768 -> -2000 degrees/s
    r = ParseInput05(d);
    CHECK(r->hasMotion && Near(r->accelG.z, 1.0f) && Near(r->gyroDps.x, -2000.0f, 0.1f));
    CHECK(!ParseInput05(std::span(d).first(15)));
}

static void TestInput09() {
    // Real report, captured from a controller at rest (without the ID).
    auto d = Hex("e1 1f 00 00 00 02 28 85 70 08 85 38 00 00 1e a6 44 00 0c 02 30 b1 69 01 f2 35");
    auto r = ParseInput09(d);
    CHECK(r && r->buttons == 0 && !r->hasMotion);
    CHECK(r->batteryLevel == 7 && r->charging);
    CHECK(BatteryPercent(0) == 10 && BatteryPercent(7) == 80 && BatteryPercent(9) == 100);
    CHECK(BatteryPercent(-1) == -1 && BatteryPercent(10) == -1);
    CHECK(r->lx == 0x802 && r->ly == 0x852 && r->rx == 0x870 && r->ry == 0x850);
    Calibration c;
    CHECK(NormalizeStick(r->lx, r->ly, c.left, 0.05f).y > 0.0f); // would drift on its own
    CenterSticks(c, *r);
    CHECK(NormalizeStick(r->lx, r->ly, c.left, 0.05f).y == 0.0f);
    InputReport held;
    held.lx = 3600;
    CenterSticks(c, held);
    CHECK(c.left.x.neutral == 0x802); // a pushed stick does not become the center

    d[2] = 0x21, d[3] = 0x48, d[4] = 0x1C;
    r = ParseInput09(d);
    CHECK(r->buttons == (BtnB | BtnZR | BtnUp | BtnMinus | BtnGR | BtnGL | BtnC));
}

static void TestCalibration() {
    // Real examples published in memory_layout.md.
    const auto left = ParseStickCalibration(Hex("B3 67 83 2E 66 5E 3A 06 5F"));
    CHECK(left && left->x.neutral == 0x7B3 && left->y.neutral == 0x836);
    CHECK(left->x.max == 0x62E && left->y.max == 0x5E6);
    CHECK(left->x.min == 0x63A && left->y.min == 0x5F0);
    CHECK(!ParseStickCalibration(std::vector<uint8_t>(9, 0xFF)));
    CHECK(!ParseStickCalibration(std::vector<uint8_t>(9, 0x00)));

    Calibration c;
    std::vector<uint8_t> block(0x40, 0xFF);
    ApplyCalibrationBlock(c, kFlashUserLeftStick, block); // no marker: ignored
    CHECK(!c.sticksFromDevice && c.left.x.neutral == 2048);
    const auto gyro = Hex("3B E0 D3 41 C6 60 6A BC 4D D7 A2 BB 71 1E DD 37");
    std::copy(gyro.begin(), gyro.end(), block.begin());
    ApplyCalibrationBlock(c, kFlashGyro, block);
    CHECK(Near(c.gyroBiasDps.x, -0.8196f, 0.001f) && Near(c.gyroBiasDps.y, -0.2847f, 0.001f));
    Calibration blank;
    ApplyCalibrationBlock(blank, kFlashGyro, std::vector<uint8_t>(0x40, 0xFF)); // NaN
    CHECK(blank.gyroBiasDps.x == 0.0f);

    const StickCalibration& s = *left;
    CHECK(NormalizeStick(s.x.neutral, s.y.neutral, s, 0.05f).x == 0.0f);
    CHECK(Near(NormalizeStick(s.x.neutral + s.x.max, s.y.neutral, s, 0.05f).x, 1.0f));
    CHECK(Near(NormalizeStick(s.x.neutral - s.x.min, s.y.neutral, s, 0.05f).x, -1.0f));
    CHECK(Near(NormalizeStick(0, s.y.neutral, s, 0.05f).x, -1.0f)); // beyond the limit
    const auto diagonal = NormalizeStick(4095, 4095, s, 0.05f);
    CHECK(Near(std::hypot(diagonal.x, diagonal.y), 1.0f));
    CHECK(NormalizeStick(s.x.neutral + 60, s.y.neutral, s, 0.05f).x == 0.0f); // deadzone
    const float edge = NormalizeStick(s.x.neutral + 90, s.y.neutral, s, 0.05f).x;
    CHECK(edge > 0.0f && edge < 0.02f); // leaves the deadzone without a jump
}

static void TestCommands() {
    CHECK(BuildCommand(Bus::Bluetooth, 0x0C, 0x02, Hex("2f 00 00 00")) ==
          Hex("0c 91 01 02 00 04 00 00 2f 00 00 00"));
    CHECK(BuildFlashRead(Bus::Bluetooth, 0x13040) ==
          Hex("02 91 01 04 00 08 00 00 40 7e 00 00 40 30 01 00"));
    auto reply = Hex("02 01 00 04 10 78 00 00 40 00 00 00 40 30 01 00");
    reply.resize(0x50, 0x5A);
    const auto block = ParseFlashReply(reply, 0x13040);
    CHECK(block && (*block)[0] == 0x5A && (*block)[0x3F] == 0x5A);
    CHECK(!ParseFlashReply(reply, 0x13080)); // reply from another address
    CHECK(!ParseFlashReply(std::span(reply).first(0x4F), 0x13040));

    // The app must not send commands that write to the controller during initialization.
    for (Bus bus : {Bus::Usb, Bus::Bluetooth}) {
        for (const Command& c : InitSequence(bus)) {
            CHECK(c.command != 0x02 && c.command != 0x0D && c.command != 0x15);
            CHECK(!(c.command == 0x03 && c.subcommand >= 0x07 && c.subcommand <= 0x09));
        }
    }
}

static void TestRumble() {
    const auto usb = BuildRumble(Bus::Usb, 0x13, 0, 0, 1.0f);
    CHECK(usb[0] == 0x02 && usb[1] == 0x53 && usb[17] == 0x53);
    // Idle frame: only the 0x187 and 0x112 frequencies.
    CHECK(usb[2] == 0x87 && usb[3] == 0x01 && usb[4] == 0x20 && usb[5] == 0x11 && usb[6] == 0x00);
    const auto full = BuildRumble(Bus::Bluetooth, 0, 255, 255, 1.0f);
    CHECK(full[0] == 0x00);
    const int high = ((full[3] & 0xFC) << 4) | ((full[4] & 0x0F) << 12);
    const int low = (full[5] & 0xC0) | (full[6] << 8);
    CHECK(high == (29000 & ~0x3F) && low == (29000 & ~0x3F));
    CHECK(BuildRumble(Bus::Usb, 0, 255, 255, 9.0f)[6] == full[6]); // strength capped at 100%
}

static void TestBluetooth() {
    const auto sync = ParseAdvertisement(
        Hex("01 00 03 7e 05 69 20 00 01 00 00 00 00 00 00 00 0f 00 00 00 00 00 00 00"));
    CHECK(sync && sync->vendor == kVendorId && sync->product == kProductId && sync->host == 0);
    const auto back = ParseAdvertisement(
        Hex("01 00 03 7e 05 69 20 00 01 00 5f 11 85 eb f1 48 0f 00 00 00 00 00 00 00"));
    CHECK(back && back->host == 0x48F1EB85115FULL);
    CHECK(PairingAddresses(0x48F1EB3AEB81ULL) == Hex("00 02 81 eb 3a eb f1 48 81 eb 3a eb f1 48"));

    // Real exchange between console and controller, published in commands.md.
    const auto answer = PairingResponse(ToKey("3503e92982877124bea80c664615834b"),
                                        ToKey("5cf6ee792cdf05e1ba2b6325c41a5f10"),
                                        ToKey("6fc6df8ad8fedf15bb8c15e91f320544"));
    CHECK(answer && *answer == ToKey("134c97f511b9b6dd4d86fd40f536e9ed"));
}

static void TestMapping() {
    Gamepad pad;
    MappingOptions options;
    pad.buttons = BtnB;
    CHECK(ToXbox(pad, options).buttons == XbA); // by position
    options.matchLetters = true;
    CHECK(ToXbox(pad, options).buttons == XbB); // by printed letter
    pad.buttons = BtnZL | BtnGL | BtnHome;
    CHECK(ToXbox(pad, options).buttons == XbGuide && ToXbox(pad, options).leftTrigger == 255);
    options.gl = 1;
    CHECK(ToXbox(pad, options).buttons == (XbGuide | XbA));
    options.gl = 999; // invalid value from the file
    CHECK(ToXbox(pad, options).buttons == XbGuide);
    pad.left = {1.0f, -1.0f};
    CHECK(ToXbox(pad, options).lx == 32767 && ToXbox(pad, options).ly == -32767);

    // Resting on a table: gravity on controller +Z, y = -1 in DSU.
    Gamepad flat;
    flat.accelG = {0, 0, 1};
    flat.gyroDps = {10, 20, 30};
    const DsuMotion m = ToDsuMotion(flat);
    CHECK(m.accel.y == -1.0f && m.accel.x == 0.0f && m.accel.z == 0.0f);
    CHECK(m.pitch == 10.0f && m.yaw == -30.0f && m.roll == 20.0f);
}

static void TestDsu() {
    const char* text = "123456789";
    CHECK(Crc32({reinterpret_cast<const uint8_t*>(text), 9}) == 0xCBF43926);
    Gamepad pad;
    const auto data = BuildDsuPadData(1, 2, {true, false}, pad, 3);
    CHECK(data.size() == 100 && std::memcmp(data.data(), "DSUS", 4) == 0);
    CHECK(BuildDsuPortInfo(1, 0, {true, false}).size() == 32);
    CHECK(BuildDsuVersion(1).size() == 22);

    auto request = Hex("44 53 55 43 e9 03 04 00 00 00 00 00 01 00 00 00 00 00 10 00");
    const uint32_t crc = Crc32(request);
    DsuRequest parsed;
    CHECK(!ParseDsuRequest(request, parsed)); // wrong CRC
    std::memcpy(&request[8], &crc, 4);
    CHECK(ParseDsuRequest(request, parsed) && parsed.type == kDsuVersion);
    request[6] = 0xFF; // declared length larger than the packet
    CHECK(!ParseDsuRequest(request, parsed));
}

int main() {
    TestInput();
    TestInput09();
    TestCalibration();
    TestCommands();
    TestRumble();
    TestBluetooth();
    TestMapping();
    TestDsu();
    std::printf(g_failures ? "%d checks failed\n" : "All tests passed\n",
                g_failures);
    return g_failures != 0;
}
