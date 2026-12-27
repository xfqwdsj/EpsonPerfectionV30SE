#!/bin/sh
set -eu

project_root=$1
xcrun_path=${2:-xcrun}
include_dir="$project_root/scanner_core/include"
libusb_include_dir="$project_root/scanner_transport/libusb/include"
registry_include_dir="$project_root/scanner_transport/registry/include"
bridging_header="$project_root/platform/macos/V30Scan/ScannerCoreBridge.h"
work_dir=$(mktemp -d "${TMPDIR:-/tmp}/v30scan-swift-enum.XXXXXX")
trap 'rm -rf "$work_dir"' EXIT

cat >"$work_dir/incomplete.swift" <<'SWIFT'
func classify(_ diagnostic: ScannerDiagnosticID) -> Int {
    switch diagnostic {
    case .none:
        return 0
    }
}
SWIFT

if "$xcrun_path" swiftc -typecheck -swift-version 6 -Xcc -std=c23 \
    -Xcc -I"$include_dir" -Xcc -I"$libusb_include_dir" -Xcc -I"$registry_include_dir" \
    -import-objc-header "$bridging_header" \
    "$work_dir/incomplete.swift" >"$work_dir/stdout.log" 2>"$work_dir/stderr.log"; then
  echo "expected the incomplete Swift switch to fail" >&2
  exit 1
fi

if ! grep -q "switch must be exhaustive" "$work_dir/stderr.log"; then
  cat "$work_dir/stderr.log" >&2
  exit 1
fi

cat >"$work_dir/capacity.swift" <<'SWIFT'
let capacity: UInt32 = SCANNER_LIBUSB_STRING_CAPACITY
print(capacity)
SWIFT

if ! "$xcrun_path" swiftc -swift-version 6 -Xcc -std=c23 \
    -Xcc -I"$include_dir" -Xcc -I"$libusb_include_dir" -Xcc -I"$registry_include_dir" \
    -import-objc-header "$bridging_header" \
    "$work_dir/capacity.swift" -o "$work_dir/capacity_probe" \
    >"$work_dir/capacity-build.log" 2>&1; then
  cat "$work_dir/capacity-build.log" >&2
  exit 1
fi

capacity=$("$work_dir/capacity_probe")
if [ "$capacity" != "64" ]; then
  echo "unexpected SCANNER_LIBUSB_STRING_CAPACITY value: $capacity" >&2
  exit 1
fi
