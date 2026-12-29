#!/usr/bin/env bash
TEST_FILE=$1


qemu-system-lthl \
    -M lthl \
    -m 16M \
    -device rtl8139,bus=pcie.0,addr=0x1 \
    -nographic \
    -d exec,cpu,guest_errors \
    -D /tmp/lthl.log \
    -bios $TEST_FILE \
    -serial none \
    -monitor stdio
