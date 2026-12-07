#!/usr/bin/env python3
"""Configure the standalone Media Deck's Wi-Fi over USB using .env."""
import argparse
import json
from pathlib import Path

from provision import Connection, ROOT, credentials


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--env", type=Path, default=ROOT / ".env")
    args = parser.parse_args()
    try:
        body = json.dumps(credentials(args.env), separators=(",", ":"), ensure_ascii=False).encode()
        with Connection(args.port) as connection:
            connection.handshake()
            connection.send(b"CONFIG " + body)
            connection.expect(b"OK CONFIG", 4)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    print("Media Deck Wi-Fi saved. The display is restarting.")


if __name__ == "__main__":
    main()
