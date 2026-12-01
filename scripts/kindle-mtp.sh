#!/usr/bin/env bash
# Localiza el binario kindle-mtp y lo ejecuta con los mismos argumentos.
# Útil cuando no está en el PATH o se acaba de compilar en build/.
set -euo pipefail

find_bin() {
    if [ -n "${KINDLE_MTP_BIN:-}" ]; then
        printf '%s\n' "$KINDLE_MTP_BIN"
        return 0
    fi
    local here
    here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
    local cand
    for cand in "$here/../kindle-mtp" "$here/../build/kindle-mtp" "$here/kindle-mtp"; do
        [ -x "$cand" ] && { printf '%s\n' "$cand"; return 0; }
    done
    if command -v kindle-mtp >/dev/null 2>&1; then
        command -v kindle-mtp
        return 0
    fi
    return 1
}

BIN=$(find_bin) || {
    echo "kindle-mtp no encontrado." >&2
    echo "Compílalo con 'make' o define KINDLE_MTP_BIN=/ruta/al/binario." >&2
    exit 2
}

exec "$BIN" "$@"
