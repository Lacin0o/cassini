#!/bin/sh
# Builds the library and runs the C API smoke test (Linux/macOS).
set -e
cd "$(dirname "$0")/.."
cargo build --release
cc -std=c11 -Wall -Wextra -Werror -Iinclude tests/c_api_test.c target/release/liborion_adblock.a -lpthread -ldl -lm -o target/c_api_test
./target/c_api_test
