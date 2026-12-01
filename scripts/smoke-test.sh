#!/usr/bin/env bash
# Pruebas rápidas que no necesitan dispositivo conectado.
set -uo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
BIN="${KINDLE_MTP_BIN:-$here/../kindle-mtp}"
[ -x "$BIN" ] || BIN=$(command -v kindle-mtp || true)
[ -n "${BIN:-}" ] && [ -x "$BIN" ] || { echo "FAIL: binario no encontrado" >&2; exit 1; }

fail=0

check() { # descripción, esperado, real
    if [ "$2" = "$3" ]; then printf 'ok   %s\n' "$1"
    else printf 'FAIL %s (esperado %s, obtenido %s)\n' "$1" "$2" "$3"; fail=1; fi
}

"$BIN" --version >/dev/null; check "--version" 0 $?
"$BIN" --help >/dev/null;    check "--help"    0 $?
"$BIN" >/dev/null 2>&1;      check "sinargs"   2 $?
"$BIN" inventado >/dev/null 2>&1; check "orden inválida" 2 $?
"$BIN" send solo-un-argumento >/dev/null 2>&1; check "pares incompletos" 2 $?
"$BIN" get solo-un-argumento >/dev/null 2>&1;  check "get impar" 2 $?
"$BIN" rmfile >/dev/null 2>&1;                 check "rmfile sin args" 2 $?
"$BIN" rm / >/dev/null 2>&1;                   check "rm raiz bloqueado" 2 $?
"$BIN" --storage >/dev/null 2>&1;              check "opcion sin valor" 2 $?
"$BIN" --retries abc info >/dev/null 2>&1;     check "retries no numerico" 2 $?
"$BIN" --wait -1 info >/dev/null 2>&1;         check "wait negativo" 2 $?
"$BIN" -x info >/dev/null 2>&1;                check "opcion corta invalida" 2 $?

# Sin dispositivo: 0 si hay uno, 3 si no. Ambos son válidos.
"$BIN" --wait 1 --quiet info >/dev/null 2>&1
rc=$?
if [ "$rc" -eq 0 ] || [ "$rc" -eq 3 ]; then printf 'ok   %s\n' "info"
else printf 'FAIL info (código %s)\n' "$rc"; fail=1; fi

exit $fail
