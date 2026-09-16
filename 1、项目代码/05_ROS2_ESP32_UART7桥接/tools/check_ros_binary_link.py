#!/usr/bin/env python3
"""Read-only HELLO/STATE test for the ROS -> ESP32 -> STM32 binary link."""

import argparse
import struct
import time

import serial


MAGIC = b"\xAA\x55"
VERSION = 1
MSG_HELLO = 0x01
MSG_STATE = 0x11
MAX_PAYLOAD = 224


def crc16_ccitt(data: bytes) -> int:
    crc = 0xFFFF
    for value in data:
        crc ^= value << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def make_frame(message_type: int, sequence: int) -> bytes:
    body = struct.pack("<BBHH", VERSION, message_type, sequence & 0xFFFF, 0)
    return MAGIC + body + struct.pack("<H", crc16_ccitt(body))


class Parser:
    def __init__(self) -> None:
        self.buffer = bytearray()

    def push(self, data: bytes):
        self.buffer.extend(data)
        while True:
            start = self.buffer.find(MAGIC)
            if start < 0:
                self.buffer[:] = self.buffer[-1:] if self.buffer[-1:] == MAGIC[:1] else b""
                return
            del self.buffer[:start]
            if len(self.buffer) < 8:
                return
            version, msg_type, sequence, payload_len = struct.unpack_from("<BBHH", self.buffer, 2)
            if version != VERSION or payload_len > MAX_PAYLOAD:
                del self.buffer[0]
                continue
            frame_len = 10 + payload_len
            if len(self.buffer) < frame_len:
                return
            body = bytes(self.buffer[2 : 8 + payload_len])
            expected = struct.unpack_from("<H", self.buffer, 8 + payload_len)[0]
            if crc16_ccitt(body) != expected:
                del self.buffer[0]
                continue
            payload = bytes(self.buffer[8 : 8 + payload_len])
            del self.buffer[:frame_len]
            yield msg_type, sequence, payload


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", default="/dev/ttyUSB0")
    parser.add_argument("--timeout", type=float, default=10.0)
    args = parser.parse_args()

    frames = Parser()
    sequence = 0
    deadline = time.monotonic() + args.timeout
    next_hello = 0.0

    with serial.Serial(args.port, 115200, timeout=0.05, write_timeout=0.1) as port:
        while time.monotonic() < deadline:
            now = time.monotonic()
            if now >= next_hello:
                port.write(make_frame(MSG_HELLO, sequence))
                sequence = (sequence + 1) & 0xFFFF
                next_hello = now + 1.0

            for msg_type, _, payload in frames.push(port.read(port.in_waiting or 1)):
                if msg_type != MSG_STATE or len(payload) < 6:
                    continue
                count, ready_mask, fault_mask, status = struct.unpack_from("<BHHB", payload)
                print(
                    f"STATE count={count}, ready_mask=0x{ready_mask:04X}, "
                    f"fault_mask=0x{fault_mask:04X}, status=0x{status:02X}"
                )
                return 0

    print("No valid STATE frame received before timeout")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
