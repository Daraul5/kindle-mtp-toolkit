#!/usr/bin/env bash
# kindle-backup.sh — copia los ajustes de KOReader del Kindle a un tar.gz.
#
#   ./scripts/kindle-backup.sh [directorio-destino]
#
# Todo va en UNA sola sesión MTP (los archivos que no existan se omiten).
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
BIN="${KINDLE_MTP_BIN:-$here/../kindle-mtp}"
[ -x "$BIN" ] || BIN=$(command -v kindle-mtp || true)
[ -n "$BIN" ] && [ -x "$BIN" ] || { echo "kindle-mtp no encontrado (make)" >&2; exit 2; }

STAMP=$(date +%Y%m%d-%H%M%S)
OUT="${1:-kindle-backup-$STAMP}"
mkdir -p "$OUT/settings/simpleui"

"$BIN" get \
    /koreader/settings.reader.lua                 "$OUT/settings.reader.lua" \
    /koreader/settings/simpleui/sui_settings.lua  "$OUT/settings/simpleui/sui_settings.lua" \
    /koreader/crash.log                           "$OUT/crash.log" \
    || echo "Aviso: algún archivo no existía; el resto se copió igualmente." >&2

tar czf "$OUT.tar.gz" "$OUT"
echo "Copia guardada en $OUT.tar.gz"
