# syntax=docker/dockerfile:1.7

FROM ubuntu:22.04 AS builder

ARG TARGETARCH
ARG BLOOD_VERSION=v0.0.28

ENV DEBIAN_FRONTEND=noninteractive \
    BLOOD_CC=clang-18 \
    PATH="/root/.local/bin:/root/.blood/bin:${PATH}"

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    curl \
    gnupg \
    lsb-release \
    build-essential \
    pkg-config \
    libx264-dev \
    libopus0 \
    libx11-dev \
    libxext-dev \
    libxdamage-dev \
    libxfixes-dev \
    libxrandr-dev \
    libxtst-dev \
    libgl-dev \
    && curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key | gpg --dearmor -o /usr/share/keyrings/llvm.gpg \
    && echo "deb [signed-by=/usr/share/keyrings/llvm.gpg] https://apt.llvm.org/jammy/ llvm-toolchain-jammy-18 main" > /etc/apt/sources.list.d/llvm-18.list \
    && apt-get update \
    && apt-get install -y --no-install-recommends clang-18 lld-18 \
    && ln -sf /usr/bin/clang-18 /usr/local/bin/clang \
    && ln -sf /usr/bin/ld.lld-18 /usr/local/bin/ld.lld \
    && ln -sf /usr/bin/wasm-ld-18 /usr/local/bin/wasm-ld \
    && curl -fsSL https://deb.nodesource.com/setup_22.x | bash - \
    && apt-get install -y --no-install-recommends nodejs \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY scripts/install-blood.sh ./scripts/install-blood.sh
RUN chmod +x ./scripts/install-blood.sh && BLOOD_VERSION="${BLOOD_VERSION}" ./scripts/install-blood.sh

COPY workspace.blood ./workspace.blood
COPY packages/ ./packages/
COPY apps/ ./apps/
COPY web/ ./web/
COPY Makefile ./Makefile

RUN set -eux; \
    export XDG_CACHE_HOME=/tmp/blood-cache; \
    if [ -f packages/fec/package.blood ]; then \
      (cd packages/fec && blood build --emit cdylib --target wasm32-unknown-unknown --release -o ../../web/pulse-fec.wasm); \
    fi; \
    node packages/ws_server/gen_assets.mjs; \
    mkdir -p /out; \
    ARCH="${TARGETARCH:-$(uname -m)}"; \
    if [ "${ARCH}" = "amd64" ] || [ "${ARCH}" = "x86_64" ]; then \
      (cd apps/rhage && BLOOD_NO_RELR=1 BLOOD_CPU=x86-64-v2 blood build --release -o /out/rhage); \
    else \
      (cd apps/rhage && BLOOD_NO_RELR=1 blood build --release -o /out/rhage); \
    fi; \
    rm -rf /tmp/blood-cache

FROM ubuntu:22.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive \
    DISPLAY=:99 \
    RHAGE_GEOMETRY=1280x720 \
    RHAGE_PORT=8080 \
    RHAGE_WT_PORT=8443

RUN apt-get update && apt-get install -y --no-install-recommends \
    libx264-163 \
    libopus0 \
    libx11-6 \
    libxext6 \
    libxdamage1 \
    libxfixes3 \
    libxrandr2 \
    libxtst6 \
    xsel \
    xvfb \
    openbox \
    xterm \
    x11-xserver-utils \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --create-home --shell /bin/bash rhage \
    && mkdir -p /tmp/.X11-unix \
    && chmod 1777 /tmp/.X11-unix

COPY --from=builder --chmod=0755 /out/rhage /usr/local/bin/rhage
COPY --chmod=0755 docker/entrypoint.sh /usr/local/bin/entrypoint.sh

EXPOSE 8080/tcp
EXPOSE 8443/udp

HEALTHCHECK --interval=15s --timeout=3s --start-period=5s --retries=3 \
    CMD bash -c 'exec 3<>/dev/tcp/127.0.0.1/${RHAGE_PORT:-${PULSE_PORT:-8080}} && printf "GET /healthz HTTP/1.0\r\nHost: localhost\r\n\r\n" >&3 && grep -q "200 OK" <&3'

USER rhage
WORKDIR /home/rhage

ENTRYPOINT ["/usr/local/bin/entrypoint.sh"]
