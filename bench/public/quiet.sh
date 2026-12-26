#!/bin/bash
# Two full batches in opposite order on a dedicated Linux machine.
# bench/MEASURING.md says how to prepare it. Build first, then as root:
#
#     bench/public/quiet.sh public CORE OUTPUT "a few words about the machine"
#     bench/public/quiet.sh window CORE OUTPUT
#
# "window" is the private mainnet comparison. It reads its inputs from
# ORACLE CONSTANTS LIVE EKUBO ERC20 ACCOUNT.
set -euo pipefail
cd "$(dirname "$0")/../.."

stop() { echo "quiet.sh: $*" >&2; exit 2; }
[ $# -ge 3 ] || stop "usage: quiet.sh public|window CORE OUTPUT [MACHINE]"
suite=$1 core=$2 out=$3 where=${4:-Dedicated machine}
sys=/sys/devices/system/cpu
[ "$(uname -s)" = Linux ] || stop "this needs Linux"
[[ $core =~ ^[1-9][0-9]*$ ]] && [ -d "$sys/cpu$core" ] || stop "choose a core from 1 to $(($(nproc) - 1)), core 0 serves interrupts"
[ "$(id -u)" = 0 ] || stop "run it as root: it fixes the clock speed and puts it back"
[ ! -e "$out" ] || stop "$out exists, choose a new folder"

case $suite in
public)
    for build in portable tuned; do
        [ -x "build/bench/$build/rust" ] || stop "run make bench-programs first"
    done ;;
window)
    for name in ORACLE CONSTANTS LIVE EKUBO ERC20 ACCOUNT; do
        [ -e "${!name:-}" ] || stop "set $name, see bench/MEASURING.md"
    done
    [ -e build/window-meter.so ] || stop "build the window programs first, see bench/MEASURING.md" ;;
*) stop "choose public or window" ;;
esac

# Other load, and time that a hypervisor took away, spoil every number.
awk '{ exit !($1 < 0.3) }' /proc/loadavg || stop "the machine is busy: load $(cut -d' ' -f1 /proc/loadavg)"
stolen() { awk '/^cpu / { print $9 }' /proc/stat; }
stolen_before=$(stolen)

# Fix the clock speed and rest the other thread of the core. Everything
# written here is noted first and put back at the end.
changed=()
restore() {
    for ((i = ${#changed[@]} - 2; i >= 0; i -= 2)); do
        echo "${changed[i + 1]}" > "${changed[i]}" || echo "quiet.sh: could not restore ${changed[i]}" >&2
    done
}
trap restore EXIT
trap 'exit 130' INT TERM
put() { # FILE VALUE
    [ -w "$1" ] || return 0
    changed+=("$1" "$(cat "$1")")
    echo "$2" > "$1"
}
siblings=$(cat "$sys/cpu$core/topology/thread_siblings_list")
for cpu in $(echo "$siblings" | awk -F, '{ for (i = 1; i <= NF; i++) { n = split($i, r, "-"); for (j = r[1]; j <= r[n]; j++) print j } }'); do
    [ "$cpu" = "$core" ] || put "$sys/cpu$cpu/online" 0
done
put "$sys/cpu$core/cpufreq/scaling_governor" performance
put "$sys/intel_pstate/no_turbo" 1
put "$sys/cpufreq/boost" 0

mkdir -p "$out"
{
    lscpu
    echo "governor: $(cat "$sys/cpu$core/cpufreq/scaling_governor" 2>/dev/null || echo unknown)"
    echo "threads of the core: $siblings, only $core in use"
} > "$out/machine.txt"

if [ "$suite" = public ]; then
    python3 -B bench/public/measure.py --core "$core" --pairs 40 --where "$where" --json "$out/batch-1.json"
    python3 -B bench/public/measure.py --core "$core" --pairs 40 --where "$where" --reverse --json "$out/batch-2.json"
    python3 -B bench/public/report.py "$out/batch-1.json" --against "$out/batch-2.json"
else
    blocks() {
        python3 -IB bench/contracts/window.py "$ORACLE/fixtures" --oracle "$ORACLE" --constants "$CONSTANTS" \
            --live "$LIVE" --cpu "$core" --samples 20 --json "$out/window-$1.json"
    }
    swaps() {
        python3 -IB bench/contracts/signed_swaps.py "$EKUBO" "$ERC20" "$ACCOUNT" --constants "$CONSTANTS" \
            --live "$LIVE" --cpu "$core" --samples 20 --json "$out/swaps-$1.json"
    }
    blocks 1
    swaps 1
    swaps 2
    blocks 2
fi

[ "$(stolen)" = "$stolen_before" ] || stop "a hypervisor took time away during the run: this machine is not dedicated"
echo "done, results in $out"
