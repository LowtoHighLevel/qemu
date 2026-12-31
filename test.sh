#!/usr/bin/env bash
TEST_FILE=$1


qemu-system-lthl \
    -M lthl \
    -m 16M \
    -netdev user,id=net0 \
    -device rtl8139,netdev=net0,bus=pcie.0,addr=0x1 \
    -drive if=none,id=sata0,file=sata.img,format=raw \
    -device ich9-ahci,id=ahci0,bus=pcie.0,addr=2 \
    -device ide-hd,drive=sata0,bus=ahci0.0 \
    -nographic \
    -bios $TEST_FILE \
    -serial stdio \
    -monitor none

#    -d exec,cpu,guest_errors \
#    -D /tmp/lthl.log \
#     -d exec,int -D /tmp/lthl-exec.log \
