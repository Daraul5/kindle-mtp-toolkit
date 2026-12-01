# Windows

> **Lee esto antes de nada.** libmtp no habla con el driver MTP de Amazon. Para
> usar `kindle-mtp` en Windows hay que darle al dispositivo un driver compatible
> con **WinUSB** (con Zadig) o pasar el USB a WSL2. Las dos opciones hacen que el
> Explorador deje de ver el Kindle mientras estén activas; se revierten fácil.

---

## Opción A — MSYS2 + Zadig (nativo)

### 1. Compilar libmtp y kindle-mtp

En una consola **MSYS2 UCRT64**:

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-pkgconf \
  mingw-w64-ucrt-x86_64-libusb mingw-w64-ucrt-x86_64-gettext \
  mingw-w64-ucrt-x86_64-libiconv make autoconf automake libtool curl tar

curl -LO https://downloads.sourceforge.net/project/libmtp/libmtp/1.1.23/libmtp-1.1.23.tar.gz
tar xf libmtp-1.1.23.tar.gz
cd libmtp-1.1.23
./configure --prefix=/ucrt64 --disable-static --disable-dependency-tracking
make -j"$(nproc)" && make install
cd ..

git clone https://github.com/Daraul5/kindle-mtp-toolkit
cd kindle-mtp-toolkit
make
```

Copia junto a `kindle-mtp.exe` las DLL de las que depende:

```bash
mkdir -p dist && cp kindle-mtp.exe dist/
ldd kindle-mtp.exe | awk '/ucrt64/ {print $3}' | xargs -I{} cp {} dist/
```

Suelen ser `libmtp-9.dll`, `libusb-1.0.dll`, `libintl-8.dll`, `libiconv-2.dll`,
`libgcc_s_seh-1.dll` y `libwinpthread-1.dll`.

### 2. Driver WinUSB con Zadig

1. Descarga [Zadig](https://zadig.akeo.ie/) y ábrelo.
2. `Options → List All Devices`.
3. Selecciona el Kindle (VID `1949`).
4. Driver destino: **WinUSB** → `Replace Driver`.

### 3. Usar

```powershell
.\scripts\kindle-mtp.ps1 info
.\scripts\kindle-mtp.ps1 send .\plugin.koplugin /koreader/plugins/plugin.koplugin
```

Para devolver el Kindle al Explorador: Administrador de dispositivos →
botón derecho sobre el dispositivo → *Desinstalar dispositivo* → *Acción →
Buscar cambios de hardware*.

---

## Opción B — WSL2 + usbipd-win (sin tocar drivers a mano)

1. Instala [usbipd-win](https://github.com/dorssel/usbipd-win/releases).
2. En PowerShell **como administrador**:

```powershell
usbipd list
usbipd bind --busid 3-2          # el busid que muestre para el Kindle
usbipd attach --wsl --busid 3-2
```

3. Dentro de WSL2:

```bash
sudo apt install build-essential pkg-config libmtp-dev
make
./kindle-mtp info
```

Mientras está *attached*, Windows no ve el Kindle. Para devolverlo:
`usbipd detach --busid 3-2`.

---

## Por qué no vale el Explorador de Windows

Copiar por el Explorador funciona, pero es lento con árboles grandes, no
reanuda, no verifica y no permite automatizar. `kindle-mtp` está pensado para
plugins, fuentes y ajustes (cientos de archivos pequeños).

---

# Windows (English)

libmtp cannot use Amazon's MTP driver. You either give the device a
**WinUSB** driver (Zadig) or pass it through to WSL2. Both make Windows
Explorer stop seeing the Kindle while active; both are reversible.

**Option A:** build libmtp + kindle-mtp in MSYS2 UCRT64 (commands above), copy
the DLLs listed by `ldd` next to the exe, then replace the driver with WinUSB in
Zadig. Restore the Amazon driver by uninstalling the device in Device Manager
and rescanning.

**Option B:** install usbipd-win, `usbipd bind/attach --wsl`, then build and run
inside WSL2 with `libmtp-dev`. Use `usbipd detach` to give the device back.

**Why not Explorer?** It works for a handful of files, but it is slow for large
trees, cannot resume, cannot verify and cannot be scripted.
