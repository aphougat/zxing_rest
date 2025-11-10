# syntax=docker/dockerfile:1

# ---- Build stage ----
FROM ubuntu:22.04 AS build

# Base tools
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y \
    build-essential git ca-certificates curl pkg-config \
 && update-ca-certificates && rm -rf /var/lib/apt/lists/*

# Install a modern CMake without APT repos (choose version you like)
ARG CMAKE_VERSION=3.29.6
RUN set -eux; \
  arch="$(dpkg --print-architecture)"; \
  case "$arch" in \
    amd64)  cm_arch="linux-x86_64" ;; \
    arm64)  cm_arch="linux-aarch64" ;; \
    *) echo "Unsupported arch: $arch" && exit 1 ;; \
  esac; \
  curl -fsSL -o /tmp/cmake.tgz \
    "https://github.com/Kitware/CMake/releases/download/v${CMAKE_VERSION}/cmake-${CMAKE_VERSION}-${cm_arch}.tar.gz"; \
  tar -xzf /tmp/cmake.tgz -C /opt; \
  ln -s /opt/cmake-${CMAKE_VERSION}-${cm_arch}/bin/* /usr/local/bin/; \
  cmake --version

WORKDIR /src
COPY . .

# Ensure ZXing examples/tests are OFF so we never hit pkg-config paths
ENV CMAKE_BUILD_PARALLEL_LEVEL=4
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
      -DBUILD_EXAMPLES=OFF -DBUILD_TESTING=OFF \
      -DZXING_BUILD_EXAMPLES=OFF -DZXING_BUILD_TESTS=OFF \
 && cmake --build build -j \
 && strip build/zxing-rest

# ---- Runtime stage ----
FROM gcr.io/distroless/cc-debian12:nonroot
WORKDIR /app
COPY --from=build /src/build/zxing-rest /app/zxing-rest
USER nonroot
ENV BIND_HOST=0.0.0.0 PORT=8080
EXPOSE 8080
ENTRYPOINT ["/app/zxing-rest"]
