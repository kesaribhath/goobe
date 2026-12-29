# DualScreen Studio — ESP32-S3 + 4.2" E-Paper (Rev 6)

PlatformIO / Arduino-compatible firmware for **ES3C28P**, **4.2" HINK-E042A13-A0 (Driver V1.5)**, **4-Key AD Button Strip**, and **onboard MicroSD card**.

## Configuration
- **Driver V1.5 switch SW1:** `0.47 Ω` (right position) · Leave **CS2** & **BUSY** empty
- **Wiring Mode:** Zero-Solder (P3 + I2C + 1-to-2 splitters + UART TX0/RX0 + 4-Key AD + onboard MicroSD FREE!)
- **Panel Variant:** Black / White (GxEPD2_420)
- **BLE Keyboard:** Enabled (NimBLE, BLE 4.0/5.0 ONLY)

## MicroSD Card Setup (FAT32)
Create these folders (the firmware also auto-creates them on first boot):
- `/books/` — drop `.epub`, `.txt`, or `.pdf` books here
- `/journal/` — auto-saves `entry.txt`
- `/wallpapers/` — optional 1-bit or 24-bit uncompressed `.bmp` (400×300) for Home background
- `/screensavers/` — optional 1-bit or 24-bit uncompressed `.bmp` (400×300) for Sleep screen

## Bluetooth Classic Note
The ESP32-S3 chip only includes **BLE 4.0/5.0** hardware (no Bluetooth Classic BR/EDR radio).
- Classic-only keyboards cannot pair wirelessly.
- Test typing right away over **USB-C Serial** (115200 baud) — anything typed goes straight into the **Journal** app and saves to MicroSD!
- Check whether your **Rii i4** (`Fn + Sun`) advertises BLE with the free *nRF Connect* phone app.

## Free GitHub Actions Build
1. Upload all files (including `.github/workflows/build.yml`, `platformio.ini`, `src/main.cpp`) to a GitHub repo.
2. Open **Actions → Build ESP32-S3 Firmware → Run workflow**.
3. Download **`es3c28p-eink-firmware`** and extract `merged_firmware_0x0.bin`.

*(Want `.ino` for Arduino IDE? Just copy `src/main.cpp` into `DualScreen/DualScreen.ino` and install LovyanGFX, GxEPD2, Adafruit GFX, and NimBLE-Arduino.)*

## Flash with Espressif Flash Download Tool
- **ESP32-S3** · **Develop** · **UART**
- Row 1 ticked: `merged_firmware_0x0.bin` at **`0x0`**
- **SPI SPEED:** `80MHz` · **SPI MODE:** `DIO` · **DoNotChgBin:** Unchecked · **BAUD:** `921600`
- Hold **BOOT** → Tap **RESET** → Release **BOOT** → **ERASE** once → **START** → **RESET**
