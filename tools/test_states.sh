#!/usr/bin/env bash
# Recorre los 6 estados de la mascota y comprueba que /health los refleja.
# Uso: tools/test_states.sh [ip-o-host]     (por defecto $PET_HOST o pet.local)
# API: GET|POST /state?name=<estado>&msg=<texto>
#      GET /health -> {"state","msg","ip","since_update_ms","uptime_ms","rssi","partition","ota_pending","build",
#                      "dimmed","boots","reset_reason","heap_free","heap_min","psram_free",
#                      "session","sessions":[{"id","state","age_ms"}]}
#      POST /sessions/clear
#      GET /screenshot -> BMP 24 bits 172x320;  POST /update (OTA, basic auth)

set -u
HOST="${1:-${PET_HOST:-pet.local}}"
BASE="http://$HOST"
. "$(dirname "$0")/quiet_hooks.sh"
tmp=""
trap 'rm -f "$tmp"; quiet_hooks_end' EXIT
quiet_hooks_start
STATES=(working connecting waiting done idle error)
fail=0

top_state() { grep -oE '"state" *: *"[a-z]+"' | head -n 1 | cut -d'"' -f4; }  # el primero es el global
get_uptime() { curl -s -m 5 "$BASE/health" | grep -oE '"uptime_ms" *: *[0-9]+' | grep -oE '[0-9]+$'; }

code=$(curl -s -o /dev/null -m 5 -w '%{http_code}' "$BASE/health")
if [ "$code" != "200" ]; then
  echo "FAIL: $BASE/health no responde (HTTP $code)"
  exit 2
fi
uptime_before=$(get_uptime)
curl -s -o /dev/null -m 5 -X POST "$BASE/sessions/clear"   # empezar sin sesiones de otros clientes

for s in "${STATES[@]}"; do
  code=$(curl -s -o /dev/null -m 5 -w '%{http_code}' "$BASE/state?name=$s&msg=test")
  if [ "$code" != "200" ]; then
    echo "FAIL  set $s (HTTP $code)"; fail=1; continue
  fi
  sleep 1
  body=$(curl -s -m 5 "$BASE/health")
  if [ "$(echo "$body" | top_state)" = "$s" ]; then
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

# /health trae todos los campos documentados
body=$(curl -s -m 5 "$BASE/health")
missing=""
for k in state msg ip since_update_ms uptime_ms rssi partition ota_pending build dimmed boots reset_reason heap_free heap_min psram_free session sessions; do
  echo "$body" | grep -q "\"$k\"" || missing="$missing $k"
done
if [ -z "$missing" ]; then echo "ok    /health con todos los campos"; else echo "FAIL  /health sin:$missing"; fail=1; fi

# Varias sesiones: se muestra la de mayor prioridad
curl -s -o /dev/null -m 5 -X POST "$BASE/sessions/clear"
setst() { curl -s -o /dev/null -m 5 -G --data-urlencode "name=$1" --data-urlencode "session=$2" "$BASE/state"; }
expect() {  # descripción, estado esperado, sesión esperada
  b=$(curl -s -m 5 "$BASE/health"); st=$(echo "$b" | top_state)
  ses=$(echo "$b" | grep -oE '"session" *: *"[^"]*"' | cut -d'"' -f4)
  if [ "$st" = "$2" ] && [ "$ses" = "$3" ]; then echo "ok    $1 -> $st ($ses)"; else echo "FAIL  $1: esperado $2 ($3), obtuve $st ($ses)"; fail=1; fi
}
setst waiting test-a; setst working test-b; expect "A waiting + B working" waiting test-a
setst error test-b;                       expect "waiting gana a error" waiting test-a
setst idle test-a;                        expect "A idle, B error" error test-b
setst done test-b;                        expect "A idle, B done" done test-b
setst working 'raro <x>/y';               expect "id saneado" working raroxy
n=$(curl -s -m 5 "$BASE/health" | grep -oE '"id" *:' | wc -l | tr -d ' ')
[ "$n" = 3 ] && echo "ok    3 sesiones listadas" || { echo "FAIL  se esperaban 3 sesiones, hay $n"; fail=1; }
curl -s -o /dev/null -m 5 -X POST "$BASE/sessions/clear"; expect "sessions/clear" idle ""

# /screenshot: BMP de 172x320 24 bits, rápido
tmp=$(mktemp)
res=$(curl -s -m 5 -o "$tmp" -w '%{http_code} %{time_total}' "$BASE/screenshot")
size=$(wc -c <"$tmp" | tr -d ' ')
magic=$(head -c 2 "$tmp")
dims=$(od -An -tu4 -j18 -N8 "$tmp" | tr -s ' ' | sed 's/^ //')
if [ "${res%% *}" = 200 ] && [ "$magic" = BM ] && [ "$size" = 165174 ] && [ "$dims" = "172 320" ]; then
  echo "ok    /screenshot BMP 172x320 (${res#* }s)"
else
  echo "FAIL  /screenshot: HTTP ${res%% *}, magic '$magic', $size bytes, dims '$dims'"; fail=1
fi

# /update sin credenciales: debe pedir autenticación (no tocar el firmware)
code=$(curl -s -o /dev/null -m 5 -w '%{http_code}' "$BASE/update")
if [ "$code" = "401" ]; then echo "ok    /update protegido"; else echo "FAIL  /update sin auth devolvió HTTP $code (se esperaba 401)"; fail=1; fi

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
