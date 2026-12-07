#!/usr/bin/env python3
"""Set or remove the Groq API key on the CoreS3 over USB."""

import argparse
import getpass
import re
import warnings

from provision import Connection


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--forget", action="store_true")
    args = parser.parse_args()
    try:
        with Connection(args.port) as connection:
            connection.handshake()
        if args.forget:
            key = "FORGET"
        else:
            with warnings.catch_warnings():
                warnings.simplefilter("error", getpass.GetPassWarning)
                key = getpass.getpass("Groq API key (hidden): ").strip()
            if not re.fullmatch(r"[a-zA-Z0-9_-]{20,200}", key):
                raise ValueError("The Groq key format was not recognized")
        with Connection(args.port) as connection:
            connection.send(b"VOICE " + key.encode())
            connection.expect(b"OK VOICE", 3)
    except (OSError, ValueError, EOFError, KeyboardInterrupt, getpass.GetPassWarning) as error:
        parser.exit(1, f"{error or 'Voice setup cancelled.'}\n")
    print("Groq key removed." if args.forget else "Voice search is set up on the CoreS3.")


if __name__ == "__main__":
    main()
