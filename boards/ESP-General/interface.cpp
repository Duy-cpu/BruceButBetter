#include "core/display.h" // drawStatusBar(), requestCompactMenuRedraw()
#include "core/powerSave.h"
#include "core/utils.h"
#include <Wire.h>
#include <driver/rtc_io.h>
#include <interface.h>

/***************************************************************************************
** Function name: _setup_gpio()
** Description:   Initial hardware setup called before tft.init()
***************************************************************************************/
void _setup_gpio() {
    // Start I2C: shared bus for OLED (0x3C) + PN532 (0x24) + Si5351 (0x60)
    Wire.begin(GROVE_SDA, GROVE_SCL);
    Wire.setClock(400000);

    // Hold SPI chip-select pins high to avoid bus contention
    pinMode(CC1101_SS_PIN, OUTPUT);
    digitalWrite(CC1101_SS_PIN, HIGH);
    pinMode(NRF24_SS_PIN, OUTPUT);
    digitalWrite(NRF24_SS_PIN, HIGH);
#ifdef NRF24_2_SS_PIN
    pinMode(NRF24_2_SS_PIN, OUTPUT);
    digitalWrite(NRF24_2_SS_PIN, HIGH);
#endif
    pinMode(NRF24_CE_PIN, OUTPUT);
    digitalWrite(NRF24_CE_PIN, LOW);
#ifdef NRF24_2_CE_PIN
    pinMode(NRF24_2_CE_PIN, OUTPUT);
    digitalWrite(NRF24_2_CE_PIN, LOW);
#endif
    pinMode(SDCARD_CS, OUTPUT);
    digitalWrite(SDCARD_CS, HIGH);

    // Đưa chân TTP223 (GPIO 4) về chế độ GPIO số thông thường và đọc INPUT thường
    rtc_gpio_deinit(static_cast<gpio_num_t>(SEL_BTN));
    pinMode(SEL_BTN, INPUT);

#if UP_BTN >= 0
    rtc_gpio_deinit(static_cast<gpio_num_t>(UP_BTN));
    pinMode(UP_BTN, INPUT_PULLUP);
#endif
#if DW_BTN >= 0
    pinMode(DW_BTN, INPUT_PULLUP);
#endif
#if L_BTN >= 0
    pinMode(L_BTN, INPUT_PULLUP);
#endif
#if R_BTN >= 0
    pinMode(R_BTN, INPUT_PULLUP);
#endif
#if ESC_BTN >= 0
    pinMode(ESC_BTN, INPUT_PULLUP);
#endif

    // Mark CC1101 as the default RF module
    bruceConfigPins.rfModule = CC1101_SPI_MODULE;
    bruceConfigPins.irRx     = RXLED;
}

/***************************************************************************************
** Function name: getBattery()
***************************************************************************************/
int getBattery() { return 0; }

/***************************************************************************************
** Function name: isCharging()
***************************************************************************************/
bool isCharging() { return false; }

/***************************************************************************************
** Function name: _setBrightness()
***************************************************************************************/
void _setBrightness(uint8_t brightval) { (void)brightval; }

/***************************************************************************************
** Function name: InputHandler()
** Description:   1 nút cảm ứng TTP223 (GPIO 4) với 4 cử chỉ:
**                - Bấm 1 cái (< 1s): Lựa / Xuống (NextPress / DownPress)
**                - Bấm đúp (2 cái trong 320ms): Quay lại mục trên (PrevPress / UpPress)
**                - Giữ 1 giây (1.0s - 1.9s rồi thả): Enter (SelPress)
**                - Giữ đủ 2 giây (>= 2.0s): Back ngay lập tức (EscPress)
***************************************************************************************/
void InputHandler(void) {
    static bool lastRawState = false;
    static bool stableState = false;
    static unsigned long lastDebounceTime = 0;

    static unsigned long pressStartTime = 0;
    static bool isHolding = false;
    static bool backTriggered = false;
    static bool suppressTouch = false;

    static uint8_t tapCount = 0;
    static unsigned long lastTapReleaseTime = 0;

    const unsigned long DEBOUNCE_MS = 25;
    const unsigned long DOUBLE_TAP_WINDOW = 320;
    const unsigned long ENTER_HOLD_MS = 1000;
    const unsigned long BACK_HOLD_MS = 2000;

    const uint32_t now = millis();
    bool rawState = (digitalRead(SEL_BTN) == BTN_ACT);

    // Chống nhiễu tín hiệu
    if (rawState != lastRawState) {
        lastDebounceTime = now;
        lastRawState = rawState;
    }

    if ((now - lastDebounceTime) >= DEBOUNCE_MS) {
        if (rawState != stableState) {
            stableState = rawState;

            if (stableState) {
                // --- BẮT ĐẦU CHẠM TAY ---
                if (wakeUpScreen()) {
                    suppressTouch = true;
                    isHolding = false;
                    tapCount = 0;
                    return;
                }
                suppressTouch = false;
                pressStartTime = now;
                isHolding = true;
                backTriggered = false;
            } else {
                // --- THẢ TAY RA ---
                if (suppressTouch) {
                    suppressTouch = false;
                    return;
                }
                if (isHolding) {
                    unsigned long heldDuration = now - pressStartTime;
                    isHolding = false;

                    if (!backTriggered) {
                        if (heldDuration >= ENTER_HOLD_MS) {
                            // Giữ 1s -> ENTER
                            tapCount = 0;
                            SelPress = true;
                            AnyKeyPress = true;
                        } else {
                            // Chạm ngắn -> Đếm số lần chạm
                            tapCount++;
                            if (tapCount == 1) {
                                lastTapReleaseTime = now;
                            } else if (tapCount >= 2) {
                                // Chạm đúp -> QUAY LẠI MỤC TRƯỚC
                                tapCount = 0;
                                PrevPress = true;
                                UpPress = true;
                                PrevPagePress = true;
                                AnyKeyPress = true;
                            }
                        }
                    }
                }
            }
        }
    }

    // Đang giữ đủ 2 giây -> Kích hoạt BACK ngay lập tức
    if (!suppressTouch && isHolding && !backTriggered && (now - pressStartTime >= BACK_HOLD_MS)) {
        backTriggered = true;
        tapCount = 0;
        EscPress = true;
        AnyKeyPress = true;
    }

    // Hết thời gian chờ chạm đúp (320ms) mà chỉ có 1 chạm -> LỰA (Xuống)
    if (!suppressTouch && !isHolding && tapCount == 1 && (now - lastTapReleaseTime >= DOUBLE_TAP_WINDOW)) {
        tapCount = 0;
        NextPress = true;
        DownPress = true;
        NextPagePress = true;
        AnyKeyPress = true;
    }
}

/***************************************************************************************
** Function name: powerOff()
** Description:   Deep sleep, chạm TTP223 (GPIO 4 - mức HIGH) để đánh thức lại
***************************************************************************************/
void powerOff() {
    const gpio_num_t wakePin = static_cast<gpio_num_t>(SEL_BTN);
    tft.fillScreen(TFT_BLACK);
    while (digitalRead(SEL_BTN) == BTN_ACT) delay(10);
    if (esp_sleep_enable_ext0_wakeup(wakePin, 1) != ESP_OK) {
        Serial.println("powerOff: SEL_BTN (GPIO4) cannot be set as wake-up pin");
        requestCompactMenuRedraw();
        return;
    }
    rtc_gpio_pullup_dis(wakePin);
    rtc_gpio_pulldown_en(wakePin);
    esp_deep_sleep_start();
}

/***************************************************************************************
** Function name: checkReboot()
***************************************************************************************/
void checkReboot() {
#if ESC_BTN >= 0
    if (digitalRead(SEL_BTN) != BTN_ACT || digitalRead(ESC_BTN) != BTN_ACT) return;
    uint32_t holdStart = millis();
    int countDown = 0;
    while (digitalRead(SEL_BTN) == BTN_ACT && digitalRead(ESC_BTN) == BTN_ACT) {
        uint32_t elapsed = millis() - holdStart;
        if (elapsed > 500) {
            int step = elapsed / 1000 + 1;
            if (step != countDown) {
                countDown = step;
                tft.setTextSize(1);
                tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
                tft.drawCentreString("OFF IN " + String(4 - countDown) + "...", tftWidth / 2, 10, 1);
            }
        }
        if (elapsed >= 3000) {
            tft.fillScreen(bruceConfig.bgColor);
            while (digitalRead(SEL_BTN) == BTN_ACT || digitalRead(ESC_BTN) == BTN_ACT) delay(10);
            delay(100);
            powerOff();
            return;
        }
        delay(20);
    }
    if (countDown > 0) {
        tft.fillRect(0, 5, tftWidth, 18, bruceConfig.bgColor);
        drawStatusBar();
#if defined(UI_COMPACT) && UI_COMPACT
        requestCompactMenuRedraw();
#endif
    }
#endif
}
