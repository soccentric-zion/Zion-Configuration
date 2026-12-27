# Changelog

Notable changes to this repository, newest first.

## Unreleased

- Add the proprietary license notice, contributing guide, security policy and this changelog.

## 2026-12-27

- Standardise README and add getting started guide and system diagram

## 2026-12-24

- Requests that read no longer wait for a busy card, for each other or for the journal: settings, accounts and alerts from memory, config.db stays open, parallel reads, asynchronous log; test with a slowed disk
- Update page: a slow answer during an install keeps slots and progress; unavailable only after several misses over 30 s; frontend tests in make test
- Updates: name the version that waits for the reboot, from the install record of the ota daemon when the agent cannot read the slot
- Update page: show a restart that failed after OK (OTA code 1019, target_blocked_reason) instead of a success
- System reset: say ordered and restarting instead of done, clear the settings backup row, name what stays; tests that nothing is erased when istate refuses or is away
- Sync istate.proto and common.proto: the retired HQ peer and enrollment messages are gone
- Take over common.proto of Zion-Instrumentation
- G10: a setting counts as saved only when the device has applied it; wait for istate after boot and say that the device is starting
- eMMC wear comes from the kernel's life_time file; the mmc fallback could not run in the sandbox
- Board manifest: remove the RPU firmware key placeholder and the signed firmware claim
- G10: Revert now undoes a network change on trial; test that stored network secrets never leave the daemon
- Keep webhook and update server addresses off command lines; look up names and disk usage without a program
- Remove MQTT alerts and the broker settings; stored settings still load and the stored password is erased
- G10: the live log uses istate's source and severity filter and shows the severity
- G10: reboot and power off through istate, for administrators
- G30: deleting a user, changing the role or the password ends that user's sessions at once
- G12: factory reset uses the device's own reset, which also clears accounts and pairing
- G30: create a missing setup code at start and on a claim while no administrator exists
- Fix charts that stayed empty: the first sample raised an error
- G12: GPIO and LEDs go through the hardware service; remove the last local appliers, CAN, serial and MCU pages
- G12: logs come from the device's log service; remove journald, remote syslog and journalctl use
- G31: stop sending HSTS, which sent browsers to port 443 where nothing listens

## 2026-12-23

- G12: services come from istate; remove the systemd client, unit allowlist and apply hooks
- G14: update page shows real slots and streams packages through istate; remove RAUC and the mock backend
- G12 G13: host name, time, SSH, identity and reset go through istate; remove power, PTP, GNSS and root password controls
- G12: WireGuard tunnels go through istate; remove the local applier and key
- G12: network, firewall, Wi-Fi and backup work through istate; remove their local appliers
- G30: a power cut during a reset or a damaged setup code file never leaves the device unclaimable
- G20: add the HQ page: pair, unpair and live link status
- G15: keep all data in WEBCONFIG_DATA_DIR, private, with a certificate that survives a wrong clock
- G11: add an istate client library with an in-process fake for tests
- G31: port 80 only redirects to HTTPS, session cookies are always Secure
- G30: require the setup code to create the first administrator
- Write the company name as SOCCENTRIC
- Switch license from MIT to AGPL-3.0, with a production license option

## 2026-12-05

- frontend: rework the WebConfig UI into a considered product shell
- yocto: move the meta-webconfig layer to meta-zion
- target: serve the web UI on plain HTTP port 80
- port: remove the Rust implementation; CMake packaging, Yocto recipes and docs
- daemon: empty 405 replies carry no content type
- ignore CMake build directories
- test: daemon tests; empty TLS hostname falls back to webconfig
- test: engine tests ported to GoogleTest
- daemon: quiet routine socket noise, exit cleanly; smoke test
- port: Drogon daemon (sessions, TLS, API, SSE, timers)
- port: monitoring, alerts, update backends
- port: appliers
- port: C++ engine core (config, store, schema, manifest, users, audit, backup)
- docs: plan for the C++/Drogon port

## 2026-12-04

- build: no-sudo setup; .basecamp.yml runs make only
- ci: install docker-buildx for BuildKit builds [skip ci]
- ci: set up Basecamp pipeline for a clean runner [skip ci]

## 2026-12-03

- Remove .github folder [skip ci]
- Add Basecamp pipeline [skip ci]

## 2026-12-02

- fix(docker): drop the missing vendor COPY from the build image
- docs: describe the Docker-based default make target
- build: make the Docker build the default make target

## 2026-12-01

- Initial public release of Zion-Configuration
