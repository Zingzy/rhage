UNAME_S := $(shell uname -s)
UNAME_M := $(shell uname -m)
BIN_DIR := bin
BIN := $(BIN_DIR)/rhage
GO_REF_BIN ?= /tmp/pulse-go-ref/bin/pulse
PURE_PKGS := packages/proto packages/fec packages/flow packages/ws_server
FEC_WASM := web/pulse-fec.wasm
DOCKER_IMAGE ?= ghcr.io/zingzy/rhage:local
PARITY_HTTP ?= http://127.0.0.1:18774
PARITY_TOKEN ?=

.DEFAULT_GOAL := help

.PHONY: help test-core test-sdk sync-assets build-wasm build-macos build-linux test-parity bench-vs-go docker clean

help: ## Show available targets
	@grep -E '^[a-zA-Z0-9_-]+:.*##' $(MAKEFILE_LIST) | awk 'BEGIN {FS = ":.*## "}; {printf "  %-16s %s\n", $$1, $$2}'

test-core: ## Run pure Blood unit/sim/property tests (<1s)
	@pkgs=""; \
	for p in $(PURE_PKGS); do \
		if [ -f "$$p/package.blood" ]; then pkgs="$$pkgs $$p"; fi; \
	done; \
	if [ -z "$$pkgs" ]; then \
		echo "test-core: no pure package manifests found under $(PURE_PKGS)" >&2; exit 1; \
	fi; \
	for p in $$pkgs; do \
		echo "==> blood test $$p"; \
		(cd "$$p" && blood test) || exit 1; \
	done

test-sdk: ## Run canonical Web SDK verification suite (14 checks)
	node web/test-sdk.mjs

sync-assets: ## Sync web/ assets (including pulse-fec.wasm) into packages/ws_server/src/assets.blood
	node packages/ws_server/gen_assets.mjs

build-wasm: ## Build packages/fec as wasm32-unknown-unknown module and sync embedded assets
	@if [ ! -f packages/fec/package.blood ]; then \
		echo "build-wasm: packages/fec/package.blood not found" >&2; exit 1; \
	fi
	@mkdir -p $(dir $(FEC_WASM))
	cd packages/fec && blood build --emit cdylib --target wasm32-unknown-unknown --release -o ../../$(FEC_WASM)
	$(MAKE) sync-assets
	@echo "Built $(FEC_WASM) and synced embedded assets"

build-macos: ## Build macOS Apple Silicon rhage binary (syncs embedded web/ assets when node is present)
	@if command -v node >/dev/null 2>&1; then $(MAKE) sync-assets; else echo "build-macos: node not found; using committed packages/ws_server/src/assets.blood"; fi
	@mkdir -p $(BIN_DIR)
	cd apps/rhage && blood build --release -o ../../$(BIN)
	@echo "Built $(BIN) (macOS $(UNAME_M))"

build-linux: ## Build Linux glibc 2.35 compatible rhage binary (syncs embedded web/ assets when node is present)
	@if command -v node >/dev/null 2>&1; then $(MAKE) sync-assets; else echo "build-linux: node not found; using committed packages/ws_server/src/assets.blood"; fi
	@mkdir -p $(BIN_DIR)
	@if [ "$(UNAME_M)" = "x86_64" ]; then \
		cd apps/rhage && BLOOD_NO_RELR=1 BLOOD_CPU=x86-64-v2 blood build --release -o ../../$(BIN); \
	else \
		cd apps/rhage && BLOOD_NO_RELR=1 blood build --release -o ../../$(BIN); \
	fi
	@echo "Built $(BIN) (Linux $(UNAME_M))"

test-parity: ## Run golden wire-parity harness against PARITY_HTTP
	node tests/parity/golden-parity.mjs --http $(PARITY_HTTP) $(if $(PARITY_TOKEN),--token $(PARITY_TOKEN),)

bench-vs-go: ## Benchmark Go pulse baseline vs Blood rhage binary
	node tests/parity/bench-compare.mjs --go $(GO_REF_BIN) --blood $(BIN)

docker: ## Build multi-arch-ready Ubuntu 22.04 rhage image
	docker build -t $(DOCKER_IMAGE) .

clean: ## Remove build outputs
	rm -rf $(BIN_DIR) dist $(FEC_WASM)
