#!/usr/bin/env bash
# Compila y sube el firmware por WiFi (OTA por HTTP). El USB sigue sirviendo de respaldo.
# Uso: tools/ota-upload.sh [ip-o-host]     (por defecto $PET_HOST, $PET_URL o pet.local)
#
# La contraseña se toma de OTA_PASS en include/secrets.h (o de la variable PET_OTA_PASS) y
# nunca se imprime. Tras subir, espera a que la mascota vuelva y muestra /health.
set -eu
cd "$(dirname "$0")/.."
HOST="${1:-${PET_HOST:-${PET_URL:-pet.local}}}"
PIO="$(command -v pio || echo "$HOME/.platformio/penv/bin/pio")"

pass="${PET_OTA_PASS:-$(sed -n 's/^#define OTA_PASS "\(.*\)".*/\1/p' include/secrets.h 2>/dev/null)}"
[ -n "$pass" ] || { echo "ERROR: falta OTA_PASS en include/secrets.h (o PET_OTA_PASS)"; exit 2; }

"$PIO" run >/dev/null || { echo "ERROR: la compilación falló (corré 'pio run' para ver el detalle)"; exit 1; }
bin=.pio/build/pet/firmware.bin

before=$(curl -s -m 5 "http://$HOST/health" | grep -oE '"build" *: *"[^"]*"' || true)
echo "subiendo $(du -k "$bin" | cut -f1) KB a $HOST ..."
# El core exige Origin == http://<Host> (protección CSRF de HTTPUpdateServer).
resp=$(curl -s -m 180 -u "pet:$pass" -H "Origin: http://$HOST" -F "firmware=@$bin" "http://$HOST/update" || true)
unset pass
case "$resp" in
  *"Update Success"*) echo "imagen aceptada; reiniciando..." ;;
  *) echo "ERROR: la mascota rechazó la imagen: $(printf '%s' "$resp" | head -c 200)"; exit 1 ;;
esac

for _ in $(seq 1 30); do
  sleep 2
  h=$(curl -s -m 3 "http://$HOST/health" || true)
  if [ -n "$h" ]; then
    echo "$h"
    now=$(printf '%s' "$h" | grep -oE '"build" *: *"[^"]*"' || true)
    [ "$now" != "$before" ] && echo "OK: firmware nuevo en ejecución" || echo "AVISO: el build no cambió"
    exit 0
  fi
done
echo "ERROR: la mascota no volvió en 60 s (si la imagen falla, el bootloader vuelve a la anterior)"
exit 1
