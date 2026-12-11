// Copia este archivo a include/secrets.h y completa tus datos.
// include/secrets.h esta en .gitignore: nunca lo subas a git.
#pragma once

#define WIFI_SSID "tu-red"
#define WIFI_PASS "tu-password"

// Contraseña para actualizar el firmware por WiFi (POST /update, usuario "pet").
// Si no se define, la OTA queda desactivada.
#define OTA_PASS "cambia-esta-password"
