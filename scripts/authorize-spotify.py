#!/usr/bin/env python3
"""Link Spotify to the CoreS3 over USB with a one-time PKCE browser sign-in."""
import argparse
import base64
import getpass
import hashlib
import json
import re
import secrets
from urllib.error import HTTPError, URLError
from urllib.parse import parse_qs, urlencode, urlsplit
from urllib.request import Request, urlopen

from provision import Connection

REDIRECT = "http://127.0.0.1:8767/callback"
SCOPES = (
    "user-read-playback-state",
    "user-modify-playback-state",
    "playlist-read-private",
    "playlist-read-collaborative",
    "user-library-read",
    "user-library-modify",
)


def client_id(value):
    if not re.fullmatch(r"[a-fA-F0-9]{32}", value):
        raise argparse.ArgumentTypeError("Enter the 32-character Spotify Client ID.")
    return value


def b64(data):
    return base64.urlsafe_b64encode(data).decode("ascii").rstrip("=")


def callback_code(value, expected_state):
    expected = urlsplit(REDIRECT)
    parsed = urlsplit(value.strip())
    if (parsed.scheme, parsed.netloc, parsed.path) != (expected.scheme, expected.netloc, expected.path):
        raise ValueError(f"Paste the full URL beginning with {REDIRECT}.")
    fields = parse_qs(parsed.query)
    states = fields.get("state", [])
    if len(states) != 1 or not secrets.compare_digest(states[0], expected_state):
        raise ValueError("The authorization did not match this setup session. Start sign-in again.")
    if "error" in fields:
        raise ValueError("Spotify authorization was declined or interrupted.")
    codes = fields.get("code", [])
    if len(codes) != 1:
        raise ValueError("The redirect URL did not contain an authorization code.")
    return codes[0]


def sign_in(id):
    verifier = secrets.token_urlsafe(56)
    state = secrets.token_urlsafe(32)
    params = urlencode({
        "client_id": id,
        "response_type": "code",
        "redirect_uri": REDIRECT,
        "scope": " ".join(SCOPES),
        "code_challenge_method": "S256",
        "code_challenge": b64(hashlib.sha256(verifier.encode()).digest()),
        "state": state,
    })
    print("Open this link and approve the Spotify permissions:")
    print("https://accounts.spotify.com/authorize?" + params, flush=True)
    print("The browser's final page will say it cannot connect. Copy its full address into this terminal.")
    code = callback_code(getpass.getpass("Redirect URL (hidden): "), state)
    form = urlencode({
        "grant_type": "authorization_code",
        "code": code,
        "redirect_uri": REDIRECT,
        "client_id": id,
        "code_verifier": verifier,
    }).encode()
    request = Request("https://accounts.spotify.com/api/token", form,
                      {"Content-Type": "application/x-www-form-urlencoded"})
    try:
        with urlopen(request, timeout=12) as response:
            payload = json.load(response)
    except HTTPError as error:
        raise ValueError(f"Spotify rejected this authorization (HTTP {error.code}). Start sign-in again.") from None
    except URLError:
        raise ValueError("Could not reach Spotify to complete sign-in.") from None
    refresh = payload.get("refresh_token")
    if not isinstance(refresh, str) or not 20 <= len(refresh) <= 900:
        raise ValueError("Spotify did not return a usable refresh token.")
    return {"id": id, "refresh": refresh}


def check_usb(port):
    with Connection(port) as connection:
        try:
            connection.handshake()
        except TimeoutError as error:
            raise OSError(str(error)) from None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--client-id", type=client_id)
    mode.add_argument("--forget", action="store_true")
    args = parser.parse_args()
    try:
        check_usb(args.port)
        body = b"FORGET" if args.forget else json.dumps(
            sign_in(args.client_id), separators=(",", ":"), ensure_ascii=True
        ).encode()
        with Connection(args.port) as connection:
            connection.send(b"SPOTIFY " + body)
            try:
                connection.expect(b"OK SPOTIFY", 5)
            except TimeoutError:
                raise OSError("The firmware did not confirm the Spotify setup.") from None
    except (OSError, ValueError, EOFError, KeyboardInterrupt) as error:
        parser.exit(1, f"{error or 'Spotify setup cancelled.'}\n")
    print("Spotify account removed." if args.forget else "Spotify linked. Open Spotify on the CoreS3.")


if __name__ == "__main__":
    main()
