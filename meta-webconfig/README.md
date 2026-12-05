# meta-webconfig

Yocto layer that adds the SoCcentric **WebConfig** on-device configuration UI to
an Zion image: the `webconfigd` C++ daemon, its vanilla-JS frontend, schema
files, and the Zion board manifest.

Per the SoCcentric global rules, **all OS customization lives in this meta
layer — upstream Yocto/BSP layers are never patched.**

## Recipes

| Recipe | Installs | Purpose |
|---|---|---|
| `webconfigd` | `/usr/bin/webconfigd`, systemd unit, polkit rule | The daemon (spec §2). Non-root, hardened. |
| `drogon` | static libraries (build-time only) | HTTP framework the daemon links. |
| `webconfig-static` | `/usr/share/webconfig/static/` | Frontend assets (<500 KB, no build step). |
| `webconfig-schemas` | `/usr/share/webconfig/schemas/*.schema.json` | Schema-driven rendering + validation (spec §3). |
| `webconfig-manifest` | `/usr/share/webconfig/board-manifest.json` | Zion board manifest (spec §3 platform layer). |

## Adding to an image

```bitbake
IMAGE_INSTALL:append = " webconfigd webconfig-static webconfig-schemas webconfig-manifest"
```

The layer depends on `meta-openembedded/meta-oe`. Recipes read the sources
straight from the repository the layer sits in (`externalsrc`), so use the layer
from a checkout of this repository.

## Machine manifest

Board-specific behavior lives **only** in the board manifest.
`webconfig-manifest.bb` defaults `WEBCONFIG_BOARD_FILE` to the real
`zion.json` (this repo is Zion-only), referenced directly from the
repo-root `board-manifests/` directory — never copied into this layer, so
there's exactly one source of truth. Override per `MACHINE` only if a future
board revision needs a distinct manifest file, in
`recipes-core/webconfig/webconfig-manifest.bbappend`:

```bitbake
WEBCONFIG_BOARD_FILE:k26-smk-kr-sdt = "zion.json"
```

## Adding a customer setting (zero UI code — spec §3)

1. Drop a `my-app.schema.json` into a bbappend:
   ```bitbake
   # webconfig-schemas.bbappend
   WEBCONFIG_SCHEMAS_EXTRA:append = " file://my-app.schema.json"
   ```
2. The frontend renders it generically; the backend validates it. No UI code,
   no daemon rebuild for new *schema-driven* settings.

## Hardening (spec §4.8)

- Runs as a non-root system user (`webconfig`).
- systemd unit: `ProtectSystem=strict`, `NoNewPrivileges`, `PrivateDevices`,
  `ProtectKernel*`, `MemoryDenyWriteExecute`, only `CAP_NET_BIND_SERVICE` (for
  port 80; privileged ops go through D-Bus + polkit), `MemoryMax=32M`.
- polkit rule grants only the curated service allowlist + reboot/poweroff.
- TLS by default (self-signed on first boot); plain HTTP is an opt-in.

## Supply chain

- Drogon is pinned by commit (`recipes-support/drogon`); the other libraries come
  from oe-core and meta-oe.

## Status

These recipes have not been built with BitBake since the C++ port.
