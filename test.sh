#!/usr/bin/env bash
TEST_FILE=$1


./build/qemu-system-lthl \
    -M lthl \
    -m 16M \
    -nographic \
    -serial stdio \
    -monitor none \
    -bios $TEST_FILE \
