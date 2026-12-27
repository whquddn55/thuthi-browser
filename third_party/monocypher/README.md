# Monocypher 4.0.3

Encryption for the password vault (`host/views/vault.cpp`): Argon2id, XChaCha20-Poly1305 and BLAKE2b.
`monocypher-ed25519.*` (its optional part) checks the signature of updates (`host/views/updater.cpp`).
Unmodified files from <https://monocypher.org/download/monocypher-4.0.3.tar.gz>
(SHA-512 `40904ada5c7ee4f7741733e38b69a30a4b0561cbffba5ffe7c2dce16136d540251ec0d9056ff606510d3b5b708fb8a40db7e0870d4a0b2dc17ba2bfb880f8965`).
The library was audited by Cure53 in 2020. Look at its changelog before updating.
