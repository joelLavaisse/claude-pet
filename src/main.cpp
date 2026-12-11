// Mascota fisica para Claude - firmware (Fase 1)
// Waveshare ESP32-S3-LCD-1.47B
//
// API HTTP (puerto 80):
//   GET|POST /state?name=<working|connecting|waiting|done|idle|error>&msg=<texto>&session=<id>
//            (varias sesiones: se muestra la de mayor prioridad; sin session = "default")
//   GET      /health
//   POST     /sessions/clear   (olvida todas las sesiones; util para pruebas)
//   GET      /screenshot  (BMP 24 bits 172x320 de lo que muestra la pantalla)
//   POST     /debug/wifi-outage?secs=N  (simula un corte de WiFi; misma auth que /update)
//   POST     /debug/hang   (cuelga el loop para probar el watchdog; misma auth que /update)
//   GET|POST /update   (OTA por HTTP, basic auth usuario "pet" / OTA_PASS; ver README)

#include <Arduino.h>
#include <ESPmDNS.h>
#include <HTTPUpdateServer.h>
#include <Preferences.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <esp_task_wdt.h>

#include "lgfx_config.h"
#include "secrets.h"
#include "sprites.h"  // incluir SOLO aqui (define arrays static const)

// ---------------------------------------------------------------- layout
static constexpr int SCREEN_W = 172;
static constexpr int SCREEN_H = 320;
static constexpr int SCALE = 3;
static constexpr int SPR_W = SPRITE_W * SCALE;  // 168
static constexpr int SPR_H = SPRITE_H * SCALE;  // 168
static constexpr int SPR_X = (SCREEN_W - SPR_W) / 2;  // 2
static constexpr int SPR_Y = 30;
static constexpr int TEXT_Y = 232;  // tercio inferior
static constexpr int TEXT_H = 40;
static constexpr int TEXT_MAX_W = SCREEN_W - 8;
static constexpr uint8_t BRIGHTNESS = 200;
static constexpr uint8_t DIM_BRIGHTNESS = 12;  // pantalla atenuada tras un rato en idle

// ---------------------------------------------------------------- tiempos
static constexpr uint32_t DONE_TO_IDLE_MS = 2UL * 60 * 1000;
static constexpr uint32_t WORKING_TO_IDLE_MS = 10UL * 60 * 1000;
// Tras este tiempo en idle sin recibir estados: pantalla atenuada y LED apagado.
#ifdef IDLE_DIM_MS_OVERRIDE  // solo para pruebas (PLATFORMIO_BUILD_FLAGS=-DIDLE_DIM_MS_OVERRIDE=10000)
static constexpr uint32_t IDLE_DIM_MS = IDLE_DIM_MS_OVERRIDE;
#else
static constexpr uint32_t IDLE_DIM_MS = 5UL * 60 * 1000;
#endif
static constexpr uint32_t IP_BANNER_MS = 5000;
static constexpr uint32_t WIFI_ATTEMPT_MS = 20000;
static constexpr uint32_t WIFI_LOST_GRACE_MS = 15000;
static constexpr uint32_t BACKOFF_MIN_MS = 5000;
static constexpr uint32_t BACKOFF_MAX_MS = 60000;
static constexpr size_t MSG_MAX_BYTES = 64;
// Sesiones: una sin novedades se libera a los 60 min (las que esperan al usuario, a las 4 h).
static constexpr int MAX_SESSIONS = 8;
static constexpr size_t SESSION_ID_MAX = 40;
static constexpr uint32_t SESSION_TTL_MS = 60UL * 60 * 1000;
static constexpr uint32_t SESSION_WAITING_TTL_MS = 4UL * 60 * 60 * 1000;
// Rollback OTA: una imagen nueva se marca valida tras OTA_VALID_AFTER_MS con WiFi y HTTP
// funcionando. Si se reinicia antes (crash), el bootloader vuelve a la imagen anterior.
// Si en OTA_GIVE_UP_MS no logro validarse, fuerza el rollback.
static constexpr uint32_t OTA_VALID_AFTER_MS = 30000;
static constexpr uint32_t OTA_GIVE_UP_MS = 5UL * 60 * 1000;
// Watchdog del loop: reinicia si el loop queda colgado. 15 s y no los 5 s por defecto porque
// WebServer puede esperar hasta 5 s a un cliente lento (HTTP_MAX_DATA_WAIT).
static constexpr uint32_t LOOP_WDT_MS = 15000;

static const char* const STATE_NAMES[PET_STATE_COUNT] = {
    "working", "connecting", "waiting", "done", "idle", "error"};
static const char* const STATE_TEXT[PET_STATE_COUNT] = {
    "pensando...", "conectando WiFi...", "te necesito", "listo", "zzz", "algo falló"};
// Colores del texto (RGB565 nativo), tomados de la paleta de sprites.
static const uint16_t STATE_COLOR[PET_STATE_COUNT] = {
    0x657F /*blue*/, 0xB45F /*violet*/, 0xFE08 /*amber*/,
    0x7751 /*green*/, 0x955B /*zc*/, 0xFAA9 /*red*/};

// ---------------------------------------------------------------- LED RGB
// LED direccionable (WS2812) en GPIO38, segun el demo de Waveshare (RGB_lamp.h).
static constexpr uint8_t LED_PIN = 38;
static constexpr uint32_t LED_TICK_MS = 20;

enum LedMode : uint8_t {
  LED_SOLID,    // fijo
  LED_BREATHE,  // respiracion suave (periodo = period_ms)
  LED_BLINK,    // encendido/apagado 50%
  LED_DOUBLE,   // dos destellos cortos y pausa (llamada de atencion)
};

struct LedStyle {
  uint8_t r, g, b;  // color a brillo maximo (ya limitado para no encandilar)
  LedMode mode;
  uint16_t period_ms;
};

// Mismo orden que PetState.
static const LedStyle LED_STYLES[PET_STATE_COUNT] = {
    {60, 18, 0, LED_BREATHE, 1600},  // working: naranja respirando rapido
    {0, 10, 60, LED_BREATHE, 2400},  // connecting: azul respirando lento
    {0, 45, 60, LED_DOUBLE, 1400},   // waiting: cian, doble destello (te necesito)
    {0, 50, 0, LED_SOLID, 0},        // done: verde fijo
    {12, 3, 0, LED_SOLID, 0},        // idle: naranja tenue fijo
    {70, 0, 0, LED_BLINK, 500},      // error: rojo parpadeando 2 Hz
};

// ---------------------------------------------------------------- globales
static LGFX lcd;
static LGFX_Sprite textSpr(&lcd);
static WebServer server(80);
#ifdef OTA_PASS
static HTTPUpdateServer otaServer;
#endif
static bool otaPendingVerify = false;  // imagen recien flasheada por OTA, aun sin validar
static uint32_t bootCount = 0;          // arranques totales (NVS)
static esp_reset_reason_t resetReason = ESP_RST_UNKNOWN;

static uint16_t palSwapped[SPRITE_PALETTE_SIZE];  // paleta con bytes en orden del panel
static uint16_t lineBuf[SPR_W * SCALE];           // 168 x 3 px: una fila del sprite escalada

struct Pet {
  PetState state = PET_CONNECTING;
  String msg;            // vacio = texto por defecto
  uint32_t lastUpdate = 0;
  uint8_t frame = 0;
  uint32_t frameAt = 0;  // millis() en que se dibujo el frame actual
  bool redrawSprite = true;
  bool redrawText = true;
  bool ipBanner = false;  // mostrando la IP tras conectar
  uint32_t ipBannerUntil = 0;
  uint32_t stateSince = 0;  // millis() del ultimo cambio de estado (fase del LED)
} pet;

static uint8_t activeSessions = 0;  // sesiones que no estan en idle (se indica si hay mas de una)
static bool netOverride();
static uint32_t ledLastTick = 0;
static bool dimmed = false;
static uint32_t ledLastColor = 0xFFFFFFFF;

enum NetPhase { NET_CONNECTING, NET_BACKOFF, NET_UP };
static NetPhase netPhase = NET_CONNECTING;
static uint32_t netPhaseAt = 0;
static uint32_t backoffMs = BACKOFF_MIN_MS;
static uint32_t wifiLostAt = 0;
static bool serverStarted = false;
static String lastBackoffText;
// Corte de WiFi simulado (/debug/wifi-outage): mientras dure, los intentos van a un SSID inexistente.
static constexpr uint32_t OUTAGE_MAX_S = 600;
static uint32_t outageUntil = 0;
static bool outageActive = false;
static bool outageStartPending = false;

// Una entrada por sesion de Claude Code. La pantalla muestra la de mayor prioridad.
struct Session {
  bool used = false;
  String id;
  PetState state = PET_IDLE;
  String msg;
  uint32_t updatedAt = 0;
};
static Session sessions[MAX_SESSIONS];
static int shownSession = -1;  // indice de la sesion en pantalla (-1 = ninguna)
// Prioridad por estado (mismo orden que PetState): waiting > error > working > connecting > done > idle.
static const uint8_t STATE_PRIORITY[PET_STATE_COUNT] = {3, 2, 5, 1, 0, 4};

// ---------------------------------------------------------------- render
static void drawSpriteFrame(const uint8_t* px) {
  lcd.startWrite();
  for (int r = 0; r < SPRITE_H; r++) {
    const uint8_t* row = px + r * SPRITE_W;
    uint16_t* p = lineBuf;
    for (int c = 0; c < SPRITE_W; c++) {
      uint8_t idx = row[c];
      uint16_t v = palSwapped[idx < SPRITE_PALETTE_SIZE ? idx : 0];
      p[0] = v; p[1] = v; p[2] = v;
      p += SCALE;
    }
    // Repetir la fila escalada 3 veces en vertical.
    memcpy(lineBuf + SPR_W, lineBuf, SPR_W * sizeof(uint16_t));
    memcpy(lineBuf + 2 * SPR_W, lineBuf, SPR_W * sizeof(uint16_t));
    lcd.pushImage(SPR_X, SPR_Y + r * SCALE, SPR_W, SCALE,
                  reinterpret_cast<const lgfx::swap565_t*>(lineBuf));
  }
  lcd.endWrite();
}

// Recorta un texto UTF-8 para que entre en TEXT_MAX_W, agregando "..." si hace falta.
static String fitText(const String& in) {
  if (textSpr.textWidth(in) <= TEXT_MAX_W) return in;
  String s = in;
  while (s.length() > 0) {
    // quitar el ultimo codepoint UTF-8 completo
    int i = s.length() - 1;
    while (i > 0 && (static_cast<uint8_t>(s[i]) & 0xC0) == 0x80) i--;
    s.remove(i);
    if (textSpr.textWidth(s + "...") <= TEXT_MAX_W) break;
  }
  return s + "...";
}

static constexpr uint16_t SUBTEXT_COLOR = 0x955B;  // gris azulado de la paleta

// Texto inferior; con `sub`, el principal sube y debajo va una linea chica.
static void drawText(const String& text, uint16_t color, const String& sub = String()) {
  textSpr.fillScreen(SPRITE_PALETTE[0]);
  textSpr.setFont(&fonts::efontJA_16);
  textSpr.setTextColor(color);
  textSpr.drawString(fitText(text), SCREEN_W / 2, sub.length() ? 13 : TEXT_H / 2);
  if (sub.length()) {
    textSpr.setFont(&fonts::efontJA_12);
    textSpr.setTextColor(SUBTEXT_COLOR);
    textSpr.drawString(sub, SCREEN_W / 2, 32);
  }
  textSpr.pushSprite(0, TEXT_Y);
}

static String currentText() {
  return pet.msg.length() ? pet.msg : String(STATE_TEXT[pet.state]);
}

static void renderTick(uint32_t now) {
  const SpriteAnim& anim = PET_ANIMS[pet.state];
  if (!pet.redrawSprite && now - pet.frameAt >= anim.ms) {
    pet.frame = (pet.frame + 1) % anim.count;
    pet.redrawSprite = true;
  }
  if (pet.redrawSprite) {
    if (pet.frame >= anim.count) pet.frame = 0;
    drawSpriteFrame(anim.frames[pet.frame]);
    pet.frameAt = now;
    pet.redrawSprite = false;
  }
  if (pet.redrawText) {
    String sub;
    if (activeSessions > 1 && !netOverride()) sub = String(activeSessions) + " sesiones activas";
    drawText(currentText(), STATE_COLOR[pet.state], sub);
    pet.redrawText = false;
  }
}

// Nivel 0..255 del LED segun el modo y el tiempo transcurrido en el estado.
static uint8_t ledLevel(const LedStyle& st, uint32_t t) {
  if (st.mode == LED_SOLID || st.period_ms == 0) return 255;
  uint32_t ph = t % st.period_ms;
  switch (st.mode) {
    case LED_BREATHE: {
      // triangulo 0..1..0 elevado al cuadrado (mas natural al ojo), con piso del 8%
      float x = 2.0f * ph / st.period_ms;
      float tri = x < 1.0f ? x : 2.0f - x;
      return static_cast<uint8_t>(20 + 235 * tri * tri);
    }
    case LED_BLINK:
      return ph < st.period_ms / 2 ? 255 : 0;
    case LED_DOUBLE:
      // destellos de 120 ms en 0 y 240 ms; resto apagado
      return (ph < 120 || (ph >= 240 && ph < 360)) ? 255 : 0;
    default:
      return 255;
  }
}

static void ledTick(uint32_t now) {
  if (now - ledLastTick < LED_TICK_MS) return;
  ledLastTick = now;
  const LedStyle& st = LED_STYLES[pet.state];
  if (dimmed) {
    if (ledLastColor != 0) {
      ledLastColor = 0;
      rgbLedWriteOrdered(LED_PIN, LED_COLOR_ORDER_RGB, 0, 0, 0);
    }
    return;
  }
  int32_t inState = static_cast<int32_t>(now - pet.stateSince);
  uint16_t lv = ledLevel(st, inState > 0 ? inState : 0);
  uint8_t r = st.r * lv / 255, g = st.g * lv / 255, b = st.b * lv / 255;
  uint32_t packed = (uint32_t(r) << 16) | (uint32_t(g) << 8) | b;
  if (packed == ledLastColor) return;  // solo escribe si cambia
  ledLastColor = packed;
  // Este LED espera orden RGB (rgbLedWrite asume GRB y salian rojo/verde invertidos).
  rgbLedWriteOrdered(LED_PIN, LED_COLOR_ORDER_RGB, r, g, b);
}

// ---------------------------------------------------------------- estado
static void setState(PetState s, const String& msg) {
  if (s != pet.state) {
    pet.state = s;
    pet.frame = 0;
    pet.redrawSprite = true;
    pet.stateSince = millis();
  }
  if (msg != pet.msg) pet.msg = msg;
  pet.redrawText = true;
  Serial.printf("[pet] estado=%s msg=\"%s\"\n", STATE_NAMES[s], msg.c_str());
}

static bool parseState(const String& name, PetState& out) {
  for (int i = 0; i < PET_STATE_COUNT; i++) {
    if (name.equalsIgnoreCase(STATE_NAMES[i])) {
      out = static_cast<PetState>(i);
      return true;
    }
  }
  return false;
}

// Red caida, conectando o mostrando la IP: la pantalla es de la red, no de las sesiones.
static bool netOverride() { return netPhase != NET_UP || pet.ipBanner; }

// Pone en pantalla la sesion de mayor prioridad (empate: la mas reciente); sin sesiones, idle.
static void refreshDisplay() {
  int best = -1;
  for (int i = 0; i < MAX_SESSIONS; i++) {
    if (!sessions[i].used) continue;
    if (best < 0) { best = i; continue; }
    uint8_t pi = STATE_PRIORITY[sessions[i].state], pb = STATE_PRIORITY[sessions[best].state];
    if (pi > pb || (pi == pb && (int32_t)(sessions[i].updatedAt - sessions[best].updatedAt) > 0)) best = i;
  }
  shownSession = best;
  uint8_t active = 0;
  for (int i = 0; i < MAX_SESSIONS; i++) active += sessions[i].used && sessions[i].state != PET_IDLE;
  if (active != activeSessions) {
    activeSessions = active;
    pet.redrawText = true;
  }
  if (netOverride()) return;
  PetState st = best >= 0 ? sessions[best].state : PET_IDLE;
  const String& msg = best >= 0 ? sessions[best].msg : String();
  if (st != pet.state || msg != pet.msg) setState(st, msg);
}

// Deja solo [A-Za-z0-9._-], max SESSION_ID_MAX; vacio = "default".
static String sanitizeSessionId(const String& in) {
  String o;
  for (size_t i = 0; i < in.length() && o.length() < SESSION_ID_MAX; i++) {
    char c = in[i];
    if (isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.') o += c;
  }
  return o.length() ? o : String("default");
}

static Session& sessionFor(const String& id) {
  int freeSlot = -1;
  for (int i = 0; i < MAX_SESSIONS; i++) {
    if (sessions[i].used && sessions[i].id == id) return sessions[i];
    if (!sessions[i].used && freeSlot < 0) freeSlot = i;
  }
  if (freeSlot < 0) {  // lleno: reemplaza la mas vieja, mejor si no esta esperando al usuario
    uint32_t now = millis();
    for (int pass = 0; pass < 2 && freeSlot < 0; pass++) {
      uint32_t oldest = 0;
      for (int i = 0; i < MAX_SESSIONS; i++) {
        if (pass == 0 && sessions[i].state == PET_WAITING) continue;
        uint32_t age = now - sessions[i].updatedAt;
        if (freeSlot < 0 || age > oldest) { freeSlot = i; oldest = age; }
      }
    }
  }
  Session& ses = sessions[freeSlot];
  ses = Session();
  ses.used = true;
  ses.id = id;
  return ses;
}

static void stateTimers(uint32_t now) {
  if (pet.ipBanner && (int32_t)(now - pet.ipBannerUntil) >= 0) {
    pet.ipBanner = false;
    refreshDisplay();
    return;
  }
  bool changed = false;
  for (int i = 0; i < MAX_SESSIONS; i++) {
    Session& ses = sessions[i];
    if (!ses.used) continue;
    // updatedAt puede ser posterior a `now` si un request llego en esta vuelta del loop.
    int32_t age = static_cast<int32_t>(now - ses.updatedAt);
    if (age < 0) continue;
    if ((ses.state == PET_DONE && age >= (int32_t)DONE_TO_IDLE_MS) ||
        (ses.state == PET_WORKING && age >= (int32_t)WORKING_TO_IDLE_MS)) {
      ses.state = PET_IDLE;
      ses.msg = "";
      changed = true;
    }
    uint32_t ttl = ses.state == PET_WAITING ? SESSION_WAITING_TTL_MS : SESSION_TTL_MS;
    if ((uint32_t)age >= ttl) {
      ses.used = false;
      changed = true;
    }
  }
  if (changed) refreshDisplay();
}

// Atenua la pantalla y apaga el LED tras IDLE_DIM_MS en idle sin novedades; vuelve con cualquier estado.
static void powerTick(uint32_t now) {
  uint32_t lastActivity = (int32_t)(pet.lastUpdate - pet.stateSince) > 0 ? pet.lastUpdate : pet.stateSince;
  int32_t quiet = static_cast<int32_t>(now - lastActivity);
  bool wantDim = pet.state == PET_IDLE && quiet >= (int32_t)IDLE_DIM_MS;
  if (wantDim == dimmed) return;
  dimmed = wantDim;
  lcd.setBrightness(dimmed ? DIM_BRIGHTNESS : BRIGHTNESS);
  ledLastColor = 0xFFFFFFFF;  // fuerza a ledTick a reescribir el color
  Serial.printf("[power] %s\n", dimmed ? "atenuada" : "normal");
}

// ---------------------------------------------------------------- HTTP
static String jsonEscape(const String& s) {
  String o;
  o.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (static_cast<uint8_t>(c) < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", c);
          o += buf;
        } else {
          o += c;
        }
    }
  }
  return o;
}

// Limpia el msg recibido: sin caracteres de control, max MSG_MAX_BYTES sin cortar UTF-8.
static String sanitizeMsg(const String& in) {
  String o;
  for (size_t i = 0; i < in.length(); i++) {
    uint8_t c = static_cast<uint8_t>(in[i]);
    o += (c < 0x20 || c == 0x7F) ? ' ' : static_cast<char>(c);
  }
  o.trim();
  if (o.length() > MSG_MAX_BYTES) {
    size_t cut = MSG_MAX_BYTES;
    while (cut > 0 && (static_cast<uint8_t>(o[cut]) & 0xC0) == 0x80) cut--;
    o.remove(cut);
  }
  return o;
}

static const char* resetReasonName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "poweron";
    case ESP_RST_EXT: return "ext";
    case ESP_RST_SW: return "sw";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "wdt";
    case ESP_RST_DEEPSLEEP: return "deepsleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "sdio";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    default: return "unknown";
  }
}

static String stateJson() {
  String j = "{\"state\":\"";
  j += STATE_NAMES[pet.state];
  j += "\",\"msg\":\"" + jsonEscape(currentText()) + "\"";
  j += ",\"ip\":\"" + WiFi.localIP().toString() + "\"";
  j += ",\"since_update_ms\":" + String(millis() - pet.lastUpdate);
  j += ",\"uptime_ms\":" + String(millis());
  j += ",\"rssi\":" + String(WiFi.RSSI());
  const esp_partition_t* part = esp_ota_get_running_partition();
  j += ",\"partition\":\"" + String(part ? part->label : "?") + "\"";
  j += ",\"ota_pending\":" + String(otaPendingVerify ? "true" : "false");
  j += ",\"build\":\"" __DATE__ " " __TIME__ "\"";
  j += ",\"dimmed\":" + String(dimmed ? "true" : "false");
  j += ",\"boots\":" + String(bootCount);
  j += ",\"reset_reason\":\"" + String(resetReasonName(resetReason)) + "\"";
  j += ",\"heap_free\":" + String(ESP.getFreeHeap());
  j += ",\"heap_min\":" + String(ESP.getMinFreeHeap());
  j += ",\"psram_free\":" + String(ESP.getFreePsram());
  j += ",\"session\":\"" + (shownSession >= 0 ? sessions[shownSession].id : String()) + "\"";
  j += ",\"sessions\":[";
  bool first = true;
  for (int i = 0; i < MAX_SESSIONS; i++) {
    if (!sessions[i].used) continue;
    j += first ? "{" : ",{";
    first = false;
    j += "\"id\":\"" + sessions[i].id + "\",\"state\":\"" + STATE_NAMES[sessions[i].state] + "\"";
    j += ",\"age_ms\":" + String(millis() - sessions[i].updatedAt) + "}";
  }
  j += "]";
  j += "}";
  return j;
}

static void handleState() {
  PetState s;
  if (!server.hasArg("name") || !parseState(server.arg("name"), s)) {
    server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"name debe ser working|connecting|waiting|done|idle|error\"}");
    return;
  }
  Session& ses = sessionFor(sanitizeSessionId(server.arg("session")));
  ses.state = s;
  ses.msg = server.hasArg("msg") ? sanitizeMsg(server.arg("msg")) : String();
  ses.updatedAt = millis();
  pet.lastUpdate = ses.updatedAt;
  pet.ipBanner = false;
  refreshDisplay();
  server.send(200, "application/json", "{\"ok\":true," + stateJson().substring(1));
}

static void handleSessionsClear() {
  for (int i = 0; i < MAX_SESSIONS; i++) sessions[i].used = false;
  refreshDisplay();
  server.send(200, "application/json", "{\"ok\":true," + stateJson().substring(1));
}

static void handleHealth() { server.send(200, "application/json", stateJson()); }

static void handleNotFound();
static void handleWifiOutage();
static void handleHang();

// ---------------------------------------------------------------- /screenshot
// No hay framebuffer: la imagen se reconstruye con fondo + frame actual del sprite (x3) +
// contenido de textSpr. Se envia como BMP 24 bits, de a pocas filas (bloquea el loop ~0.2 s).
static constexpr bool SCREENSHOT_ENABLED = true;
static constexpr int BMP_ROW_BYTES = SCREEN_W * 3;  // 516, ya es multiplo de 4 (sin relleno)
static constexpr int BMP_ROWS_PER_CHUNK = 4;
static_assert(BMP_ROW_BYTES % 4 == 0, "las filas BMP necesitarian relleno");

static inline void put565(uint8_t* p, uint16_t c) {  // RGB565 nativo -> BGR888 (orden BMP)
  uint8_t r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
  p[0] = (b << 3) | (b >> 2);
  p[1] = (g << 2) | (g >> 4);
  p[2] = (r << 3) | (r >> 2);
}

static uint16_t screenPixel(int x, int y, const uint8_t* frame) {
  if (x >= SPR_X && x < SPR_X + SPR_W && y >= SPR_Y && y < SPR_Y + SPR_H) {
    uint8_t idx = frame[((y - SPR_Y) / SCALE) * SPRITE_W + (x - SPR_X) / SCALE];
    return SPRITE_PALETTE[idx < SPRITE_PALETTE_SIZE ? idx : 0];
  }
  if (y >= TEXT_Y && y < TEXT_Y + TEXT_H) return textSpr.readPixel(x, y - TEXT_Y);
  return SPRITE_PALETTE[0];
}

static void handleScreenshot() {
  if (!SCREENSHOT_ENABLED) { handleNotFound(); return; }
  const SpriteAnim& anim = PET_ANIMS[pet.state];
  const uint8_t* frame = anim.frames[pet.frame < anim.count ? pet.frame : 0];
  const uint32_t imgSize = uint32_t(BMP_ROW_BYTES) * SCREEN_H;
  const uint32_t fileSize = 54 + imgSize;

  uint8_t h[54] = {'B', 'M'};
  auto le32 = [&](int off, uint32_t v) { for (int i = 0; i < 4; i++) h[off + i] = (v >> (8 * i)) & 0xFF; };
  le32(2, fileSize);
  le32(10, 54);         // offset de los pixeles
  le32(14, 40);         // BITMAPINFOHEADER
  le32(18, SCREEN_W);
  le32(22, SCREEN_H);   // positivo = filas de abajo hacia arriba
  h[26] = 1;            // planos
  h[28] = 24;           // bits por pixel
  le32(34, imgSize);

  server.sendHeader("Cache-Control", "no-store");
  server.setContentLength(fileSize);
  server.send(200, "image/bmp", "");
  WiFiClient client = server.client();
  client.write(h, sizeof(h));
  static uint8_t buf[BMP_ROW_BYTES * BMP_ROWS_PER_CHUNK];
  int n = 0;
  for (int y = SCREEN_H - 1; y >= 0; y--) {
    uint8_t* p = buf + n * BMP_ROW_BYTES;
    for (int x = 0; x < SCREEN_W; x++, p += 3) put565(p, screenPixel(x, y, frame));
    if (++n == BMP_ROWS_PER_CHUNK || y == 0) {
      if (client.write(buf, n * BMP_ROW_BYTES) == 0) return;  // cliente desconectado
      n = 0;
    }
  }
}

static void handleNotFound() {
  server.send(404, "application/json", "{\"ok\":false,\"error\":\"no encontrado\"}");
}

// ---------------------------------------------------------------- WiFi
static void wifiStartAttempt(uint32_t now) {
  Serial.println("[wifi] conectando...");
  WiFi.disconnect();
  if (outageActive) {
    WiFi.begin("pet-corte-simulado", "no-existe");  // simula router apagado
  } else {
    WiFi.begin(WIFI_SSID, WIFI_PASS);
  }
  netPhase = NET_CONNECTING;
  netPhaseAt = now;
  pet.ipBanner = false;
  setState(PET_CONNECTING, "");
}

static void onWifiUp(uint32_t now) {
  netPhase = NET_UP;
  backoffMs = BACKOFF_MIN_MS;
  wifiLostAt = 0;
  String ip = WiFi.localIP().toString();
  Serial.printf("[wifi] conectado, IP %s\n", ip.c_str());

  MDNS.end();
  if (MDNS.begin("pet")) {
    MDNS.addService("http", "tcp", 80);
    Serial.println("[mdns] http://pet.local");
  } else {
    Serial.println("[mdns] fallo al iniciar");
  }
  if (!serverStarted) {
    server.on("/state", HTTP_ANY, handleState);
    server.on("/health", HTTP_GET, handleHealth);
    server.on("/screenshot", HTTP_GET, handleScreenshot);
    server.on("/sessions/clear", HTTP_POST, handleSessionsClear);
    server.on("/debug/wifi-outage", HTTP_POST, handleWifiOutage);
    server.on("/debug/hang", HTTP_POST, handleHang);
    server.onNotFound(handleNotFound);
#ifdef OTA_PASS
    otaServer.setup(&server, "/update", "pet", OTA_PASS);
#endif
    server.begin();
    serverStarted = true;
  }
  setState(PET_DONE, ip);
  pet.ipBanner = true;
  pet.ipBannerUntil = now + IP_BANNER_MS;
}

static void outageTick(uint32_t now) {
  if (outageStartPending) {  // se aplica en el loop, despues de haber respondido el request
    outageStartPending = false;
    outageActive = true;
    Serial.println("[wifi] corte simulado: inicio");
    WiFi.begin("pet-corte-simulado", "no-existe");
  } else if (outageActive && (int32_t)(now - outageUntil) >= 0) {
    outageActive = false;
    Serial.println("[wifi] corte simulado: fin");
  }
}

static void handleHang() {
#ifdef OTA_PASS
  if (!server.authenticate("pet", OTA_PASS)) { server.requestAuthentication(); return; }
  server.send(200, "application/json", "{\"ok\":true,\"msg\":\"colgando el loop\"}");
  server.client().flush();
  Serial.println("[debug] colgando el loop: el watchdog deberia reiniciar");
  for (;;) delay(100);  // delay cede CPU pero el loop no vuelve: el watchdog del loop salta
#else
  handleNotFound();
#endif
}

static void handleWifiOutage() {
#ifdef OTA_PASS
  if (!server.authenticate("pet", OTA_PASS)) { server.requestAuthentication(); return; }
  long secs = server.hasArg("secs") ? server.arg("secs").toInt() : 0;
  if (secs < 1 || secs > (long)OUTAGE_MAX_S) {
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"secs debe ser 1..600\"}");
    return;
  }
  outageUntil = millis() + secs * 1000UL;
  outageStartPending = true;
  server.send(200, "application/json", "{\"ok\":true,\"secs\":" + String(secs) + "}");
#else
  handleNotFound();
#endif
}

static void netTick(uint32_t now) {
  outageTick(now);
  bool connected = WiFi.status() == WL_CONNECTED;
  switch (netPhase) {
    case NET_CONNECTING:
      if (connected) {
        onWifiUp(now);
      } else if (now - netPhaseAt >= WIFI_ATTEMPT_MS) {
        Serial.printf("[wifi] fallo; reintento en %lus\n", backoffMs / 1000);
        WiFi.disconnect();
        netPhase = NET_BACKOFF;
        netPhaseAt = now;
        lastBackoffText = "";
      }
      break;
    case NET_BACKOFF: {
      uint32_t elapsed = now - netPhaseAt;
      if (elapsed >= backoffMs) {
        backoffMs = min(backoffMs * 2, BACKOFF_MAX_MS);
        wifiStartAttempt(now);
      } else {
        String t = "reintento en " + String((backoffMs - elapsed + 999) / 1000) + "s";
        if (t != lastBackoffText) {  // actualiza la cuenta regresiva 1 vez por segundo
          lastBackoffText = t;
          if (pet.state != PET_ERROR) setState(PET_ERROR, t);
          else { pet.msg = t; pet.redrawText = true; }
        }
      }
      break;
    }
    case NET_UP:
      if (connected) {
        wifiLostAt = 0;
      } else if (wifiLostAt == 0) {
        wifiLostAt = now ? now : 1;
        Serial.println("[wifi] conexion perdida");
      } else if (now - wifiLostAt >= WIFI_LOST_GRACE_MS) {
        wifiStartAttempt(now);
      }
      break;
  }
}

// ---------------------------------------------------------------- OTA
// El core llama a esto en el arranque: true = validar la imagen OTA mas tarde (otaTick).
// extern "C": el core lo declara débil en un archivo .c; sin esto no se reemplaza.
extern "C" bool verifyRollbackLater() { return true; }

static void otaInit() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t st;
  otaPendingVerify = running && esp_ota_get_state_partition(running, &st) == ESP_OK &&
                     st == ESP_OTA_IMG_PENDING_VERIFY;
  // Progreso en pantalla mientras se recibe la imagen (el loop queda bloqueado en la subida).
  Update.onProgress([](size_t done, size_t total) {
    static uint32_t lastDraw = 0;
    uint32_t now = millis();
    feedLoopWDT();  // la subida bloquea el loop varios segundos
    if (now - lastDraw < 250) return;
    lastDraw = now;
    String t = "actualizando " + String(done / 1024) + " KB";
    drawText(t, STATE_COLOR[PET_CONNECTING]);
    pet.redrawText = true;  // al terminar (o fallar) se vuelve a dibujar el texto del estado
  });
}

static void otaTick(uint32_t now) {
  if (!otaPendingVerify) return;
#ifdef OTA_TEST_CRASH  // solo para probar el rollback: reinicia antes de validarse
  if (now > 8000) ESP.restart();
#endif
  if (netPhase == NET_UP && serverStarted && now >= OTA_VALID_AFTER_MS) {
    esp_ota_mark_app_valid_cancel_rollback();
    otaPendingVerify = false;
    Serial.println("[ota] imagen validada");
  } else if (now >= OTA_GIVE_UP_MS) {
    Serial.println("[ota] imagen sin validar: rollback");
    esp_ota_mark_app_invalid_rollback_and_reboot();
  }
}

// ---------------------------------------------------------------- estabilidad
static void stabilityInit() {
  resetReason = esp_reset_reason();
  Preferences prefs;
  if (prefs.begin("pet", false)) {
    bootCount = prefs.getUInt("boots", 0) + 1;
    prefs.putUInt("boots", bootCount);
    prefs.end();
  }
  esp_task_wdt_config_t cfg = {};
  cfg.timeout_ms = LOOP_WDT_MS;
  cfg.idle_core_mask = 1 << 0;  // como el default del core: tambien la tarea idle del CPU0
  cfg.trigger_panic = true;
  esp_task_wdt_reconfigure(&cfg);
  enableLoopWDT();
  Serial.printf("[boot] arranque #%lu, reset=%s\n", (unsigned long)bootCount, resetReasonName(resetReason));
}

// ---------------------------------------------------------------- setup/loop
void setup() {
  Serial.begin(115200);
  // Con USB conectado pero sin monitor abierto, el CDC nativo se llena y cada print
  // bloquea el loop (y con el el servidor HTTP). Con timeout 0 el log se descarta.
  Serial.setTxTimeoutMs(0);
  for (int i = 0; i < SPRITE_PALETTE_SIZE; i++) {
    palSwapped[i] = __builtin_bswap16(SPRITE_PALETTE[i]);
  }

  lcd.init();
  lcd.setRotation(0);
  lcd.fillScreen(SPRITE_PALETTE[0]);
  lcd.setBrightness(BRIGHTNESS);

  textSpr.setColorDepth(16);
  textSpr.createSprite(SCREEN_W, TEXT_H);
  textSpr.setFont(&fonts::efontJA_16);
  textSpr.setTextDatum(middle_center);

  otaInit();
  stabilityInit();

  WiFi.mode(WIFI_STA);
  WiFi.setHostname("pet");
  WiFi.setSleep(false);  // menor latencia en las peticiones HTTP
  WiFi.setAutoReconnect(true);
  wifiStartAttempt(millis());
}

void loop() {
  uint32_t now = millis();
  netTick(now);
  if (serverStarted) server.handleClient();
  stateTimers(now);
  otaTick(now);
  powerTick(now);
  renderTick(now);
  ledTick(now);
  delay(1);  // cede CPU a las tareas de WiFi; no afecta los tiempos de animacion
}
