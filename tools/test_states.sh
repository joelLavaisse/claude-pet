#!/usr/bin/env bash
# Recorre los 6 estados de la mascota y comprueba que /health los refleja.
# Uso: tools/test_states.sh [ip-o-host]     (por defecto $PET_HOST o pet.local)
# API: GET|POST /state?name=<estado>&msg=<texto>  y  GET /health -> {"state","msg","ip","since_update_ms","uptime_ms","rssi"}

set -u
HOST="${1:-${PET_HOST:-pet.local}}"
BASE="http://$HOST"
STATES=(working connecting waiting done idle error)
fail=0

get_uptime() { curl -s -m 5 "$BASE/health" | grep -oE '"uptime_ms" *: *[0-9]+' | grep -oE '[0-9]+$'; }

code=$(curl -s -o /dev/null -m 5 -w '%{http_code}' "$BASE/health")
if [ "$code" != "200" ]; then
  echo "FAIL: $BASE/health no responde (HTTP $code)"
  exit 2
fi
uptime_before=$(get_uptime)

for s in "${STATES[@]}"; do
  code=$(curl -s -o /dev/null -m 5 -w '%{http_code}' "$BASE/state?name=$s&msg=test")
  if [ "$code" != "200" ]; then
    echo "FAIL  set $s (HTTP $code)"; fail=1; continue
  fi
  sleep 1
  body=$(curl -s -m 5 "$BASE/health")
  if echo "$body" | grep -qE "\"state\" *: *\"$s\""; then
    echo "ok    $s"
  else
    echo "FAIL  /health no refleja '$s': $body"; fail=1
  fi
done

# Estado inválido: debe rechazarse con 400
code=$(curl -s -o /dev/null -m 5 -w '%{http_code}' "$BASE/state?name=bogus")
if [ "$code" = "400" ]; then echo "ok    estado inválido rechazado"; else echo "FAIL  estado inválido devolvió HTTP $code (se esperaba 400)"; fail=1; fi

# Mensaje largo y con caracteres no ASCII: debe aceptarse y /health debe seguir siendo JSON válido
long="ñandú-$(printf 'x%.0s' $(seq 1 100))"
code=$(curl -s -o /dev/null -m 5 -w '%{http_code}' -G --data-urlencode "name=working" --data-urlencode "msg=$long" "$BASE/state")
if [ "$code" != "200" ]; then
  echo "FAIL  mensaje largo (HTTP $code)"; fail=1
else
  body=$(curl -s -m 5 "$BASE/health")
  if command -v python3 >/dev/null 2>&1; then
    if echo "$body" | python3 -c 'import sys,json; json.load(sys.stdin)' 2>/dev/null; then echo "ok    mensaje largo, JSON válido"; else echo "FAIL  /health no es JSON válido tras mensaje largo: $body"; fail=1; fi
  else
    echo "ok    mensaje largo aceptado (sin python3 para validar JSON)"
  fi
fi

# Sin reinicios durante la prueba
uptime_after=$(get_uptime)
if [ -n "${uptime_before:-}" ] && [ -n "${uptime_after:-}" ]; then
  if [ "$uptime_after" -lt "$uptime_before" ]; then
    echo "FAIL  el dispositivo se reinició durante la prueba"; fail=1
  else
    echo "ok    sin reinicios"
  fi
fi

curl -s -o /dev/null -m 5 "$BASE/state?name=idle"   # dejar en reposo

[ "$fail" = 0 ] && echo "TODO OK" || echo "HAY FALLOS"
exit $fail
