# kindle-mtp

**Fast, resumable MTP transfers for Kindle (and any MTP device).**
One session. No gvfs. No FUSE. No per-file reconnect storms.

[Español](README.es.md) · [Windows notes](docs/windows.md)

---

## The problem it solves

Most MTP tools open and close a session **for every single file**. A Kindle
resets its USB gadget every time a session closes, so transferring a plugin
folder with 300 files means 300 disconnect/reconnect cycles:

```
usb 3-1: USB disconnect, device number 21
usb 3-1: new high-speed USB device number 22 using xhci_hcd
usb 3-1: USB disconnect, device number 22
usb 3-1: new high-speed USB device number 23 using xhci_hcd
...
xhci_hcd 0000:03:00.4: xHCI host controller not responding, assume dead
xhci_hcd 0000:03:00.4: HC died; cleaning up
```

That last line is the **host controller of your PC dying**. After it, the port
sees nothing at all — not even after replugging the cable — until the controller
is reset or the machine reboots.

`kindle-mtp` was written after hitting exactly that, installing ~800 files on a
Kindle Basic 2024.

## How it fixes it

| Technique | Effect |
|---|---|
| **Single session** for the whole command | 1 open/close instead of 800 |
| **Per-folder listing cache** | 1 round trip per folder, not 3 per file |
| **Idempotent sends** (name + size) | Re-running resumes instead of duplicating |
| **Automatic retry + wait** | If the device re-enumerates, it waits and carries on |
| **No gvfs / no FUSE mount** | Nothing else holds the device open |

It is not a daemon, it does not poll, and it does not leave anything running.

## Install

### Linux

```bash
sudo apt install build-essential pkg-config libmtp-dev   # Debian/Ubuntu
sudo pacman -S base-devel pkgconf libmtp                 # Arch
sudo dnf install gcc make pkgconf libmtp-devel           # Fedora

git clone https://github.com/Daraul5/kindle-mtp-toolkit
cd kindle-mtp-toolkit
make
sudo make install          # optional, installs to /usr/local/bin
```

### macOS (Apple Silicon and Intel)

```bash
brew install libmtp pkg-config
git clone https://github.com/Daraul5/kindle-mtp-toolkit
cd kindle-mtp-toolkit
make
```

The same source builds natively on `arm64` and `x86_64`; CI produces both.

### Windows

Windows needs libmtp built with MinGW, plus a WinUSB-compatible driver for the
device. Read **[docs/windows.md](docs/windows.md)** — it includes the `Zadig`
route, the required DLLs, and the WSL2 alternative that avoids replacing the
Amazon driver.

## Usage

```bash
# what is connected, how much space
kindle-mtp info

# inspect a remote folder (read-only)
kindle-mtp tree /koreader/plugins/ink-away.koplugin

# copy a whole tree, creating folders as needed
kindle-mtp send ./ink-away.koplugin /koreader/plugins/ink-away.koplugin

# several pairs in ONE session
kindle-mtp send ./font.ttf  /koreader/fonts/literata/Literata-Regular.ttf \
                ./wall.png  /koreader/settings/simpleui/sui_wallpapers/paper.png

# resume a transfer that was interrupted (same command; existing files are skipped)
kindle-mtp send ./bookshelf.koplugin /koreader/plugins/bookshelf.koplugin

# pull files or entire folders back
kindle-mtp get /koreader/settings.reader.lua ./settings.reader.lua
kindle-mtp get /koreader/plugins/bookshelf.koplugin ./bookshelf.koplugin

# see what would happen, touching nothing
kindle-mtp --dry-run send ./plugins /koreader/plugins

# delete (the only commands that delete anything)
kindle-mtp rm     /koreader/plugins/old.koplugin
kindle-mtp rmfile /documents/_test.txt
```

### Options

| Option | Meaning |
|---|---|
| `--storage <text>` | Pick the storage whose description contains `<text>` (default: the largest) |
| `--force` | Re-send/re-download even if name and size match |
| `--dry-run` | Print the plan, modify nothing |
| `--exclude <glob>` | Skip paths/names; repeatable (`--exclude '*.po' --exclude .git`) |
| `--retries <n>` | Full retries after a disconnect (default `2`) |
| `--wait <secs>` | Max time to wait for the device to show up (default `90`) |
| `--quiet` | Less output |
| `--json` | Machine-readable summary on stdout |

### Exit codes

| Code | Meaning |
|---|---|
| `0` | Everything done |
| `1` | Partial: some files failed |
| `2` | Bad usage |
| `3` | No MTP device found |
| `4` | Transport error |

## Why not just `mtp-sendfile`?

`mtp-sendfile` is fine for one file. For a tree it is the worst case: process
start, device open, send, device close — per file. `kindle-mtp` keeps the device
open, caches directory listings, and resumes.

## Troubleshooting

### "No MTP device found" (exit 3)

1. Unlock the screen and check the cable is a **data** cable.
2. On Linux, make sure gvfs is not holding the device:
   ```bash
   gio mount -u "mtp://Amazon_Kindle_.../"    # or: pkill -f gvfsd-mtp
   pgrep -af 'gvfsd-mtp|jmtpfs|simple-mtpfs'
   ```
3. Try another port, directly on the machine (no hub).

### The port died and nothing appears any more

Symptom in `dmesg` / `journalctl -k`:

```
xhci_hcd 0000:03:00.4: xHCI host controller not responding, assume dead
```

The **host controller** is wedged, not the Kindle. Run:

```bash
./scripts/usb-doctor.sh          # diagnose
./scripts/usb-doctor.sh --fix    # rebind the wedged controller (asks for sudo)
```

or manually:

```bash
echo -n 0000:03:00.4 | sudo tee /sys/bus/pci/drivers/xhci_hcd/unbind
sleep 3
echo -n 0000:03:00.4 | sudo tee /sys/bus/pci/drivers/xhci_hcd/bind
```

Last resort: reboot the PC. On macOS, unplug/replug or reboot. On Windows,
disable/enable the USB controller in Device Manager.

### The Kindle still re-enumerates now and then

That is the device, not the tool. It comes back by itself in ~1 minute;
`--wait` covers it. To avoid triggering it, do everything in **one** command and
never run two MTP clients at once.

## Safety

- `send`, `get`, `ls`, `tree`, `info` never delete anything.
- Existing files are only replaced when the name matches **and** the size differs.
- `rm` / `rmfile` are explicit and print what they delete.
- `--dry-run` shows the plan first.

## License

MIT. libmtp is LGPL-2.1+; this program links against it dynamically.
