# Build environment for webconfigd (C++17 / Drogon). Used by `make build/test/lint`.
# Drogon is built from a pinned tag: Debian's 1.9.0 has no async stream
# response, which the server-sent-events endpoint needs.
FROM debian:13-slim
ENV DEBIAN_FRONTEND=noninteractive
ARG DROGON_VERSION=v1.9.11
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config ca-certificates git \
      libjsoncpp-dev uuid-dev zlib1g-dev libssl-dev libc-ares-dev libbrotli-dev \
      libsqlite3-dev libyaml-cpp-dev nlohmann-json3-dev libargon2-dev \
      libsystemd-dev libspdlog-dev libgtest-dev \
      clang-format cppcheck curl \
 && rm -rf /var/lib/apt/lists/*
RUN git clone --depth 1 --branch ${DROGON_VERSION} --recurse-submodules --shallow-submodules \
      https://github.com/drogonframework/drogon.git /tmp/drogon \
 && cmake -S /tmp/drogon -B /tmp/drogon/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DBUILD_CTL=OFF -DBUILD_EXAMPLES=OFF -DBUILD_ORM=OFF -DBUILD_YAML_CONFIG=OFF \
      -DBUILD_REDIS=OFF \
 && cmake --build /tmp/drogon/build \
 && cmake --install /tmp/drogon/build \
 && rm -rf /tmp/drogon
