#!/usr/bin/env python3
"""Detailed, read-only diagnosis for the ROS -> ESP32 -> STM32 binary link."""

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


def make_hello(sequence: int) -> bytes:
    body = struct.pack("<BBHH", VERSION, MSG_HELLO, sequence & 0xFFFF, 0)
    return MAGIC + body + struct.pack("<H", crc16_ccitt(body))


def analyze(data: bytes) -> dict:
    result = {
        "magic": 0,
        "valid": 0,
        "state": 0,
        "crc": 0,
        "header": 0,
        "noise": 0,
        "frames": [],
    }
    offset = 0
    while offset < len(data):
        start = data.find(MAGIC, offset)
        if start < 0:
            result["noise"] += len(data) - offset
            break
        result["noise"] += start - offset
        result["magic"] += 1
        if len(data) - start < 8:
            result["header"] += 1
            break
        version, msg_type, sequence, payload_len = struct.unpack_from("<BBHH", data, start + 2)
        if version != VERSION or payload_len > MAX_PAYLOAD:
            result["header"] += 1
            offset = start + 1
            continue
        frame_len = 10 + payload_len
        if len(data) - start < frame_len:
            result["header"] += 1
            break
        body = data[start + 2 : start + 8 + payload_len]
        expected_crc = struct.unpack_from("<H", data, start + 8 + payload_len)[0]
        actual_crc = crc16_ccitt(body)
        if expected_crc != actual_crc:
            result["crc"] += 1
            offset = start + 1
            continue
        result["valid"] += 1
        if msg_type == MSG_STATE:
            result["state"] += 1
        result["frames"].append((msg_type, sequence, payload_len))
        offset = start + frame_len
    return result


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", default="/dev/ttyUSB0")
    parser.add_argument("--timeout", type=float, default=10.0)
    parser.add_argument("--baud", type=int, default=115200)
    args = parser.parse_args()

    received = bytearray()
    sent = 0
    sequence = 0
    deadline = time.monotonic() + args.timeout
    next_hello = 0.0

    with serial.Serial(args.port, args.baud, timeout=0.05, write_timeout=0.2) as port:
        port.reset_input_buffer()
        while time.monotonic() < deadline:
            now = time.monotonic()
            if now >= next_hello:
                frame = make_hello(sequence)
                sent += port.write(frame)
                port.flush()
                sequence = (sequence + 1) & 0xFFFF
                next_hello = now + 0.5
            received.extend(port.read(port.in_waiting or 1))

    report = analyze(bytes(received))
    print(f"TX_BYTES={sent} RX_BYTES={len(received)}")
    print(
        "MAGIC={magic} VALID={valid} STATE={state} CRC_ERROR={crc} "
        "HEADER_ERROR={header} NOISE_BYTES={noise}".format(**report)
    )
    print("FRAMES=", report["frames"][:20])
    print("HEX_FIRST_256=", bytes(received[:256]).hex(" "))
    print("ASCII_FIRST_256=", repr(bytes(received[:256])))

    if report["state"] > 0:
        print("RESULT=PASS: valid STATE frame received")
        return 0
    if len(received) == 0:
        print("RESULT=NO_RETURN: inspect STM32 firmware, PE7/PE8, power and GND")
    elif report["valid"] > 0:
        print("RESULT=VALID_NON_STATE: loopback, echo or incompatible firmware")
    elif report["magic"] > 0 and report["crc"] > 0:
        print("RESULT=CRC_FAILURE: UART corruption, baud mismatch or framing error")
    elif report["magic"] == 0:
        print("RESULT=NO_PROTOCOL_MAGIC: floating RX, text firmware or wrong baud")
    else:
        print("RESULT=MALFORMED_HEADER: incompatible protocol or corrupted UART")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
