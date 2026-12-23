"""Host side of the version-1 UART/USB protocol; standard library only."""
from dataclasses import dataclass
import struct
import zlib

MAX_PAYLOAD = 256
WIRE_CAPACITY = 269
STATUS, COMMAND, RESULT, FRAME, LINK_DIAGNOSTICS, FEATURE_PREVIEW, BUSINESS_SNAPSHOT, BUSINESS_CONFIG = range(1, 9)

@dataclass(frozen=True)
class Packet:
    kind: int
    sequence: int
    payload: bytes

def encode(packet: Packet) -> bytes:
    if not 1 <= packet.kind <= 19 or not 0 <= packet.sequence <= 65535 or len(packet.payload) > MAX_PAYLOAD:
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
                if version != 1 or not 1 <= kind <= 19 or size > MAX_PAYLOAD or len(raw) != 10 + size:
                    raise ValueError("header")
                if zlib.crc32(raw[:-4]) != struct.unpack_from("<I", raw, len(raw) - 4)[0]:
                    raise ValueError("CRC")
                packets.append(Packet(kind, sequence, bytes(raw[6:-4])))
            except (ValueError, struct.error):
                self.errors += 1
        return packets

def command(sequence: int, op: int, bus=0, argument=0) -> Packet:
    valid = (op == 1 and bus == 0 and argument == 0 or
             op == 2 and 0 <= bus < 3 and argument in (0, 1, 2, 3) or
             op == 3 and 0 <= bus < 3 and argument in (125000, 250000, 500000, 1000000) or
             op == 4 and bus == 0 and argument in (0, 1) or
             op == 5 and 0 <= bus < 3 and argument == 0 or
             op == 6 and bus == 0 and argument in (0, 1, 2, 3, 4) or
             op in (7, 8, 10, 11) and bus == 0 and argument == 0 or
             op==13 and bus==0 and argument in (0,1) or
             op==12 and bus==0 and 1<=argument<=24 or
             op == 9 and bus == 0 and valid_feature_argument(argument))
    if not valid:
        raise ValueError("invalid command")
    return Packet(COMMAND, sequence, struct.pack("<BBI", op, bus, argument))

def valid_feature_settings(vehicle, turn, buses, preview, delay, stabilize):
    return (vehicle in range(6) and sorted(buses) == [0,1,2] and preview in (0,1) and
            0 <= delay <= 30000 and 1 <= stabilize <= 20 and
            (vehicle == 0 and turn == 0 and not preview or
             vehicle == 4 and turn in (1,2) or vehicle in (1,2,3,5) and turn == 1))

def unpack_feature_settings(argument):
    if not isinstance(argument,int) or not 0 <= argument <= 0xffffffff: raise ValueError('preview argument range')
    vehicle=argument&7;turn=(argument>>3)&3;preview=(argument>>5)&1
    buses=[(argument>>(6+2*n))&3 for n in range(3)]
    delay=(argument>>12)&0x7fff;stabilize=(argument>>27)&31
    if not valid_feature_settings(vehicle,turn,buses,preview,delay,stabilize):raise ValueError('preview settings')
    return dict(vehicle=vehicle,turn_signal=turn,buses=buses,auto_blinker_preview=bool(preview),
                delay_ms=delay,stabilize_seconds=stabilize)

def valid_feature_argument(argument):
    try:unpack_feature_settings(argument);return True
    except (ValueError,TypeError):return False

def pack_feature_settings(vehicle=0,turn=0,buses=(0,1,2),preview=False,delay=2000,stabilize=10):
    if not valid_feature_settings(vehicle,turn,buses,preview,delay,stabilize):raise ValueError('preview settings')
    argument=vehicle|(turn<<3)|(int(preview)<<5)|(delay<<12)|(stabilize<<27)
    for n,bus in enumerate(buses):argument|=bus<<(6+2*n)
    return argument

def empty_features():
    return dict(supported=True,linked=True,**unpack_feature_settings(pack_feature_settings()),
                generation=1,observed_frames=0,decisions=0,last_decision_at_ms=0,last_token=0,
                snapshot_ms=0,last_direction=0,ap_fresh=False,noa_phase=0,armed=False,preview_supported=1,actuators=0)

def decode_feature_snapshot(payload):
    if len(payload)!=48 or payload[0]!=1 or payload[3]>1 or payload[36]>2 or payload[37]>1 or payload[38]>3 or payload[39]>1:
        raise ValueError('feature snapshot schema')
    vehicle,turn,preview=payload[1:4];buses=list(payload[4:7]);stabilize=payload[7];delay=struct.unpack_from('<I',payload,8)[0]
    if not valid_feature_settings(vehicle,turn,buses,preview,delay,stabilize):raise ValueError('feature snapshot settings')
    generation,observed,decisions,last_at,token,at=struct.unpack_from('<6I',payload,12)
    supported,actuators=struct.unpack_from('<2I',payload,40)
    if supported!=1 or actuators!=0:raise ValueError('unsupported feature capability')
    return dict(supported=True,linked=True,vehicle=vehicle,turn_signal=turn,buses=buses,
                auto_blinker_preview=bool(preview),delay_ms=delay,stabilize_seconds=stabilize,
                generation=generation,observed_frames=observed,decisions=decisions,last_decision_at_ms=last_at,
                last_token=token,snapshot_ms=at,last_direction=payload[36],ap_fresh=bool(payload[37]),
                noa_phase=payload[38],armed=bool(payload[39]),preview_supported=supported,actuators=actuators)

def decode_status(payload: bytes) -> dict:
    if len(payload) not in (127, 128):
        raise ValueError("status size")
    gear = payload[127] if len(payload) == 128 else 255
    if gear not in (1, 2, 3, 4, 255):
        raise ValueError("status gear")
    boot, uptime, errors, dropped, jumper, capture, profile, ap_valid, speed_valid, ap, hands, noa, speed = struct.unpack_from("<IIII8Bi", payload)
    if jumper > 1 or capture > 1 or profile > 4 or ap_valid > 1 or speed_valid > 1 or noa > 3:
        raise ValueError("status values")
    buses = []
    for index in range(3):
        mode, bitrate, rx, tx, error, drop, age, last_id, epoch = struct.unpack_from("<B8I", payload, 28 + 33 * index)
        if mode > 3 or bitrate not in (125000, 250000, 500000, 1000000):
            raise ValueError("bus config")
        buses.append(dict(index=index, mode=mode, bitrate=bitrate, rx=rx, tx=tx, errors=error,
                          dropped=drop, last_rx_age_ms=None if age == 0xffffffff else age, last_id=last_id, epoch=epoch))
    return dict(boot_id=boot, uptime_ms=uptime, link_errors=errors, stream_dropped=dropped,
                bench_jumper=bool(jumper), capture=bool(capture), profile=profile, ap_valid=bool(ap_valid),
                speed_valid=bool(speed_valid), ap_state=ap, hands_on=hands, noa_phase=noa,
                speed_kph=speed / 100, gear=gear, gear_valid=gear != 255, buses=buses)

def decode_frame(payload: bytes) -> dict:
    if len(payload) != 19:
        raise ValueError("frame size")
    bus, dlc, flags, can_id, timestamp, data = struct.unpack("<BBBII8s", payload)
    if bus > 2 or dlc > 8 or flags & ~3 or can_id > (0x1fffffff if flags & 1 else 0x7ff):
        raise ValueError("frame values")
    return dict(bus=bus, dlc=dlc, flags=flags, id=can_id, timestamp_ms=timestamp, data=data[:dlc].hex().upper())

def decode_link_diagnostics(payload: bytes) -> dict:
    if len(payload) != 58 or payload[0] != 1 or payload[57] > 1:
        raise ValueError('link diagnostic schema')
    names = ('uart_baud', 'uart_rx_bytes', 'uart_good', 'uart_malformed',
             'uart_crc_errors', 'uart_overflow', 'uart_framing_errors',
             'uart_parity_errors', 'uart_breaks', 'uart_overruns',
             'usb_good', 'usb_malformed', 'usb_crc_errors', 'usb_overflow')
    result = dict(zip(names, struct.unpack_from('<14I', payload, 1)))
    result['uart_rx_high'] = bool(payload[57])
    return result
