#!/usr/bin/env bash
# Wrapper: run ghq.py quietly (PyGhidra prints noisy warnings on stderr).
GHIDRA_INSTALL_DIR=/opt/ghidra exec ~/.local/share/uv/tools/ghidra-mcp/bin/python -I "$(dirname "$0")/ghq.py" "$@" 2>/dev/null
