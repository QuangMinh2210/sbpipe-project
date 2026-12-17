#!/usr/bin/env bash
set -Eeuo pipefail

project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd -- "$project_dir"
export LC_ALL=C

(( EUID == 0 )) || { printf 'Run: sudo bash tests/run_all.sh\n' >&2; exit 1; }
[[ ! -d /sys/module/sbpipe ]] || {
    printf 'Unload sbpipe before running this script.\n' >&2
    exit 1
}
for tool in gcc make timeout dmesg stdbuf grep awk tee insmod rmmod \
            udevadm nproc git sha256sum; do
    command -v "$tool" >/dev/null || { printf 'Missing tool: %s\n' "$tool"; exit 1; }
done
(( $(nproc) >= 2 )) || { printf 'At least two CPUs are required.\n'; exit 1; }
[[ -w /dev/kmsg ]] || { printf 'Cannot write kernel log boundary markers.\n'; exit 1; }

run_id="run-$(date +%Y%m%d-%H%M%S)-$$"
run_dir="$project_dir/logs/$run_id"
mkdir -p "$run_dir"
printf '%s\n' "$run_dir" > logs/last-run-path.txt
exec > >(tee "$run_dir/console.log") 2>&1

begin_marker="sbpipe-test: BEGIN $run_id"
end_marker="sbpipe-test: END $run_id"
monitor_pid=""
monitor_ready=0
completed=0
passed=0
bad_kernel='(^|[^[:alnum:]_])(oops|bug|warning)([^[:alnum:]_]|$)|kernel panic|general protection fault|KASAN:|KCSAN:|UBSAN:|possible circular locking dependency|scheduling while atomic|sleeping function called from invalid context'
printf 'check\texpected_exit\tactual_exit\tresult\n' > "$run_dir/summary.tsv"

die() {
    printf 'FAIL: %s\n' "$*" >&2
    exit 1
}

extract_kernel_window() {
    awk -v first="$begin_marker" -v last="$end_marker" '
        index($0, first) { active=1 }
        active { print }
        active && index($0, last) { exit }
    ' "$run_dir/dmesg-live.log" > "$run_dir/dmesg-test-window.log"
}

check_kernel() {
    local scan_status
    kill -0 "$monitor_pid" 2>/dev/null || die "dmesg monitor stopped unexpectedly"
    extract_kernel_window
    if grep -Ein "$bad_kernel" "$run_dir/dmesg-test-window.log" \
            > "$run_dir/kernel-issues.log"; then
        die "kernel diagnostics detected; see kernel-issues.log"
    else
        scan_status=$?
        (( scan_status == 1 )) || die "could not scan kernel log"
    fi
}

wait_for_marker() {
    local marker=$1
    for ((attempt=0; attempt<100; attempt++)); do
        kill -0 "$monitor_pid" 2>/dev/null || return 1
        if grep -Fq "$marker" "$run_dir/dmesg-live.log"; then
            return 0
        fi
        sleep 0.05
    done
    return 1
}

cleanup() {
    local result=$?
    local kernel_result=0
    local scan_status
    trap - EXIT INT TERM
    set +e

    if [[ -d /sys/module/sbpipe ]]; then
        if rmmod sbpipe; then
            udevadm settle || result=1
        else
            printf 'FAIL: could not unload sbpipe during cleanup\n'
            result=1
        fi
    fi
    if [[ -e /dev/sbpipe0 || -L /dev/sbpipe0 ||
          -e /dev/sbpipe1 || -L /dev/sbpipe1 || -d /sys/class/sbpipe ]]; then
        printf 'FAIL: device resources remain after cleanup\n'
        result=1
    fi

    if (( monitor_ready )); then
        printf '<6>%s\n' "$end_marker" > /dev/kmsg || kernel_result=1
        wait_for_marker "$end_marker" || kernel_result=1
    else
        kernel_result=1
    fi
    if [[ -n "$monitor_pid" ]]; then
        kill -TERM "$monitor_pid" 2>/dev/null
        wait "$monitor_pid" 2>/dev/null
    fi
    dmesg --color=never > "$run_dir/dmesg-after.log" || kernel_result=1

    if [[ -f "$run_dir/dmesg-live.log" ]]; then
        extract_kernel_window || kernel_result=1
        if grep -Ein "$bad_kernel" "$run_dir/dmesg-test-window.log" \
                > "$run_dir/kernel-issues.log"; then
            kernel_result=1
            printf 'FAIL: kernel diagnostics were recorded:\n'
            sed -n '1,25p' "$run_dir/kernel-issues.log"
        else
            scan_status=$?
            if (( scan_status != 1 )); then
                printf 'FAIL: could not scan kernel log\n'
                kernel_result=1
            fi
        fi
    fi
    if [[ -s "$run_dir/dmesg-monitor-errors.log" ]]; then
        printf 'FAIL: dmesg monitor reported an error\n'
        kernel_result=1
    fi
    if (( kernel_result == 0 )); then
        printf 'kernel_log\t0\t0\tPASS\n' >> "$run_dir/summary.tsv"
        printf 'PASS: no Oops, BUG or WARNING in the test window\n'
    else
        printf 'kernel_log\t0\t1\tFAIL\n' >> "$run_dir/summary.tsv"
        result=1
    fi

    if (( result == 0 && completed )); then
        printf '\nALL CHECKS PASSED: %d command checks plus kernel log check\n' "$passed"
    else
        (( result != 0 )) || result=1
        printf '\nRUN FAILED OR INCOMPLETE\n'
    fi
    printf 'Logs: %s\n' "$run_dir"
    printf 'Runner exit code: %d\n' "$result"
    exit "$result"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

run_case() {
    local name=$1 expected=$2 limit=$3
    shift 3
    local logfile="$run_dir/$name.log"
    local verdict=PASS
    local -a statuses

    printf '\n===== %s (expected exit %s) =====\n' "$name" "$expected"
    printf 'Command:'
    printf ' %q' "$@"
    printf '\n'
    set +e
    timeout --signal=TERM --kill-after=5s "${limit}s" "$@" 2>&1 | tee "$logfile"
    statuses=("${PIPESTATUS[@]}")
    set -e

    if (( statuses[0] != expected || statuses[1] != 0 )); then
        verdict=FAIL
    fi
    if [[ "$name" == build_* ]] && grep -Eiq '(^|[^[:alpha:]])warning:' "$logfile"; then
        printf 'FAIL: build output contains a warning\n'
        verdict=FAIL
    fi
    printf '%s\t%s\t%s\t%s\n' "$name" "$expected" "${statuses[0]}" "$verdict" \
        >> "$run_dir/summary.tsv"
    printf 'RESULT: %s expected=%s actual=%s %s\n' \
        "$name" "$expected" "${statuses[0]}" "$verdict"
    [[ "$verdict" == PASS ]] || die "$name failed; see $logfile"
    passed=$((passed + 1))
    check_kernel
}

load_module() {
    local module=$1
    shift
    [[ ! -d /sys/module/sbpipe ]] || die "sbpipe already loaded"
    for node in /dev/sbpipe0 /dev/sbpipe1; do
        [[ ! -e "$node" && ! -L "$node" ]] || die "unexpected existing node: $node"
    done
    insmod "$module" "$@" trace=0
    udevadm settle
    [[ -c /dev/sbpipe0 && -c /dev/sbpipe1 ]] || die "character nodes missing"
}

unload_module() {
    rmmod sbpipe
    udevadm settle
    [[ ! -d /sys/module/sbpipe && ! -d /sys/class/sbpipe ]] || die "module/class remains"
    for node in /dev/sbpipe0 /dev/sbpipe1; do
        [[ ! -e "$node" && ! -L "$node" ]] || die "node remains: $node"
    done
}

printf 'Run ID: %s\nLogs: %s\n' "$run_id" "$run_dir"
dmesg --color=never > "$run_dir/dmesg-before.log"
stdbuf -oL -eL dmesg --follow --color=never \
    > "$run_dir/dmesg-live.log" 2> "$run_dir/dmesg-monitor-errors.log" &
monitor_pid=$!
printf '<6>%s\n' "$begin_marker" > /dev/kmsg
wait_for_marker "$begin_marker" || die "dmesg monitor did not capture BEGIN marker"
monitor_ready=1

{
    date --iso-8601=seconds
    uname -a
    printf 'CPUs: %s\n' "$(nproc)"
    gcc --version
    make --version
    git -c safe.directory="$project_dir" log -1 --oneline
    git -c safe.directory="$project_dir" status --short
} > "$run_dir/environment.log"
sha256sum driver/sbpipe.c driver/Makefile \
    experiments/hold_lock/sbpipe.c experiments/hold_lock/Makefile \
    tests/*.c tests/*.sh > "$run_dir/source-sha256.log"
git -c safe.directory="$project_dir" diff -- driver tests experiments docs \
    > "$run_dir/source-changes.diff"

for script in tests/*.sh; do
    bash -n "$script"
done
run_case build_driver_clean 0 60 make -C driver clean
run_case build_driver 0 180 make -C driver
run_case build_experiment_clean 0 60 make -C experiments/hold_lock clean
run_case build_experiment 0 180 make -C experiments/hold_lock

test_names=(basic nonblock signal atomic_nonblock atomic_blocking poll \
            poll_wakeup efault read_wait capacity stress)
for name in "${test_names[@]}"; do
    run_case "build_test_$name" 0 60 gcc -std=c11 -Wall -Wextra -Werror \
        -O2 -pthread "tests/test_$name.c" -o "tests/test_$name"
done

run_case lifecycle 0 30 bash tests/test_lifecycle.sh
[[ ! -d /sys/module/sbpipe ]] || die "lifecycle test left module loaded"

for name in basic nonblock signal atomic_nonblock atomic_blocking \
            poll poll_wakeup efault read_wait; do
    load_module ./driver/sbpipe.ko capacity=64
    run_case "$name" 0 15 "./tests/test_$name"
    unload_module
done

for capacity in 64 97; do
    load_module ./driver/sbpipe.ko "capacity=$capacity"
    run_case "capacity_$capacity" 0 15 ./tests/test_capacity "$capacity"
    unload_module
done
load_module ./driver/sbpipe.ko
run_case capacity_default 0 15 ./tests/test_capacity 4096
unload_module

load_module ./driver/sbpipe.ko
run_case stress_4w4r_60s 0 90 ./tests/test_stress 60
unload_module

load_module ./experiments/hold_lock/sbpipe.ko capacity=64
run_case mutation_read_wait 124 10 ./tests/test_read_wait
grep -Fq 'PASS: RW01a:' "$run_dir/mutation_read_wait.log" \
    || die "mutation test did not reach the expected blocking-read stage"
if grep -Eq '^(FAIL:|ALL READ WAIT AND EOF TESTS PASSED)' "$run_dir/mutation_read_wait.log"; then
    die "mutation test failed for an unexpected reason"
fi
unload_module

load_module ./driver/sbpipe.ko capacity=64
run_case read_wait_after_fix 0 15 ./tests/test_read_wait
unload_module
completed=1
