# SOCCENTRIC WebConfig — top-level Makefile.
#
# The repo-root Makefile is the single entry point for build/test/lint.
# Everything compiles inside Docker (docker/Dockerfile), so a stock host needs
# only make and Docker: no compiler, no libraries, no sudo.
#
# Targets:
#   make build      — build the production webconfigd Docker image
#   make test       — engine + HTTP tests (fake sysroot, no hardware)
#   make lint       — cppcheck + clang-format check
#   make fmt        — format in place
#   make run        — run the image with persistent state in ./data
#   make run-mock   — run the image against a throw-away fake sysroot
#   make stop       — stop the process listening on the WebConfig TCP port
#   make clean      — remove build directories
.DEFAULT_GOAL := all

BUILD_IMAGE ?= zion-configuration-build:cpp
DOCKER_TTY := $(shell [ -t 0 ] && echo -t)
IN_BUILD = docker run --rm -i $(DOCKER_TTY) -u $(shell id -u):$(shell id -g) \
	-e HOME=/tmp -v $(CURDIR):/workspace -w /workspace $(BUILD_IMAGE)
BUILD_DIR ?= build
CMAKE_FLAGS ?=
JOBS ?=
SOURCES = find engine istate daemon tests -name '*.cpp' -o -name '*.h'
WEBCONFIG_PORT ?= 8443
export WEBCONFIG_PORT

.PHONY: help build test test-sanitize lint check-protos sync-protos fmt run run-mock stop clean check

test: ## Engine + HTTP tests (fake sysroot, no hardware)
	$(IN_BUILD) sh -c 'cmake -S . -B $(BUILD_DIR) -G Ninja $(CMAKE_FLAGS) && cmake --build $(BUILD_DIR) $(JOBS:%=-j%) && ctest --test-dir $(BUILD_DIR) --output-on-failure -j"$$(nproc)"'

test-sanitize: ## The tests under AddressSanitizer and UBSan
	$(MAKE) test BUILD_DIR=build-asan CMAKE_FLAGS=-DWEBCONFIG_SANITIZE=ON

lint: ## cppcheck + clang-format check
	$(IN_BUILD) sh -c "cppcheck --quiet --error-exitcode=1 --enable=warning,performance,portability --std=c++17 --suppress=missingIncludeSystem --suppress=normalCheckLevelMaxBranches -I engine/include -I istate/include -I daemon/src engine/src istate/src daemon/src && $(SOURCES) | xargs clang-format --dry-run --Werror"

check-protos: ## Compare istate/proto with Zion-Instrumentation's master
	tools/check-protos.sh

sync-protos: ## Take the current .proto files from Zion-Instrumentation
	tools/check-protos.sh --sync

fmt: ## Format the sources in place
	$(IN_BUILD) sh -c "$(SOURCES) | xargs clang-format -i"

run: docker-build ## Run the image, persistent state in ./data (https://localhost:$$WEBCONFIG_PORT)
	@mkdir -p data/webconfig
	@# On a device the image writes this code and shows it on the serial console.
	@f=data/webconfig/setup-code; [ -e data/webconfig/config.db ] || [ -e $$f ] || \
		(umask 077; LC_ALL=C tr -dc 'A-HJ-NP-Z2-9' </dev/urandom | head -c 10 >$$f)
	@[ ! -e data/webconfig/setup-code ] || echo "Setup code: $$(cat data/webconfig/setup-code)"
	docker run --rm -i $(DOCKER_TTY) -u $(shell id -u):$(shell id -g) -p "$$WEBCONFIG_PORT:8443" \
		-v $(CURDIR)/data:/data zion-webconfigd

run-mock: docker-build ## Run against a throw-away fake sysroot (mock backends, no hardware)
	docker run --rm -i $(DOCKER_TTY) -p "$$WEBCONFIG_PORT:8443" \
		-e WEBCONFIG_SYSROOT=/tmp/sysroot -e WEBCONFIG_DATA_DIR=/tmp/sysroot/data \
		-e WEBCONFIG_SETUP_CODE_FILE=/tmp/setup-code --entrypoint sh zion-webconfigd -c \
		'umask 077; LC_ALL=C tr -dc A-HJ-NP-Z2-9 </dev/urandom | head -c 10 >/tmp/setup-code; echo "Setup code: $$(cat /tmp/setup-code)"; exec webconfigd'

# Stop the process holding the default daemon port, or an overridden
# WEBCONFIG_PORT. A clear port is already in the desired state.
stop: ## Stop the process listening on WEBCONFIG_PORT (default: 8443)
	@case "$$WEBCONFIG_PORT" in \
		[1-9]|[1-9][0-9]|[1-9][0-9][0-9]|[1-9][0-9][0-9][0-9]|[1-9][0-9][0-9][0-9][0-9]) ;; \
		*) echo "WEBCONFIG_PORT must be an integer between 1 and 65535" >&2; exit 2 ;; \
	esac; \
	if [ "$$WEBCONFIG_PORT" -lt 1 ] || [ "$$WEBCONFIG_PORT" -gt 65535 ]; then \
		echo "WEBCONFIG_PORT must be an integer between 1 and 65535" >&2; exit 2; \
	fi; \
	fuser "$$WEBCONFIG_PORT/tcp" >/dev/null 2>&1; status=$$?; \
	if [ $$status -eq 0 ]; then \
		fuser -k -TERM "$$WEBCONFIG_PORT/tcp" >/dev/null || exit $$?; \
		for attempt in 1 2 3 4 5; do \
			if ! fuser "$$WEBCONFIG_PORT/tcp" >/dev/null 2>&1; then \
				echo "Stopped process listening on port $$WEBCONFIG_PORT"; exit 0; \
			fi; \
			sleep 1; \
		done; \
		echo "Port $$WEBCONFIG_PORT is still in use after SIGTERM" >&2; exit 1; \
	fi; \
	if [ $$status -eq 1 ]; then \
		echo "No process is listening on port $$WEBCONFIG_PORT"; \
	else \
		echo "Unable to inspect port $$WEBCONFIG_PORT" >&2; exit $$status; \
	fi

clean: ## Remove build directories
	rm -rf build build-asan

# ── Docker (fleet-standard build) ────────────────────────────────────────────
# The default build is the production container image (daemon + frontend +
# schemas + board manifest) — see docker/Dockerfile. `make build` = Docker.

.PHONY: docker-build docker-build-arm64 docker-build-armv7 docker-run docker-stop docker-logs docker-clean

build: docker-build ## Build the production webconfigd image in Docker (fleet default)

docker-build: ## Build the production webconfigd image (host arch)
	$(MAKE) -C docker build IMAGE_NAME=zion-webconfigd

docker-build-arm64: ## Cross-build the arm64 webconfigd image (Raspberry Pi 5 / Zynq MPSoC)
	$(MAKE) -C docker build-arm64 IMAGE_NAME=zion-webconfigd

docker-build-armv7: ## Cross-build the armv7 webconfigd image (32-bit Pi 2/3-class)
	$(MAKE) -C docker build-armv7 IMAGE_NAME=zion-webconfigd

docker-run: ## Run the container (production, port 8443)
	$(MAKE) -C docker run IMAGE_NAME=zion-webconfigd

docker-stop: ## Stop and remove the container
	$(MAKE) -C docker stop

docker-logs: ## Tail container logs
	$(MAKE) -C docker logs

docker-clean: ## Remove the built image
	$(MAKE) -C docker clean IMAGE_NAME=zion-webconfigd

# Convenience alias: full validation gate (§9 step 6).
check: build test lint check-protos ## Full validation gate: build (Docker) && test && lint

# ── Fleet-standard aliases ────────────────────────────────────────────────────
# Same verbs mean the same thing in every repo; these forward to this
# repo's own targets rather than duplicating their recipes.
.PHONY: format
format: fmt ## Alias for fmt

# ── Help ──────────────────────────────────────────────────────────────────────
# Targets are self-documenting: text after `## ` on a target line is picked up
# by `make help` automatically, so the listing can never drift from the rules.
.PHONY: help
help: ## Show this help
	@printf '\n  \033[1m%s\033[0m\n' 'Zion-Configuration'
	@printf '  Usage: make <target> [VAR=value ...]\n'
	@printf '\n'
	@awk 'BEGIN {FS = ":.*?## "} /^[a-zA-Z0-9_.\/-]+:.*?## / { printf "    \033[36m%-24s\033[0m %s\n", $$1, $$2 }' $(MAKEFILE_LIST)
	@printf '\n'

# Default target: Docker build
all: build

# Targets that compile need the build container first.
.PHONY: build-env
test lint fmt: build-env
build-env: docker-install ## Build the C++ build container (compiler + Drogon)
	DOCKER_BUILDKIT=1 docker build --target build-env -t $(BUILD_IMAGE) -f docker/Dockerfile .

# Host prerequisites. Never uses sudo: Docker must already be installed and
# the current user must be in the docker group. Everything else (buildx,
# emulation, toolchains) is fetched through Docker into $$HOME.
.PHONY: setup docker-install
setup: docker-install ## Prepare host: Docker access, buildx, emulation (no sudo)
	@docker buildx version >/dev/null 2>&1 || { \
		echo "Installing docker buildx plugin into $$HOME/.docker/cli-plugins..."; \
		mkdir -p "$$HOME/.docker/cli-plugins" && \
		c=$$(docker create docker/buildx-bin /buildx) && \
		docker cp "$$c:/buildx" "$$HOME/.docker/cli-plugins/docker-buildx" && \
		docker rm "$$c" >/dev/null; }
	@echo "Host is ready."

docker-install: ## Verify Docker is installed and usable without sudo
	@command -v docker >/dev/null 2>&1 || { echo "ERROR: Docker is not installed. Ask an admin to install it and add $$(id -un) to the docker group."; exit 1; }
	@docker info >/dev/null 2>&1 || { echo "ERROR: cannot reach the Docker daemon as $$(id -un). Add this user to the docker group."; exit 1; }

# Standard fleet target: run the same stages as .basecamp.yml locally.
.PHONY: ci
ci: ## Run the Basecamp pipeline stages locally (setup, build, test, lint)
	@./bootstrap.sh
