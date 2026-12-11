# Se incluye con `.` desde los scripts de prueba.
# Silencia los hooks reales de Claude Code mientras dura la prueba: marca la mascota como "caída"
# en la caché real de pet-notify.sh (se omiten envíos durante PET_DOWN_SECS, 60 s por defecto),
# así la sesión que corre la prueba no pisa los estados. Al salir se restaura la marca previa.
REAL_DOWN="${XDG_CACHE_HOME:-$HOME/.cache}/pet-notify/down"
REAL_DOWN_BACKUP=""
quiet_hooks_start() {
  mkdir -p "$(dirname "$REAL_DOWN")" 2>/dev/null || return 0
  [ -f "$REAL_DOWN" ] && REAL_DOWN_BACKUP=$(cat "$REAL_DOWN" 2>/dev/null)
  date +%s >"$REAL_DOWN" 2>/dev/null
  sleep 1.5   # deja terminar un envío de hook que ya estuviera en curso
}
quiet_hooks_end() {
  if [ -n "$REAL_DOWN_BACKUP" ]; then echo "$REAL_DOWN_BACKUP" >"$REAL_DOWN"; else rm -f "$REAL_DOWN"; fi
}
