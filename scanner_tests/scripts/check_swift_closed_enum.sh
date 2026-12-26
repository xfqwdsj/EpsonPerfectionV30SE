#!/bin/sh
set -eu

project_root=$1
xcrun_path=${2:-xcrun}
include_dir="$project_root/scanner_core/include"
bridging_header="$include_dir/scanner/scanner_c_api.h"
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
    -Xcc -I"$include_dir" -import-objc-header "$bridging_header" \
    "$work_dir/incomplete.swift" >"$work_dir/stdout.log" 2>"$work_dir/stderr.log"; then
  echo "expected the incomplete Swift switch to fail" >&2
  exit 1
fi

if ! grep -q "switch must be exhaustive" "$work_dir/stderr.log"; then
  cat "$work_dir/stderr.log" >&2
  exit 1
fi
