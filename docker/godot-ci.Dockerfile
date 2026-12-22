# Composite CI image with Godot 4.7.2 headless + gdpm native core
FROM ghcr.io/chaslui/gdpm:slim AS gdpm-bin

FROM debian:bookworm-slim
ARG GODOT_VERSION=4.7.2-stable
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates curl unzip libcurl4 zlib1g libfontconfig1 && rm -rf /var/lib/apt/lists/*
COPY --from=gdpm-bin /usr/local/bin/gdpm /usr/local/bin/gdpm
COPY --from=gdpm-bin /usr/local/bin/gdx /usr/local/bin/gdx
COPY --from=gdpm-bin /usr/local/lib/libgdpm_core.so /usr/local/lib/libgdpm_core.so
RUN ldconfig && useradd -u 10001 -m gdpm
USER 10001:10001
WORKDIR /workspace
