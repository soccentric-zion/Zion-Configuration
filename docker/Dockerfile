# syntax=docker/dockerfile:1
# WebConfig (webconfigd). Three stages:
#   build-env  compiler, libraries and Drogon; `make test/lint` run inside it
#   build      compiles the daemon
#   runtime    the daemon with the frontend, schemas and board manifest, laid
#              out as the Yocto image has them
# arm64/armv7 images are built with buildx under emulation (see docker/Makefile).
FROM debian:13-slim AS build-env
ENV DEBIAN_FRONTEND=noninteractive
# Pinned: Debian's own Drogon (1.9.0) lacks the async stream response that the
# server-sent-events endpoint needs.
ARG DROGON_VERSION=v1.9.11
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config ca-certificates git curl \
      libjsoncpp-dev uuid-dev zlib1g-dev libssl-dev libc-ares-dev libbrotli-dev \
      libsqlite3-dev libyaml-cpp-dev nlohmann-json3-dev libargon2-dev \
      libspdlog-dev libgtest-dev clang-format cppcheck \
      protobuf-compiler protobuf-compiler-grpc libprotobuf-dev libgrpc++-dev \
 && rm -rf /var/lib/apt/lists/*
RUN git clone --depth 1 --branch ${DROGON_VERSION} --recurse-submodules --shallow-submodules \
      https://github.com/drogonframework/drogon.git /tmp/drogon \
 && cmake -S /tmp/drogon -B /tmp/drogon/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DBUILD_CTL=OFF -DBUILD_EXAMPLES=OFF -DBUILD_ORM=OFF -DBUILD_YAML_CONFIG=OFF \
      -DBUILD_REDIS=OFF \
 && cmake --build /tmp/drogon/build \
 && cmake --install /tmp/drogon/build \
 && rm -rf /tmp/drogon
# Runs the frontend tests only; the frontend itself has no build step.
RUN apt-get update && apt-get install -y --no-install-recommends nodejs \
 && rm -rf /var/lib/apt/lists/*

FROM build-env AS build
WORKDIR /src
COPY CMakeLists.txt ./
COPY engine ./engine
COPY istate ./istate
COPY daemon ./daemon
# Embedded as the fallback board manifests at configure time.
COPY board-manifests ./board-manifests
RUN cmake -S . -B /build -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel -DWEBCONFIG_TESTS=OFF \
 && cmake --build /build \
 && cmake --install /build --prefix /out --strip

FROM debian:13-slim AS runtime
RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      ca-certificates tzdata curl \
      libspdlog1.15 libfmt10 libsqlite3-0 libyaml-cpp0.8 libargon2-1 \
      libssl3t64 libc-ares2 libjsoncpp26 libuuid1 libbrotli1 zlib1g \
      libgrpc++1.51t64 libprotobuf32t64 \
 && rm -rf /var/lib/apt/lists/* \
 && useradd --system --no-create-home --uid 1001 webconfig

COPY --from=build /out/bin/webconfigd /usr/bin/webconfigd
COPY frontend /usr/share/webconfig/static
COPY schemas /usr/share/webconfig/schemas
COPY board-manifests/zion.json /usr/share/webconfig/board-manifest.json

# Mutable state lives on the /data partition (mirrors the device layout).
RUN mkdir -p /data/webconfig && chown -R webconfig:webconfig /data

USER webconfig
WORKDIR /data

ENV WEBCONFIG_PORT=8443 \
    WEBCONFIG_PLATFORM=zion \
    WEBCONFIG_STATIC_DIR=/usr/share/webconfig/static \
    WEBCONFIG_DATA_DIR=/data/webconfig \
    WEBCONFIG_LOG=info

EXPOSE 8443

HEALTHCHECK --interval=30s --timeout=5s --start-period=10s --retries=3 \
  CMD curl -kfsS -o /dev/null https://127.0.0.1:8443/ || exit 1

ENTRYPOINT ["/usr/bin/webconfigd"]
