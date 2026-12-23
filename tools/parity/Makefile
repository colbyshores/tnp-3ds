# Differential parity harness — Phase 3 slice 1
#
# No build step: the harness is Python 3 stdlib only. These targets are the
# documented entry points; see README.md for what each proves and DESIGN.md for
# what parity can and cannot be claimed.
#
# ASSETS must point at a user-supplied copy of the game data. Nothing is bundled.
#   make check ASSETS=/path/to/TC                       retail .VPK archives
#   make check ASSETS=/path/to/tnp_demo_iso/data32/tnp  loose, uncompressed demo
#
# Provenance: original.

PYTHON ?= python3
ASSETS ?=
PARITY  = $(PYTHON) -m parity

.PHONY: help selftest assets vpk rle tex seq rpc sfd vbm dem check clean

help:
	@echo "targets:"
	@echo "  selftest          trace format round-trip + comparator policy (no game data needed)"
	@echo "  assets            full asset-load validation suite (requires ASSETS=...)"
	@echo "  vpk rle tex seq   individual asset checks (also: rpc sfd vbm dem)"
	@echo "  check             selftest + assets"
	@echo ""
	@echo "  ASSETS=$(if $(ASSETS),$(ASSETS),<not set — required for the asset checks>)"

selftest:
	@$(PARITY) trace-selftest
	@$(PARITY) demo-selftest

assets:
	@test -n "$(ASSETS)" || { echo "ASSETS=<path to game data> is required"; exit 2; }
	@$(PARITY) assets --assets "$(ASSETS)"

vpk:
	@test -n "$(ASSETS)" || { echo "ASSETS=<path> is required"; exit 2; }
	@$(PARITY) assets --assets "$(ASSETS)" --check vpk

rle:
	@test -n "$(ASSETS)" || { echo "ASSETS=<path> is required"; exit 2; }
	@$(PARITY) assets --assets "$(ASSETS)" --check rle

tex:
	@test -n "$(ASSETS)" || { echo "ASSETS=<path> is required"; exit 2; }
	@$(PARITY) assets --assets "$(ASSETS)" --check tex

seq:
	@test -n "$(ASSETS)" || { echo "ASSETS=<path> is required"; exit 2; }
	@$(PARITY) assets --assets "$(ASSETS)" --check seq

rpc:
	@test -n "$(ASSETS)" || { echo "ASSETS=<path> is required"; exit 2; }
	@$(PARITY) assets --assets "$(ASSETS)" --check rpc

sfd:
	@test -n "$(ASSETS)" || { echo "ASSETS=<path> is required"; exit 2; }
	@$(PARITY) assets --assets "$(ASSETS)" --check sfd

vbm:
	@test -n "$(ASSETS)" || { echo "ASSETS=<path> is required"; exit 2; }
	@$(PARITY) assets --assets "$(ASSETS)" --check vbm

dem:
	@test -n "$(ASSETS)" || { echo "ASSETS=<path> is required"; exit 2; }
	@$(PARITY) assets --assets "$(ASSETS)" --check dem

check: selftest
	@test -n "$(ASSETS)" || { echo "ASSETS=<path to game data> is required for the asset suite"; exit 2; }
	@$(PARITY) assets --assets "$(ASSETS)"

clean:
	@find . -name '__pycache__' -type d -prune -exec rm -rf {} + 2>/dev/null || true
	@find . -name '*.pyc' -delete 2>/dev/null || true
