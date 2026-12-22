# ==========================================
# Stage 1: Cross-platform build on Debian 11
# ==========================================
# FROM debian:11-slim AS builder
FROM debian:12-slim AS builder

ARG ZIG_VERSION=0.17.1

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    python3 \
    g++-mingw-w64-x86-64 \
    zstd \
    zip \
    curl \
    xz-utils \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

# Install Zig for macOS cross-compilation
RUN curl -fsSL "https://ziglang.org/download/${ZIG_VERSION}/zig-x86_64-linux-${ZIG_VERSION}.tar.xz" -o /tmp/zig.tar.xz \
    && tar -xJf /tmp/zig.tar.xz -C /opt \
    && mv "/opt/zig-x86_64-linux-${ZIG_VERSION}" /opt/zig \
    && ln -s /opt/zig/zig /usr/local/bin/zig \
    && rm /tmp/zig.tar.xz

WORKDIR /src
COPY . .

# Read exact version from VERSION file
RUN test -f /src/VERSION && BO_VER=$(tr -d '[:space:]' < /src/VERSION | sed 's/^v//') \
    && mkdir -p /dist \
    # 1. Build portable Linux binary
    && cmake -S . -B build \
       -DCMAKE_BUILD_TYPE=Release \
       -DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc" \
    && cmake --build build -j$(nproc) \
    # Pack Linux release archive (matching bo-win / bo-mac structure)
    && mkdir -p /tmp/linux-pkg \
    && cp bo /tmp/linux-pkg/bo \
    && cp README.md /tmp/linux-pkg/ \
    && (cp LICENSE /tmp/linux-pkg/ || true) \
    && (cd /tmp/linux-pkg && zip -q -r "/dist/bo-linux-v${BO_VER}.zip" .) \
    && rm -rf /tmp/linux-pkg

# 2. Build Windows and macOS release archives. The tools are installed above, so a failure
#    here is a failure of the build, not an image without the archives
RUN python3 ./pm.py build --win \
    && python3 ./pm.py build --mac \
    && cp -f /src/bo-*.zip /dist/

# ==========================================
# Stage 2: Final server runtime image
# ==========================================
FROM debian:12-slim

RUN apt-get update && apt-get install -y --no-install-recommends \
    libssl3 \
    ca-certificates \
    openssl \
    && rm -rf /var/lib/apt/lists/*

COPY --from=builder /src/bo /usr/local/bin/bo
COPY --from=builder /dist/ /opt/bo-releases/

RUN mkdir -p /etc/bo-server /var/bo-projects /export

COPY <<'EOF' /usr/local/bin/docker-entrypoint.sh
#!/bin/sh
set -e

SERVER_DIR="/etc/bo-server"
EXPORT_DIR="/export"

# 1. Initial server setup (runs only once)
if [ ! -f "$SERVER_DIR/bo-server.yml" ]; then
    echo "Initializing bo server..."
    bo server init --config-dir "$SERVER_DIR"

    # Restrict client working directories to /var/bo-projects by default
    sed -i 's|# allowed-dirs:|allowed-dirs:\n  - /var/bo-projects|' "$SERVER_DIR/bo-server.yml"

    # Generate example client credentials
    TMP_EXAMPLE="/tmp/bo-client.example"
    mkdir -p "$TMP_EXAMPLE"
    BO_HOME="$TMP_EXAMPLE" bo config pubkey > /dev/null

    # Register this example client key on the server so it works out of the box
    cp "$TMP_EXAMPLE/id.pub" "$SERVER_DIR/clients/example-client.pub"

    SERVER_FP=$(openssl x509 -in "$SERVER_DIR/server.crt" -outform DER | sha256sum | awk '{print $1}')

    cat <<CFG > "$TMP_EXAMPLE/config.yml.example"
servers:
  base:
    host: "<YOUR_SERVER_IP_OR_DOMAIN>"
    port: 4319
    tls_fingerprint: "${SERVER_FP}"
CFG

    cat <<MD > "$TMP_EXAMPLE/README.md"
# Example Client Configuration

This directory contains a pre-generated client identity (\`id.key\`, \`id.crt\`, \`id.pub\`) whose public key is already registered on the server in \`clients/example-client.pub\`.

## Quick Start

1. Extract the appropriate \`bo-<platform>-v*.zip\` archive for your OS and place the \`bo\` binary into your \`PATH\`.
2. Copy \`id.key\`, \`id.crt\`, and \`id.pub\` into your client's \`BO_HOME\` directory (default: \`~/.bo-by-sea5kg/\`).
3. Optionally rename \`config.yml.example\` to \`config.yml\` inside \`BO_HOME\` and replace \`<YOUR_SERVER_IP_OR_DOMAIN>\` with your server's address.
4. Go to your project directory and run:
   \`\`\`bash
   bo config init
   \`\`\`
5. When prompted on the first connection, verify that the server's SHA-256 fingerprint matches:
   \`${SERVER_FP}\`
MD

    if [ -d "$EXPORT_DIR" ] && mountpoint -q "$EXPORT_DIR"; then
        rm -rf "$EXPORT_DIR/bo-client.example"
        mv "$TMP_EXAMPLE" "$EXPORT_DIR/bo-client.example"
        echo "Client example exported to $EXPORT_DIR/bo-client.example"
    else
        rm -rf "$TMP_EXAMPLE"
    fi
fi

# 2. Export platform release archives (bo-<platform>-v*.zip)
if [ -d "$EXPORT_DIR" ] && mountpoint -q "$EXPORT_DIR"; then
    for archive in /opt/bo-releases/bo-*.zip; do
        [ -f "$archive" ] || continue
        base=$(basename "$archive")
        cp "$archive" "$EXPORT_DIR/${base}.tmp"
        mv "$EXPORT_DIR/${base}.tmp" "$EXPORT_DIR/${base}"
    done
    echo "Platform archives exported to $EXPORT_DIR"
fi

exec bo server --config-dir "$SERVER_DIR"
EOF

RUN chmod +x /usr/local/bin/docker-entrypoint.sh

EXPOSE 4319

ENTRYPOINT ["/usr/local/bin/docker-entrypoint.sh"]
