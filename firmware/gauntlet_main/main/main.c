// AI Gauntlet - main controller.
//
//  Voice:    hold the TALK gem (or the physical button on GPIO16) -> mic records -> ElevenLabs Scribe (speech-to-text)
//            -> Claude -> reply shown on the round AMOLED + spoken by ElevenLabs TTS.
//  PC mode:  the USB button on screen toggles it. The gauntlet then drives another computer
//            through the ESP32-S3 PC dongle plugged into it (ESP-NOW) and/or Bluetooth:
//            the round screen is a trackpad (drag / tap = click / hold = right click),
//            holding the gem DICTATES (speech is typed into the PC), and the keyboard
//            button types Claude's last reply. AIR turns on the air mouse: turning /
//            tilting the hand moves the pointer (QMI8658 IMU); long-press AIR to recalibrate.
//  Optional: a USB keyboard/mouse receiver on the gauntlet (GAUNTLET_ENABLE_USB_HOST):
//            typing + Enter asks Claude, Esc = new chat, F1 = PC mode, F2 = type reply,
//            F3 = say it again; in PC mode the keyboard/mouse pass through to the PC.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "audio.h"
#include "ble_hid.h"
#include "claude.h"
#include "elevenlabs.h"
#include "esp_log.h"
#include "gpio_ext.h"
#include "imu_mouse.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net.h"
#include "nvs_flash.h"
#include "pc_link.h"
#include "ui.h"
#include "usb_input.h"

static const char *TAG = "gauntlet";

QueueHandle_t g_app_events;
volatile bool g_bridge_mode;

static app_state_t s_state = ST_IDLE;
static char s_typed[512];
static size_t s_typed_len;
static char *s_last_reply;

static void set_state(app_state_t st, const char *status)
{
    s_state = st;
    ui_set_state(st, status);
    // mirror the state on the optional header LED (GPIO17)
    gpio_ext_led(st == ST_LISTENING ? LED_ON :
                 (st == ST_TRANSCRIBING || st == ST_THINKING) ? LED_BLINK_FAST :
                 st == ST_SPEAKING ? LED_BLINK_SLOW : LED_OFF);
}

static void refresh_indicators(void)
{
    ui_set_indicators(net_wifi_connected(), ble_hid_connected(), pc_link_dongle_linked(),
                      GAUNTLET_ENABLE_USB_HOST && usb_input_keyboard_present());
}

static void idle_status(void)
{
    set_state(ST_IDLE, g_bridge_mode ? (pc_link_connected() ? "PC mode - hold gem to dictate" : "PC mode - no dongle/PC yet")
                                     : "Hold to talk");
}

// Send text to Claude, show + speak the answer.
static void ask_and_answer(const char *question)
{
    if (!net_wifi_connected()) {
        set_state(ST_ERROR, "No Wi-Fi");
        audio_beep(300, 150);
        return;
    }
    char shown[600];
    snprintf(shown, sizeof(shown), "\"%s\"", question);
    ui_set_text(shown);
    set_state(ST_THINKING, "Thinking...");

    const char *err = NULL;
    char *reply = claude_ask(question, NULL, 0, &err);
    if (!reply) {
        set_state(ST_ERROR, err ? err : "Claude error");
        audio_beep(300, 150);
        return;
    }
    free(s_last_reply);
    s_last_reply = reply;
    ui_set_text(reply);
    set_state(ST_SPEAKING, "Speaking...");
    if (!eleven_speak(reply)) {
        set_state(ST_ERROR, "Voice unavailable");
        vTaskDelay(pdMS_TO_TICKS(1200));
    }
    idle_status();
}

static void handle_voice_turn(void)
{
    size_t samples = 0;
    const int16_t *pcm = audio_record_stop(&samples);
    if (samples < AUDIO_RATE / 3) {
        idle_status();
        return;
    }
    set_state(ST_TRANSCRIBING, "Listening back...");
    char *text = eleven_transcribe(pcm, samples);
    if (!text) {
        set_state(ST_ERROR, "Didn't catch that");
        vTaskDelay(pdMS_TO_TICKS(1000));
        idle_status();
        return;
    }
    ESP_LOGI(TAG, "heard: %s", text);
    if (g_bridge_mode) {
        // dictation: type what was said straight into the PC
        if (pc_link_connected()) {
            set_state(ST_SPEAKING, "Typing...");
            pc_link_type(text);
            pc_link_type(" ");
        } else {
            set_state(ST_ERROR, "Plug in the dongle / pair a PC");
            vTaskDelay(pdMS_TO_TICKS(1200));
        }
        idle_status();
    } else {
        ask_and_answer(text);
    }
    free(text);
}

static void controller_task(void *arg)
{
    app_event_t e;
    TickType_t last_ind = 0;
    while (true) {
        if (!xQueueReceive(g_app_events, &e, pdMS_TO_TICKS(1000))) {
            // periodic indicator refresh
            if (xTaskGetTickCount() - last_ind > pdMS_TO_TICKS(2000)) {
                refresh_indicators();
                last_ind = xTaskGetTickCount();
            }
            continue;
        }
        switch (e.type) {
        case EV_TALK_DOWN:
            if (s_state == ST_IDLE || s_state == ST_ERROR) {
                audio_beep(880, 60);
                set_state(ST_LISTENING, "Listening...");
                audio_record_start();
            }
            break;
        case EV_TALK_UP:
            if (s_state == ST_LISTENING) {
                handle_voice_turn();
            }
            break;
        case EV_NEW_CHAT:
            claude_reset();
            s_typed_len = 0;
            s_typed[0] = 0;
            ui_set_input(NULL);
            ui_set_text("New conversation.");
            audio_beep(660, 60);
            idle_status();
            break;
        case EV_KEY_CHAR:
            if (s_typed_len < sizeof(s_typed) - 1) {
                s_typed[s_typed_len++] = (char)e.arg;
                s_typed[s_typed_len] = 0;
                ui_set_input(s_typed);
            }
            break;
        case EV_KEY_BACKSPACE:
            if (s_typed_len > 0) {
                s_typed[--s_typed_len] = 0;
                ui_set_input(s_typed_len ? s_typed : NULL);
            }
            break;
        case EV_KEY_ENTER:
            if (s_typed_len > 0 && s_state != ST_THINKING && s_state != ST_SPEAKING) {
                char q[sizeof(s_typed)];
                strcpy(q, s_typed);
                s_typed_len = 0;
                s_typed[0] = 0;
                ui_set_input(NULL);
                ask_and_answer(q);
            }
            break;
        case EV_PC_MODE:
            g_bridge_mode = !g_bridge_mode;
            ui_set_pc_mode(g_bridge_mode);
            if (!g_bridge_mode) {
                imu_mouse_enable(false);
                ui_set_air(false);
            }
            audio_beep(g_bridge_mode ? 1200 : 600, 80);
            refresh_indicators();
            idle_status();
            break;
        case EV_AIR_TOGGLE:
            if (!g_bridge_mode) {
                break;
            }
            if (!imu_mouse_available()) {
                set_state(ST_ERROR, "Motion sensor not found");
                break;
            }
            if (e.arg == 1) {
                set_state(ST_THINKING, "Hold still - calibrating");
                imu_mouse_recalibrate();
                vTaskDelay(pdMS_TO_TICKS(1300));
                idle_status();
                break;
            }
            imu_mouse_enable(!imu_mouse_enabled());
            ui_set_air(imu_mouse_enabled());
            audio_beep(imu_mouse_enabled() ? 1320 : 700, 60);
            break;
        case EV_TYPE_REPLY:
            if (s_last_reply && pc_link_connected()) {
                pc_link_type(s_last_reply);
            } else {
                set_state(ST_ERROR, pc_link_connected() ? "No reply yet" : "Plug in the dongle / pair a PC");
            }
            break;
        case EV_KEY_FN:
            if (e.arg == 2) {               // F2: type last reply into the PC
                app_post(EV_TYPE_REPLY, 0);
            } else if (e.arg == 3 && s_last_reply) {   // F3: say it again
                set_state(ST_SPEAKING, "Speaking...");
                eleven_speak(s_last_reply);
                idle_status();
            }
            break;
        case EV_SCROLL:
            ui_scroll(e.arg);
            break;
        }
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    g_app_events = xQueueCreate(32, sizeof(app_event_t));

    ui_init();
    set_state(ST_THINKING, "Starting...");
    ESP_ERROR_CHECK(audio_init());
    claude_init();

    net_wifi_start();
    pc_link_start();       // ESP-NOW link to the PC dongle (needs Wi-Fi started)
    ble_hid_start();
#if GAUNTLET_ENABLE_USB_HOST
    usb_input_start();
#endif
    gpio_ext_start();      // physical push-to-talk on GPIO16, LED on GPIO17
    imu_mouse_start();     // QMI8658 air mouse (PC mode -> AIR)

    ui_set_state(ST_THINKING, "Connecting Wi-Fi...");
    if (net_wifi_wait(20000)) {
        ui_set_text("Hold the gem and ask me anything.\nTap USB for PC mode.");
    } else {
        ui_set_text("Wi-Fi not connected yet.\nCheck secrets.h");
    }
    refresh_indicators();
    idle_status();
    audio_beep(1046, 80);

    xTaskCreatePinnedToCore(controller_task, "ctrl", 12288, NULL, 5, NULL, 1);
}
