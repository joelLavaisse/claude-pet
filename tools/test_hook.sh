#!/usr/bin/env bash
# Prueba hooks/pet-notify.sh contra la mascota real.
# Uso: tools/test_hook.sh [ip-o-host]     (por defecto $PET_HOST o pet.local)

set -u
HOST="${1:-${PET_HOST:-pet.local}}"
. "$(dirname "$0")/quiet_hooks.sh"
quiet_hooks_start
HOOK="$(cd "$(dirname "$0")/.." && pwd)/hooks/pet-notify.sh"
export PET_URL="$HOST"
CACHE="$(mktemp -d)"
export XDG_CACHE_HOME="$CACHE"
trap 'rm -rf "$CACHE" "${CACHE2:-}"; quiet_hooks_end' EXIT
fail=0

current() { curl -s -m 5 "http://$HOST/health" | grep -oE '"state" *: *"[a-z]+"' | cut -d'"' -f4; }
check() {  # descripción, estado esperado
  got=$(current)
  if [ "$got" = "$2" ]; then echo "ok    $1 -> $got"; else echo "FAIL  $1: esperado $2, obtuve '${got:-nada}'"; fail=1; fi
}

[ -x "$HOOK" ] || { echo "FAIL: $HOOK no existe o no es ejecutable"; exit 2; }
[ -n "$(current)" ] || { echo "FAIL: la mascota no responde en $HOST"; exit 2; }

# 1. Estados simples
for s in done idle error waiting working; do
  rm -f "$CACHE/pet-notify/last"
  "$HOOK" "$s" </dev/null; sleep 0.5; check "hook $s" "$s"
done

# 2. AskUserQuestion en PreToolUse debe mostrarse como waiting
rm -f "$CACHE/pet-notify/last"
printf '{"hook_event_name":"PreToolUse","tool_name":"AskUserQuestion"}' | "$HOOK" working
sleep 0.5; check "AskUserQuestion -> waiting" waiting

# 3. Debounce de working: el segundo working seguido no debe enviarse
rm -f "$CACHE/pet-notify/last"
"$HOOK" working </dev/null; sleep 0.3
curl -s -o /dev/null -m 5 "http://$HOST/state?name=done"
"$HOOK" working </dev/null; sleep 0.3
check "debounce de working" done

# 4. Mascota inalcanzable: sale con 0 rápido y no imprime nada
CACHE2="$(mktemp -d)"
SECONDS=0
out=$(PET_URL="127.0.0.1:9" XDG_CACHE_HOME="$CACHE2" "$HOOK" done </dev/null 2>&1); rc=$?
if [ "$rc" = "0" ] && [ -z "$out" ] && [ "$SECONDS" -le 2 ]; then
  echo "ok    mascota caída: salida 0, silencioso, ${SECONDS}s"
else
  echo "FAIL  mascota caída: rc=$rc, salida='$out', ${SECONDS}s"; fail=1
fi
[ -f "$CACHE2/pet-notify/down" ] && echo "ok    marca 'down' creada" || { echo "FAIL  no creó la marca 'down'"; fail=1; }

curl -s -o /dev/null -m 5 "http://$HOST/state?name=idle"
[ "$fail" = 0 ] && echo "TODO OK" || echo "HAY FALLOS"
exit $fail
