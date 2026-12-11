# pet — mascota física para Claude

Una mascota animada en una **Waveshare ESP32-S3-LCD-1.47B** que muestra qué está haciendo Claude Code:
trabajando, esperándote, terminado, dormida o con error. Pantalla + LED RGB, actualizable por WiFi.

![Los 6 estados, capturados con /screenshot](docs/estados.png)

| Estado | Texto | LED |
|---|---|---|
| working | pensando... | naranja, respiración rápida |
| connecting | conectando WiFi... | azul, respiración lenta |
| waiting | te necesito | cian, doble destello |
| done | listo | verde fijo |
| idle | zzz | naranja tenue fijo |
| error | algo falló | rojo parpadeando |

## Hardware (según el demo oficial de Waveshare)

| | |
|---|---|
| Pantalla | ST7789 172×320 · MOSI 45 · SCLK 40 · CS 42 · DC 41 · RST 39 · BL 46 · offset X 34 · invertida |
| LED RGB | WS2812 en GPIO38, orden **RGB** |
| Memoria | 16 MB flash QIO · 8 MB PSRAM octal (particiones `default_16MB.csv`: dos apps para OTA) |
| USB | USB-Serial/JTAG nativo (`/dev/ttyACM0`) |

## Instalación

1. **Credenciales** (nunca se suben a git: `include/secrets.h` está en `.gitignore`):
   ```bash
   cp include/secrets.example.h include/secrets.h
   # completar WIFI_SSID / WIFI_PASS (red de 2.4 GHz) y OTA_PASS (contraseña para actualizar por WiFi)
   ```
2. **Primer flasheo por USB** ([PlatformIO](https://platformio.org/)):
   ```bash
   pio run -t upload
   ```
   Desde WSL, primero exponer la placa con `usbipd attach --wsl --busid <BUSID>` (en PowerShell;
   `usbipd list` muestra el BUSID).
3. **IP**: al conectarse, la mascota muestra su IP 5 s en pantalla. También responde como `pet.local` (mDNS;
   desde WSL no resuelve, usar la IP). Conviene reservarla en el DHCP del router.
4. **Comprobar**: `tools/test_states.sh <ip>` debe terminar en `TODO OK`.
5. **Hooks**: configurar Claude Code (ver [Hooks de Claude Code](#hooks-de-claude-code)).

### Actualizar por WiFi (OTA)

Después del primer flasheo por USB:

```bash
tools/ota-upload.sh <ip>     # compila, sube, espera el reinicio y compara el build en /health
```

- Sube a `POST /update` con basic auth (usuario `pet`, contraseña `OTA_PASS`); el script la lee de
  `include/secrets.h` (o de `PET_OTA_PASS`) y no la imprime. Sin `OTA_PASS` la OTA queda desactivada.
- Se alternan las particiones `app0`/`app1` (`/health` → `partition`).
- **Rollback automático**: una imagen nueva queda `ota_pending: true` hasta pasar 30 s con WiFi y HTTP
  funcionando. Si se reinicia antes (crash), el bootloader vuelve sola a la imagen anterior; si en 5 min no logra
  validarse, fuerza el rollback.
- Es OTA por HTTP y no ArduinoOTA/espota porque espota necesita que la placa se conecte de vuelta al PC, y eso no
  funciona desde WSL en modo NAT.
- La contraseña viaja en claro (basic auth sobre HTTP): pensado solo para la red local.
- El USB (`pio run -t upload`) sigue sirviendo de respaldo.

## API HTTP (puerto 80)

| Método y ruta | Qué hace |
|---|---|
| `GET\|POST /state?name=<estado>&msg=<texto>&session=<id>` | Cambia el estado. `msg` opcional (máx. 64 bytes, reemplaza el texto por defecto); `session` opcional (ver abajo). 200 con el JSON de `/health`; 400 si el estado no existe |
| `GET /health` | Estado y diagnóstico (ver abajo) |
| `GET /screenshot` | BMP 24 bits 172×320 de lo que muestra la pantalla (~0.3 s) |
| `POST /sessions/clear` | Olvida todas las sesiones (lo usan las pruebas) |
| `GET\|POST /update` | OTA (basic auth); lo usa `tools/ota-upload.sh` |
| `POST /debug/wifi-outage?secs=N` | Simula un corte de WiFi de N s (1–600). Basic auth |
| `POST /debug/hang` | Cuelga el loop para probar el watchdog (reinicia a los ~15 s). Basic auth |

```bash
curl "http://<ip>/state?name=working&msg=compilando"
curl "http://<ip>/health"
curl -o pet.bmp "http://<ip>/screenshot"
```

`/health` devuelve:

| Campo | |
|---|---|
| `state`, `msg` | lo que se ve en pantalla |
| `session`, `sessions` | sesión mostrada y lista de sesiones (`id`, `state`, `age_ms`) |
| `ip`, `rssi` | red |
| `since_update_ms`, `uptime_ms` | tiempo desde el último `/state` y desde el arranque |
| `partition`, `ota_pending`, `build` | partición en uso, imagen OTA aún sin validar, fecha de compilación |
| `dimmed` | pantalla atenuada por reposo |
| `boots`, `reset_reason` | arranques totales (NVS) y motivo del último reinicio (`poweron`, `sw`, `panic`, `task_wdt`, `brownout`, …) |
| `heap_free`, `heap_min`, `psram_free` | memoria libre (bytes) |

`/screenshot` reconstruye la imagen (fondo + frame actual del sprite + texto inferior) porque no hay
framebuffer; mientras se transmite, la animación queda en pausa ~0.3 s.

## Comportamiento

- **Expiración**: `done` → `idle` a los 2 min sin novedades; `working` → `idle` a los 10 min (por si una
  herramienta larga no dispara hooks); `waiting` no expira.
- **Varias sesiones**: cada cliente puede mandar `session=<id>` (solo `[A-Za-z0-9._-]`, máx. 40; sin él se usa
  `default`). Se guardan hasta 8 y se muestra la de mayor prioridad:
  `waiting` > `error` > `working` > `connecting` > `done` > `idle` (empate: la más reciente). Las expiraciones
  corren por sesión; una sesión sin novedades se olvida a los 60 min (en `waiting`, a las 4 h). Con más de una
  sesión activa (no `idle`), debajo del texto aparece "N sesiones activas".
- **WiFi**: si se pierde la red, 15 s de gracia y después intentos de 20 s con backoff 5→60 s (cuenta regresiva en
  pantalla). Al volver muestra la IP 5 s y vuelve a mostrar las sesiones tal como estaban (p. ej. `waiting`).
  Tras un corte largo tarda hasta ~80 s en volver desde que regresa el router.
- **Reposo**: tras 5 min en `idle` sin recibir estados, la pantalla se atenúa y el LED se apaga; cualquier
  `/state` la despierta.
- **Watchdog**: reinicia la placa si el loop queda colgado más de 15 s (no 5 s, porque el servidor HTTP puede
  esperar hasta 5 s a un cliente lento). La subida OTA lo alimenta.

## Hooks de Claude Code

`hooks/pet-notify.sh <estado>` avisa a la mascota. Siempre sale con 0 y no imprime nada (la salida de algunos
hooks se inyecta como contexto). Lee el JSON que Claude Code le pasa por stdin para obtener el `session_id`
(varias sesiones a la vez) y para detectar `AskUserQuestion`.

- `working` se envía como mucho cada 20 s por sesión (`PreToolUse`/`PostToolUse` se disparan en cada herramienta).
- Si falla, reintenta una vez (por WiFi ~1 % de las conexiones pierden un paquete). Si la mascota sigue sin
  responder, no se intenta durante 60 s, para no demorar a Claude Code (peor caso: ~2 s una vez por minuto).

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
Sin `PET_URL` el script no hace nada.

### App de escritorio / Claude Code en Windows

La pestaña **Code** de la app de escritorio y Claude Code nativo de Windows leen
`%USERPROFILE%\.claude\settings.json`, **no** el de WSL, así que necesitan su propia configuración. Probado con la
pestaña Code de la app (2026-12-11). El **chat** normal de la app no es Claude Code y no tiene hooks: no mueve la
mascota.

1. Instalar [Git for Windows](https://git-scm.com/download/win) (trae Git Bash).
2. Copiar `hooks/pet-notify.sh` a `%USERPROFILE%\.claude\pet-notify.sh`.
3. En `%USERPROFILE%\.claude\settings.json`, el mismo bloque de arriba (con `env.PET_URL`) pero con rutas
   absolutas y la ruta completa de Git Bash (cambiar `<usuario>`):

   ```json
   "command": "C:/PROGRA~1/Git/bin/bash.exe C:/Users/<usuario>/.claude/pet-notify.sh working"
   ```

   No usar `bash ~/.claude/pet-notify.sh`: en Windows `bash` suele resolver a `C:\Windows\System32\bash.exe`, que
   es el lanzador de **WSL**; ahí `~` es el home de Linux, el script no existe y el hook falla en silencio.
   `C:/PROGRA~1/...` (nombre corto de `C:\Program Files`, sin espacios) funciona igual si el hook lo lanza cmd,
   PowerShell o Git Bash; si no existe en tu equipo, verlo con `dir /x C:\`.
4. Reiniciar la app (cerrarla también desde la bandeja) y abrir una sesión nueva en la pestaña Code.

Para comprobar que el hook corre: con cada `working` el script escribe `%USERPROFILE%\.cache\pet-notify\last-<sesión>`.

## Herramientas y pruebas

| Script | Qué hace |
|---|---|
| `tools/ota-upload.sh [ip]` | compila y sube por WiFi |
| `tools/test_states.sh [ip]` | API: los 6 estados, errores, mensajes largos, sesiones, `/screenshot`, `/update` protegido, sin reinicios |
| `tools/test_hook.sh [ip]` | el hook: estados, `AskUserQuestion`, debounce, sesiones, mascota caída |
| `tools/test_wifi.sh [ip] [s]` | corte de WiFi simulado: vuelve sola, sin reiniciar y con el estado previo |
| `tools/test_e2e_hooks.sh [ip]` | lanza una sesión headless real de Claude Code (consume un poco de uso) y comprueba que su sesión pase por `working` y termine en `done` |
| `tools/demo-states.sh [s]` | recorre los estados para verlos (`PET_URL=<ip>`) |

Los scripts toman la IP del argumento, de `PET_HOST`/`PET_URL` o usan `pet.local`. Las pruebas silencian los
hooks reales mientras corren (para que la sesión de Claude Code que las lanza no pise los estados) y dejan la
mascota en `idle`.

## Solución de problemas

| Síntoma | Qué revisar |
|---|---|
| Cuenta regresiva "reintento en Ns" en rojo | no conecta al WiFi: SSID/password en `secrets.h`, red de 2.4 GHz, señal. Reintenta sola |
| La mascota no cambia con Claude Code | `PET_URL` en el `env` de settings.json; `curl http://<ip>/health` desde la misma máquina; que el script sea ejecutable. Si la mascota estuvo caída, el hook no intenta por 60 s: borrar `~/.cache/pet-notify/down` |
| La app de escritorio no la mueve | solo la pestaña Code tiene hooks (el chat no). Hooks en el settings.json de **Windows** con la ruta completa de Git Bash (ver arriba); si no aparece `%USERPROFILE%\.cache\pet-notify\last-*`, el hook no se está ejecutando |
| Queda en "te necesito" | otra sesión está esperando: ver `sessions` en `/health`. `curl -X POST http://<ip>/sessions/clear` la limpia |
| `ota-upload.sh`: "rechazó la imagen" / 401 | `OTA_PASS` de `secrets.h` distinto del que tiene el firmware en ejecución: flashear una vez por USB |
| Tras una OTA volvió el build anterior | la imagen nueva se reinició antes de validarse (30 s): rollback. Ver `reset_reason` y probar por USB con `pio device monitor` |
| Reinicios inesperados | `/health` → `boots` y `reset_reason` (`task_wdt` = loop colgado, `brownout` = alimentación, `panic` = crash) |
| `pet.local` no resuelve | desde WSL el mDNS no llega: usar la IP |
| `/dev/ttyACM0` no aparece en WSL | `usbipd attach --wsl --busid <BUSID>` en PowerShell; o actualizar por OTA |
| Log serie vacío | el firmware descarta el log si no hay un monitor abierto (para no bloquear el loop): abrir `pio device monitor` antes |

## Pendiente

- **Router apagado de verdad**: la reconexión se probó con un corte simulado (`tools/test_wifi.sh`), no apagando el router.
- **Transiciones animadas** entre estados: requerirían un framebuffer en PSRAM y rehacer el render.
