ARG GDPM_SLIM_IMAGE=ghcr.io/chaslui/gdpm:slim
FROM ${GDPM_SLIM_IMAGE} AS gdpm-bin

FROM debian:bookworm-slim
ARG GODOT_VERSION=4.7.2-stable
ARG TARGETARCH
ARG GODOT_SHA256=""
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates curl unzip libcurl4 zlib1g libfontconfig1 && rm -rf /var/lib/apt/lists/* \
    && case "${TARGETARCH:-amd64}" in \
      amd64) GODOT_ARCH="x86_64" ;; \
      arm64) GODOT_ARCH="arm64" ;; \
      *) echo "Unsupported TARGETARCH: ${TARGETARCH}" >&2; exit 1 ;; \
    esac \
    && curl -fsSL "https://github.com/godotengine/godot/releases/download/${GODOT_VERSION}/Godot_v${GODOT_VERSION}_linux.${GODOT_ARCH}.zip" -o /tmp/godot.zip \
    && if [ -n "${GODOT_SHA256}" ]; then echo "${GODOT_SHA256}  /tmp/godot.zip" | sha256sum -c -; fi \
    && unzip -q /tmp/godot.zip -d /tmp/godot_extract \
    && mv "/tmp/godot_extract/Godot_v${GODOT_VERSION}_linux.${GODOT_ARCH}" /usr/local/bin/godot \
    && chmod 0755 /usr/local/bin/godot \
    && rm -rf /tmp/godot.zip /tmp/godot_extract
COPY --from=gdpm-bin /usr/local/bin/gdpm /usr/local/bin/gdpm
COPY --from=gdpm-bin /usr/local/bin/gdx /usr/local/bin/gdx
COPY --from=gdpm-bin /usr/local/lib/libgdpm_core.so /usr/local/lib/libgdpm_core.so
RUN ldconfig && useradd -u 10001 -m gdpm && mkdir -p /workspace && chown 10001:10001 /workspace
USER 10001:10001
WORKDIR /workspace
