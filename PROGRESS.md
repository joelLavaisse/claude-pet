# PROGRESS.md

Registro del loop de mejoras (ver LOOP.md). Dispositivo: 192.168.1.237 (PET_URL).

## Iteración 1 — OTA por WiFi (backlog #1)

**Hecho**
- `POST /update` con `HTTPUpdateServer` (basic auth `pet` / `OTA_PASS` de secrets.h). Sin `OTA_PASS` la OTA queda
  desactivada (sin warning). `OTA_PASS` agregado a secrets.example.h; en secrets.h se agregó una contraseña aleatoria
  sin leer ni imprimir el archivo.
- `tools/ota-upload.sh [ip]`: compila, sube (con `Origin`, que el core exige como protección CSRF), espera el reinicio
  y compara `build` en /health.
- Rollback: el sdkconfig del core trae `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`. Se reemplaza `verifyRollbackLater()`
  (con `extern "C"`: sin eso el símbolo débil del core no se reemplazaba) y `otaTick()` valida la imagen tras 30 s con
  WiFi+HTTP; si en 5 min no valida, fuerza el rollback.
- /health suma `partition`, `ota_pending` y `build` (extensión compatible).

**Decisión**: OTA por HTTP en vez de ArduinoOTA/espota porque WSL está en modo NAT y espota necesita que la placa
abra una conexión TCP hacia el PC.

**Verificación**
- `pio run` sin warnings.
- Flasheo por USB (tras `usbipd attach --wsl --busid 2-1`; ttyACM0 no estaba al empezar).
- OTA real: app0 -> app1 -> app0, `ota_pending` true -> false a los 30 s.
- Rollback real: imagen compilada con `-DOTA_TEST_CRASH` (se reinicia a los 8 s sin validarse) subida a app1; volvió
  sola a app0 con el build anterior.
- Contraseña incorrecta -> 401.
- `tools/test_states.sh` y `tools/test_hook.sh`: TODO OK.

**Falló y se corrigió**: 401 por falta de cabecera Origin; `verifyRollbackLater` sin `extern "C"`.

**Queda**: /screenshot (siguiente).

## Iteración 2 — GET /screenshot (backlog #2)

**Hecho**: `GET /screenshot` devuelve un BMP 24 bits 172x320 (165174 bytes) reconstruido con fondo
(`SPRITE_PALETTE[0]`) + frame actual de `PET_ANIMS[pet.state]` x3 + `textSpr.readPixel` (RGB565 nativo). Se envía
de a 4 filas. Se puede desactivar con `SCREENSHOT_ENABLED`.

**Verificación**: `pio run` sin warnings; subido por OTA (`tools/ota-upload.sh`); capturados los 6 estados
(~0.31 s cada uno, < 1 s), convertidos a PNG y revisados: colores correctos (sin intercambio de bytes), sprite y texto
en su lugar. test_states.sh y test_hook.sh: TODO OK.

**Queda**: backlog #3 (pruebas) ya pasa contra el hardware desde la iteración 1; siguiente: recuperación de WiFi.

## Iteración 3 — Pruebas contra el hardware (backlog #3)

**Hecho**: ambos scripts ya pasaban contra el dispositivo real desde la iteración 1 (no hubo que corregir nada en
firmware ni hook). Como las iteraciones 1 y 2 ampliaron la API, `tools/test_states.sh` ahora también comprueba:
todos los campos de /health, /screenshot (cabecera BM, 165174 bytes, 172x320, tiempo) y que /update sin
credenciales devuelva 401. `test_hook.sh` no usa la API nueva: sin cambios.

**Verificación**: test_states.sh y test_hook.sh: TODO OK.

**Riesgo conocido**: los hooks de la propia sesión de Claude Code que corre las pruebas también envían estados a la
mascota (PET_URL está en settings.json). El debounce de 20 s lo limita, pero puede causar un fallo intermitente;
si pasa, repetir o correr con los hooks desactivados.
- Corrección posterior (mismo número de iteración): una corrida de test_hook.sh falló de forma intermitente
  justo por ese riesgo (el commit a0c00e6 se hizo tras un `| tail` que ocultó el código de salida; los scripts en sí
  eran correctos). Se agregó `tools/quiet_hooks.sh`: ambos scripts marcan la mascota como "caída" en la caché real del
  hook durante la prueba (los hooks reales no envían nada) y restauran la marca al salir. 3 corridas seguidas de
  ambos scripts: TODO OK. A partir de ahora se verifica el código de salida, no la última línea.

## Iteración 4 — Recuperación de WiFi (backlog #4)

**Hecho**
- `POST /debug/wifi-outage?secs=N` (1..600, basic auth `pet`/`OTA_PASS`; sin OTA_PASS da 404): durante N s los
  intentos de conexión van a un SSID inexistente, que es lo que ve la placa con el router apagado. Así se ejercita
  el camino real: gracia 15 s -> intento 20 s -> backoff -> reconexión. El corte empieza en el loop, después de
  responder el request.
- Bug encontrado y corregido: tras reconectar, la mascota mostraba la IP y pasaba a `idle`, perdiendo el estado
  previo (`waiting` no expira, así que se perdía un "te necesito"). Ahora se guarda el estado al iniciar la
  reconexión y se restaura tras el banner de IP con su `lastUpdate` original (done/working siguen expirando a
  tiempo). Un `/state` nuevo descarta lo guardado.
- `tools/test_wifi.sh [ip] [secs]`: auth del endpoint, sin red durante el corte, tiempo de vuelta, sin reinicio,
  estado `waiting` restaurado, /state operativo.

**Verificación**: `pio run` sin warnings; OTA; test_wifi.sh con 60 s (vuelve 14 s tras el fin) y 180 s (vuelve 71 s
tras el fin, por el backoff máximo de 60 s): TODO OK; test_states.sh y test_hook.sh: TODO OK.

**Decisión**: no se bajó BACKOFF_MAX_MS (60 s); ~1 min de demora tras un corte largo es aceptable y evita insistir.
No se probó un apagado físico del router (no hay acceso): el corte simulado recorre la misma máquina de estados.

## Iteración 5 — Varias sesiones (backlog #5)

**Hecho**
- Firmware: tabla de 8 sesiones (`session=<id>` en /state, saneado a `[A-Za-z0-9._-]` máx. 40, por defecto
  `default`, así que la API anterior sigue igual). Se muestra la de mayor prioridad
  (waiting > error > working > connecting > done > idle; empate: la más reciente). Expiración por sesión
  (done/working -> idle como antes) y olvido a los 60 min (waiting: 4 h). Tabla llena: se reemplaza la más vieja
  que no esté en waiting.
- Los estados de red (conectando, backoff, banner de IP) se superponen y al volver la red se recalcula desde las
  sesiones; esto reemplaza el "resume" de la iteración 4 (más simple y general).
- /health suma `session` (la que se ve) y `sessions` (`id`, `state`, `age_ms`). `POST /sessions/clear` borra todas
  (lo usan las pruebas para empezar limpias).
- pet-notify.sh: extrae `session_id` del JSON, lo envía y cachea el debounce por sesión (`last-<id>`).
- Scripts: leen solo el `state` global (ahora hay varios en el JSON); nuevos casos multi-sesión en test_states.sh
  y test_hook.sh; test_wifi.sh ajustado.

**Verificación**: `pio run` sin warnings; OTA; test_states.sh, test_hook.sh y test_wifi.sh (corte de 45 s,
recupera `waiting`): TODO OK.

**Decisión**: SessionEnd -> idle se recomienda en el README pero no se agregó a ~/.claude/settings.json (configuración
personal fuera del repo).

## Iteración 6 — Watchdog y estabilidad (backlog #6)

**Hecho**
- Watchdog del loop (`enableLoopWDT`) con el TWDT reconfigurado a 15 s (el default de 5 s reiniciaría con un cliente
  HTTP lento: WebServer espera hasta 5 s). Se mantiene la vigilancia de la tarea idle del CPU0 como en el default.
  La subida OTA alimenta el watchdog desde `Update.onProgress`.
- /health: `boots` (contador en NVS con Preferences), `reset_reason` (`esp_reset_reason`), `heap_free`, `heap_min`,
  `psram_free`.
- `POST /debug/hang` (auth) para probar el watchdog.

**Verificación**: `pio run` sin warnings; OTA; /debug/hang sin auth -> 401; con auth -> reinicio a los ~15-19 s con
`reset_reason: task_wdt`, `boots` +1, sin rollback (imagen ya validada); otra OTA con el watchdog activo -> reset
`sw` (la subida no dispara el watchdog); test_states.sh (ahora comprueba los campos nuevos), test_hook.sh y
test_wifi.sh (20 s): TODO OK. Memoria: heap libre ~218 KB, mínimo ~201 KB, PSRAM ~8.0 MB.

## Iteración 7 — Hooks: documentación y prueba (backlog #7)

**Hecho**
- README: tabla evento -> estado con el motivo de cada uno, `settings.json` completo listo para copiar (validado
  como JSON), variables opcionales, y sección para la app de escritorio / Claude Code en Windows.
- `tools/test_e2e_hooks.sh`: lanza `claude -p` (haiku, un `echo`) con la configuración real de hooks y registra
  en /health la secuencia de estados de SU sesión.

**Verificación**
- E2E con la CLI real en WSL: sesión 5f3535d0-…: `idle -> working -> done` (SessionStart, UserPromptSubmit/
  PreToolUse, Stop). TODO OK.
- App de escritorio: su `%USERPROFILE%\.claude\settings.json` no tiene hooks ni PET_URL, así que hoy no avisa
  a la mascota. Se probó el mismo script en Git Bash de Windows (lo que ejecutaría la app): sale con 0 en ~1 s y
  la mascota registró la sesión en `waiting` (AskUserQuestion).

**Decisiones**: no se modificó ningún settings.json del usuario (ni WSL ni Windows): configuración personal fuera
del repo; queda documentada. No se pudo probar dentro de la app de escritorio (no hay forma de manejar su interfaz
desde aquí): anotado como pendiente en el README.

## Iteración 8 — Energía y confort (backlog #8)

**Hecho**: `powerTick()`: tras `IDLE_DIM_MS` (5 min) en idle sin recibir estados, brillo 200 -> 12 y LED apagado;
cualquier `/state` (incluso otro `idle`) lo despierta. /health suma `dimmed`. `-DIDLE_DIM_MS_OVERRIDE=<ms>` permite
probarlo rápido sin tocar platformio.ini.

**Verificación**: `pio run` sin warnings; build de prueba con 10 s por OTA: idle -> `dimmed:true` a los ~10 s,
`working` -> `dimmed:false`, `idle` nuevo -> `dimmed:false`; vuelta al build normal por OTA; test_states.sh (con
`dimmed`) OK. El brillo y el LED apagado no se pudieron ver (sin cámara): se verificó el estado por /health.

**Falló**: test_hook.sh falló 1 de cada ~4 corridas. Causa medida: ~1.3 % de las conexiones tardan ~1 s en conectar
(retransmisión del SYN por WiFi), y el hook usa `--connect-timeout 0.5`: con un solo paquete perdido marca la
mascota como caída y descarta todo durante 60 s. Bug del hook, preexistente: se corrige en la iteración 9.

## Iteración 9 — Hook resistente a paquetes perdidos (bug encontrado en la iteración 8)

**Decisión**: se prioriza este bug sobre el pulido visual (#9): hace perder hasta 60 s de estados en uso real.

**Hecho**: pet-notify.sh reintenta una vez (conexión nueva) antes de marcar la mascota como caída. Se descartó subir
`--connect-timeout` a >1 s: haría esperar más cada vez que la mascota está de verdad apagada.

**Verificación**: test_hook.sh 10 de 10 corridas OK (antes ~1 de 4 fallaba); IP que no contesta: 1.07 s la primera vez
(dos intentos de 0.5 s) y 0.02 s las siguientes (marca "caída"); test_states.sh OK.

## Iteración 10 — Pulido visual (backlog #9)

**Revisión**: capturas de los 6 estados: texto legible, colores y layout correctos; la velocidad de las animaciones
se dejó como está (no se puede juzgar mejor sin ver el aparato).

**Hecho**: con más de una sesión activa (no idle), una segunda línea chica (efontJA_12, gris) indica
"N sesiones activas" y el texto principal sube; con una sola sesión la pantalla queda igual que antes.

**Descartado**: transiciones animadas entre estados: el sprite se dibuja directo al LCD fila por fila; un fundido
necesitaría un framebuffer en PSRAM y rehacer el render (refactor grande, fuera de "una mejora pequeña").

**Verificación**: `pio run` sin warnings; OTA; capturas de los 6 estados con una sesión (idénticas a la iteración 2)
y con 2 y 3 sesiones (línea extra legible, sin pisar el texto); test_states.sh y test_hook.sh OK.

## Iteración 11 — README (backlog #10)

**Hecho**: README reorganizado: captura real de los 6 estados (`docs/estados.png`, hecha con /screenshot),
instalación paso a paso, OTA, tabla de la API (todas las rutas) y de los campos de /health, comportamiento
(expiración, sesiones, WiFi, reposo, watchdog), hooks (tabla evento -> estado con motivo, settings.json completo,
Windows/app de escritorio), tabla de herramientas y pruebas, solución de problemas y pendientes.

**Verificación**: el JSON de ejemplo parsea; todos los scripts citados existen; los datos (tiempos, límites,
campos) se contrastaron con src/main.cpp y hooks/pet-notify.sh.

## Iteración 12 — Verificación final y resumen

**Verificación (build final, `Dec 11 2026 18:17:50`, subido por OTA)**
- `pio run -t clean && pio run`: 0 warnings (ni propios ni de librerías). RAM 17.2 %, flash 31.0 % de una partición.
- test_states.sh, test_hook.sh, test_wifi.sh (corte de 30 s) y test_e2e_hooks.sh: los cuatro TODO OK seguidos.

### Condición de "terminado"
- [x] `pio run` sin warnings propios — 0 warnings en compilación limpia.
- [x] `tools/test_states.sh` y `tools/test_hook.sh` pasan contra el dispositivo — y además test_wifi.sh y
      test_e2e_hooks.sh.
- [x] OTA funcionando — HTTP OTA con rollback automático probado (iteración 1); usada en todas las iteraciones.
- [x] /screenshot disponible y revisado para los 6 estados — iteraciones 2 y 10 (también con varias sesiones).
- [x] Recuperación tras caída de WiFi probada — cortes simulados de 20/30/45/60/180 s (iteraciones 4–6, 12).
      No se apagó el router físico (sin acceso); el corte simulado recorre la misma máquina de estados.
- [x] Varias sesiones soportadas — iteración 5.
- [x] Hooks documentados y probados — iteración 7 (E2E con la CLI real; script probado en Git Bash de Windows).
- [x] README actualizado — iteración 11.

### Resumen
12 iteraciones (de 15). Backlog completo: OTA (#1), /screenshot (#2), pruebas (#3), WiFi (#4), sesiones (#5),
watchdog (#6), hooks (#7), reposo (#8), pulido visual (#9, parcial: transiciones descartadas con motivo), README (#10).
Bugs encontrados y corregidos en el camino: `verifyRollbackLater` sin `extern "C"`; estado perdido tras reconectar;
hook que daba la mascota por caída 60 s por un solo paquete perdido; fallos intermitentes de las pruebas por los
hooks de la propia sesión.

### Pendiente (para una persona)
- Configurar los hooks en `%USERPROFILE%\.claude\settings.json` si se quiere usar con la app de escritorio, y
  confirmarlo desde la app (ver README). Opcional: agregar `SessionEnd -> idle` al settings.json de WSL.
- Si se quiere, mover el tag `known-good` al último commit (no se tocó).

## Confirmación posterior (usuario, 2026-12-11)
- Modo reposo confirmado a ojo en el aparato: la pantalla se atenúa y el LED se apaga como se describe.
- Siguen pendientes de validar: hooks en la app de escritorio y recuperación con el router apagado de verdad.

## Cierre de la versión 1.0 (2026-12-11)
- Hooks en la app de escritorio (pestaña Code) confirmados por el usuario. Problema encontrado en el camino: en
  Windows `bash` resolvía al lanzador de WSL (`System32\bash.exe`), donde el script no existe; se cambió el comando
  a la ruta completa de Git Bash (`C:/PROGRA~1/Git/bin/bash.exe`), probado desde Git Bash, cmd y PowerShell.
  README corregido. El chat normal de la app no tiene hooks (se descartó por ahora un servidor MCP para él).
- Sigue pendiente: recuperación con el router apagado de verdad.
- Versión publicada en master con el tag `v1.0`; `known-good` movido al mismo commit. Las próximas iteraciones
  siguen en la rama `loop/v2`.
