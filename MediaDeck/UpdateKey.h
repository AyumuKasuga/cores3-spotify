#pragma once

// The public half of the firmware signing key (scripts/update-key). Updates over Wi-Fi
// install only firmware signed by the matching private key. Empty turns them off.
constexpr char UpdatePublicKey[] =
    "-----BEGIN PUBLIC KEY-----\n"
    "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEj2jRB1v/b7GwVW5rMI29btYKvzjZ\n"
    "MBplhJh5ygBWMNhspskql8mz/sJA41XjePiiwUKlzWpIGGhcz5fjktd84A==\n"
    "-----END PUBLIC KEY-----\n"
    ;
