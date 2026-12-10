// Configuracion LovyanGFX para Waveshare ESP32-S3-LCD-1.47B.
// Valores tomados del demo oficial de Waveshare (Arduino/examples/*/Display_ST7789.h):
//   ST7789, 172x320, MOSI=45 SCLK=40 CS=42 DC=41 RST=39 BL=46 (PWM 1 kHz),
//   MISO sin usar, offset X=34 en vertical (MADCTL 0x00), inversion activada.
#pragma once
#define LGFX_USE_V1
#include <LovyanGFX.hpp>

class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789 _panel;
  lgfx::Bus_SPI _bus;
  lgfx::Light_PWM _light;

 public:
  LGFX() {
    {
      auto cfg = _bus.config();
      cfg.spi_host = SPI2_HOST;  // FSPI, igual que el demo
      cfg.spi_mode = 0;
      cfg.freq_write = 40000000;  // el demo usa 80 MHz; empezamos conservadores
      cfg.freq_read = 16000000;
      cfg.spi_3wire = true;  // no hay MISO
      cfg.use_lock = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk = 40;
      cfg.pin_mosi = 45;
      cfg.pin_miso = -1;
      cfg.pin_dc = 41;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs = 42;
      cfg.pin_rst = 39;
      cfg.pin_busy = -1;
      cfg.memory_width = 240;
      cfg.memory_height = 320;
      cfg.panel_width = 172;
      cfg.panel_height = 320;
      cfg.offset_x = 34;
      cfg.offset_y = 0;
      cfg.offset_rotation = 0;
      cfg.readable = false;
      cfg.invert = true;
      cfg.rgb_order = false;
      cfg.dlen_16bit = false;
      cfg.bus_shared = false;
      _panel.config(cfg);
    }
    {
      auto cfg = _light.config();
      cfg.pin_bl = 46;
      cfg.invert = false;
      cfg.freq = 1000;
      cfg.pwm_channel = 7;
      _light.config(cfg);
      _panel.setLight(&_light);
    }
    setPanel(&_panel);
  }
};
