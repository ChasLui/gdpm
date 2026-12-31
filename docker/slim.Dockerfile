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
COPY --from=builder /src/core_cpp/include/gdpm_c_api.h /usr/local/include/gdpm_c_api.h
RUN ldconfig && mkdir -p /workspace && chown 10001:10001 /workspace
USER 10001:10001
WORKDIR /workspace
ENTRYPOINT ["/usr/local/bin/gdpm"]
