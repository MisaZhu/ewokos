CARGO ?= cargo
NSH_CARGO_DIR := $(abspath $(ARCH)/cargo)
RUST_LIB := $(NSH_CARGO_DIR)/aarch64-unknown-none/release/libnsh.a

$(RUST_LIB): rust/Cargo.toml rust/Cargo.lock $(wildcard rust/*.rs rust/reactive/*.rs) taffy.mk
	$(CARGO) build --locked --manifest-path rust/Cargo.toml --target-dir $(NSH_CARGO_DIR) \
		--release --target aarch64-unknown-none

.PHONY: test-rust
test-rust:
	$(CARGO) test --locked --manifest-path rust/Cargo.toml --target-dir $(NSH_CARGO_DIR)
