// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/observer.hpp"
#include "tesla_port/ring.hpp"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); std::abort(); } } while (0)
using namespace tesla_port;
static int tests = 0;
static void run(const char* name, void (*test)()) { test(); ++tests; std::printf("PASS %s\n", name); }
static bool roundtrip(const Packet& input, Packet& output) {
  uint8_t wire[kWireCapacity]; const auto size = encodePacket(input, wire, sizeof(wire));
  CHECK(size > 0); Decoder decoder; bool got = false;
  for (size_t i = 0; i < size; ++i) got = decoder.feed(wire[i], output) || got;
  return got;
}
static void protocolRoundtrips() {
  std::mt19937 rng(0x2350c3);
  for (unsigned n = 0; n < 5000; ++n) {
    Packet in, out; in.type = PacketType(1 + rng() % 4); in.sequence = uint16_t(rng()); in.size = uint16_t(rng() % 257);
    for (auto& byte : in.payload) byte = uint8_t(rng());
    CHECK(roundtrip(in, out)); CHECK(in.type == out.type && in.sequence == out.sequence && in.size == out.size);
    CHECK(std::memcmp(in.payload, out.payload, in.size) == 0);
  }
  Packet zero, out; zero.size = kMaxPayload; CHECK(roundtrip(zero, out));
  std::memset(zero.payload, 0xff, kMaxPayload); CHECK(roundtrip(zero, out));
}
static void corruptAndResync() {
  auto good = commandPacket(321, {Operation::SetMode, 2, 2});
  uint8_t wire[kWireCapacity]; const size_t length = encodePacket(good, wire, sizeof(wire));
  for (size_t offset = 0; offset < length - 1; ++offset) {
    Decoder decoder; Packet output; uint8_t corrupted[kWireCapacity]; std::memcpy(corrupted, wire, length);
    corrupted[offset] ^= 0x40; bool accepted = false;
    for (size_t i = 0; i < length; ++i) accepted = decoder.feed(corrupted[i], output) || accepted;
    CHECK(!accepted);
    for (size_t i = 0; i < length; ++i) if (decoder.feed(wire[i], output)) accepted = true;
    CHECK(accepted && output.sequence == 321);
  }
  Decoder decoder; Packet output;
  for (size_t i = 0; i < kWireCapacity * 10; ++i) CHECK(!decoder.feed(1, output));
  // Even a valid command suffix cannot become a command before the delimiter.
  for (size_t i = 0; i < length; ++i) CHECK(!decoder.feed(wire[i], output));
  bool accepted = false;
  for (size_t i = 0; i < length; ++i) accepted = decoder.feed(wire[i], output) || accepted;
  CHECK(accepted && decoder.counters.overflow == 1);
}
static void garbageFuzz() {
  std::mt19937 rng(44); Decoder decoder; Packet output;
  for (unsigned i = 0; i < 1000000; ++i) decoder.feed(uint8_t(rng()), output);
  decoder.feed(0, output);
  const auto good = commandPacket(77, {}); uint8_t wire[kWireCapacity];
  const size_t length = encodePacket(good, wire, sizeof(wire)); bool accepted = false;
  for (size_t i = 0; i < length; ++i) accepted = decoder.feed(wire[i], output) || accepted;
  CHECK(accepted && output.sequence == 77);
}
static void commandValidation() {
  Command decoded;
  CHECK(readCommand(commandPacket(1, {Operation::SetBitrate, 2, 500000}), decoded));
  CHECK(!readCommand(commandPacket(1, {Operation::SetMode, 3, 1}), decoded));
  CHECK(!readCommand(commandPacket(1, {Operation::SetMode, 0, 255}), decoded));
  CHECK(!readCommand(commandPacket(1, {Operation::SetBitrate, 0, 1234}), decoded));
  CHECK(!readCommand(commandPacket(1, {Operation::SetProfile, 0, 4}), decoded));
  CHECK(!readCommand(commandPacket(1, {Operation::SendTest, 0, 0x399}), decoded));
  auto bad = commandPacket(1, {}); bad.size = 5; CHECK(!readCommand(bad, decoded));
  bad = commandPacket(1, {}); bad.type = PacketType::Frame; CHECK(!readCommand(bad, decoded));
}
static void statusContract() {
  Status input; input.bootId = 0xdeadbeef; input.uptimeMs = 0xffffffe0;
  input.benchJumper = true; input.apValid = true; input.apState = 5; input.speedKphX100 = -4000;
  for (uint8_t b = 0; b < 3; ++b) { input.buses[b].rx = 123 * b; input.buses[b].lastRxAgeMs = b ? b : kUnknownAge; }
  auto packet = statusPacket(input, 91); Packet unpacked; Status output;
  CHECK(roundtrip(packet, unpacked)); CHECK(readStatus(unpacked, output));
  CHECK(output.bootId == input.bootId && output.speedKphX100 == -4000 && output.buses[2].rx == 246);
  packet.payload[28] = 9; CHECK(!readStatus(packet, output)); CHECK(output.bootId == input.bootId);
  packet = statusPacket(input, 0); packet.size--; CHECK(!readStatus(packet, output));
}
static void benchGates() {
  CHECK(benchPermission(false, Mode::Bench, false, 0, 0) == ResultCode::JumperRequired);
  CHECK(benchPermission(true, Mode::Silent, false, 0, 0) == ResultCode::NotBench);
  CHECK(benchPermission(true, Mode::Bench, false, 0, 0) == ResultCode::Ok);
  CHECK(benchPermission(true, Mode::Bench, true, 99, 0) == ResultCode::RateLimited);
  CHECK(benchPermission(true, Mode::Bench, true, 100, 0) == ResultCode::Ok);
  CHECK(benchPermission(true, Mode::Bench, true, 10, 0xfffffff0) == ResultCode::RateLimited);
  const auto frame = makeTestFrame(2, 123, 0xabcdef01);
  CHECK(validFrame(frame) && frame.id == 0x702 && frame.data[3] == 2 && get32(frame.data + 4) == 0xabcdef01);
}
static CanFrame apFrame(uint8_t bus, uint32_t id, uint32_t ms, uint8_t state) {
  CanFrame frame; frame.bus = bus; frame.id = id; frame.timestampMs = ms; frame.dlc = 8;
  frame.data[0] = state; frame.data[5] = 4; return frame;
}
static void observerIsolation() {
  Observer observer; Status status;
  observer.observe(apFrame(1, 0x399, 100, 5)); observer.append(status, 100); CHECK(!status.apValid);
  observer.setProfile(Profile::Standard399);
  observer.observe(apFrame(2, 0x399, 100, 5)); observer.append(status, 100); CHECK(!status.apValid);
  observer.observe(apFrame(1, 0x399, 100, 5)); observer.append(status, 100);
  CHECK(status.apValid && status.apState == 5 && status.handsOnState == 1 && status.noaPhase == 1);
  observer.append(status, 1601); CHECK(!status.apValid && status.noaPhase == 0);
  observer.setProfile(Profile::Legacy39B); observer.observe(apFrame(0, 0x39b, 2000, 3));
  observer.append(status, 2000); CHECK(status.apValid && status.apState == 3);
  observer.setProfile(Profile::YL399); observer.append(status, 2001); CHECK(!status.apValid);
  auto frame = apFrame(2, 0x399, 2200, 5); frame.flags = 1;
  observer.observe(frame); observer.append(status, 2200); CHECK(!status.apValid);
  frame.flags = 2; observer.observe(frame); observer.append(status, 2200); CHECK(!status.apValid);
  frame.flags = 0; frame.dlc = 5; observer.observe(frame); observer.append(status, 2200); CHECK(!status.apValid);
}
static void observerSpeedAndRollover() {
  Observer observer; observer.setProfile(Profile::YL399); Status status;
  auto frame = apFrame(2, 0x399, 0xffffff00, 5); observer.observe(frame);
  observer.append(status, 0x100); CHECK(status.apValid);
  CanFrame speed; speed.bus = 2; speed.id = 0x257; speed.dlc = 8; speed.timestampMs = 0x100;
  // raw=1750 -> 100.00 km/h, Intel 12|12.
  speed.data[1] = 0x60; speed.data[2] = 0x6d;
  observer.observe(speed); observer.append(status, 0x100); CHECK(status.speedValid && status.speedKphX100 == 10000);
  speed.data[1] = 0xf0; speed.data[2] = 0xff; observer.observe(speed);
  observer.append(status, 0x100); CHECK(!status.speedValid);
  observer.reset(); observer.append(status, 0x101); CHECK(!status.apValid && !status.speedValid);
}
static void upstreamNoaSession() {
  Observer observer; observer.setProfile(Profile::Standard399); Status status;
  for (uint32_t now = 0; now <= 10000; now += 100) observer.observe(apFrame(1, 0x399, now, 5));
  observer.append(status, 10000); CHECK(status.noaPhase == 2); // shadow READY, no output function exists
  observer.observe(apFrame(1, 0x399, 10100, 3)); observer.append(status, 10100); CHECK(status.noaPhase == 3);
  observer.observe(apFrame(1, 0x399, 11000, 5)); observer.append(status, 11000); CHECK(status.noaPhase == 2);
}
static void ringBackpressure() {
  SpscRing<unsigned, 4> ring; unsigned n;
  for (unsigned i = 0; i < 4; ++i) CHECK(ring.push(i));
  CHECK(!ring.push(9));
  for (unsigned i = 0; i < 4; ++i) { CHECK(ring.pop(n)); CHECK(n == i); }
  CHECK(!ring.pop(n));
}
static void ringConcurrency() {
  SpscRing<uint32_t, 256> ring; constexpr uint32_t count = 300000;
  std::thread producer([&] { for (uint32_t i = 0; i < count; ++i) while (!ring.push(i)) std::this_thread::yield(); });
  for (uint32_t i = 0; i < count; ++i) { uint32_t item; while (!ring.pop(item)) std::this_thread::yield(); CHECK(item == i); }
  producer.join();
}
int main(int argc, char** argv) {
  if (argc == 2 && std::strcmp(argv[1], "--golden") == 0) {
    const auto packet = commandPacket(0x1234, {Operation::SetBitrate, 2, 500000});
    uint8_t wire[kWireCapacity]; const auto size = encodePacket(packet, wire, sizeof(wire));
    for (size_t i = 0; i < size; ++i) std::printf("%02x", wire[i]); std::puts(""); return 0;
  }
  run("COBS/CRC variable-length round trips", protocolRoundtrips);
  run("corruption, overflow, delimiter resynchronization", corruptAndResync);
  run("one million malformed input bytes", garbageFuzz);
  run("strict command validation", commandValidation);
  run("status wire contract", statusContract);
  run("physical jumper, mode and TX rate gates", benchGates);
  run("profile/bus/frame-type/freshness isolation", observerIsolation);
  run("speed SNA, invalidation and millisecond rollover", observerSpeedAndRollover);
  run("upstream NOA session shadow", upstreamNoaSession);
  run("bounded ring backpressure", ringBackpressure);
  run("cross-thread ring ordering", ringConcurrency);
  std::printf("%d test groups passed\n", tests);
}
