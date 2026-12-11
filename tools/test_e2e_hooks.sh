#!/usr/bin/env bash
# Prueba de punta a punta de los hooks: lanza una sesión headless de Claude Code (usa tu cuenta: consume un poco
# de uso) que ejecuta un comando, y registra en /health los estados por los que pasa SU sesión.
# Uso: tools/test_e2e_hooks.sh [ip-o-host]      Requiere los hooks configurados (ver README) y la CLI `claude`.
set -u
HOST="${1:-${PET_HOST:-${PET_URL:-pet.local}}}"
LOG=$(mktemp); OUT=$(mktemp)
trap 'kill "$poller" 2>/dev/null; rm -f "$LOG" "$OUT"' EXIT
# Las pruebas pueden haber dejado la marca "caída" en la caché del hook: quitarla para esta prueba.
rm -f "${XDG_CACHE_HOME:-$HOME/.cache}/pet-notify/down"

( while :; do curl -s -m 1 "http://$HOST/health" | tr -d '\n'; echo; sleep 0.25; done ) >"$LOG" &
poller=$!
PET_URL="$HOST" claude -p --model haiku --output-format json --allowedTools 'Bash(echo:*)' -- \
  "Ejecuta exactamente el comando: echo hola-mascota . Luego responde solo: listo" >"$OUT" 2>&1
sleep 2; kill "$poller" 2>/dev/null

sid=$(grep -oE '"session_id" *: *"[^"]*"' "$OUT" | head -n 1 | cut -d'"' -f4)
[ -n "$sid" ] || { echo "FAIL: no se obtuvo session_id de claude -p: $(head -c 300 "$OUT")"; exit 2; }
echo "sesión $sid"
# Secuencia de estados (sin repetir consecutivos) de esa sesión según /health.
seq=$(grep -oE "\"id\":\"$sid\",\"state\":\"[a-z]+\"" "$LOG" | cut -d'"' -f8 | uniq | tr '\n' ' ')
echo "estados: $seq"
fail=0
case " $seq" in *" working "*) echo "ok    working (UserPromptSubmit/PreToolUse)";; *) echo "FAIL  nunca llegó working"; fail=1;; esac
case "$seq" in *"done "*) echo "ok    done (Stop)";; *) echo "FAIL  nunca llegó done"; fail=1;; esac
last=$(echo "$seq" | awk '{print $NF}')
[ "$last" = done ] && echo "ok    termina en done" || { echo "FAIL  termina en '$last'"; fail=1; }
[ "$fail" = 0 ] && echo "TODO OK" || echo "HAY FALLOS"
exit $fail
