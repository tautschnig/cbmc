#!/usr/bin/env bash
# Compile the test's Rust library (lib.rs) to a goto model with Kani's
# compiler, starting reachability from all public functions (as
# kani-compiler --reachability=pub_fns; no harnesses needed), link it with
# Kani's C library using this tree's goto-cc, and run goto-analyzer with
# the test's options.
# Usage: chain.sh <goto-cc> <goto-analyzer> <kani home> [options] lib.rs
set -e

goto_cc=$1
goto_analyzer=$2
kani=$3
source=${*:$#}
args=${*:4:$#-4}

work=$(mktemp -d "${TMPDIR:-/tmp}/goto-analyzer-rust.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/src"
cp "$source" "$work/src/lib.rs"
cat > "$work/Cargo.toml" <<TOML
[package]
name = "perf_test"
version = "0.1.0"
edition = "2021"

[lib]
path = "src/lib.rs"
TOML

flags=(-C overflow-checks=on -Z unstable-options -Z trim-diagnostic-paths=no
  -Z human_readable_cgu_names -Z always-encode-mir --cfg=kani
  -Z 'crate-attr=feature(register_tool)'
  -Z 'crate-attr=register_tool(kanitool)'
  --force-warn unstable_features --sysroot "$kani" -L "$kani/lib"
  --extern force:kani --extern "noprelude,nounused:std=$kani/lib/libstd.rlib"
  -C panic=abort -C symbol-mangling-version=v0 -Z panic_abort_tests=yes
  -Z mir-enable-passes=-RemoveStorageMarkers '--check-cfg=cfg(kani)'
  -Clinker=echo --kani-compiler
  "-Cllvm-args=--check-version=$(basename "$kani" | sed 's/^kani-//')")
encoded=$(printf '%s\x1f' "${flags[@]}")
encoded=${encoded%$'\x1f'}
(
  cd "$work"
  CARGO_ENCODED_RUSTFLAGS="$encoded" CARGO_TERM_PROGRESS_WHEN=never \
    RUSTC="$kani/bin/kani-compiler" RUSTC_BOOTSTRAP=1 \
    CARGO_HOME="$work/cargo-home" \
    "$kani/toolchain/bin/cargo" rustc --offline -q \
    --target "$(uname -m)-unknown-linux-gnu" \
    -Zhost-config -Ztarget-applies-to-host \
    '--config=host.rustflags=["--cfg=kani_host"]' \
    --target-dir "$work/target" --lib -- \
    "-Cllvm-args=--reachability=pub_fns --log-level=error" 2> "$work/cargo.log" \
    || { cat "$work/cargo.log"; exit 1; }
)
symtab=$(ls "$work"/target/*/debug/build/perf_test/*/out/perf_test-*.symtab.out)
"$goto_cc" "$symtab" "$kani/library/kani/kani_lib.c" -o "$work/model.gb"
"$goto_analyzer" "$work/model.gb" $args
