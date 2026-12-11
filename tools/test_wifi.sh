#!/usr/bin/env bash
# Prueba la recuperación tras un corte de WiFi simulado (POST /debug/wifi-outage).
# Uso: tools/test_wifi.sh [ip-o-host] [segundos-de-corte]   (por defecto $PET_HOST/$PET_URL, 60 s)
# Usa OTA_PASS de include/secrets.h (o PET_OTA_PASS); nunca la imprime.
set -u
cd "$(dirname "$0")/.."
HOST="${1:-${PET_HOST:-${PET_URL:-pet.local}}}"
SECS="${2:-60}"
BASE="http://$HOST"
. tools/quiet_hooks.sh
trap quiet_hooks_end EXIT
pass="${PET_OTA_PASS:-$(sed -n 's/^#define OTA_PASS "\(.*\)".*/\1/p' include/secrets.h 2>/dev/null)}"
[ -n "$pass" ] || { echo "FAIL: falta OTA_PASS"; exit 2; }
fail=0
field() { grep -oE "\"$1\" *: *\"?[^\",}]*" | sed -E 's/.*: *"?//' | head -n 1; }

h=$(curl -s -m 5 "$BASE/health"); [ -n "$h" ] || { echo "FAIL: la mascota no responde"; exit 2; }
up0=$(echo "$h" | field uptime_ms)
quiet_hooks_start
curl -s -o /dev/null -m 5 -X POST "$BASE/sessions/clear"
curl -s -o /dev/null -m 5 "$BASE/state?name=waiting"

code=$(curl -s -o /dev/null -m 5 -w '%{http_code}' -X POST "$BASE/debug/wifi-outage?secs=5")
[ "$code" = 401 ] && echo "ok    endpoint de depuración protegido" || { echo "FAIL  sin auth devolvió $code"; fail=1; }
code=$(curl -s -o /dev/null -m 5 -w '%{http_code}' -u "pet:$pass" -X POST "$BASE/debug/wifi-outage?secs=$SECS")
unset pass
[ "$code" = 200 ] || { echo "FAIL: /debug/wifi-outage devolvió HTTP $code"; exit 1; }

SECONDS=0
sleep 3
if curl -s -m 2 "$BASE/health" >/dev/null; then echo "FAIL  sigue respondiendo durante el corte"; fail=1; else echo "ok    sin red durante el corte"; fi
limit=$((SECS + 120))
back=""
while [ "$SECONDS" -lt "$limit" ]; do
  # Mantener silenciados los hooks reales durante toda la espera.
  date +%s >"$REAL_DOWN" 2>/dev/null
  h=$(curl -s -m 2 "$BASE/health") && { back=$SECONDS; break; }
  sleep 3
done
if [ -z "$back" ]; then echo "FAIL  no volvió en ${limit}s"; exit 1; fi
echo "ok    volvió a los ${back}s (corte de ${SECS}s, $((back - SECS))s después del fin)"
up1=$(echo "$h" | field uptime_ms)
[ "$up1" -gt "$up0" ] && echo "ok    sin reinicio (uptime ${up1} ms)" || { echo "FAIL  se reinició"; fail=1; }
st=$(echo "$h" | field state); echo "info  estado al volver: $st"
sleep 6
st=$(curl -s -m 5 "$BASE/health" | field state)
[ "$st" = waiting ] && echo "ok    recupera el estado previo al corte (waiting)" || { echo "FAIL  tras el corte quedó '$st' (antes: waiting)"; fail=1; }
code=$(curl -s -o /dev/null -m 5 -w '%{http_code}' "$BASE/state?name=idle")
[ "$code" = 200 ] && echo "ok    /state funciona tras la reconexión" || { echo "FAIL  /state HTTP $code"; fail=1; }
[ "$fail" = 0 ] && echo "TODO OK" || echo "HAY FALLOS"
exit $fail
