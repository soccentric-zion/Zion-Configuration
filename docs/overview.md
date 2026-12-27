# Zion-Configuration

## Project Summary

Zion-Configuration is an on-device configuration service for Zion Yocto and embedded-Linux systems. It is written in C++17 with two principal concerns: the engine library (`engine/`) owns the UI's own state, schemas, board manifests, monitoring, alerts, and persistence; the `webconfigd` daemon (`daemon/`, built on Drogon) exposes the HTTP service, authentication, CSRF protection, section APIs, and server-sent events. The frontend is vanilla JavaScript and is served without a Node build step. JSON schemas drive forms and validation, while `board-manifests/zion.json` supplies board-specific data and a generic fallback supports other environments. Tests run against a fake sysroot and an in-process istate, so they need no hardware, but they do not prove production integration. The Makefile is the documented entry point for debug and release builds, tests, linting, formatting, and a fake-sysroot run. Everything builds inside Docker, so a host needs only make and Docker. Device settings, services, logs, pins and updates belong to istate, the device service: the UI reads and changes them through it, and a network change is taken back by istate unless it is confirmed in time. This README summarizes repository evidence rather than claiming that a device, TLS certificate, role flow, rollback, or Yocto image has been manually exercised. Consult `docs/` for API, schema, board-manifest, and readiness details.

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
| 9 | Network changes on trial, confirmed through istate | Implemented | API tests against an in-process istate | [ ] Manual verification required |
| 10 | Updates through istate and Zion-OTA-Agent, upload streamed | Implemented | API tests against an in-process istate | [ ] Manual verification required |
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

The documented validation gate is `make build && make test && make lint`. See [PORTING.md](../PORTING.md) for the Rust-to-C++ port and its known differences.

## Limitations

No physical board, browser role flow, TLS deployment, rollback timeout, A/B update, or Yocto image was manually verified.

## What it is

A field engineer or operator points a browser at the device
(`https://<device>:8443`) and configures system identity, networking, services,
updates, monitoring, logs, alerts, security and I/O, behind authenticated,
role-based access. Network changes are provisional until confirmed.

- One daemon (`webconfigd`), state in SQLite, TLS by default.
- Vanilla JS frontend, no build step.
- Schema-driven forms: a new setting is a schema file, no UI code.
- No privileges: `webconfigd` writes only its own data directory. istate does
  everything else, over `/run/instrumentation/configuration.sock`.

## Repository layout

```
engine/            C++ library: config store, schema, manifest, users, alerts
istate/            client of istate, the device service (gRPC over a Unix socket)
daemon/            webconfigd: Drogon transport, sessions, CSRF, TLS, APIs, SSE, timers
tests/             GoogleTest suites, and `frontend/` for Node's test runner; `fake_istate.h` is an in-process istate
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
`WEBCONFIG_SETUP_CODE_FILE` (`<data dir>/setup-code`; when set, a missing code is created until an administrator exists), `WEBCONFIG_ISTATE_SOCKET`
(`/run/instrumentation/configuration.sock`).

## First administrator

Creating the first administrator needs the setup code in
`WEBCONFIG_SETUP_CODE_FILE`. On a device the image writes it on first boot and
shows it on the serial console; `make run` and `make run-mock` print one. After
five wrong codes there is a 60 s pause, and restarting the daemon does not give
more tries. The file is deleted once the administrator exists. Without the file
the daemon refuses to create an administrator. After a
factory reset the device makes a new code.

## Reads and the disk

While an update is written, one file operation on `/pst` can take a second. A
request that only reads therefore does not use it: settings, accounts and alert
history are answered from memory, and `config.db` stays open. Reads run in
parallel, so one that waits for istate holds up no other. A change is answered
only once it is on the disk (`synchronous = FULL`), its audit entry included;
only the last alert events may be lost in a power cut. The audit log page and
the diagnostics file do read the disk. When the journal does not keep up, the
oldest log messages are dropped. `tests/slow_disk_test.sh` checks this with the
real daemon.

## Reset

`POST /api/v1/system/factory-reset` with `{"confirm":"RESET","mode":...}` orders
the reset through istate, which restarts the device and clears it while it
starts. The answer means "ordered"; the outcome is known only after the restart.
If istate refuses or is away, nothing is erased.

| Mode | Erased | Kept |
|---|---|---|
| `settings` (system reset) | device settings, state and logs; settings, audit log, alert history and certificate of this service | accounts, pairing with HQ, WireGuard keys, backups |
| `settings+users` (factory reset) | all of it, accounts, pairing and backups included | identity of the device |

## Device settings

`GET /api/v1/settings` returns the settings istate holds (network, DNS, Wi-Fi,
firewall, WireGuard, SSH, host name, time zone, time servers) with stored
passwords shown as `********`. `PUT` changes whole top-level sections; a refused
value is reported with its JSON pointer. A network change returns
`pending: {change_id, seconds_left}` and is undone by istate unless
`POST /api/v1/settings/confirm` follows in time. `POST /api/v1/settings/revert`
undoes it at once.

Stored is not applied. `PUT` waits up to 3 s for the result: 200 means in
effect or on trial, 202 stored but not (known to be) in effect yet, 502 stored
but the device could not apply it, with the reason, and 504 that it is not
known whether it was stored. `apply: {state, error}` in `/settings` and
`/settings/pending` has the current state, and `undone` the last network change
the device took back, with the reason.

For three minutes after its start webconfigd answers 503 with
`error_code: "starting"` while istate cannot be reached; `/settings` waits up to
15 s for it.

An older version kept these settings in `config.db` and applied them itself.
They are removed at the first start, not imported, because importing them could
cut the device off; the audit log lists what was removed. An old backup
restores the UI's own data and names the device settings it ignored.

There is no control for what istate does not offer: PTP and GNSS time, a manual
clock, the root password, the serial console, log forwarding, CAN, serial
ports, a Wi-Fi scan and MCU firmware.

## Persistent data

Accounts, the UI's own settings, the audit log (`config.db`), certificates and keys live in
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
(`recipes-apps/webconfig`), including the systemd unit and environment file. The
service user must be in the group `instr-config` to reach istate; it needs no
polkit rule and no other write access than its data directory.

## License

Dual licensed.

- **AGPL-3.0-only:** free for personal use, education, research and prototyping. You can also ship it if you publish your source as the [AGPL](../LICENSE) requires.
- **Production license:** for products that keep their source closed, contact info@soccentric.com.

Third-party code in this repository keeps its own license.
