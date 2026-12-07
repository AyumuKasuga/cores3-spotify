#!/usr/bin/env python3
"""Shared Media Deck USB transport and Wi-Fi configuration helpers."""
import os
from pathlib import Path
import select
import termios
import time
import tty

FIELDS = {"WIFI_SSID": "ssid", "WIFI_PASSWORD": "password"}
ROOT = Path(__file__).resolve().parents[1]


def credentials(path):
    values = {}
    for number, line in enumerate(path.read_text(encoding="utf-8-sig").splitlines(), 1):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        name, sep, value = line.removeprefix("export ").partition("=")
        if not sep:
            raise ValueError(f"Expected NAME=value on line {number}")
        name = name.strip()
        if name not in FIELDS:
            continue
        value = value.strip()
        if value[:1] in ('"', "'"):
            if len(value) < 2 or value[-1] != value[0]:
                raise ValueError(f"Unclosed quote on line {number}")
            value = value[1:-1]
        values[name] = value
    missing = [name for name in FIELDS if name not in values]
    if missing:
        raise ValueError("Missing .env settings: " + ", ".join(missing))
    ssid, password = (values[name].encode() for name in FIELDS)
    if not (1 <= len(ssid) <= 32 and len(password) <= 64):
        raise ValueError("Check the SSID and Wi-Fi password lengths")
    if any(b"\x00" in value for value in (ssid, password)):
        raise ValueError("Credential values cannot contain NUL")
    return {field: values[name] for name, field in FIELDS.items()}


class Connection:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            tty.setraw(self.fd)
            config = termios.tcgetattr(self.fd)
            config[4:6] = [termios.B115200, termios.B115200]
            termios.tcsetattr(self.fd, termios.TCSANOW, config)
        except BaseException:
            os.close(self.fd)
            raise
        self.buffer = b""

    def __enter__(self):
        return self

    def __exit__(self, *_):
        os.close(self.fd)

    def send(self, command):
        data = memoryview(command + b"\n")
        while data:
            if not select.select([], [self.fd], [], 2)[1]:
                raise TimeoutError("USB write timed out")
            data = data[os.write(self.fd, data):]

    def read(self, deadline):
        while b"\n" not in self.buffer:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([self.fd], [], [], remaining)[0]:
                return None
            chunk = os.read(self.fd, 4096)
            if not chunk:
                raise OSError("USB device disconnected")
            self.buffer = (self.buffer + chunk)[-16384:]
        line, _, self.buffer = self.buffer.partition(b"\n")
        return line.rstrip(b"\r")

    def expect(self, prefix, timeout):
        deadline = time.monotonic() + timeout
        while (line := self.read(deadline)) is not None:
            if line.startswith(prefix):
                return line
            if line.startswith(b"ERR "):
                raise ValueError("Device rejected the request")
        raise TimeoutError("Media Deck did not send the expected USB response")

    def handshake(self):
        for _ in range(7):
            self.send(b"HELLO")
            try:
                self.expect(b"OK MEDIADECK", 0.6)
                return
            except TimeoutError:
                continue
        raise TimeoutError("Media Deck did not answer over USB")
