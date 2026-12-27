# Getting started with Zion-Configuration

## Prerequisites

- Docker usable without sudo, and Make (`make setup` checks this and adds the buildx and compose plugins).

## Build

```bash
make build   # production webconfigd image
make check   # build, test and lint
```

## Run

```bash
make run        # state kept in ./data, https://localhost:8443
make run-mock   # throw-away fake sysroot, no hardware
```

## Test

```bash
make test            # engine and HTTP tests (fake sysroot)
make test-sanitize
make lint
make check-protos    # compare istate/proto with Zion-Instrumentation
```

## Troubleshooting

- No physical board, TLS deployment, rollback timeout or Yocto image has been manually verified.
