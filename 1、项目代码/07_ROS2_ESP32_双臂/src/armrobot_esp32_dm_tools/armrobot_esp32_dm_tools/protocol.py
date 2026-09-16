import struct


MAGIC = b"\xAA\x55"
VERSION = 1
MSG_HELLO = 0x01
MSG_ENABLE = 0x02
MSG_DISABLE = 0x03
MSG_COMMAND = 0x10
MSG_STATE = 0x11
STATUS_ENABLED = 0x01
STATUS_COMMAND_FRESH = 0x02
STATUS_HOME_VALID = 0x04
MAX_PAYLOAD = 224
MAX_JOINTS = 14


def crc16_ccitt(data: bytes) -> int:
    crc = 0xFFFF
    for value in data:
        crc ^= value << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def make_frame(message_type: int, sequence: int, payload: bytes = b"") -> bytes:
    if len(payload) > MAX_PAYLOAD:
        raise ValueError("payload is too large")
    body = struct.pack("<BBHH", VERSION, message_type, sequence & 0xFFFF, len(payload)) + payload
    return MAGIC + body + struct.pack("<H", crc16_ccitt(body))


def make_command(sequence: int, positions: list[float]) -> bytes:
    if not 1 <= len(positions) <= MAX_JOINTS:
        raise ValueError("joint count must be between 1 and 14")
    valid_mask = (1 << len(positions)) - 1
    payload = struct.pack("<BH", len(positions), valid_mask)
    payload += struct.pack("<" + "f" * len(positions), *positions)
    return make_frame(MSG_COMMAND, sequence, payload)


class FrameParser:
    def __init__(self) -> None:
        self.buffer = bytearray()

    def push(self, data: bytes) -> list[tuple[int, int, bytes]]:
        self.buffer.extend(data)
        frames = []
        while True:
            start = self.buffer.find(MAGIC)
            if start < 0:
                self.buffer[:] = self.buffer[-1:] if self.buffer[-1:] == MAGIC[:1] else b""
                break
            if start:
                del self.buffer[:start]
            if len(self.buffer) < 8:
                break
            version, message_type, sequence, payload_length = struct.unpack_from("<BBHH", self.buffer, 2)
            if version != VERSION or payload_length > MAX_PAYLOAD:
                del self.buffer[0]
                continue
            frame_length = 8 + payload_length + 2
            if len(self.buffer) < frame_length:
                break
            body = bytes(self.buffer[2 : 8 + payload_length])
            received_crc = struct.unpack_from("<H", self.buffer, 8 + payload_length)[0]
            if received_crc != crc16_ccitt(body):
                del self.buffer[0]
                continue
            payload = bytes(self.buffer[8 : 8 + payload_length])
            frames.append((message_type, sequence, payload))
            del self.buffer[:frame_length]
        return frames


def decode_state(payload: bytes) -> dict | None:
    if len(payload) < 6:
        return None
    count, ready_mask, fault_mask, status = struct.unpack_from("<BHHB", payload, 0)
    expected = 6 + count * 14
    if count < 1 or count > MAX_JOINTS or len(payload) != expected:
        return None
    offset = 6
    positions = list(struct.unpack_from("<" + "f" * count, payload, offset))
    offset += count * 4
    velocities = list(struct.unpack_from("<" + "f" * count, payload, offset))
    offset += count * 4
    efforts = list(struct.unpack_from("<" + "f" * count, payload, offset))
    offset += count * 4
    mos_temperatures = list(payload[offset : offset + count])
    offset += count
    rotor_temperatures = list(payload[offset : offset + count])
    return {
        "count": count,
        "ready_mask": ready_mask,
        "fault_mask": fault_mask,
        "status": status,
        "positions": positions,
        "velocities": velocities,
        "efforts": efforts,
        "mos_temperatures": mos_temperatures,
        "rotor_temperatures": rotor_temperatures,
    }
