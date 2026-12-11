#!/usr/bin/env bash
# pet-notify.sh <estado> - avisa a la mascota fisica el estado de Claude Code.
#
# Disenado para hooks de Claude Code: siempre rapido, siempre sale con 0,
# nunca imprime nada (stdout de algunos hooks se inyecta como contexto).
#
#   PET_URL  host o IP de la mascota (ej. 192.168.1.50 o pet.local). Sin PET_URL no hace nada.
#
# Varias sesiones: envia el session_id del JSON del hook; la mascota muestra la sesion
# de mayor prioridad (waiting > error > working > done > idle).
#
# Anti-spam: "working" se reenvia (por sesion) como mucho cada PET_WORKING_EVERY segundos
# (PreToolUse/PostToolUse se disparan en cada herramienta). Los demas estados
# se envian siempre. Si la mascota no responde, se omiten los envios durante
# PET_DOWN_SECS segundos para no sumar demoras a Claude Code (antes se reintenta una vez).

state="${1:-}"
[ -n "$state" ] && [ -n "${PET_URL:-}" ] || exit 0

# Leer el JSON del hook (tambien evita dejar a Claude Code esperando en el pipe).
payload=""
[ -t 0 ] || payload=$(cat 2>/dev/null)

compact=""
[ -n "$payload" ] && compact=$(printf '%s' "$payload" | head -c 4096 | tr -d ' \n\r\t')

# session_id del hook (solo [A-Za-z0-9._-], como acepta la mascota).
sid=$(printf '%s' "$compact" | grep -oE '"session_id":"[^"]*"' | head -n 1 | cut -d'"' -f4 | tr -cd 'A-Za-z0-9._-' | head -c 40)

# Una pregunta al usuario (AskUserQuestion) es "te necesito", no "trabajando".
# PreToolUse se dispara justo antes de mostrarla; Notification llega varios segundos tarde.
if [ "$state" = "working" ] && [ -n "$compact" ]; then
  case "$compact" in
    *'"hook_event_name":"PreToolUse"'*) case "$compact" in
        *'"tool_name":"AskUserQuestion"'*) state="waiting" ;;
      esac ;;
  esac
fi

cache_dir="${XDG_CACHE_HOME:-$HOME/.cache}/pet-notify"
mkdir -p "$cache_dir" 2>/dev/null || exit 0
last_file="$cache_dir/last${sid:+-$sid}"
down_file="$cache_dir/down"
now=$(date +%s)

working_every="${PET_WORKING_EVERY:-20}"
down_secs="${PET_DOWN_SECS:-60}"

# Mascota marcada como caida hace poco: no intentar.
if [ -f "$down_file" ]; then
  read -r down_at <"$down_file" 2>/dev/null || down_at=0
  if [ $((now - ${down_at:-0})) -lt "$down_secs" ]; then exit 0; fi
fi

# Debounce de working.
if [ "$state" = "working" ] && [ -f "$last_file" ]; then
  read -r last_state last_at <"$last_file" 2>/dev/null
  if [ "$last_state" = "working" ] && [ $((now - ${last_at:-0})) -lt "$working_every" ]; then
    exit 0
  fi
fi

# Un reintento inmediato: por WiFi ~1 % de las conexiones pierden el SYN y tardan ~1 s (la retransmision),
# y sin reintento un solo paquete perdido dejaria a la mascota "caida" 60 s. Peor caso: ~2 s, una vez cada
# PET_DOWN_SECS, y solo si la mascota de verdad no responde.
send() { curl -s -o /dev/null --connect-timeout 0.5 -m 1 "http://$PET_URL/state?name=$state${sid:+&session=$sid}" >/dev/null 2>&1; }
if send || send; then
  echo "$state $now" >"$last_file" 2>/dev/null
  rm -f "$down_file" 2>/dev/null
else
  echo "$now" >"$down_file" 2>/dev/null
fi
exit 0
