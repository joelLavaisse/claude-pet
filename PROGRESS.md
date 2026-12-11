# PROGRESS.md

Registro del loop de mejoras (ver LOOP.md). Dispositivo: 192.168.1.237 (PET_URL).

## Iteración 1 — OTA por WiFi (backlog #1)

**Hecho**
- `POST /update` con `HTTPUpdateServer` (basic auth `pet` / `OTA_PASS` de secrets.h). Sin `OTA_PASS` la OTA queda
  desactivada (sin warning). `OTA_PASS` agregado a secrets.example.h; en secrets.h se agregó una contraseña aleatoria
  sin leer ni imprimir el archivo.
- `tools/ota-upload.sh [ip]`: compila, sube (con `Origin`, que el core exige como protección CSRF), espera el reinicio
  y compara `build` en /health.
- Rollback: el sdkconfig del core trae `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`. Se reemplaza `verifyRollbackLater()`
  (con `extern "C"`: sin eso el símbolo débil del core no se reemplazaba) y `otaTick()` valida la imagen tras 30 s con
  WiFi+HTTP; si en 5 min no valida, fuerza el rollback.
- /health suma `partition`, `ota_pending` y `build` (extensión compatible).

**Decisión**: OTA por HTTP en vez de ArduinoOTA/espota porque WSL está en modo NAT y espota necesita que la placa
abra una conexión TCP hacia el PC.

**Verificación**
- `pio run` sin warnings.
- Flasheo por USB (tras `usbipd attach --wsl --busid 2-1`; ttyACM0 no estaba al empezar).
- OTA real: app0 -> app1 -> app0, `ota_pending` true -> false a los 30 s.
- Rollback real: imagen compilada con `-DOTA_TEST_CRASH` (se reinicia a los 8 s sin validarse) subida a app1; volvió
  sola a app0 con el build anterior.
- Contraseña incorrecta -> 401.
- `tools/test_states.sh` y `tools/test_hook.sh`: TODO OK.

**Falló y se corrigió**: 401 por falta de cabecera Origin; `verifyRollbackLater` sin `extern "C"`.

**Queda**: /screenshot (siguiente).
