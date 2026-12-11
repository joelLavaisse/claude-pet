# LOOP.md: guía para iterar sobre la mascota ESP32

Este archivo lo lee Claude Code al inicio de CADA iteración del loop, junto con PROGRESS.md.

## Contexto
Mascota física con ESP32-S3 (Waveshare ESP32-S3-LCD-1.47B, pantalla 172x320, LovyanGFX) que muestra el estado de Claude
(working, connecting, waiting, done, idle, error). El firmware (src/main.cpp) expone un servidor HTTP; los hooks de
Claude Code (hooks/pet-notify.sh) le envían el estado. La versión inicial ya funciona y ya incluye: animaciones por
estado, LED WS2812 por estado, WiFi con backoff y reconexión, mDNS (pet.local), timers done->idle y working->idle,
sanitizado de `msg`, y un hook con debounce y modo "mascota caída".

## API actual (no la rompas; extiéndela)
- `GET|POST /state?name=<working|connecting|waiting|done|idle|error>&msg=<texto>` -> 200 con JSON; 400 si el estado es inválido.
- `GET /health` -> `{"state","msg","ip","since_update_ms","uptime_ms","rssi"}`.

## Cómo trabajar en cada iteración
1. Lee este archivo y PROGRESS.md. Si PROGRESS.md no existe, créalo.
2. Elige UNA mejora del backlog (la de mayor prioridad que no esté hecha ni descartada).
3. Impleméntala en cambios pequeños.
4. Verifica (ver "Verificación"). Si falla, corrige o revierte con `git checkout -- .`; no commitees código roto.
5. Commit en la rama `loop/pet` con mensaje claro.
6. Anota en PROGRESS.md: iteración N, qué hiciste, cómo verificaste, qué falló, qué queda.
7. No me hagas preguntas: decide, y documenta la decisión en PROGRESS.md.

## Verificación (en este orden)
- `pio run` compila sin warnings propios.
- Si el dispositivo está disponible: flashear y correr `tools/test_states.sh <ip>` y `tools/test_hook.sh <ip>`; deben pasar.
- Si existe /screenshot: capturar los estados afectados por el cambio y revisarlos visualmente.
- Si cambias la API, actualiza los dos scripts de prueba en el mismo commit.

## Reglas duras (no negociables)
- Trabaja solo en la rama `loop/v2`. Existe el tag `known-good` con el último estado bueno (= `v1.0`).
- NO modifiques en platformio.ini: platform, board, flash_mode, flash_size, maximum_size, partitions, memory_type
  ni los build_flags de USB/PSRAM. No actualices la versión de pioarduino.
- NO uses `erase`, `eraseflash` ni comandos que cambien particiones o bootloader.
- NO leas, imprimas ni commitees include/secrets.h. Verifica que esté en .gitignore.
- Si /dev/ttyACM0 desaparece (usbipd se desadjuntó), no insistas más de 2 veces: anótalo en PROGRESS.md
  y sigue solo con trabajo verificable por compilación, marcando "pendiente de flashear".
- Máximo 15 iteraciones. Al llegar al tope, para y deja un resumen final en PROGRESS.md.
- Una sola mejora por iteración; no refactorices todo a la vez.
- El render de sprites y el LED no deben bloquearse: el loop() principal debe seguir rápido (nada de delay largos ni
  respuestas HTTP que tarden más de ~1 s).

## Notas del código actual (úsalas, verifícalas)
- El sprite se dibuja directo al LCD fila por fila (`drawSpriteFrame`); no hay framebuffer. El texto inferior vive en
  `textSpr` (172x40, 16 bits), que sí es legible desde memoria.
- Por eso, para /screenshot NO hace falta cambiar el render: reconstruye la imagen con (fondo = SPRITE_PALETTE[0]) +
  (frame actual de PET_ANIMS[pet.state] escalado x3 en SPR_X,SPR_Y) + (contenido de textSpr en TEXT_Y).
  Devuélvela como BMP 24 bits por streaming fila a fila. Ojo con el orden de bytes RGB565 (palSwapped está en orden de
  panel; el buffer del sprite también puede estar intercambiado): confirma con una captura real.
- /screenshot bloquea el loop mientras transmite (WebServer es de un solo hilo): mantenlo corto y que sea opcional.
- Hay un solo hilo de estado global: si dos sesiones de Claude envían estados a la vez, se pisan (p. ej. una en
  `waiting` y otra en `working` -> se ve `working`). El hook tampoco envía id de sesión; su cache es global.
- `WORKING_TO_IDLE_MS` (10 min) pasa a idle aunque una herramienta larga siga corriendo sin disparar hooks.
- Con `Serial.setTxTimeoutMs(0)` los logs se descartan si no hay monitor abierto: no dependas del log serie para pruebas
  automáticas; usa /health.
- pet-notify.sh puede sumar hasta ~1 s de espera por hook si la mascota no responde; ya tiene modo "caída" (60 s).

## Backlog (en orden de prioridad)
1. **OTA por WiFi** (ArduinoOTA o similar, con contraseña en secrets.example.h). Objetivo: poder flashear sin depender del USB.
   La tabla default_16MB.csv tiene dos particiones de aplicación, así que es viable. Mantén el USB como respaldo.
   Evalúa rollback automático si el core lo permite; si no, documenta el riesgo.
2. **GET /screenshot** (ver "Notas del código actual").
3. **Pruebas**: ejecutar tools/test_states.sh y tools/test_hook.sh contra el dispositivo real y corregir lo que falle
   (los scripts se escribieron sin ver el hardware).
4. **Recuperación de WiFi**: probar que el dispositivo vuelve tras apagar y encender el router (o `WiFi.disconnect` forzado
   vía un endpoint de depuración protegido) y corregir lo que falle. Ya existe backoff y gracia de 15 s.
5. **Varias sesiones a la vez**: aceptar `session=<id>` en /state; mostrar el estado de mayor prioridad
   (waiting > error > working > done > idle) con expiración por sesión. Actualizar pet-notify.sh para enviar el id
   (viene en el JSON del hook como session_id) y cachear por sesión.
6. **Watchdog y estabilidad**: contador de reinicios y motivo del último reset en /health (`esp_reset_reason`), y
   heap/PSRAM libres.
7. **Hooks**: documentar en el README la configuración recomendada (qué evento mapea a qué estado: PreToolUse/PostToolUse ->
   working, Notification -> waiting, Stop -> done, fallos -> error) y comprobar el funcionamiento con la app de escritorio.
8. **Energía y confort**: tras N minutos en idle, atenuar la pantalla y apagar el LED; volver al recibir un estado.
9. **Pulido visual**: transiciones entre estados, texto inferior legible, velocidad de animaciones.
10. **README**: instalación, configuración de hooks, API HTTP, solución de problemas.

## Condición de "terminado"
- [x] `pio run` sin warnings propios
- [x] `tools/test_states.sh` y `tools/test_hook.sh` pasan contra el dispositivo
- [x] OTA funcionando (o descartada con motivo escrito)
- [x] /screenshot disponible y revisado para los 6 estados
- [x] Recuperación tras caída de WiFi probada
- [x] Varias sesiones soportadas (o descartado con motivo escrito)
- [x] Hooks documentados y probados
- [x] README actualizado
