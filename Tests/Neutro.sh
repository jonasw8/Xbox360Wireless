#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -f "$work/main.swift" "$work/neutro"; rmdir "$work"' EXIT
{ echo 'import Foundation'; sed -n '/^struct NeutralSummary {/,/^}/p' DiagnosticoControle.swift; cat Tests/Neutral.swift; } > "$work/main.swift"
xcrun swiftc "$work/main.swift" -o "$work/neutro"
"$work/neutro"
