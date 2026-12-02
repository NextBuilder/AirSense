/**
 * AirSense v1.2 — Smart Air Purifier & Air Quality Monitor
 * Author : Kishan Pratap Singh (Next Builder)
 * Board  : ESP32-S3 · 320x240 TFT (TFT_eSPI) · LVGL v9 · Arduino IoT Cloud
 * Dust   : Waveshare Dust Sensor (Sharp GP2Y1010AU0F) — ILED HIGH = LED on, AOUT = sensor / 11
 */

#include <Arduino.h>
#include <TFT_eSPI.h>
#include <lvgl.h>
#include <SPI.h>
#include <Adafruit_BME680.h>
#include <Wire.h>
#include <WiFi.h>
#include <ArduinoIoTCloud.h>
#include <Arduino_ConnectionHandler.h>

// ═══════════════════════════════════════════════════════════════
//  CONFIGURATION
// ═══════════════════════════════════════════════════════════════

const char SSID[] = "YOUR_WIFI_SSID";
const char PASS[] = "YOUR_WIFI_PASSWORD";

const char THING_ID[]     = "YOUR_THING_ID";
const char DEVICE_LOGIN[] = "YOUR_DEVICE_ID";
const char DEVICE_KEY[]   = "YOUR_DEVICE_SECRET_KEY";

#define AIRSENSE_VERSION "1.2"

#define BME_SDA        43
#define BME_SCL        44
#define DUST_ILED_PIN   5
#define DUST_AOUT_PIN   6
#define RELAY_PIN       7

#define RELAY_ON   HIGH
#define RELAY_OFF  LOW

#define DUST_LED_ON          HIGH
#define DUST_LED_OFF         LOW
#define DUST_GAIN            11.0f
#define DUST_ZERO_MV         400.0f
#define DUST_UGM3_PER_MV     0.2f
#define DUST_MAX_UGM3        500.0f
#define DUST_NO_SIGNAL_MV    4.0f
#define DUST_SAMPLES         20
#define DUST_TRIM            4
#define DUST_SAMPLE_US       280
#define DUST_PULSE_US        320
#define DUST_PERIOD_US       10000
#define DUST_FILTER_ALPHA    0.25f

#define AQI_INDIA            1

#define BME_INTERVAL_MS      2000
#define BME_WARMUP_MS        300000UL
#define IAQ_FILTER_ALPHA     0.1f

#define UI_INTERVAL_MS       2000
#define LOG_HEADER_EVERY     15

#ifndef INTER_FONTS_AVAILABLE
  #define inter_bold_32    lv_font_montserrat_28
  #define inter_medium_14  lv_font_montserrat_10
  #define inter_regular_12 lv_font_montserrat_12
  #define inter_regular_16 lv_font_montserrat_14
#endif

// ═══════════════════════════════════════════════════════════════
//  DATA TYPES
// ═══════════════════════════════════════════════════════════════

typedef struct {
  float pm25, temperature, humidity, pressure, iaq, filterLife;
  int   aqi;
  bool  wifiConnected;
  bool  dustValid;
} SensorData;

typedef struct { const char *label; lv_color_t color; } AQIStatus;

typedef struct {
  float cLo, cHi;
  int   iLo, iHi;
  const char *label;
  uint32_t color;
} AQIBand;

// ═══════════════════════════════════════════════════════════════
//  AQI  (PM2.5 based)
// ═══════════════════════════════════════════════════════════════

#if AQI_INDIA
static const AQIBand AQI_BANDS[] = {
  {   0,  30,   0,  50, "Good",         0x00B050 },
  {  31,  60,  51, 100, "Satisfactory", 0x92D050 },
  {  61,  90, 101, 200, "Moderate",     0xFFFF00 },
  {  91, 120, 201, 300, "Poor",         0xFF9900 },
  { 121, 250, 301, 400, "Very Poor",    0xFF0000 },
  { 251, 500, 401, 500, "Severe",       0xC00000 },
};
static float aqiRound(float c) { return floorf(c + 0.5f); }
#else
static const AQIBand AQI_BANDS[] = {
  {   0.0f,   9.0f,   0,  50, "Good",                           0x00E400 },
  {   9.1f,  35.4f,  51, 100, "Moderate",                       0xFFFF00 },
  {  35.5f,  55.4f, 101, 150, "Unhealthy for\nSensitive Groups", 0xFF7E00 },
  {  55.5f, 125.4f, 151, 200, "Unhealthy",                      0xFF0000 },
  { 125.5f, 225.4f, 201, 300, "Very Unhealthy",                 0x8F3F97 },
  { 225.5f, 325.4f, 301, 500, "Hazardous",                      0x7E0023 },
};
static float aqiRound(float c) { return floorf(c * 10.0f) / 10.0f; }
#endif

static const int AQI_BAND_COUNT = sizeof(AQI_BANDS) / sizeof(AQI_BANDS[0]);

static int calcAQI(float pm25) {
  float c = aqiRound(pm25);
  if (c < 0) c = 0;
  for (int i = 0; i < AQI_BAND_COUNT; i++) {
    const AQIBand &b = AQI_BANDS[i];
    if (c <= b.cHi) {
      float lo = c < b.cLo ? b.cLo : c;
      return (int)lroundf((b.iHi - b.iLo) * (lo - b.cLo) / (b.cHi - b.cLo) + b.iLo);
    }
  }
  return 500;
}

static int aqiBandIndex(int aqi) {
  for (int i = 0; i < AQI_BAND_COUNT; i++) if (aqi <= AQI_BANDS[i].iHi) return i;
  return AQI_BAND_COUNT - 1;
}

static AQIStatus getAQIStatus(int aqi) {
  const AQIBand &b = AQI_BANDS[aqiBandIndex(aqi)];
  return { b.label, lv_color_hex(b.color) };
}

// ═══════════════════════════════════════════════════════════════
//  UI THEME & LAYOUT
// ═══════════════════════════════════════════════════════════════

#define CB    lv_color_hex(0x050505)
#define CC    lv_color_hex(0x111111)
#define CD    lv_color_hex(0x232323)
#define CW    lv_color_hex(0xFFFFFF)
#define CG    lv_color_hex(0x00DF50)
#define CGD1  lv_color_hex(0x003D18)
#define CDIM  lv_color_hex(0x757575)
#define CRED  lv_color_hex(0xFF4444)
#define CR    10

#define CSW   96
#define CH    75
#define XL     2
#define XR   222
#define XC   101
#define WC   118
#define Y1     2
#define Y2    80
#define Y3   158

#define AQI_CX  160
#define AQI_CY   86
#define AQI_R   109

#define SCREEN_W 320
#define SCREEN_H 240
#define BUF_SIZE (SCREEN_W * 24)

// ═══════════════════════════════════════════════════════════════
//  DISPLAY & LVGL CORE
// ═══════════════════════════════════════════════════════════════

static lv_color_t buf1[BUF_SIZE];
static lv_color_t buf2[BUF_SIZE];
TFT_eSPI tft = TFT_eSPI();

void lvgl_flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
  tft.startWrite();
  tft.setAddrWindow(a->x1, a->y1, a->x2 - a->x1 + 1, a->y2 - a->y1 + 1);
  tft.pushColors((uint16_t *)px, (a->x2 - a->x1 + 1) * (a->y2 - a->y1 + 1), true);
  tft.endWrite();
  lv_display_flush_ready(d);
}

void IRAM_ATTR lvgl_tick() { lv_tick_inc(1); }

void initDisplay() {
  tft.begin();
  tft.setRotation(1);
  tft.fillScreen(TFT_BLACK);
}

void initLVGL() {
  lv_init();
  lv_display_t *disp = lv_display_create(SCREEN_W, SCREEN_H);
  lv_display_set_buffers(disp, buf1, buf2, sizeof(buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(disp, lvgl_flush_cb);

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  hw_timer_t *tmr = timerBegin(1000000);
  timerAttachInterrupt(tmr, &lvgl_tick);
  timerAlarm(tmr, 1000, true, 0);
#else
  hw_timer_t *tmr = timerBegin(0, 80, true);
  timerAttachInterrupt(tmr, &lvgl_tick, true);
  timerAlarmWrite(tmr, 1000, true);
  timerAlarmEnable(tmr);
#endif
}

// ═══════════════════════════════════════════════════════════════
//  UI WIDGET HANDLES
// ═══════════════════════════════════════════════════════════════

lv_obj_t *ui_glow_arc   = NULL;
lv_obj_t *ui_aqi_arc    = NULL;
lv_obj_t *ui_aqi_value  = NULL;
lv_obj_t *ui_aqi_status = NULL;
lv_obj_t *ui_aqi_label  = NULL;

lv_obj_t *ui_pm25_val   = NULL;
lv_obj_t *ui_temp_val   = NULL;
lv_obj_t *ui_hum_val    = NULL;
lv_obj_t *ui_pres_val   = NULL;
lv_obj_t *ui_iaq_val    = NULL;
lv_obj_t *ui_filter_val = NULL;
lv_obj_t *ui_filter_status_label = NULL;
lv_obj_t *ui_wifi_label = NULL;
lv_obj_t *ui_wifi_dot   = NULL;

// ═══════════════════════════════════════════════════════════════
//  UI BUILDER HELPERS
// ═══════════════════════════════════════════════════════════════

static lv_obj_t *mkCard(lv_obj_t *p, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h) {
  lv_obj_t *c = lv_obj_create(p);
  lv_obj_set_pos(c, x, y);
  lv_obj_set_size(c, w, h);
  lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scrollbar_mode(c, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_style_bg_color(c,     CC,           0);
  lv_obj_set_style_bg_opa(c,       LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(c, CD,           0);
  lv_obj_set_style_border_width(c, 1,            0);
  lv_obj_set_style_border_opa(c,   85,           0);
  lv_obj_set_style_radius(c,       CR,           0);
  lv_obj_set_style_pad_all(c,      0,            0);
  lv_obj_set_style_shadow_color(c, lv_color_hex(0x000000), 0);
  lv_obj_set_style_shadow_width(c, 8,            0);
  lv_obj_set_style_shadow_opa(c,   70,           0);
  return c;
}

static void mkDot(lv_obj_t *c, lv_coord_t cw, lv_color_t col) {
  lv_obj_t *d = lv_obj_create(c);
  lv_obj_set_size(d, 6, 6);
  lv_obj_set_pos(d, cw - 11, 9);
  lv_obj_set_style_bg_color(d,     col,              0);
  lv_obj_set_style_bg_opa(d,       LV_OPA_COVER,     0);
  lv_obj_set_style_radius(d,       LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(d, 0,                0);
  lv_obj_set_style_pad_all(d,      0,                0);
}

static void mkTitle(lv_obj_t *c, const char *t, lv_coord_t x) {
  lv_obj_t *l = lv_label_create(c);
  lv_label_set_text(l, t);
  lv_obj_set_style_text_color(l, CDIM,             0);
  lv_obj_set_style_text_font(l,  &inter_medium_14, 0);
  lv_obj_set_pos(l, x, 11);
}

static lv_obj_t *mkVal(lv_obj_t *c, const char *v, const char *u,
                       const lv_font_t *f, const lv_font_t *unit_font,
                       lv_coord_t vx, lv_coord_t vy, lv_coord_t unit_off_x = 6) {
  lv_obj_t *vl = lv_label_create(c);
  lv_label_set_text(vl, v);
  lv_obj_set_style_text_color(vl, CW, 0);
  lv_obj_set_style_text_font(vl,  f,  0);
  lv_obj_set_pos(vl, vx, vy);

  lv_obj_t *ul = lv_label_create(c);
  lv_label_set_text(ul, u);
  lv_obj_set_style_text_color(ul, CDIM,      0);
  lv_obj_set_style_text_font(ul,  unit_font, 0);
  lv_obj_align_to(ul, vl, LV_ALIGN_OUT_RIGHT_BOTTOM, unit_off_x, -3);
  return vl;
}

static lv_obj_t *metCard(lv_obj_t *p, lv_coord_t x, lv_coord_t y, lv_coord_t w,
                         const char *ttl, const char *val, const char *unit,
                         const lv_font_t *fnt, const lv_font_t *unit_fnt,
                         lv_coord_t vx, lv_coord_t vy, lv_color_t dotCol,
                         lv_coord_t title_x, lv_coord_t unit_off_x = 6) {
  lv_obj_t *c = mkCard(p, x, y, w, CH);
  mkDot(c, w, dotCol);
  mkTitle(c, ttl, title_x);
  return mkVal(c, val, unit, fnt, unit_fnt, vx, vy, unit_off_x);
}

// ═══════════════════════════════════════════════════════════════
//  DASHBOARD
// ═══════════════════════════════════════════════════════════════

static void buildAQI(lv_obj_t *scr, int aqi) {
  AQIStatus st = getAQIStatus(aqi);
  const lv_coord_t cx = AQI_CX, cy = AQI_CY, r = AQI_R;

  ui_glow_arc = lv_arc_create(scr);
  lv_obj_set_size(ui_glow_arc, r + 2, r + 2);
  lv_obj_set_pos(ui_glow_arc, cx - (r + 2) / 2, cy - (r + 2) / 2);
  lv_arc_set_angles(ui_glow_arc,    0, 360);
  lv_arc_set_bg_angles(ui_glow_arc, 0, 360);
  lv_obj_set_style_arc_color(ui_glow_arc, CGD1, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(ui_glow_arc, CGD1, LV_PART_MAIN);
  lv_obj_set_style_arc_width(ui_glow_arc, 10,   LV_PART_INDICATOR);
  lv_obj_set_style_arc_width(ui_glow_arc, 10,   LV_PART_MAIN);
  lv_obj_set_style_arc_opa(ui_glow_arc,   130,  LV_PART_INDICATOR);
  lv_obj_set_style_arc_opa(ui_glow_arc,   130,  LV_PART_MAIN);
  lv_obj_remove_style(ui_glow_arc, NULL, LV_PART_KNOB);
  lv_obj_set_style_bg_opa(ui_glow_arc, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(ui_glow_arc, 0, 0);

  lv_coord_t fi = r - 10;
  lv_obj_t *f = lv_obj_create(scr);
  lv_obj_set_size(f, fi, fi);
  lv_obj_set_pos(f, cx - fi / 2, cy - fi / 2);
  lv_obj_set_style_bg_color(f,     lv_color_hex(0x060606), 0);
  lv_obj_set_style_bg_opa(f,       LV_OPA_COVER,           0);
  lv_obj_set_style_radius(f,       LV_RADIUS_CIRCLE,       0);
  lv_obj_set_style_border_width(f, 0, 0);
  lv_obj_set_style_pad_all(f,      0, 0);
  lv_obj_clear_flag(f, LV_OBJ_FLAG_SCROLLABLE);

  ui_aqi_arc = lv_arc_create(scr);
  lv_obj_set_size(ui_aqi_arc, r, r);
  lv_obj_set_pos(ui_aqi_arc, cx - r / 2, cy - r / 2);
  lv_arc_set_angles(ui_aqi_arc,    0, 360);
  lv_arc_set_bg_angles(ui_aqi_arc, 0, 360);
  lv_obj_set_style_arc_color(ui_aqi_arc, st.color,               LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(ui_aqi_arc, lv_color_hex(0x181818), LV_PART_MAIN);
  lv_obj_set_style_arc_width(ui_aqi_arc, 4, LV_PART_INDICATOR);
  lv_obj_set_style_arc_width(ui_aqi_arc, 4, LV_PART_MAIN);
  lv_obj_remove_style(ui_aqi_arc, NULL, LV_PART_KNOB);
  lv_obj_set_style_bg_opa(ui_aqi_arc, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(ui_aqi_arc, 0, 0);

  ui_aqi_label = lv_label_create(scr);
  lv_label_set_text(ui_aqi_label, "AQI");
  lv_obj_set_style_text_color(ui_aqi_label, CDIM,              0);
  lv_obj_set_style_text_font(ui_aqi_label,  &inter_regular_12, 0);
  lv_obj_set_width(ui_aqi_label, WC);
  lv_obj_set_style_text_align(ui_aqi_label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_pos(ui_aqi_label, XC, cy - 40);

  ui_aqi_value = lv_label_create(scr);
  lv_label_set_text(ui_aqi_value, "--");
  lv_obj_set_style_text_color(ui_aqi_value, CW,             0);
  lv_obj_set_style_text_font(ui_aqi_value,  &inter_bold_32, 0);
  lv_obj_set_width(ui_aqi_value, WC);
  lv_obj_set_style_text_align(ui_aqi_value, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_pos(ui_aqi_value, XC, cy - 21);

  ui_aqi_status = lv_label_create(scr);
  lv_label_set_text(ui_aqi_status, "Warming up");
  lv_obj_set_style_text_color(ui_aqi_status, CDIM,              0);
  lv_obj_set_style_text_font(ui_aqi_status,  &inter_regular_12, 0);
  lv_obj_set_width(ui_aqi_status, WC);
  lv_label_set_long_mode(ui_aqi_status, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(ui_aqi_status, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_pos(ui_aqi_status, XC, cy + 15);
}

static void buildWifi(lv_obj_t *scr, bool conn) {
  lv_obj_t *c = mkCard(scr, XC, Y3, WC, CH);

  ui_wifi_dot = lv_obj_create(c);
  lv_obj_set_size(ui_wifi_dot, 6, 6);
  lv_obj_set_pos(ui_wifi_dot, WC - 13, 9);
  lv_obj_set_style_bg_color(ui_wifi_dot,     conn ? CG : CRED,  0);
  lv_obj_set_style_bg_opa(ui_wifi_dot,       LV_OPA_COVER,     0);
  lv_obj_set_style_radius(ui_wifi_dot,       LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(ui_wifi_dot, 0,                0);
  lv_obj_set_style_pad_all(ui_wifi_dot,      0,                0);

  lv_obj_t *sub = lv_label_create(c);
  lv_label_set_text(sub, "WIFI");
  lv_obj_set_style_text_color(sub, CDIM,             0);
  lv_obj_set_style_text_font(sub,  &inter_medium_14, 0);
  lv_obj_set_pos(sub, 12, 10);

  ui_wifi_label = lv_label_create(c);
  lv_label_set_text(ui_wifi_label, conn ? "CONNECTED" : "OFFLINE");
  lv_obj_set_style_text_color(ui_wifi_label, conn ? CW : CRED, 0);
  lv_obj_set_style_text_font(ui_wifi_label, &inter_regular_12, 0);
  lv_obj_set_pos(ui_wifi_label, 5, 44);
  lv_obj_set_width(ui_wifi_label, WC - 11);
  lv_obj_set_style_text_align(ui_wifi_label, LV_TEXT_ALIGN_CENTER, 0);
}

void createDashboard(const SensorData *d) {
  lv_obj_t *scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, CB,           0);
  lv_obj_set_style_bg_opa(scr,   LV_OPA_COVER, 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  char b[16];

  snprintf(b, sizeof(b), "%.0f", d->pm25);
  ui_pm25_val = metCard(scr, XL, Y1, CSW, "PM2.5", b, "ug/m3",
                        &inter_bold_32, &inter_medium_14, 9, 32, lv_color_hex(0x00DF50), 9, 26);

  snprintf(b, sizeof(b), "%.0f", d->temperature);
  ui_temp_val = metCard(scr, XL, Y2, CSW, "TEMPERATURE", b, "\xC2\xB0""C",
                        &inter_bold_32, &lv_font_montserrat_16, 9, 32, lv_color_hex(0xFFAA33), 4, 26);

  snprintf(b, sizeof(b), "%.0f", d->humidity);
  ui_hum_val = metCard(scr, XL, Y3, CSW, "HUMIDITY", b, "%",
                       &inter_bold_32, &lv_font_montserrat_16, 9, 32, lv_color_hex(0x3399FF), 9, 26);

  snprintf(b, sizeof(b), "%.0f", d->pressure);
  ui_pres_val = metCard(scr, XR, Y1, CSW, "PRESSURE", b, "hPa",
                        &inter_bold_32, &inter_medium_14, 7, 34, lv_color_hex(0x9977FF), 9, 37);

  snprintf(b, sizeof(b), "%.0f", d->iaq);
  ui_iaq_val = metCard(scr, XR, Y2, CSW, "IAQ / GAS", b, "%",
                       &inter_bold_32, &lv_font_montserrat_16, 9, 32, lv_color_hex(0x3399FF), 9);

  snprintf(b, sizeof(b), "%.0f", d->filterLife);
  ui_filter_val = metCard(scr, XR, Y3, CSW, "FILTER LIFE", b, "%",
                          &inter_bold_32, &lv_font_montserrat_16, 9, 32, lv_color_hex(0x00DF50), 9);

  ui_filter_status_label = lv_label_create(lv_obj_get_parent(ui_filter_val));
  lv_label_set_text(ui_filter_status_label, "");
  lv_obj_set_style_text_font(ui_filter_status_label,  &inter_regular_12, 0);
  lv_obj_set_style_text_color(ui_filter_status_label, CRED,              0);
  lv_obj_align_to(ui_filter_status_label, ui_filter_val, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 3);

  buildAQI(scr, d->aqi);
  buildWifi(scr, d->wifiConnected);
}

void updateSensorValues(const SensorData *d) {
  char b[16];
  auto upd = [](lv_obj_t *l, const char *t) { if (l) lv_label_set_text(l, t); };

  if (d->dustValid) snprintf(b, sizeof(b), "%.0f", d->pm25); else strcpy(b, "--");
  upd(ui_pm25_val, b);
  snprintf(b, sizeof(b), "%.0f", d->temperature); upd(ui_temp_val,   b);
  snprintf(b, sizeof(b), "%.0f", d->humidity);    upd(ui_hum_val,    b);
  snprintf(b, sizeof(b), "%.0f", d->pressure);    upd(ui_pres_val,   b);
  snprintf(b, sizeof(b), "%.0f", d->iaq);         upd(ui_iaq_val,    b);
  snprintf(b, sizeof(b), "%.0f", d->filterLife);  upd(ui_filter_val, b);

  const char *filterMsg = "";
  if (d->filterLife <= 10)      filterMsg = "Replace Filter";
  else if (d->filterLife <= 20) filterMsg = "Replace Soon";
  upd(ui_filter_status_label, filterMsg);

  if (d->dustValid) {
    AQIStatus st = getAQIStatus(d->aqi);
    snprintf(b, sizeof(b), "%d", d->aqi);
    upd(ui_aqi_value, b);
    upd(ui_aqi_status, st.label);
    if (ui_aqi_status) lv_obj_set_style_text_color(ui_aqi_status, st.color, 0);
    if (ui_aqi_arc)    lv_obj_set_style_arc_color(ui_aqi_arc, st.color, LV_PART_INDICATOR);
  } else {
    upd(ui_aqi_value, "--");
    upd(ui_aqi_status, "Dust Sensor\nCheck Wiring");
    if (ui_aqi_status) lv_obj_set_style_text_color(ui_aqi_status, CRED, 0);
    if (ui_aqi_arc)    lv_obj_set_style_arc_color(ui_aqi_arc, CRED, LV_PART_INDICATOR);
  }

  upd(ui_wifi_label, d->wifiConnected ? "CONNECTED" : "OFFLINE");
  if (ui_wifi_label) lv_obj_set_style_text_color(ui_wifi_label, d->wifiConnected ? CW : CRED, 0);
  if (ui_wifi_dot)   lv_obj_set_style_bg_color(ui_wifi_dot, d->wifiConnected ? CG : CRED, 0);
}

// ═══════════════════════════════════════════════════════════════
//  UI ANIMATIONS
// ═══════════════════════════════════════════════════════════════

static uint16_t s_glowPhase = 0;
static uint16_t s_wifiPhase = 0;

static uint8_t smoothPulse(uint16_t phase, uint16_t total) {
  uint32_t p = (uint32_t)phase * 512 / total;
  if (p > 255) p = 511 - p;
  uint32_t y = p * p * (767 - 2 * p) / 65536;
  return (uint8_t)(y > 255 ? 255 : y);
}

void bootAnimation() {
  lv_obj_t *scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(0x050505), 0);
  lv_obj_set_style_bg_opa(scr,   LV_OPA_COVER,           0);

  lv_obj_t *glow = lv_arc_create(scr);
  lv_obj_set_size(glow, 120, 120);
  lv_obj_align(glow, LV_ALIGN_CENTER, 0, -10);
  lv_arc_set_bg_angles(glow, 0, 360);
  lv_obj_set_style_arc_color(glow, lv_color_hex(0x003A15), LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(glow, lv_color_hex(0x050505), LV_PART_MAIN);
  lv_obj_set_style_arc_width(glow, 18, LV_PART_INDICATOR);
  lv_obj_set_style_arc_width(glow, 18, LV_PART_MAIN);
  lv_obj_set_style_arc_opa(glow,   0,  LV_PART_INDICATOR);
  lv_obj_remove_style(glow, NULL, LV_PART_KNOB);
  lv_obj_set_style_bg_opa(glow, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(glow, 0, 0);

  lv_obj_t *sweep = lv_arc_create(scr);
  lv_obj_set_size(sweep, 100, 100);
  lv_obj_align(sweep, LV_ALIGN_CENTER, 0, -10);
  lv_arc_set_bg_angles(sweep, 0, 360);
  lv_arc_set_angles(sweep, 0, 0);
  lv_obj_set_style_arc_color(sweep, lv_color_hex(0x00DF50), LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(sweep, lv_color_hex(0x0D0D0D), LV_PART_MAIN);
  lv_obj_set_style_arc_width(sweep, 3, LV_PART_INDICATOR);
  lv_obj_set_style_arc_width(sweep, 3, LV_PART_MAIN);
  lv_obj_remove_style(sweep, NULL, LV_PART_KNOB);
  lv_obj_set_style_bg_opa(sweep, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(sweep, 0, 0);

  for (int a = 0; a <= 360; a += 4) {
    lv_arc_set_angles(sweep, 0, a);
    lv_obj_set_style_arc_opa(glow, (uint8_t)((uint32_t)a * 110 / 360), LV_PART_INDICATOR);
    lv_timer_handler();
    delay(10);
  }
  delay(300);
  for (int op = 255; op >= 0; op -= 8) {
    lv_obj_set_style_arc_opa(sweep, op, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(glow, (uint8_t)(op * 110 / 255), LV_PART_INDICATOR);
    lv_timer_handler();
    delay(8);
  }
  lv_obj_del(sweep);
  lv_obj_del(glow);
  lv_timer_handler();
}

void animateGlow() {
  if (!ui_glow_arc) return;
  if (++s_glowPhase >= 480) s_glowPhase = 0;
  uint8_t pulse = smoothPulse(s_glowPhase, 480);
  lv_obj_set_style_arc_opa(ui_glow_arc, 55 + (uint8_t)((uint32_t)pulse * 145 / 255), LV_PART_INDICATOR);
  lv_obj_set_style_arc_opa(ui_glow_arc, 0, LV_PART_MAIN);
  if (ui_aqi_arc)
    lv_obj_set_style_arc_opa(ui_aqi_arc, 210 + (uint8_t)((uint32_t)pulse * 45 / 255), LV_PART_INDICATOR);
}

void animateWiFi() {
  if (!ui_wifi_dot) return;
  if (++s_wifiPhase >= 90) s_wifiPhase = 0;
  uint8_t pulse = smoothPulse(s_wifiPhase, 90);
  lv_obj_set_style_bg_opa(ui_wifi_dot, 120 + (uint8_t)((uint32_t)pulse * 135 / 255), 0);
}

// ═══════════════════════════════════════════════════════════════
//  DUST SENSOR  (non-blocking, one 0.32 ms pulse every 10 ms)
// ═══════════════════════════════════════════════════════════════

typedef struct {
  uint16_t    samples[DUST_SAMPLES];
  uint8_t     count;
  uint32_t    lastPulseUs;
  float       pinMv;
  float       sensorMv;
  float       ugm3;
  bool        filterReady;
  bool        valid;
  bool        ready;
  uint32_t    errors;
  const char *status;
} DustState;

DustState dust = {};

void dustBegin() {
  pinMode(DUST_ILED_PIN, OUTPUT);
  digitalWrite(DUST_ILED_PIN, DUST_LED_OFF);
  pinMode(DUST_AOUT_PIN, INPUT);
  analogSetPinAttenuation(DUST_AOUT_PIN, ADC_0db);
  analogReadMilliVolts(DUST_AOUT_PIN);
  dust.status = "STARTING";
}

static void dustCompute() {
  for (uint8_t i = 1; i < DUST_SAMPLES; i++) {
    uint16_t v = dust.samples[i];
    uint8_t j = i;
    while (j > 0 && dust.samples[j - 1] > v) { dust.samples[j] = dust.samples[j - 1]; j--; }
    dust.samples[j] = v;
  }
  float sum = 0;
  for (uint8_t i = DUST_TRIM; i < DUST_SAMPLES - DUST_TRIM; i++) sum += dust.samples[i];
  dust.pinMv    = sum / (DUST_SAMPLES - 2 * DUST_TRIM);
  dust.sensorMv = dust.pinMv * DUST_GAIN;
  dust.ready    = true;

  if (dust.pinMv < DUST_NO_SIGNAL_MV) {
    dust.valid       = false;
    dust.filterReady = false;
    dust.status      = "NO SIGNAL";
    dust.errors++;
    return;
  }

  float instant = (dust.sensorMv - DUST_ZERO_MV) * DUST_UGM3_PER_MV;
  if (instant < 0)             instant = 0;
  if (instant > DUST_MAX_UGM3) instant = DUST_MAX_UGM3;

  if (!dust.filterReady) { dust.ugm3 = instant; dust.filterReady = true; }
  else                   { dust.ugm3 += DUST_FILTER_ALPHA * (instant - dust.ugm3); }

  dust.valid  = true;
  dust.status = instant >= DUST_MAX_UGM3 ? "SATURATED" : "OK";
}

void dustPoll() {
  uint32_t start = micros();
  if (start - dust.lastPulseUs < DUST_PERIOD_US) return;
  dust.lastPulseUs = start;

  digitalWrite(DUST_ILED_PIN, DUST_LED_ON);
  while (micros() - start < DUST_SAMPLE_US) {}
  uint32_t mv = analogReadMilliVolts(DUST_AOUT_PIN);
  while (micros() - start < DUST_PULSE_US) {}
  digitalWrite(DUST_ILED_PIN, DUST_LED_OFF);

  dust.samples[dust.count++] = (uint16_t)mv;
  if (dust.count >= DUST_SAMPLES) {
    dustCompute();
    dust.count = 0;
  }
}

// ═══════════════════════════════════════════════════════════════
//  BME680  (non-blocking reads)
// ═══════════════════════════════════════════════════════════════

Adafruit_BME680 bme;
bool     bme680_ok   = false;
bool     bmeBusy     = false;
uint32_t bmeLastMs   = 0;
uint32_t bmeErrors   = 0;
float    gasKOhm     = 0;
float    iaqFiltered = -1;

void bmeBegin() {
  Wire.begin(BME_SDA, BME_SCL);
  bme680_ok = bme.begin();
  if (!bme680_ok) return;
  bme.setTemperatureOversampling(BME680_OS_8X);
  bme.setHumidityOversampling(BME680_OS_2X);
  bme.setPressureOversampling(BME680_OS_4X);
  bme.setIIRFilterSize(BME680_FILTER_SIZE_3);
  bme.setGasHeater(320, 150);
}

void bmePoll(SensorData *d, uint32_t now) {
  if (!bme680_ok) return;

  if (!bmeBusy) {
    if (now - bmeLastMs < BME_INTERVAL_MS) return;
    bmeLastMs = now;
    if (bme.beginReading() == 0) { bmeErrors++; return; }
    bmeBusy = true;
    return;
  }

  if (bme.remainingReadingMillis() != Adafruit_BME680::reading_complete) return;
  bmeBusy = false;
  if (!bme.endReading()) { bmeErrors++; return; }

  d->temperature = bme.temperature;
  d->humidity    = bme.humidity;
  d->pressure    = bme.pressure / 100.0f;
  gasKOhm        = bme.gas_resistance / 1000.0f;

  float iaqPercent = constrain((gasKOhm - 10.0f) * 100.0f / (200.0f - 10.0f), 0.0f, 100.0f);
  if (now < BME_WARMUP_MS) {
    d->iaq = 50;
  } else {
    if (iaqFiltered < 0) iaqFiltered = iaqPercent;
    iaqFiltered += IAQ_FILTER_ALPHA * (iaqPercent - iaqFiltered);
    d->iaq = iaqFiltered;
  }
}

// ═══════════════════════════════════════════════════════════════
//  HEPA FILTER LIFE
// ═══════════════════════════════════════════════════════════════

unsigned long fanRuntimeSeconds = 0;
unsigned long lastFanSecond     = 0;
bool          fanIsOn           = true;

void updateFanRuntime() {
  if (millis() - lastFanSecond >= 1000) {
    lastFanSecond += 1000;
    if (fanIsOn) fanRuntimeSeconds++;
  }
}

float calculateFilterLife() {
  float life = 100.0f - (fanRuntimeSeconds / 360000.0f);
  return life < 0.0f ? 0.0f : life;
}

// ═══════════════════════════════════════════════════════════════
//  ARDUINO IOT CLOUD
// ═══════════════════════════════════════════════════════════════

float DUST;
float Humidity;
float Temperature;
int   AQI;
bool  Power;

void onPowerChange();

WiFiConnectionHandler ArduinoIoTPreferredConnection(SSID, PASS);

void initProperties() {
  ArduinoCloud.setBoardId(DEVICE_LOGIN);
  ArduinoCloud.setSecretDeviceKey(DEVICE_KEY);
  ArduinoCloud.setThingId(THING_ID);

  ArduinoCloud.addProperty(DUST,        Permission::Read).publishOnChange(0.5f);
  ArduinoCloud.addProperty(Humidity,    Permission::Read).publishOnChange(0.1f);
  ArduinoCloud.addProperty(Temperature, Permission::Read).publishOnChange(0.1f);
  ArduinoCloud.addProperty(AQI,         Permission::Read).publishOnChange(1);
  ArduinoCloud.addProperty(Power,       Permission::ReadWrite).onUpdate(onPowerChange).onSync(CLOUD_WINS);
}

void onPowerChange() {
  fanIsOn = Power;
  digitalWrite(RELAY_PIN, fanIsOn ? RELAY_ON : RELAY_OFF);
}

// ═══════════════════════════════════════════════════════════════
//  SERIAL MONITOR
// ═══════════════════════════════════════════════════════════════

static const char *LINE = "==============================================================================================================";
static const char *RULE = "---------+--------+-----+--------------+--------+-------+--------+-------+--------+-------------------+-----------+--------";

void logBanner() {
  Serial.println();
  Serial.println(LINE);
  Serial.printf ("   AirSense v%s  -  Smart Air Purifier & Air Quality Monitor\n", AIRSENSE_VERSION);
  Serial.printf ("   AQI standard: %s   |   Dust zero: %.0f mV   |   Gain: x%.0f\n",
                 AQI_INDIA ? "India (CPCB NAQI)" : "US EPA (2024)", DUST_ZERO_MV, DUST_GAIN);
  Serial.println(LINE);
}

void logStep(bool ok, const char *msg) {
  Serial.printf("   %s  %s\n", ok ? "[ OK ]" : "[FAIL]", msg);
}

void logHeader() {
  Serial.println();
  Serial.println("  Time    |  PM2.5 | AQI | Category     | Temp C | Hum % |  hPa   | IAQ % | Filter | Dust pin / sensor | Dust      | Cloud");
  Serial.println(RULE);
}

void logRow(const SensorData *d) {
  static uint32_t rows = 0;
  if (rows++ % LOG_HEADER_EVERY == 0) logHeader();

  char cat[16];
  if (d->dustValid) {
    const char *src = AQI_BANDS[aqiBandIndex(d->aqi)].label;
    uint8_t n = 0;
    for (; src[n] && n < sizeof(cat) - 1; n++) cat[n] = src[n] == '\n' ? ' ' : src[n];
    cat[n] = '\0';
  } else {
    strcpy(cat, "--");
  }

  uint32_t s = millis() / 1000;
  Serial.printf("  %02lu:%02lu:%02lu| %6.1f | %3d | %-12.12s | %6.1f | %5.1f | %6.1f | %5.1f | %5.1f%% |  %4.0f / %5.0f mV | %-9.9s | %s\n",
                (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60),
                d->pm25, d->dustValid ? d->aqi : 0, cat,
                d->temperature, d->humidity, d->pressure, d->iaq, d->filterLife,
                dust.pinMv, dust.sensorMv, dust.status,
                ArduinoCloud.connected() ? "ONLINE" : (d->wifiConnected ? "WIFI" : "OFF"));

  if (dust.ready && !dust.valid)
    Serial.println("   [WARN] Dust sensor: no signal on AOUT - check VCC / GND / AOUT -> GPIO6 / ILED -> GPIO5");
}

// ═══════════════════════════════════════════════════════════════
//  MAIN
// ═══════════════════════════════════════════════════════════════

SensorData g_data = {
  .pm25 = 0, .temperature = 0, .humidity = 0, .pressure = 0,
  .iaq = 50, .filterLife = 100, .aqi = 0,
  .wifiConnected = false, .dustValid = false
};

uint32_t tUi = 0, tAnim = 0;

void setup() {
  Serial.begin(115200);
  delay(300);
  logBanner();

  initDisplay();
  tft.fillScreen(TFT_RED);
  delay(1500);
  tft.fillScreen(TFT_BLACK);
  logStep(true, "Display self-test");

  bmeBegin();
  logStep(bme680_ok, bme680_ok ? "BME680 ready (gas warm-up 5 min)" : "BME680 not found on SDA 43 / SCL 44");

  dustBegin();
  logStep(true, "Dust sensor ready (ILED GPIO5, AOUT GPIO6)");

  pinMode(RELAY_PIN, OUTPUT);
  Power = true;
  onPowerChange();
  logStep(true, "Fan relay ON");

  initLVGL();
  bootAnimation();
  createDashboard(&g_data);
  logStep(true, "Dashboard UI ready");

  initProperties();
  ArduinoCloud.begin(ArduinoIoTPreferredConnection);
  setDebugMessageLevel(2);
  ArduinoCloud.printDebugInfo();
  logStep(true, "Arduino IoT Cloud started");

  Serial.println(LINE);
}

void loop() {
  uint32_t now = millis();

  dustPoll();
  ArduinoCloud.update();
  dustPoll();
  lv_timer_handler();
  dustPoll();
  bmePoll(&g_data, now);

  updateFanRuntime();

  if (now - tAnim >= 16) {
    tAnim = now;
    animateGlow();
    animateWiFi();
  }

  if (now - tUi >= UI_INTERVAL_MS) {
    tUi = now;

    g_data.filterLife    = calculateFilterLife();
    g_data.wifiConnected = WiFi.status() == WL_CONNECTED;
    g_data.dustValid     = dust.valid;
    if (dust.valid) {
      g_data.pm25 = dust.ugm3;
      g_data.aqi  = calcAQI(dust.ugm3);
    }

    updateSensorValues(&g_data);
    logRow(&g_data);

    Temperature = g_data.temperature;
    Humidity    = g_data.humidity;
    if (dust.valid) {
      DUST = g_data.pm25;
      AQI  = g_data.aqi;
    }
  }

  delay(2);
}
