#!/usr/bin/env bash
# usb-doctor.sh — diagnostica (y opcionalmente repara) el USB del PC cuando el
# Kindle ha desaparecido por completo.
#
#   ./usb-doctor.sh          diagnóstico
#   ./usb-doctor.sh --fix    reintenta el rebind del controlador xHCI (sudo)
#
# Solo Linux. En macOS: desenchufar/reenchufar o reiniciar.
# En Windows: Administrador de dispositivos -> deshabilitar/habilitar el
# controlador USB, o reiniciar.
set -uo pipefail

FIX=0
for a in "$@"; do
    case "$a" in
        --fix) FIX=1 ;;
        -h|--help)
            sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'
            exit 0 ;;
        *) echo "Opción desconocida: $a" >&2; exit 2 ;;
    esac
done

if [ ! -d /sys/bus/usb ]; then
    echo "Este script es para Linux (no encuentro /sys/bus/usb)." >&2
    exit 2
fi

echo "== Equipos MTP visibles =="
if command -v lsusb >/dev/null 2>&1; then
    lsusb | grep -iE 'kindle|lab126|1949:' || echo "  ninguno"
else
    echo "  (falta lsusb: instala usbutils)"
fi

echo
echo "== Clientes que podrían estar reteniendo el equipo =="
pgrep -af 'gvfsd-mtp|jmtpfs|simple-mtpfs|kio_mtp|mtp-sendfile|mtp-files' 2>/dev/null \
    || echo "  ninguno"

echo
echo "== Montajes MTP de gvfs =="
if command -v gio >/dev/null 2>&1; then
    gio mount -l 2>/dev/null | grep -i mtp || echo "  ninguno"
fi

echo
echo "== Controladores xHCI =="
for d in /sys/bus/pci/drivers/xhci_hcd/0000:*; do
    [ -e "$d" ] || continue
    pci=$(basename "$d")
    buses=$(ls -d "$d"/usb* 2>/dev/null | xargs -r -n1 basename | tr '\n' ' ')
    echo "  $pci -> ${buses:-(sin buses)}"
done

echo
echo "== ¿Algún controlador se declaró muerto? (últimos 30 min) =="
DEAD=""
if command -v journalctl >/dev/null 2>&1; then
    OUT=$(journalctl -k --since "-30 min" --no-pager 2>/dev/null \
          | grep -E 'xHCI host controller not responding|HC died; cleaning up' || true)
    if [ -n "$OUT" ]; then
        printf '%s\n' "$OUT" | sed 's/^/  /'
        DEAD=$(printf '%s\n' "$OUT" \
               | grep -oE 'xhci_hcd [0-9a-f]{4}:[0-9a-f]{2}:[0-9a-f]{2}\.[0-9]' \
               | awk '{print $2}' | sort -u)
    else
        echo "  ninguno"
    fi
else
    echo "  (sin journalctl; prueba: dmesg | grep -i 'HC died')"
fi

echo
echo "== Puertos deshabilitados =="
FOUND=0
for p in /sys/bus/usb/devices/*/*-0:1.0/*-port*; do
    [ -e "$p/disable" ] || continue
    if [ "$(cat "$p/disable" 2>/dev/null)" = "1" ]; then
        echo "  $(basename "$p"): disable=1"
        FOUND=1
    fi
done
[ "$FOUND" -eq 0 ] && echo "  ninguno"

if [ -z "$DEAD" ]; then
    echo
    echo "No hay controladores muertos."
    echo "Si el equipo sigue sin aparecer: prueba otro cable/puerto, evita hubs"
    echo "y desbloquea la pantalla del dispositivo."
    exit 0
fi

echo
echo "Controlador(es) muerto(s): $DEAD"
if [ "$FIX" -eq 0 ]; then
    echo "Ejecuta '$0 --fix' para reintentar el rebind (pedirá sudo)."
    exit 1
fi

for pci in $DEAD; do
    echo "-- reiniciando $pci"
    if ! sudo sh -c "echo -n '$pci' > /sys/bus/pci/drivers/xhci_hcd/unbind"; then
        echo "   fallo al desatascar (unbind) $pci" >&2
        continue
    fi
    sleep 3
    sudo sh -c "echo -n '$pci' > /sys/bus/pci/drivers/xhci_hcd/bind" \
        || echo "   fallo al reatar (bind) $pci" >&2
done

sleep 3
echo
if command -v lsusb >/dev/null 2>&1 && lsusb | grep -qiE 'kindle|lab126|1949:'; then
    echo "Kindle detectado de nuevo."
else
    echo "El dispositivo aún no aparece: reenchufa el cable."
    echo "Si sigue igual, reinicia el PC (es la vía garantizada)."
    exit 1
fi
