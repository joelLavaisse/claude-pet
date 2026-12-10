#!/usr/bin/env bash
# Recorre todos los estados de la mascota para verlos en pantalla y en el LED.
# Uso: PET_URL=192.168.1.237 tools/demo-states.sh [segundos_por_estado]
set -u
PET_URL="${PET_URL:-pet.local}"
SECS="${1:-8}"
for s in connecting working waiting done error idle; do
  echo "-> $s"
  curl -s -m 2 "http://$PET_URL/state?name=$s" >/dev/null || echo "   (sin respuesta)"
  sleep "$SECS"
done
