# pet — mascota física para Claude

Una mascota animada en una **Waveshare ESP32-S3-LCD-1.47B** que muestra qué está haciendo Claude Code:
trabajando, esperándote, terminado, dormida o con error. Pantalla + LED RGB.

## Hardware (según el demo oficial de Waveshare)

| | |
|---|---|
| Pantalla | ST7789 172×320 · MOSI 45 · SCLK 40 · CS 42 · DC 41 · RST 39 · BL 46 · offset X 34 · invertida |
| LED RGB | WS2812 en GPIO38, orden **RGB** |
| Memoria | 16 MB flash QIO · 8 MB PSRAM octal |
| USB | USB-Serial/JTAG nativo (`/dev/ttyACM0`) |

## Firmware

```bash
cp include/secrets.example.h include/secrets.h   # completar SSID y password (2.4 GHz)
pio run -t upload
pio device monitor
```

Desde WSL la placa se expone con `usbipd attach --wsl --busid <BUSID>` (en PowerShell).

### Actualizar por WiFi (OTA)

Con `OTA_PASS` definido en `include/secrets.h`, el firmware acepta imágenes nuevas en `POST /update`
(basic auth, usuario `pet`). Hace falta flashear una vez por USB; después:

```bash
tools/ota-upload.sh <ip>     # compila, sube, espera el reinicio y muestra /health
```

- Se alternan las particiones `app0`/`app1` (`/health` → `partition`).
- **Rollback automático**: una imagen nueva queda `ota_pending: true` hasta pasar 30 s con WiFi y
  HTTP funcionando. Si se reinicia antes (crash), el bootloader vuelve sola a la imagen anterior;
  si en 5 min no logra validarse, fuerza el rollback.
- Se usa OTA por HTTP y no ArduinoOTA/espota porque espota necesita que la placa se conecte de vuelta
  al PC, y eso no funciona desde WSL en modo NAT.
- La contraseña viaja en claro (basic auth sobre HTTP): pensado solo para la red local.
- El USB (`pio run -t upload`) sigue funcionando como respaldo.

### API (puerto 80)

```bash
curl "http://<ip>/state?name=working&msg=texto%20opcional&session=abc"   # GET o POST; session opcional
curl "http://<ip>/health"   # estado, msg, ip, uptime, rssi, partition, ota_pending, build,
                            # dimmed, boots, reset_reason, heap_free, heap_min, psram_free, session, sessions
curl -o pet.bmp "http://<ip>/screenshot"   # captura BMP 172x320 de la pantalla (~0.3 s)
```

`/screenshot` reconstruye la imagen (fondo + frame actual del sprite + texto inferior) porque no hay
framebuffer; mientras se transmite, la animación queda en pausa ~0.3 s.

Estados: `working`, `connecting`, `waiting`, `done`, `idle`, `error`.
`done` → `idle` a los 2 min sin novedades; `working` → `idle` a los 10 min; `waiting` no expira.

**Varias sesiones**: cada cliente puede mandar `session=<id>` (solo `[A-Za-z0-9._-]`, máx. 40; sin él se usa
`default`). La mascota guarda hasta 8 sesiones y muestra la de mayor prioridad:
`waiting` > `error` > `working` > `connecting` > `done` > `idle` (empate: la más reciente). Los tiempos de
arriba corren por sesión; una sesión sin novedades se olvida a los 60 min (si está en `waiting`, a las 4 h).
Con más de una sesión activa (no `idle`), debajo del texto aparece "N sesiones activas".
`/health` lista las sesiones (`sessions`) y cuál se muestra (`session`); `POST /sessions/clear` las borra todas.
mDNS: `pet.local` (desde WSL no resuelve; usar la IP).

| Estado | Texto | LED |
|---|---|---|
| working | pensando... | naranja, respiración rápida |
| connecting | conectando WiFi... | azul, respiración lenta |
| waiting | te necesito | cian, doble destello |
| done | listo | verde fijo |
| idle | zzz | naranja tenue fijo |
| error | algo falló | rojo parpadeando |

**WiFi**: si se pierde la red, espera 15 s de gracia y reintenta (intentos de 20 s con backoff 5→60 s, con la
cuenta regresiva en pantalla). Al volver muestra la IP 5 s y **recupera el estado que tenía antes del corte**
(p. ej. `waiting`). Tras un corte largo tarda hasta ~80 s en volver desde que regresa el router.
`tools/test_wifi.sh <ip> [segundos]` lo prueba con un corte simulado (`POST /debug/wifi-outage?secs=N`, con la
misma auth que `/update`: los intentos de conexión van a un SSID inexistente durante N segundos).

**Reposo**: tras 5 min en `idle` sin recibir estados, la pantalla se atenúa y el LED se apaga
(`/health` → `dimmed: true`); cualquier `/state` la despierta.

**Estabilidad**: un watchdog reinicia la placa si el loop queda colgado más de 15 s (no 5 s, porque el servidor
HTTP puede esperar hasta 5 s a un cliente lento). `/health` muestra el número de arranques (`boots`, en NVS), el
motivo del último reinicio (`reset_reason`: `poweron`, `sw`, `panic`, `task_wdt`, `brownout`, …) y la memoria
libre. `POST /debug/hang` (misma auth que `/update`) cuelga el loop a propósito para probar el watchdog.

`tools/demo-states.sh` recorre todos los estados (`PET_URL=<ip> tools/demo-states.sh`).

## Hooks de Claude Code

`hooks/pet-notify.sh <estado>` avisa a la mascota. Siempre sale con 0 y no imprime nada;
`working` se envía como mucho cada 20 s por sesión (anti-spam); si falla reintenta una vez (por WiFi ~1 % de
las conexiones pierden un paquete) y, si la mascota sigue sin responder, se omiten
los envíos durante 60 s para no demorar a Claude Code. Lee el JSON que Claude Code le pasa por stdin para
obtener el `session_id` (varias sesiones a la vez) y para detectar `AskUserQuestion`.

| Evento | Estado | Por qué |
|---|---|---|
| `SessionStart` | idle | la sesión existe pero no hace nada |
| `UserPromptSubmit`, `PreToolUse`, `PostToolUse` | working | `PostToolUse` también saca a la mascota de `waiting` al aprobar un permiso |
| `PreToolUse` de `AskUserQuestion` | waiting | el script lo cambia solo: la pregunta se ve al instante |
| `PermissionRequest` | waiting | aparece un permiso |
| `Notification` (matcher `permission_prompt\|elicitation_dialog`) | waiting | respaldo; llega varios segundos tarde. Sin `idle_prompt`, para que "listo" no pase a "te necesito" al minuto |
| `Stop` | done | |
| `StopFailure` | error | |
| `SessionEnd` | idle | recomendado: una sesión cerrada mientras esperaba no queda en "te necesito" (se olvidaría sola a las 4 h) |

`~/.claude/settings.json` (nivel usuario; cambiar la ruta y la IP):

```json
{
  "env": { "PET_URL": "192.168.1.50" },
  "hooks": {
    "SessionStart":      [{ "hooks": [{ "type": "command", "command": "/ruta/a/pet/hooks/pet-notify.sh idle" }] }],
    "UserPromptSubmit":  [{ "hooks": [{ "type": "command", "command": "/ruta/a/pet/hooks/pet-notify.sh working" }] }],
    "PreToolUse":        [{ "hooks": [{ "type": "command", "command": "/ruta/a/pet/hooks/pet-notify.sh working" }] }],
    "PostToolUse":       [{ "hooks": [{ "type": "command", "command": "/ruta/a/pet/hooks/pet-notify.sh working" }] }],
    "PermissionRequest": [{ "hooks": [{ "type": "command", "command": "/ruta/a/pet/hooks/pet-notify.sh waiting" }] }],
    "Notification":      [{ "matcher": "permission_prompt|elicitation_dialog",
                            "hooks": [{ "type": "command", "command": "/ruta/a/pet/hooks/pet-notify.sh waiting" }] }],
    "Stop":              [{ "hooks": [{ "type": "command", "command": "/ruta/a/pet/hooks/pet-notify.sh done" }] }],
    "StopFailure":       [{ "hooks": [{ "type": "command", "command": "/ruta/a/pet/hooks/pet-notify.sh error" }] }],
    "SessionEnd":        [{ "hooks": [{ "type": "command", "command": "/ruta/a/pet/hooks/pet-notify.sh idle" }] }]
  }
}
```

Variables opcionales: `PET_WORKING_EVERY` (s entre `working`, 20) y `PET_DOWN_SECS` (pausa si no responde, 60).

**Probarlo**: `tools/test_hook.sh <ip>` prueba el script solo; `tools/test_e2e_hooks.sh <ip>` lanza una sesión
headless real de Claude Code (consume un poco de uso) y comprueba que su sesión pase por `working` y termine en
`done`.

### App de escritorio / Claude Code en Windows

La app de escritorio y Claude Code nativo de Windows leen `%USERPROFILE%\.claude\settings.json`, **no** el de
WSL, así que necesitan su propia configuración. El script funciona tal cual en Git Bash de Windows (probado:
sale con 0 en ~1 s y la mascota registra la sesión):

1. Copiar `hooks/pet-notify.sh` a `%USERPROFILE%\.claude\pet-notify.sh`.
2. En `%USERPROFILE%\.claude\settings.json`, el mismo bloque de arriba con
   `"command": "bash ~/.claude/pet-notify.sh <estado>"`.

La IP debe ser la de la mascota en la red local (Windows la alcanza directo; desde WSL en modo NAT también).

## Pendiente

- **App de escritorio**: configuración documentada arriba; falta confirmarla desde la app misma (el script se
  probó en Git Bash de Windows, no dentro de la app). Las conversaciones de chat de la app (no Claude Code) no
  tienen hooks.
