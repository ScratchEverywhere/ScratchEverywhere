# syntax=docker/dockerfile:1
# Builds the scratch-cloud node and runs secloud-gateway in one image.

FROM ubuntu:24.04 AS node-builder
ENV DEBIAN_FRONTEND=noninteractive
ENV CATALOG_NON_INTERACTIVE=1

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake ninja-build pkg-config curl git ca-certificates \
        libxml2-dev libffi-dev libedit-dev zlib1g-dev libzstd-dev \
        libminizip-dev libicu-dev \
    && update-ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY . .

RUN cmake -S . -B build-cloud -G Ninja \
        -DSE_CLOUD=ON \
        -DCMAKE_BUILD_TYPE=Release \
        -DSE_JIT_OPT_BACKEND=none \
    && cmake --build build-cloud -j"$(nproc)" \
    && test -x build-cloud/scratch-cloud

FROM node:22-bookworm-slim AS gateway
ENV DEBIAN_FRONTEND=noninteractive
WORKDIR /app

RUN apt-get update && apt-get install -y --no-install-recommends \
        libxml2 libffi8 libedit2 zlib1g libzstd1 libminizip1 libicu72 \
    && rm -rf /var/lib/apt/lists/*

COPY cloud/gateway/package.json cloud/gateway/package-lock.json ./cloud/gateway/
RUN cd cloud/gateway && npm ci

COPY cloud/gateway ./cloud/gateway
COPY cloud/clients ./cloud/clients
RUN cd cloud/gateway && npm run build && npm prune --omit=dev

COPY --from=node-builder /app/build-cloud/scratch-cloud /app/build-cloud/scratch-cloud
COPY gfx /app/gfx

ENV SE_CLOUD_HOST=0.0.0.0
ENV SE_CLOUD_PORT=5300
ENV SE_CLOUD_NODE_BIN=/app/build-cloud/scratch-cloud
ENV SE_CLOUD_RUNTIME_DIR=/app
ENV SE_CLOUD_SESSIONS_DIR=/app/cloud/sessions
ENV SE_CLOUD_SANDBOX=strict

EXPOSE 5300
CMD ["node", "cloud/gateway/dist/index.js"]
