# Changelog

## [1.0.0] - 2026-12-01

### Funcionalidades añadidas
- **`get` recursivo y reanudable (`get_tree` / `get_one_ent`):** `kindle-mtp get` ahora descarga tanto archivos individuales como carpetas completas, creando directorios locales automáticamente (`ensure_local_dir`), respetando `--exclude`, `--dry-run` y saltando archivos locales existentes con igual tamaño salvo que se pase `--force`.
- **Normalización de rutas Windows en `--exclude`:** `excluded()` normaliza `\` a `/` antes de evaluar globs y `path_join()` respeta separadores `\` en `_WIN32`.

### Corregido en `src/kindle_mtp.c`
- **Conteo de bytes en 64 bits (`uint64_t`):** `Ctx.bytes` usa `uint64_t` (y `json_summary` usa `%llu`) para evitar desbordamiento a partir de 4 GiB en Windows x64 (LLP64) y sistemas de 32 bits.
- **Selección estricta de `--storage`:** `pick_storage()` realiza búsqueda insensible a mayúsculas (`str_contains_ci`) y falla explícitamente si `--storage <texto>` no coincide con ningún almacenamiento, en lugar de hacer fallback silencioso al mayor.
- **Caché de carpetas filtrada por almacenamiento:** `load_paths()` usa `LIBMTP_Get_Folder_List_For_Storage(dev, storage)` en lugar de `LIBMTP_Get_Folder_List(dev)`, evitando colisiones en dispositivos multi-almacenamiento, y distingue almacenamiento vacío de error real con `LIBMTP_Get_Errorstack()` y `paths_loaded`.
- **Protección al enviar sobre una carpeta remota:** `send_one()` falla con mensaje claro si en la ruta destino ya existe una carpeta con el mismo nombre (`e->is_dir`), en lugar de intentar borrarla.
- **Bloqueo de `rm /`:** `main()` rechaza borrar la raíz del almacenamiento (`/`) con código de salida `2` (`EX_USAGE`).
- **Soporte de `--dry-run` en `get` y `rm`:** `get_one_ent()` / `get_tree()` y `rm_recursive()` muestran lo que harían sin modificar el dispositivo ni el disco local.
- **Validación de argumentos CLI y limpieza de memoria:**
  - `--storage`, `--exclude`, `--retries` y `--wait` reportan `option ... requires an argument` si falta el valor.
  - `--retries` y `--wait` se validan con `strtol` (`parse_nonneg_int`), rechazando valores no numéricos o negativos.
  - Se soporta `--` como fin de opciones y se rechazan opciones cortas desconocidas.
  - Se liberan `ctx.excludes`, `pos` y la caché en todos los retornos tempranos de `main()`.

### Documentación, scripts y CI
- **`README.md`, `README.es.md`, `docs/windows.md`:** Actualizados los enlaces del repositorio a `Daraul5/kindle-mtp-toolkit` y documentado el soporte recursivo de `get`.
- **`.github/workflows/build.yml`:** Actualizado el runner Intel de macOS de `macos-13` (retirado) a `macos-15-intel` y añadido el paso `./scripts/smoke-test.sh` en el job de Windows.
- **`scripts/usb-doctor.sh`:** La comprobación final detecta cualquier dispositivo Kindle/Lab126 (`kindle|lab126|1949:`) en lugar de limitarse a `1949:9981`.
- **`CMakeLists.txt`:** Si se configura con `MSVC`, falla explícitamente indicando usar MSYS2/MinGW.
- **`scripts/smoke-test.sh`:** Ampliado a 13 pruebas CLI sin dispositivo.
