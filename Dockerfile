# AuroraOS developer / CI-aligned build & test environment.
# Matches the ubuntu-24.04 GitHub Actions runner baseline (.github/workflows/build.yml).
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

# Toolchains and system packages mirror the CI apt matrix:
#  - ARM: gcc-arm-none-eabi + newlib (libnewlib-arm-none-eabi, libnewlib-dev,
#    libstdc++-arm-none-eabi-newlib)
#  - RISC-V RV32: gcc-riscv64-unknown-elf + picolibc-riscv64-unknown-elf
#    (package name verified against build-rv32 on ubuntu-24.04)
#  - AArch64: gcc/g++-aarch64-linux-gnu
#  - QEMU: qemu-system-arm, qemu-system-misc (RISC-V), qemu-system-aarch64
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    ninja-build \
    git \
    ca-certificates \
    python3 \
    python3-pip \
    python3-venv \
    python-is-python3 \
    gcc-arm-none-eabi \
    libstdc++-arm-none-eabi-newlib \
    libnewlib-arm-none-eabi \
    libnewlib-dev \
    gcc-riscv64-unknown-elf \
    picolibc-riscv64-unknown-elf \
    gcc-aarch64-linux-gnu \
    g++-aarch64-linux-gnu \
    qemu-system-arm \
    qemu-system-aarch64 \
    qemu-system-misc \
    && rm -rf /var/lib/apt/lists/*

# Install Python dependencies into a virtual environment to avoid Ubuntu 24.04
# PEP 668 (externally-managed-environment) failures. The venv bin dir takes
# precedence on PATH and provides pinned kconfiglib, pexpect and gcovr (8.9).
COPY requirements.txt /tmp/requirements.txt
RUN python3 -m venv /opt/venv \
    && /opt/venv/bin/pip install --no-cache-dir --upgrade pip \
    && /opt/venv/bin/pip install --no-cache-dir -r /tmp/requirements.txt

ENV PATH="/opt/venv/bin:$PATH"

WORKDIR /workspace

CMD ["bash"]
