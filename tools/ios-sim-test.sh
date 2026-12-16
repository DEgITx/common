#!/usr/bin/env bash
# Runs degitx test executables of an iOS Simulator build in a simulator (macOS with Xcode).
#
# Usage:
#   tools/ios-sim-test.sh [preset] [gtest filter]        # default preset: ios-sim-arm64-debug
#
# Runs every degitx_test_* and degitx_fuzz_replay_* binary of build/<preset> with
# `xcrun simctl spawn` and exits non-zero if any of them fails. Simulator processes see the host's
# file system, so binaries and the fuzz corpus are used where they are. The simulator is created
# from the newest installed iOS runtime and deleted at the end.

set -euo pipefail

preset="${1:-ios-sim-arm64-debug}"
filter="${2:-*}"
root="$(cd "$(dirname "$0")/.." && pwd)"
build="$root/build/$preset"
if [[ ! -d "$build" ]]; then
    echo "Build directory not found: $build (build the preset first)" >&2
    exit 2
fi

# "<runtime identifier> <iPhone device type identifier>" of the newest available iOS runtime.
read -r runtime device_type < <(xcrun simctl list runtimes --json | python3 -c '
import json, sys
runtimes = [r for r in json.load(sys.stdin)["runtimes"]
            if r.get("platform") == "iOS" and r.get("isAvailable")]
if not runtimes:
    sys.exit("no available iOS simulator runtime")
runtime = max(runtimes, key=lambda r: tuple(int(p) for p in r["version"].split(".")))
phones = [t for t in runtime.get("supportedDeviceTypes", []) if t.get("productFamily") == "iPhone"]
if not phones:
    sys.exit("the iOS runtime supports no iPhone device type")
print(runtime["identifier"], phones[-1]["identifier"])
')

udid="$(xcrun simctl create degitx-test "$device_type" "$runtime")"
cleanup() {
    xcrun simctl shutdown "$udid" >/dev/null 2>&1 || true
    xcrun simctl delete "$udid" >/dev/null 2>&1 || true
}
trap cleanup EXIT
xcrun simctl bootstatus "$udid" -b >/dev/null
echo "Simulator: $device_type, $runtime ($udid)"

tests=()
while IFS= read -r -d '' test; do
    tests+=("$test")
done < <(find "$build" -type f -perm -u+x ! -name '*.*' \
             \( -name 'degitx_test_*' -o -name 'degitx_fuzz_replay_*' \) -print0 | sort -z)
if [[ ${#tests[@]} -eq 0 ]]; then
    echo "No test executables found in $build" >&2
    exit 2
fi

failed=()
for test in "${tests[@]}"; do
    name="$(basename "$test")"
    if [[ "$name" == degitx_fuzz_replay_* ]]; then
        args=("$root/fuzz/corpus/${name#degitx_fuzz_replay_}")
    else
        args=("--gtest_filter=$filter")
    fi
    echo "==> $name"
    if ! xcrun simctl spawn "$udid" "$test" "${args[@]}"; then
        failed+=("$name")
    fi
done

echo
if [[ ${#failed[@]} -gt 0 ]]; then
    echo "FAILED: ${failed[*]}" >&2
    exit 1
fi
echo "All ${#tests[@]} test executable(s) passed in the simulator."
