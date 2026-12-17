// 2FA Sidecar
// Matt Perkins & fujiba - Copyright (C) 2024-2025
// Spawned out of the need to often type a lot of two factor authentication
// but still have some security while remaning mostly isolated from the host
// system. See github for 3D models and wiring diagram.
/*

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <https://www.gnu.org/licenses/>.

*/
// --- CHOOSE DEVICE MODE ---
#define MODE_5_KEY 5
#define MODE_2_KEY 2
// Set to MODE_5_KEY or MODE_2_KEY
#define DEVICE_MODE MODE_2_KEY
// --------------------------

// --- DEBUG LOGGING for Arduino IDE ---
// Uncomment the line below to enable serial debug logging.
// Comment it out to disable.
#define DEBUG_LOG_ENABLED

#define NUM_KEYS DEVICE_MODE

// Change for your country.
#define NTP_SERVER "ntp.jst.mfeed.ad.jp"
#define TZ "JST-9"

const char* mainver = "1.60";  // Version updated

#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <Arduino.h>
#include <PinButton.h>
#include <Preferences.h>
#include <SPI.h>
#include <USB.h>
#include <USBHIDKeyboard.h>

#include <string>

#include "Fonts/FreeMono12pt7b.h"
#include "Fonts/FreeSans12pt7b.h"
#include "Fonts/FreeSans9pt7b.h"
#ifdef ESP32
#include <AsyncTCP.h>
#include <WiFi.h>
#endif
#include <ArduinoOTA.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <lwip/apps/sntp.h>

#include <TOTP-RC6236-generator.hpp>

#include "debug_log.h"

USBHIDKeyboard Keyboard;

const int NUM_BANKS = 3;
int current_bank = 0;

// Existing key buttons (maintaining PinButton)
PinButton key1(5);
PinButton key2(6);
#if NUM_KEYS == 5
PinButton key3(9);
PinButton key4(10);
PinButton key5(11);
#endif

// Direct control variables for bank switching buttons
bool prev_d0_state = HIGH;  // D0 initial state is HIGH (pull-up)
bool prev_d1_state = LOW;   // D1 initial state is LOW (pull-down)
bool prev_d2_state = LOW;   // D2 initial state is LOW (pull-down)
unsigned long last_d0_change = 0;
unsigned long last_d1_change = 0;
unsigned long last_d2_change = 0;
const unsigned long DEBOUNCE_DELAY = 50;
bool bank_buttons_initialized = false;

int bargraph_pos;
int updateotp;
long time_x;
int sline = 0;
int pinno = 0;
String in_pin;
int pindelay = 3000;

WebServer server(80);

String ssid = "Key-Sidecar";
String password;
String pin;

String tfa_name[NUM_BANKS][NUM_KEYS];
String tfa_seed[NUM_BANKS][NUM_KEYS];
// Kept apart from tfa_seed so switching a key's type never types a TOTP seed.
String tfa_macro[NUM_BANKS][NUM_KEYS];
// Anything but "macro" (including unset) is TOTP, for older configs.
String tfa_type[NUM_BANKS][NUM_KEYS];
bool tfa_enter[NUM_BANKS][NUM_KEYS];

Adafruit_ST7789 tft = Adafruit_ST7789(TFT_CS, TFT_DC, TFT_RST);
Preferences preferences;

bool isMacroKey(int bank, int key) { return tfa_type[bank][key] == "macro"; }

// Function for direct button control (different detection method for each pin)
bool checkButtonPress(int pin, bool& prev_state, unsigned long& last_change) {
  bool current_state = digitalRead(pin);
  unsigned long current_time = millis();

  // If the state has changed
  if (current_state != prev_state &&
      (current_time - last_change > DEBOUNCE_DELAY)) {
    last_change = current_time;

    bool button_pressed = false;

    if (pin == 0) {
      // D0 is pull-up: button press on HIGH to LOW change
      button_pressed = (prev_state == HIGH && current_state == LOW);
    } else {
      // D1, D2 are pull-down: button press on LOW to HIGH change
      button_pressed = (prev_state == LOW && current_state == HIGH);
    }

    prev_state = current_state;

    if (button_pressed) {
      D_PRINTF("Button on pin %d pressed!\n", pin);
      return true;
    }
  }

  return false;
}

void initializeBankButtons() {
  D_PRINTLN("Initializing bank buttons...");

  // For debugging: check pin states
  D_PRINTLN("--- Pin states before initialization ---");
  pinMode(0, INPUT);
  pinMode(1, INPUT);
  pinMode(2, INPUT);
  D_PRINTF("D0 (floating): %d\n", digitalRead(0));
  D_PRINTF("D1 (floating): %d\n", digitalRead(1));
  D_PRINTF("D2 (floating): %d\n", digitalRead(2));

  // Set pin modes (according to hardware wiring)
  pinMode(0, INPUT_PULLUP);    // D0 is pull-up
  pinMode(1, INPUT_PULLDOWN);  // D1 is pull-down
  pinMode(2, INPUT_PULLDOWN);  // D2 is pull-down

  // Wait a bit for the pins to stabilize
  delay(100);

  // Read and record the initial states
  prev_d0_state = digitalRead(0);
  prev_d1_state = digitalRead(1);
  prev_d2_state = digitalRead(2);

  D_PRINTF("Initial states - D0: %d, D1: %d, D2: %d\n", prev_d0_state,
           prev_d1_state, prev_d2_state);

  // Initialize the change timestamps
  last_d0_change = millis();
  last_d1_change = millis();
  last_d2_change = millis();

  bank_buttons_initialized = true;
  D_PRINTLN("Bank buttons initialized successfully.");
}

void setup() {
  D_BEGIN(115200);
  D_PRINTLN("2FA Sidecar Booting...");

  pinMode(TFT_BACKLITE, OUTPUT);
  digitalWrite(TFT_BACKLITE, HIGH);
  pinMode(TFT_I2C_POWER, OUTPUT);
  digitalWrite(TFT_I2C_POWER, HIGH);

  delay(250);
  D_PRINTLN("TFT Power ON");

  pinMode(TFT_RST, OUTPUT);
  digitalWrite(TFT_RST, LOW);
  delay(10);
  digitalWrite(TFT_RST, HIGH);
  delay(10);
  D_PRINTLN("Manual TFT Reset performed.");

  tft.init(135, 240);
  D_PRINTLN("TFT Initialized");

  tft.setRotation(3);
  tft.fillScreen(ST77XX_BLACK);
  tft.setFont(&FreeSans9pt7b);

  tft.setCursor(0, 0);
  tft.setTextColor(ST77XX_WHITE);
  tft.setTextWrap(true);
  tft.printf("\n2FA-Sidecar Ver %s\nBy Matt Perkins & fujiba\n", mainver);
  tft.printf("Press K1 to enter config/test\n");
  D_PRINTLN("Boot screen displayed. Waiting for K1 press...");

  int lcount = 0;
  while (lcount < 140) {
    key1.update();
    if (key1.isClick()) {
      D_PRINTLN("K1 pressed, entering setup_test()...");
      setup_test();
      ESP.restart();
    }
    tft.printf(".");
    delay(10);
    lcount++;
  }

  D_PRINTLN("Continuing to normal boot...");
  tft.setFont(&FreeSans9pt7b);
  tft.fillScreen(ST77XX_BLACK);
  tft.setTextColor(ST77XX_WHITE);
  tft.setCursor(1, 15);
  tft.printf("2FA-Sidecar V%s - startup\n", mainver);

  preferences.begin("2FA_Sidecar", false);
  ssid = preferences.getString("ssid", "");
  password = preferences.getString("password", "");
  pin = preferences.getString("pin", "");
  D_PRINTLN("Preferences loaded.");

  for (int b = 0; b < NUM_BANKS; b++) {
    for (int k = 0; k < NUM_KEYS; k++) {
      String name_key = "tfa_name_" + String(b) + "_" + String(k);
      String seed_key = "tfa_seed_" + String(b) + "_" + String(k);
      String type_key = "tfa_type_" + String(b) + "_" + String(k);
      String enter_key = "tfa_enter_" + String(b) + "_" + String(k);
      String macro_key = "tfa_mtxt_" + String(b) + "_" + String(k);
      tfa_name[b][k] = preferences.getString(name_key.c_str(), "");
      tfa_seed[b][k] = preferences.getString(seed_key.c_str(), "");
      tfa_type[b][k] = preferences.getString(type_key.c_str(), "totp");
      tfa_enter[b][k] = preferences.getString(enter_key.c_str(), "0") == "1";
      tfa_macro[b][k] = preferences.getString(macro_key.c_str(), "");
    }
  }
  D_PRINTLN("All bank settings loaded.");

  WiFi.begin(ssid, password);
  D_PRINT("Connecting to WiFi...");
  sline = 0;
  while (WiFi.status() != WL_CONNECTED) {
    delay(1000);
    D_PRINT(".");
    tft.printf("Establishing WiFi\n");
    sline = sline + 1;
    if (sline > 4) {
      tft.fillScreen(ST77XX_BLACK);
      tft.setTextColor(ST77XX_WHITE);
      tft.setCursor(3, 5);
      sline = 0;
    }
  }
  D_PRINTLN(" Connected!");
  tft.print("IP: ");
  tft.println(WiFi.localIP());
  tft.print("Wifi: ");
  tft.print(WiFi.RSSI());

  configTzTime(TZ, NTP_SERVER);
  tft.println();
  tft.printf("NTP started:%s", TZ);
  time_t t = time(NULL);
  tft.printf(":%lld", t);
  tft.println();
  D_PRINTLN("NTP configured.");

  const char* npin = pin.c_str();
  if (strlen(npin) > 3) {
    D_PRINTLN("PIN is set, waiting for input.");
    tft.setCursor(25, 25);
    tft.setFont(&FreeSans12pt7b);
    tft.fillScreen(ST77XX_BLACK);
    tft.setTextColor(ST77XX_YELLOW);
    tft.print("PIN?");

    while (1) {
      key1.update();
      key2.update();
#if NUM_KEYS == 5
      key3.update();
      key4.update();
      key5.update();
#endif

      if (key1.isClick()) {
        pinno++;
        in_pin += "1";
        tft.print("*");
      }
      if (key2.isClick()) {
        pinno++;
        in_pin += "2";
        tft.print("*");
      }
#if NUM_KEYS == 5
      if (key3.isClick()) {
        pinno++;
        in_pin += "3";
        tft.print("*");
      }
      if (key4.isClick()) {
        pinno++;
        in_pin += "4";
        tft.print("*");
      }
      if (key5.isClick()) {
        pinno++;
        in_pin += "5";
        tft.print("*");
      }
#endif

      if (pinno == 4) {
        if (in_pin == npin) {
          D_PRINTLN("PIN correct.");
          tft.println();
          tft.println("Correct.");
          break;
        } else {
          D_PRINTLN("PIN incorrect, restarting.");
          tft.println();
          tft.print("Incorrect!");
          delay(pindelay);
          ESP.restart();
        }
      }
    }
  }

  tft.setTextColor(ST77XX_WHITE);
  tft.setFont(&FreeSans9pt7b);
  tft.println("Iniz USB keybaord\n");
  Keyboard.begin();
  USB.begin();
  delay(2000);

  // Initialize bank switching buttons here
  initializeBankButtons();
  pinMode(LED_BUILTIN, OUTPUT);

  tft.fillScreen(ST77XX_BLACK);
  tft.setTextColor(ST77XX_WHITE);
  updateotp = 1;
  D_PRINTLN("Setup complete, entering loop().");
}

void loop() {
  // Update existing key buttons (maintaining PinButton)
  key1.update();
  key2.update();
#if NUM_KEYS == 5
  key3.update();
  key4.update();
  key5.update();
#endif

  // Direct control of bank switching buttons
  bool bank_changed = false;
  if (bank_buttons_initialized) {
    if (checkButtonPress(0, prev_d0_state, last_d0_change) &&
        current_bank != 0) {
      current_bank = 0;
      bank_changed = true;
      D_PRINTLN("Bank 1 Selected");
    }
    if (checkButtonPress(1, prev_d1_state, last_d1_change) &&
        current_bank != 1) {
      current_bank = 1;
      bank_changed = true;
      D_PRINTLN("Bank 2 Selected");
    }
    if (checkButtonPress(2, prev_d2_state, last_d2_change) &&
        current_bank != 2) {
      current_bank = 2;
      bank_changed = true;
      D_PRINTLN("Bank 3 Selected");
    }
  }

  if (bank_changed) {
    updateotp = 1;
  }

  time_t t = time(NULL);
  if (t < 1000000) {
    delay(100);
    return;
  };

  static time_t last_t = 0;
  if (t != last_t) {
    last_t = t;

    bargraph_pos = (t % 30);
    bargraph_pos = map(bargraph_pos, 0, 29, 0, 230);

    tft.fillRect(0, 122, 240, 6, ST77XX_BLACK);
    tft.fillRect(5, 125, bargraph_pos, 3,
                 bargraph_pos < 200 ? ST77XX_GREEN : ST77XX_RED);

    if ((t % 30) == 0) {
      updateotp = 1;
    }
  }

  static bool first_run = true;
  if (updateotp == 1) {
    updateotp = 0;

    bool full_redraw = bank_changed || first_run;

    if (full_redraw) {
      first_run = false;
      tft.fillScreen(ST77XX_BLACK);
      tft.setCursor(3, 17);
      tft.setTextColor(ST77XX_CYAN);
      tft.setFont(&FreeSans9pt7b);
      tft.printf("Bank %d", current_bank + 1);
    }

    for (int i = 0; i < NUM_KEYS; i++) {
      int y_pos = 40 + (i * 20);
      if (isMacroKey(current_bank, i)) {
        // Static content: draw only on a full redraw.
        if (full_redraw) {
          tft.setCursor(3, y_pos);
          tft.setTextColor(ST77XX_GREEN);
          tft.setFont(&FreeSans12pt7b);
          tft.print(tfa_name[current_bank][i].length() > 0
                        ? tfa_name[current_bank][i]
                        : String("MACRO"));
          tft.setCursor(140, y_pos);
          tft.setTextColor(ST77XX_WHITE);
          tft.setFont(&FreeSans9pt7b);
          tft.print("MACRO");
        }
        continue;
      }
      if (String* otp = TOTP::currentOTP(tfa_seed[current_bank][i])) {
        if (tfa_name[current_bank][i].length() > 0) {
          if (full_redraw) {
            tft.setCursor(3, y_pos);
            tft.setTextColor(ST77XX_RED);
            tft.setFont(&FreeSans12pt7b);
            tft.print(tfa_name[current_bank][i]);
          }

          tft.fillRect(140, y_pos - 15, 100, 20, ST77XX_BLACK);
          tft.setCursor(140, y_pos);
          tft.setTextColor(ST77XX_YELLOW);
          tft.setFont(&FreeMono12pt7b);
          tft.println(*otp);
        }
      } else {
        if (current_bank == 0 && i == 0 && tfa_seed[0][0].length() == 0) {
          tft.setCursor(3, 40);
          tft.setTextColor(ST77XX_RED);
          tft.setFont(&FreeSans12pt7b);
          tft.print("NO VALID CONFIG");
          delay(10000);
          ESP.restart();
        }
        if (full_redraw) {
          tft.setCursor(3, y_pos);
          tft.setTextColor(ST77XX_RED);
          tft.setFont(&FreeSans12pt7b);
          tft.print("UNSET");
        }
      }
    }
  }

  auto sendMacro = [&](int key_index) {
    const String& text = tfa_macro[current_bank][key_index];
    if (text.length() == 0) return;
    digitalWrite(LED_BUILTIN, HIGH);
    // USBHIDKeyboard::press() treats bytes >= 0x80 as modifiers or raw
    // keycodes (UTF-8 byte 0xB0 becomes Enter), so send ASCII only.
    for (unsigned int i = 0; i < text.length(); i++) {
      uint8_t c = (uint8_t)text[i];
      if (c < 0x80) Keyboard.write(c);
    }
    if (tfa_enter[current_bank][key_index]) {
      Keyboard.write(KEY_RETURN);
    }
    digitalWrite(LED_BUILTIN, LOW);
  };

  auto sendOTP = [&](int key_index) {
    String* otp = TOTP::currentOTP(tfa_seed[current_bank][key_index]);
    if (otp && tfa_seed[current_bank][key_index].length() > 0) {
      digitalWrite(LED_BUILTIN, HIGH);
      Keyboard.println(*otp);
      digitalWrite(LED_BUILTIN, LOW);
    }
  };

  auto sendKey = [&](int key_index) {
    if (isMacroKey(current_bank, key_index)) {
      sendMacro(key_index);
    } else {
      sendOTP(key_index);
    }
  };

  if (key1.isClick()) sendKey(0);
  if (key2.isClick()) sendKey(1);
#if NUM_KEYS == 5
  if (key3.isClick()) sendKey(2);
  if (key4.isClick()) sendKey(3);
  // isClick() fires on press, so a long press (reboot) would also send.
  // isSingleClick() tells them apart, at the cost of ~250 ms delay.
  if (key5.isSingleClick()) sendKey(4);
  if (key5.isLongClick()) ESP.restart();
#endif

  delay(10);
}