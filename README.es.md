# kindle-mtp

**Transferencias MTP rápidas y reanudables para Kindle (y cualquier equipo MTP).**
Una sola sesión. Sin gvfs. Sin FUSE. Sin tormentas de reconexión por archivo.

[English](README.md) · [Notas de Windows](docs/windows.md)

---

## El problema que resuelve

Casi todas las herramientas MTP abren y cierran una sesión **por cada archivo**.
Un Kindle reinicia su gadget USB cada vez que se cierra una sesión, así que
copiar una carpeta de plugin con 300 archivos son 300 ciclos de
desconexión/reconexión:

```
usb 3-1: USB disconnect, device number 21
usb 3-1: new high-speed USB device number 22 using xhci_hcd
usb 3-1: USB disconnect, device number 22
usb 3-1: new high-speed USB device number 23 using xhci_hcd
...
xhci_hcd 0000:03:00.4: xHCI host controller not responding, assume dead
xhci_hcd 0000:03:00.4: HC died; cleaning up
```

Esa última línea es **el controlador USB del PC muriendo**. A partir de ahí el
puerto no ve nada — ni siquiera reenchufando el cable — hasta que se resetea el
controlador o se reinicia la máquina.

`kindle-mtp` nació justo después de sufrir eso instalando ~800 archivos en un
Kindle Basic 2024.

## Cómo lo arregla

| Técnica | Efecto |
|---|---|
| **Una sola sesión** por comando | 1 apertura/cierre en vez de 800 |
| **Caché de listados por carpeta** | 1 round-trip por carpeta, no 3 por archivo |
| **Envíos idempotentes** (nombre + tamaño) | Reejecutar reanuda en vez de duplicar |
| **Reintento + espera automáticos** | Si el equipo reaparece, espera y continúa |
| **Sin gvfs / sin montaje FUSE** | Nada más retiene el dispositivo |

No es un demonio, no sondea y no deja nada corriendo.

## Instalación

### Linux

```bash
sudo apt install build-essential pkg-config libmtp-dev   # Debian/Ubuntu
sudo pacman -S base-devel pkgconf libmtp                 # Arch
sudo dnf install gcc make pkgconf libmtp-devel           # Fedora

git clone https://github.com/Daraul5/kindle-mtp-toolkit
cd kindle-mtp-toolkit
make
sudo make install          # opcional, instala en /usr/local/bin
```

### macOS (Apple Silicon e Intel)

```bash
brew install libmtp pkg-config
git clone https://github.com/Daraul5/kindle-mtp-toolkit
cd kindle-mtp-toolkit
make
```

El mismo código compila de forma nativa en `arm64` y `x86_64`; la CI genera ambos.

### Windows

Windows necesita libmtp compilado con MinGW y un driver compatible con WinUSB
para el dispositivo. Lee **[docs/windows.md](docs/windows.md)**: incluye la ruta
con `Zadig`, las DLL necesarias y la alternativa WSL2 que no sustituye el driver
de Amazon.

## Uso

```bash
# qué hay conectado y cuánto espacio queda
kindle-mtp info

# inspeccionar una carpeta remota (solo lectura)
kindle-mtp tree /koreader/plugins/ink-away.koplugin

# copiar un árbol completo creando carpetas
kindle-mtp send ./ink-away.koplugin /koreader/plugins/ink-away.koplugin

# varios pares en UNA sola sesión
kindle-mtp send ./font.ttf  /koreader/fonts/literata/Literata-Regular.ttf \
                ./wall.png  /koreader/settings/simpleui/sui_wallpapers/paper.png

# reanudar una transferencia interrumpida (mismo comando; lo ya enviado se salta)
kindle-mtp send ./bookshelf.koplugin /koreader/plugins/bookshelf.koplugin

# traer archivos o carpetas completas
kindle-mtp get /koreader/settings.reader.lua ./settings.reader.lua
kindle-mtp get /koreader/plugins/bookshelf.koplugin ./bookshelf.koplugin

# ver qué haría, sin tocar nada
kindle-mtp --dry-run send ./plugins /koreader/plugins

# borrar (las únicas órdenes que borran algo)
kindle-mtp rm     /koreader/plugins/old.koplugin
kindle-mtp rmfile /documents/_test.txt
```

### Opciones

| Opción | Significado |
|---|---|
| `--storage <texto>` | Elige el almacenamiento cuya descripción lo contenga (por defecto, el mayor) |
| `--force` | Reenvía o descarga aunque nombre y tamaño coincidan |
| `--dry-run` | Muestra el plan y no modifica nada |
| `--exclude <glob>` | Excluye rutas/nombres; repetible (`--exclude '*.po' --exclude .git`) |
| `--retries <n>` | Reintentos completos tras una desconexión (por defecto `2`) |
| `--wait <seg>` | Tiempo máximo esperando a que aparezca el equipo (por defecto `90`) |
| `--quiet` | Menos salida |
| `--json` | Resumen legible por máquina en stdout |

### Códigos de salida

| Código | Significado |
|---|---|
| `0` | Todo hecho |
| `1` | Parcial: fallaron algunos archivos |
| `2` | Uso incorrecto |
| `3` | No se encontró ningún equipo MTP |
| `4` | Error de transporte |

## ¿Y por qué no `mtp-sendfile`?

`mtp-sendfile` vale para un archivo. Para un árbol es el peor caso: arrancar
proceso, abrir dispositivo, enviar, cerrar — por archivo. `kindle-mtp` mantiene
el dispositivo abierto, cachea los listados y reanuda.

## Solución de problemas

### «No se encontró ningún equipo MTP» (salida 3)

1. Desbloquea la pantalla y comprueba que el cable es de **datos**.
2. En Linux, asegúrate de que gvfs no retiene el dispositivo:
   ```bash
   gio mount -u "mtp://Amazon_Kindle_.../"    # o: pkill -f gvfsd-mtp
   pgrep -af 'gvfsd-mtp|jmtpfs|simple-mtpfs'
   ```
3. Prueba otro puerto, directo en el equipo (sin hub).

### El puerto murió y ya no aparece nada

Síntoma en `dmesg` / `journalctl -k`:

```
xhci_hcd 0000:03:00.4: xHCI host controller not responding, assume dead
```

El que se ha colgado es el **controlador del PC**, no el Kindle. Ejecuta:

```bash
./scripts/usb-doctor.sh          # diagnostica
./scripts/usb-doctor.sh --fix    # rebind del controlador (pide sudo)
```

o a mano:

```bash
echo -n 0000:03:00.4 | sudo tee /sys/bus/pci/drivers/xhci_hcd/unbind
sleep 3
echo -n 0000:03:00.4 | sudo tee /sys/bus/pci/drivers/xhci_hcd/bind
```

Último recurso: reiniciar el PC. En macOS, desenchufar/reenchufar o reiniciar.
En Windows, deshabilitar/habilitar el controlador USB en el Administrador de
dispositivos.

### El Kindle se sigue reconectando de vez en cuando

Eso es el dispositivo, no la herramienta. Vuelve solo en ~1 minuto; `--wait` lo
cubre. Para no provocarlo, hazlo todo en **un** comando y no ejecutes dos
clientes MTP a la vez.

## Seguridad

- `send`, `get`, `ls`, `tree`, `info` nunca borran nada.
- Un archivo solo se reemplaza si coincide el nombre **y** cambia el tamaño.
- `rm` / `rmfile` son explícitos y muestran lo que borran.
- `--dry-run` enseña el plan antes.

## Licencia

MIT. libmtp es LGPL-2.1+; este programa enlaza con ella dinámicamente.
