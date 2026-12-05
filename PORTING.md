# Port of Zion-Configuration from Rust to C++17 / Drogon

Branch: `cpp-port`. `master` keeps the Rust version until this branch builds and
passes its tests.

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
| serde / serde_json | jsoncpp (already a Drogon dependency) or nlohmann/json |
| serde_yaml | yaml-cpp |
| jsonschema | nlohmann json-schema-validator, or an own subset if the schemas allow |
| rusqlite | SQLite C API |
| argon2 | libargon2 (same PHC string format, so existing hashes verify) |
| sha2, base64, hex, uuid | OpenSSL EVP and small helpers |
| rustls, rcgen | OpenSSL (the old "no OpenSSL" rule is dropped) |
| zbus | sd-bus (libsystemd) |
| tracing | spdlog |

JSON library: nlohmann/json, because its to/from conversions map directly onto
the typed config model.

## Source map and status

| Rust source | C++ target | Status |
|---|---|---|
| engine/sysroot, applier | engine core | todo |
| engine/store | store | todo |
| engine/schema | schema | todo |
| engine/manifest | manifest | todo |
| engine/users | users | todo |
| engine/audit | audit | todo |
| engine/backup | backup | todo |
| engine/monitoring | monitoring | todo |
| engine/alert | alert | todo |
| engine/update | update | todo |
| engine/appliers (12) | appliers | todo |
| daemon/main, bootstrap, state | daemon core | todo |
| daemon/engine_bridge, jobs, alert_dispatch | daemon core | todo |
| daemon/server, routes, tls | server | todo |
| daemon/auth, csrf, error, sse | middleware | todo |
| daemon/systemd, update_backend | backends | todo |
| daemon/api (10 modules) | api | todo |
| engine unit tests | tests/engine | todo |
| daemon/tests.rs (HTTP) | tests/http | todo |
| Makefile, Dockerfile, .basecamp.yml | same names | todo |
| meta-webconfig recipes | CMake recipes | todo |
| README, .claude validate stack | updated | todo |

## Order of work

1. Build skeleton: CMake, build image with Drogon, `make build/test/lint`.
2. Engine core: sysroot, applier, store, schema, manifest, users, audit.
3. Engine rest: appliers, monitoring, alert, backup, update.
4. Daemon: sessions, auth, CSRF, TLS, plain-HTTP gate, static files, every API
   module, SSE, background jobs.
5. Tests: port every Rust test; HTTP tests run the daemon against a fake
   sysroot.
6. Remove Rust; update Docker, Yocto, docs.
7. Clean-system verification; compare the two versions over HTTP before the
   Rust tree is deleted.

## Verification

- Every Rust test has a C++ counterpart.
- Before deleting Rust, run both daemons against identical fake sysroots and
  compare responses route by route.
- Build with `-Wall -Wextra -Werror`; tests also run under ASan and UBSan.
- A database, users file and backup written by the Rust version load in C++.

## Not verifiable here

Real hardware behaviour (networkd, RAUC, D-Bus/polkit, GPIO, CAN, serial) and
the Yocto image on a board. Resident-memory and binary-size budgets are
measured and reported, not assumed.
