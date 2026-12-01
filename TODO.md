# Pendientes de prueba en hardware real

El repositorio ya está compilado (`make`), probado en CLI (`./scripts/smoke-test.sh`: 13/13) e inicializado en Git (`main`).
Solo quedan las pruebas con un Kindle físico conectado por USB:

- [ ] `kindle-mtp info` y `kindle-mtp --storage <texto> info` (incluyendo un texto inexistente para verificar el error explícito).
- [ ] `kindle-mtp --dry-run send ...` y `kindle-mtp send ...` sobre un árbol grande (p. ej. un plugin de KOReader), verificando reanudación e idempotencia al reejecutar.
- [ ] `kindle-mtp --dry-run get ...` y `kindle-mtp get ...` (tanto archivo individual como carpeta completa).
- [ ] `kindle-mtp --dry-run rm ...`, `kindle-mtp rm ...` y `kindle-mtp rmfile ...`.
- [ ] Verificar `--retries` / `--wait` ante una desconexión/reconexión USB.
- [ ] Probar `./scripts/kindle-backup.sh` y `./scripts/usb-doctor.sh`.
- [ ] Subir a GitHub (`git remote add origin git@github.com:Daraul5/kindle-mtp-toolkit.git && git push -u origin main`) para verificar el workflow de GitHub Actions.
