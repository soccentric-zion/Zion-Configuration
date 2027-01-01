# Zion-Configuration

Web configuration service that runs on Zion devices.

The `webconfigd` daemon serves a web interface and a REST API for setting up a Kria board: network, updates, users, firewall and more. It is for people who install and maintain a device. The daemon is C++17 (Drogon, SQLite, OpenSSL). The frontend is plain JavaScript with no build step.

The daemon does not change the system itself. It sends device settings to istate, the hub of Zion-Instrumentation, which applies them.

## Features

- Network: wired, wireless, WireGuard, services and the connection to Zion-HQ
- Manual clock setting
- Hardware pages: GPIO and LEDs, camera, display, USB and PCI
- Updates, and backup and restore
- Access: users, TLS certificate and sessions, SSH, firewall and secure boot status
- Diagnostics: vitals, alarms, faults, logs and telemetry
- Identity, power, reboot and factory reset
- Settings on trial: confirm a risky change, or it is reverted
- A setup code is needed to create the first administrator

## Status

- Tests run in a container against a fake system tree and a fake istate. They need no hardware.
- No test on a real board is recorded in this repository.
- The memory limit of the packaged service still has to be checked on a board.
- Without istate, for example on your computer, device settings are not available. Login, users and the pages themselves work.
- There are no pages for PTP, GNSS, CAN, serial ports, Wi-Fi scanning, MCU firmware or log forwarding.

## Supported hardware

The manifest `board-manifests/zion.json` describes the Kria KR260. It controls which hardware pages appear. There is no separate manifest for the KV260. On a device, `/etc/webconfig/board.yaml` overrides the packaged manifest.

## Quick start

You need Linux, Git, Make and Docker that your user can run without sudo. The compiler and libraries are inside the containers.

```sh
git clone https://github.com/soccentric-zion/Zion-Configuration.git
cd Zion-Configuration
make setup
make run-mock
```

The command prints a setup code. Open https://localhost:8443, accept the self-signed certificate and enter the code to create the administrator. `make run-mock` uses a fake system inside the container, so your computer is not changed. Press Ctrl+C to stop. Use `make run` to keep state in `./data` between runs.

## Configuration

The daemon listens on HTTPS port 8443. The plain HTTP port only redirects to it. The containers publish only 8443. On a device, meta-zion sets the plain port to 80.

| Variable | Purpose (default) |
| --- | --- |
| `WEBCONFIG_PORT` | HTTPS port (8443) |
| `WEBCONFIG_PLAIN_PORT` | Plain HTTP port (8080); 0 turns it off |
| `WEBCONFIG_DATA_DIR` | State directory (`/data/webconfig`) |
| `WEBCONFIG_SETUP_CODE_FILE` | File with the setup code (`setup-code` in the state directory) |
| `WEBCONFIG_ISTATE_SOCKET` | istate socket (`/run/instrumentation/configuration.sock`) |
| `WEBCONFIG_SYSROOT` | Use another directory as the system root, for testing |

State is kept in the state directory: the SQLite database, the certificate and its key. On a device this is `/pst/webconfig`.

### First login

There is no default account. To create the administrator you need the setup code, which a device shows on its serial console. The code is deleted after use. After five wrong codes you must wait a minute. Passwords need at least 8 characters.

Roles are `admin`, `operator` and `viewer`. Deleting a user, or changing a role or password, ends that user's sessions.

### API

The REST API is under `/api/v1`. Device settings use these routes:

| Route | Purpose |
| --- | --- |
| `GET /api/v1/settings`, `PUT /api/v1/settings` | Read or change settings |
| `GET /api/v1/settings/pending` | Show a change on trial |
| `POST /api/v1/settings/confirm`, `POST /api/v1/settings/revert` | Keep it or undo it |

A change returns 200 when it is in effect or on trial, 202 when it is stored but not yet in effect, 502 when it failed and 504 when the result is unknown.

## Commands

| Command | What it does |
| --- | --- |
| `make setup` | Check Docker and install buildx for your user |
| `make build` | Build the `zion-webconfigd` image |
| `make run` | Build, then run in the foreground with state in `./data` |
| `make run-mock` | Build, then run against a throw-away fake system |
| `make docker-run`, `make docker-stop` | Start or remove a background container |
| `make docker-logs`, `make docker-clean` | Follow its log, or remove the image |
| `make docker-build-arm64`, `make docker-build-armv7` | Cross-build the image for ARM |
| `make build-env` | Build the compiler image that the tests use |
| `make test`, `make test-sanitize` | Run the tests, normally or under ASan and UBSan |
| `make lint`, `make fmt` | Check with cppcheck and clang-format, or format in place |
| `make check` | Build, test, lint and check the protos |
| `make check-protos`, `make sync-protos` | Compare `istate/proto` with Zion-Instrumentation, or update it (needs network) |
| `make ci` | Run the pipeline stages from `.basecamp.yml` |
| `make clean`, `make help` | Remove build directories, or list all targets |

## Testing

```sh
make test
make lint
```

`make test` runs the GoogleTest suites for the engine, daemon and istate client, and the frontend, transport and slow disk tests. Use `make test JOBS=2` to limit the compile jobs.

## Repository layout

| Path | Contents |
| --- | --- |
| `engine/` | Library for state, backups and the board manifest |
| `daemon/` | `webconfigd`: HTTP server, API, login |
| `istate/` | Client for istate and its gRPC definitions |
| `frontend/` | Web interface |
| `schemas/` | JSON schemas for application settings forms |
| `board-manifests/` | Board descriptions |
| `tests/` | Tests |
| `tools/` | Proto check and validation scripts |
| `docker/` | Dockerfile and container targets |
| `docs/` | Overview, getting started and diagram |

## How it fits

![How Zion-Configuration fits in](docs/diagrams/system.drawio.svg)

Device settings, services, logs and updates go through istate, the hub of Zion-Instrumentation, over a Unix socket. meta-zion builds this repository into the image.

## Documentation

- [Getting started](docs/getting-started.md)
- [Overview](docs/overview.md)
- [Porting notes](PORTING.md)
- [Changelog](CHANGELOG.md)

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Report security problems as described in [SECURITY.md](SECURITY.md), not in a public issue.

## License

Dual licensed: AGPL-3.0-only ([LICENSE](LICENSE)) or a [proprietary license](LICENSE-PROPRIETARY.md). Third-party code keeps its own license.
