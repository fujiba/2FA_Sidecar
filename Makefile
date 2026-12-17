FQBN ?= esp32:esp32:adafruit_feather_esp32s3_reversetft
ESP32_URL := https://espressif.github.io/arduino-esp32/package_esp32_index.json
BUILD_DIR := build
BIN := $(BUILD_DIR)/2FA_Sidecar.ino.bin
SRCS := $(wildcard *.ino *.h)

# The port name changes after a reset or replug, so look it up each time.
PORT ?= $(shell arduino-cli board list | awk -v f="$(FQBN)" 'index($$0, f) { print $$1; exit }')

.PHONY: build upload monitor deps check-port clean

build: $(BIN)

$(BIN): $(SRCS) Makefile
	arduino-cli compile --fqbn $(FQBN) --output-dir $(BUILD_DIR) .

upload: check-port $(BIN)
	arduino-cli upload --fqbn $(FQBN) --port $(PORT) --input-dir $(BUILD_DIR) .

monitor: check-port
	arduino-cli monitor --port $(PORT) --config baudrate=115200

check-port:
	@test -n "$(PORT)" || { echo "Board not found. Check the USB cable, or run: make upload PORT=/dev/cu.usbmodemXXXX"; exit 1; }
	@echo "Using port: $(PORT)"

clean:
	rm -rf $(BUILD_DIR)

# Without --no-deps, dependency resolution upgrades the pinned libraries.
deps:
	arduino-cli core update-index --additional-urls $(ESP32_URL)
	arduino-cli core install esp32:esp32@3.3.0 --additional-urls $(ESP32_URL)
	arduino-cli lib update-index
	arduino-cli lib install --no-deps \
		"Adafruit GFX Library@1.12.1" \
		"Adafruit BusIO@1.17.2" \
		"Adafruit ST7735 and ST7789 Library@1.11.0" \
		"MultiButton@1.3.0" \
		"AsyncTCP@1.1.4" \
		"TOTP-RC6236-generator@1.0.0" \
		"Base32-Decode@1.0.1"
