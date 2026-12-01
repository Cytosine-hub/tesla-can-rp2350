"""Host side of the version-1 UART/USB protocol; standard library only."""
from dataclasses import dataclass
import struct
import zlib

MAX_PAYLOAD = 256
WIRE_CAPACITY = 269
STATUS, COMMAND, RESULT, FRAME = range(1, 5)

@dataclass(frozen=True)
class Packet:
    kind: int
    sequence: int
    payload: bytes

def encode(packet: Packet) -> bytes:
    if not 1 <= packet.kind <= 4 or not 0 <= packet.sequence <= 65535 or len(packet.payload) > MAX_PAYLOAD:
        raise ValueError("invalid packet")
    raw = struct.pack("<BBHH", 1, packet.kind, packet.sequence, len(packet.payload)) + packet.payload
    raw += struct.pack("<I", zlib.crc32(raw))
    out = bytearray([0]); start, code = 0, 1
    for value in raw:
        if value == 0:
            out[start] = code; start = len(out); out.append(0); code = 1
        else:
            out.append(value); code += 1
            if code == 255:
                out[start] = code; start = len(out); out.append(0); code = 1
    out[start] = code; out.append(0)
    return bytes(out)

class Decoder:
    def __init__(self):
        self.buffer = bytearray(); self.discard = False; self.errors = 0

    def feed(self, chunk: bytes) -> list[Packet]:
        packets = []
        for value in chunk:
            if value:
                if self.discard:
                    continue
                if len(self.buffer) >= WIRE_CAPACITY - 1:
                    self.discard = True; self.errors += 1
                else:
                    self.buffer.append(value)
                continue
            if self.discard:
                self.buffer.clear(); self.discard = False; continue
            if not self.buffer:
                continue
            encoded = bytes(self.buffer); self.buffer.clear()
            try:
                raw = bytearray(); offset = 0
                while offset < len(encoded):
                    code = encoded[offset]; offset += 1
                    if not code or offset + code - 1 > len(encoded):
                        raise ValueError("COBS")
                    raw.extend(encoded[offset:offset + code - 1]); offset += code - 1
                    if code != 255 and offset < len(encoded):
                        raw.append(0)
                    if len(raw) > MAX_PAYLOAD + 10:
                        raise ValueError("oversize")
                if len(raw) < 10:
                    raise ValueError("short")
                version, kind, sequence, size = struct.unpack_from("<BBHH", raw)
                if version != 1 or not 1 <= kind <= 4 or size > MAX_PAYLOAD or len(raw) != 10 + size:
                    raise ValueError("header")
                if zlib.crc32(raw[:-4]) != struct.unpack_from("<I", raw, len(raw) - 4)[0]:
                    raise ValueError("CRC")
                packets.append(Packet(kind, sequence, bytes(raw[6:-4])))
            except (ValueError, struct.error):
                self.errors += 1
        return packets

def command(sequence: int, op: int, bus=0, argument=0) -> Packet:
    valid = (op == 1 and bus == 0 and argument == 0 or
             op == 2 and 0 <= bus < 3 and argument in (0, 1, 2) or
             op == 3 and 0 <= bus < 3 and argument in (125000, 250000, 500000, 1000000) or
             op == 4 and bus == 0 and argument in (0, 1) or
             op == 5 and 0 <= bus < 3 and argument == 0 or
             op == 6 and bus == 0 and argument in (0, 1, 2, 3))
    if not valid:
        raise ValueError("invalid command")
    return Packet(COMMAND, sequence, struct.pack("<BBI", op, bus, argument))

def decode_status(payload: bytes) -> dict:
    if len(payload) != 127:
        raise ValueError("status size")
    boot, uptime, errors, dropped, jumper, capture, profile, ap_valid, speed_valid, ap, hands, noa, speed = struct.unpack_from("<IIII8Bi", payload)
    if jumper > 1 or capture > 1 or profile > 3 or ap_valid > 1 or speed_valid > 1 or noa > 3:
        raise ValueError("status values")
    buses = []
    for index in range(3):
        mode, bitrate, rx, tx, error, drop, age, last_id, epoch = struct.unpack_from("<B8I", payload, 28 + 33 * index)
        if mode > 2 or bitrate not in (125000, 250000, 500000, 1000000):
            raise ValueError("bus config")
        buses.append(dict(index=index, mode=mode, bitrate=bitrate, rx=rx, tx=tx, errors=error,
                          dropped=drop, last_rx_age_ms=None if age == 0xffffffff else age, last_id=last_id, epoch=epoch))
    return dict(boot_id=boot, uptime_ms=uptime, link_errors=errors, stream_dropped=dropped,
                bench_jumper=bool(jumper), capture=bool(capture), profile=profile, ap_valid=bool(ap_valid),
                speed_valid=bool(speed_valid), ap_state=ap, hands_on=hands, noa_phase=noa,
                speed_kph=speed / 100, buses=buses)

def decode_frame(payload: bytes) -> dict:
    if len(payload) != 19:
        raise ValueError("frame size")
    bus, dlc, flags, can_id, timestamp, data = struct.unpack("<BBBII8s", payload)
    if bus > 2 or dlc > 8 or flags & ~3 or can_id > (0x1fffffff if flags & 1 else 0x7ff):
        raise ValueError("frame values")
    return dict(bus=bus, dlc=dlc, flags=flags, id=can_id, timestamp_ms=timestamp, data=data[:dlc].hex().upper())
