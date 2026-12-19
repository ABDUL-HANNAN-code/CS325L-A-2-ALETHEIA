#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# First program in the test VM (process 1). See run-vm.sh.
cd "$REPO"
hostname aletheia-vm
echo; echo "ALETHEIA test VM, Linux $(uname -r)"
ls -l /sys/block/sd?/aletheia_protected
if [ "$MODE" != test ]; then
    echo "Evidence disks: /dev/sda /dev/sdb. Type 'exit' to leave."
    setsid -c bash -i </dev/ttyS0 >/dev/ttyS0 2>&1
    poweroff -f 2>/dev/null || echo o > /proc/sysrq-trigger
    sleep 5
fi
dmesg -n 1   # the kernel log goes to kernel.log, not into the results
rc=0
run() { echo; echo "== $1 =="; shift; "$@" || rc=1; }
{
    echo "kernel: $(uname -srv)"
    run "experiment: 4 attempts x 2 states" bash extra-feature/experiment/protection_test.sh /run/out/protection_experiment.csv
    run "bypass attempts" env ALETHEIA_ERASE=/dev/sda bash extra-feature/experiment/bypass_test.sh /dev/sda
    run "ALETHEIA with a real protected disk" bash extra-feature/vm/workflow_test.sh /dev/sdb
    echo; [ $rc -eq 0 ] && echo "ALL EXTRA-FEATURE TESTS PASSED" || echo "EXTRA-FEATURE TESTS FAILED"
} 2>&1 | tee /run/out/extra-feature-test.log
grep -q '^ALL EXTRA-FEATURE TESTS PASSED' /run/out/extra-feature-test.log && echo 0 > /run/out/exit-code || echo 1 > /run/out/exit-code
dmesg | grep -i aletheia > /run/out/kernel.log
sync; echo o > /proc/sysrq-trigger; sleep 5
