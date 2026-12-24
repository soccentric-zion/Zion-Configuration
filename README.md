# Zion-Configuration

## Project Summary

Zion-Configuration is an on-device configuration service for Zion Yocto and embedded-Linux systems. It is written in C++17 with two principal concerns: the engine library (`engine/`) owns configuration state, schemas, board manifests, system appliers, monitoring, alerts, and persistence; the `webconfigd` daemon (`daemon/`, built on Drogon) exposes the HTTP service, authentication, CSRF protection, section APIs, and server-sent events. The frontend is vanilla JavaScript and is served without a Node build step. JSON schemas drive forms and validation, while `board-manifests/zion.json` supplies board-specific data and a generic fallback supports other environments. The repository also contains a Yocto layer that packages the daemon, static assets, schemas, manifest, and hardened service unit into an image. Existing documentation describes a fake-sysroot harness so RAUC and systemd D-Bus interactions can be replaced by mocks during host tests; this makes the project testable without physical hardware, but does not prove production integration. The Makefile is the documented entry point for debug and release builds, tests, linting, formatting, and a fake-sysroot run. Everything builds inside Docker, so a host needs only make and Docker. Network settings belong to istate, the device service: the UI reads and changes them through it, and a change that could cut the connection is taken back by istate unless it is confirmed in time. This README summarizes repository evidence rather than claiming that a device, TLS certificate, role flow, rollback, or Yocto image has been manually exercised. Consult `docs/` for API, schema, board-manifest, and readiness details.

## Feature Status

| # | Name / Description | Implemented? | Test Coverage? | Manual Test |
|---:|---|---|---|---|
| 1 | CMake build in Docker | Implemented | `make build`, `make test`, `make lint` | [ ] Manual verification required |
| 2 | Configuration store (SQLite `config.db`) | Implemented | Engine tests | [ ] Manual verification required |
| 3 | Schema-driven frontend forms and validation | Implemented | Schema/API tests present by layout; coverage unknown | [ ] Manual verification required |
| 4 | Board manifest loading with Zion and generic data | Implemented | Manifest parsing coverage unknown | [ ] Manual verification required |
| 5 | Drogon daemon and section REST APIs | Implemented | HTTP tests against a fake sysroot | [ ] Manual verification required |
| 6 | TLS serving | Implemented | Automated coverage not confirmed | [ ] Manual verification required |
| 7 | Authentication, roles, and CSRF protection | Implemented | Dedicated breadth unknown | [ ] Manual verification required |
| 8 | SSE monitoring/alert/event delivery | Partial | Integration coverage not confirmed | [ ] Manual verification required |
| 9 | Provisional network changes with rollback window | Implemented | Test presence requires review | [ ] Manual verification required |
| 10 | RAUC and systemd D-Bus real and fake backends | Partial | Fake-sysroot documented; real backend unverified | [ ] Manual verification required |
| 11 | Yocto packaging layer and hardened unit | Implemented | BitBake build not verified | [ ] Manual verification required |
| 12 | arm64 and armv7 images | Partial | Emulated buildx builds not run | [ ] Manual verification required |

## Tests and Commands

```bash
make build
make test
make test-sanitize
make lint
make run
```

The documented validation gate is `make build && make test && make lint`. See [PORTING.md](PORTING.md) for the Rust-to-C++ port and its known differences.

## Limitations

No physical board, browser role flow, TLS deployment, rollback timeout, RAUC update, or Yocto image was manually verified.

## What it is

A field engineer or operator points a browser at the device
(`https://<device>:8443`) and configures system identity, networking, services,
updates, monitoring, logs, alerts, security and I/O, behind authenticated,
role-based access. Network changes are provisional until confirmed.

- One daemon (`webconfigd`), state in SQLite, TLS by default.
- Vanilla JS frontend, no build step.
- Schema-driven forms: a new setting is a schema file, no UI code.
- Real system backends on a device, mocks on a fake sysroot.

## Repository layout

```
engine/            C++ library: config store, appliers, schema, manifest, users, alerts
istate/            client of istate, the device service (gRPC over a Unix socket)
daemon/            webconfigd: Drogon transport, sessions, CSRF, TLS, APIs, SSE, timers
tests/             GoogleTest suites; `fake_istate.h` is an in-process istate
frontend/          vanilla JS
schemas/           *.schema.json
board-manifests/   zion.json and the generic.yaml fallback
docker/            build and runtime images
```

## Building

Needs make and Docker (user in the `docker` group); no sudo.

```bash
make setup           # check Docker, install the buildx plugin if missing
make build           # production image zion-webconfigd
make test            # tests, fake sysroot, no hardware
make test-sanitize   # tests under ASan and UBSan
make lint            # cppcheck and clang-format
make check-protos    # compare istate/proto with Zion-Instrumentation, its owner
make sync-protos     # take the current .proto files
make fmt             # format sources
make run             # run the image, state in ./data
make run-mock        # run against a throw-away fake sysroot
```

## Environment

`WEBCONFIG_PORT` (8443), `WEBCONFIG_PLAIN_PORT` (8080; 80 on the target,
which only redirects to HTTPS), `WEBCONFIG_DATA_DIR`
(`/data/webconfig`; `/pst/webconfig` on the target), `WEBCONFIG_STATIC_DIR`, `WEBCONFIG_SYSROOT`, `WEBCONFIG_HOSTNAME`,
`WEBCONFIG_PLATFORM`, `WEBCONFIG_LOG` (`RUST_LOG` is still read),
`WEBCONFIG_SETUP_CODE_FILE` (`<data dir>/setup-code`), `WEBCONFIG_ISTATE_SOCKET`
(`/run/instrumentation/configuration.sock`).

## First administrator

Creating the first administrator needs the setup code in
`WEBCONFIG_SETUP_CODE_FILE`. On a device the image writes it on first boot and
shows it on the serial console; `make run` and `make run-mock` print one. After
five wrong codes there is a 60 s pause, and restarting the daemon does not give
more tries. The file is deleted once the administrator exists. Without the file
the daemon refuses to create an administrator. A factory reset that removes the
users writes a new code.

## Persistent data

Accounts, settings (`config.db`), certificates and keys live in
`WEBCONFIG_DATA_DIR`, mode 0600.

The self-signed certificate is valid for 824 days and names the host name,
`<host name>.local`, `localhost` and the addresses the device had when it was
made. It never starts before the daemon's build time, so a board without an RTC
battery gets a usable one. It is renewed with the same key 30 days before it
expires, or when the synchronised clock shows it was made at a wrong time
(chrony must have `rtcsync` for the kernel to report that). An uploaded
certificate is never renewed. An address or host name that changes later is not
added; upload a certificate if browsers must trust the device.

## Deploying (Yocto)

The recipes live in [meta-zion](https://github.com/soccentric-zion/meta-zion)
(`recipes-apps/webconfig`), including the systemd unit, environment file and
polkit rule. The polkit rule's service list must match `service_allowlist` in
`board-manifests/zion.json`.

## License

Dual licensed.

- **AGPL-3.0-only:** free for personal use, education, research and prototyping. You can also ship it if you publish your source as the [AGPL](LICENSE) requires.
- **Production license:** for products that keep their source closed, contact info@soccentric.com.

Third-party code in this repository keeps its own license.
