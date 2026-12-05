# Port of Zion-Configuration from Rust to C++17 / Drogon

Branch: `cpp-port`. The port is complete on this branch and the Rust tree has
been removed; `master` still holds the Rust version.

## Goal and rules

- Like-for-like port. Frontend, HTTP API (paths, methods, status codes, JSON
  shapes), on-disk formats (`config.db`, `users.json`, audit log, backups,
  board manifests, schemas), environment variables and the plain-HTTP/TLS
  ports do not change. A device upgrades without losing settings or logins.
- All Rust is removed at the end (crates, Cargo files, toolchain, vendor
  tarballs, Rust Docker image, Cargo-based Yocto recipe).
- C++17. No raw owning pointers. No shell: external programs are run with an
  argument vector (`posix_spawn`/`execvp`), never a command string.
- No new architecture (no `istate` integration in this port).

## Layout

```
CMakeLists.txt
engine/   include/wc/*.h, src/*.cpp, src/appliers/*.cpp   (no Drogon)
daemon/   src/*.cpp, src/api/*.cpp                        (Drogon)
tests/    engine/*.cpp, http/*.cpp                        (GoogleTest)
```

## Libraries

| Rust | C++ |
|---|---|
| axum, tokio, tower, hyper | Drogon (trantor) |
| tower-sessions (memory store) | own in-memory session store, same cookie rules |
| serde / serde_json | nlohmann/json |
| serde_yaml | yaml-cpp |
| jsonschema | own validation of the descriptor schemas (`engine/src/schema.cpp`) |
| rusqlite | SQLite C API |
| argon2 | libargon2 (same PHC string format, so existing hashes verify) |
| sha2, base64, hex, uuid | OpenSSL EVP and small helpers |
| rustls, rcgen | OpenSSL (the old "no OpenSSL" rule is dropped) |
| zbus | sd-bus (libsystemd) |
| tracing | spdlog |

JSON library: nlohmann/json, because its to/from conversions map directly onto
the typed config model.

## Where things went

| Rust | C++ |
|---|---|
| `crates/webconfig-engine` | `engine/include/wc`, `engine/src` |
| `webconfigd` main, bootstrap, state, routes, auth, csrf, error | `daemon/src/main.cpp`, `app.cpp`, `http.h` |
| server | `daemon/src/server.cpp` |
| tls | `daemon/src/tls.cpp` |
| systemd, update_backend | `daemon/src/backends.cpp` |
| jobs, alert_dispatch | `daemon/src/jobs.cpp` |
| api/* | `daemon/src/api/*` |
| unit and HTTP tests | `tests/engine`, `tests/daemon` |

## Verification done

- 130 GoogleTest cases pass, also under AddressSanitizer and UBSan. They cover
  the behaviour of the Rust tests, merged, not one C++ case per Rust test. The
  one-line "degraded update backend" predicate has no test of its own.
- Both daemons were run on identical fake sysroots with about 200 identical
  requests. Remaining differences: wording of body/query parse errors, a file
  path added to two error messages, random key material, and the restore case
  below.
- A data directory written by the Rust daemon (users, passwords, settings) reads
  the same through the C++ daemon. Encrypted backups restore in both directions.
- Production image: binary 2.9 MB (Rust release build: 8.1 MB). Resident memory
  about 16-18 MB (Rust: 8-29 MB), peak 36 MB while hashing a password. Under a
  32 MB cgroup limit, logins and a 200 MB upload ran without an OOM kill.

## Not verified

Real hardware (networkd, RAUC, D-Bus/polkit, GPIO, CAN, serial), BitBake builds
of the recipes (now in `meta-zion`), arm64/armv7 images, and the web frontend in a browser.

## Behaviour that differs on purpose

- Restore rejects a JSON body that is not an object. Rust accepted e.g. `[1]`
  and silently reset the whole configuration.
- Login issues a new session id.
- Restore (8 MiB) and MCU firmware (4 MiB) honour their declared size limits;
  Rust effectively capped both at 2 MiB.
- A large upload is authenticated from its headers before the body is accepted.
- Values starting with `-` are refused where they become program arguments
  (syslog host, bundle path, ping gateway, hook target, eMMC device).
- The certificate SAN is built without parsing a config string; `key.pem` is
  written 0600; the WireGuard key is written under umask 0077.
- Schema files load in sorted order.
- Static files are served without Last-Modified, range or directory redirects.
- Password hashing runs one at a time to bound memory.
- The target serves the UI on plain HTTP port 80 (`webconfigd.env`), so logins
  are not encrypted there. The session cookie is `Secure` only on TLS.

## Problems carried over from the Rust version (not fixed)

- Rolling back the SSH applier does not restore sshd/getty state.
- Interface, CAN, serial and GPIO names are only weakly validated before they
  are used in file paths and unit text.
- An alert "cleared" event for a disabled rule has no value and is not stored.
- Sessions of a deleted user stay valid until they expire.
- `webconfigd.service` allows writes to `/var/lib/webconfig`, while the daemon
  writes to `/data/webconfig` unless `WEBCONFIG_DATA_DIR` is set. Check this on a
  device before shipping.
