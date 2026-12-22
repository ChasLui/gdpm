# Multi-stage minimal OCI image (non-root UID 10001, includes libcurl4 + zlib1g runtime deps)
FROM debian:bookworm-slim AS builder
RUN apt-get update && apt-get install -y --no-install-recommends \
    cmake ninja-build g++ libcurl4-openssl-dev zlib1g-dev ca-certificates && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY core_cpp/ ./core_cpp/
RUN cmake -S core_cpp -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build

FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates libcurl4 zlib1g && rm -rf /var/lib/apt/lists/* \
    && useradd -u 10001 -m gdpm
COPY --from=builder /src/build/gdpm /usr/local/bin/gdpm
COPY --from=builder /src/build/gdx /usr/local/bin/gdx
COPY --from=builder /src/build/libgdpm_core.so /usr/local/lib/libgdpm_core.so
RUN ldconfig
USER 10001:10001
ENTRYPOINT ["/usr/local/bin/gdpm"]
