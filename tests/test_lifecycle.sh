#!/usr/bin/env bash
set -euo pipefail

project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd -- "$project_dir"

loaded=0
held=""
dev0=""
dev1=""

fail() {
    printf 'FAIL: %s\n' "$*" >&2
    exit 1
}

cleanup() {
    local result=$?
    trap - EXIT

    if [[ -n "$held" ]]; then
        exec {held}>&-
    fi

    if (( loaded )); then
        if ! rmmod sbpipe; then
            printf 'FAIL: cleanup could not unload sbpipe\n' >&2
            result=1
        fi
    fi

    exit "$result"
}
trap cleanup EXIT

registered() {
    awk '$2 == "sbpipe" { found=1 } END { exit (found ? 0 : 1) }' /proc/devices
}

load_module() {
    insmod ./driver/sbpipe.ko capacity=64 trace=0
    loaded=1
    udevadm settle

    [[ -d /sys/module/sbpipe ]] || fail "module missing after insmod"
    [[ -d /sys/class/sbpipe ]] || fail "device class missing"
    [[ -c /dev/sbpipe0 && -c /dev/sbpipe1 ]] || fail "character nodes missing"

    read -r dev0 < /sys/class/sbpipe/sbpipe0/dev
    read -r dev1 < /sys/class/sbpipe/sbpipe1/dev

    [[ "${dev0%:*}" == "${dev1%:*}" ]] || fail "major numbers differ"
    [[ "${dev0##*:}" == 0 && "${dev1##*:}" == 1 ]] || fail "wrong minors"

    registered || fail "sbpipe missing from /proc/devices"

    printf 'Observed device numbers: %s and %s\n' "$dev0" "$dev1"
}

check_removed() {
    local path

    for path in /sys/module/sbpipe /sys/class/sbpipe \
                /dev/sbpipe0 /dev/sbpipe1 \
                "/sys/dev/char/$dev0" "/sys/dev/char/$dev1"; do
        [[ ! -e "$path" && ! -L "$path" ]] ||
            fail "resource remains: $path"
    done

    if registered; then
        fail "sbpipe registration remains in /proc/devices"
    fi
}

(( EUID == 0 )) || fail "run this test with sudo"
[[ -r ./driver/sbpipe.ko ]] || fail "build driver/sbpipe.ko first"
[[ ! -d /sys/module/sbpipe ]] || fail "unload sbpipe before this test"

for path in /dev/sbpipe0 /dev/sbpipe1; do
    [[ ! -e "$path" && ! -L "$path" ]] ||
        fail "unexpected existing node: $path"
done

printf 'PRECONDITION: module unloaded; no existing sbpipe nodes\n'

load_module
printf 'PASS: LC01: module, device class, nodes and device-number registration exist\n'

for mode in read write; do
    for node in /dev/sbpipe0 /dev/sbpipe1; do
        [[ -c "$node" ]] || fail "not a character device: $node"

        if [[ "$mode" == read ]]; then
            exec {held}< "$node"
        else
            exec {held}> "$node"
        fi

        printf 'Action: try rmmod with %s open for %s\n' "$node" "$mode"

        if rmmod sbpipe; then
            loaded=0
            fail "rmmod succeeded while a device was open"
        fi

        [[ -d /sys/module/sbpipe && -c "$node" ]] ||
            fail "device disappeared"

        exec {held}>&-
        held=""

        printf 'PASS: unload rejected while %s was open for %s\n' "$node" "$mode"
    done
done

printf 'PASS: LC02: read-only opens on either device prevent unload\n'
printf 'PASS: LC03: write-only opens on either device prevent unload\n'

rmmod sbpipe
loaded=0
udevadm settle
check_removed

printf 'PASS: LC04: unload succeeds after close; registered resources disappear\n'

load_module
rmmod sbpipe
loaded=0
udevadm settle
check_removed

printf 'PASS: LC05: loading and unloading again succeeds without stale resources\n'
printf 'ALL LIFECYCLE TESTS PASSED\n'
