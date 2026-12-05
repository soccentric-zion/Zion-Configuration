#!/bin/sh
# Run a command inside the build image with the repository at /workspace.
exec docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp \
  -v "$(pwd):/workspace" -w /workspace "${CPP_IMAGE:-zion-configuration-build:cpp}" "$@"
