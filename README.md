# Zion-Configuration

## Overview

Zion-Configuration is the on-device web configuration service: a C++17 engine and the Drogon-based `webconfigd` daemon with a vanilla JavaScript frontend. It serves HTTPS on port 8443 of an embedded Linux device.

## How it fits

![How Zion-Configuration fits in](docs/diagrams/system.drawio.svg)

Device settings, services, logs and updates go through istate, the hub of Zion-Instrumentation, over a Unix socket. meta-zion builds it into the image.

## Getting started

See [Getting started](docs/getting-started.md).

Background and reference: [docs/overview.md](docs/overview.md).

## License

Dual licensed: AGPL-3.0-only (see [LICENSE](LICENSE)), or a production license for closed-source products (contact info@soccentric.com). Third-party code keeps its own license.
