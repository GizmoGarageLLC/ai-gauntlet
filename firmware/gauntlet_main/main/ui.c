// Round 466x466 AMOLED UI (LVGL 9). The whole screen is designed as a glowing "jewel":
// a status ring around the edge, the conversation text in the middle and a large
// press-and-hold TALK gem at the bottom.
#include <stdio.h>
#include <string.h>
#include "bsp/esp-bsp.h"
#include "lvgl.h"
#include "pc_link.h"
#include "ui.h"

static lv_obj_t *s_ring;
static lv_obj_t *s_status;
static lv_obj_t *s_text_box;
static lv_obj_t *s_text;
static lv_obj_t *s_input;
static lv_obj_t *s_talk;
static lv_obj_t *s_icons;
static lv_obj_t *s_trackpad;     // PC mode: drag = move, tap = left click, long-press = right click
static lv_obj_t *s_pc_btn;
static lv_obj_t *s_type_btn;
static lv_obj_t *s_air_btn;
static float s_acc_x, s_acc_y;
#define TRACKPAD_GAIN 1.6f

static const uint32_t STATE_COLORS[] = {
    [ST_IDLE] = 0x3A7BD5,          // sapphire
    [ST_LISTENING] = 0xE53950,     // ruby
    [ST_TRANSCRIBING] = 0xB46CFF,  // amethyst
    [ST_THINKING] = 0xF2B134,      // topaz
    [ST_SPEAKING] = 0x25D3A0,      // emerald
    [ST_ERROR] = 0xFF4040,
};

static void talk_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        app_post(EV_TALK_DOWN, 0);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        app_post(EV_TALK_UP, 0);
    } else if (code == LV_EVENT_LONG_PRESSED_REPEAT) {
        // nothing: holding keeps recording
    }
}

static int8_t take_int8(float *acc)
{
    float v = *acc;
    if (v > 127.f) v = 127.f;
    if (v < -127.f) v = -127.f;
    int8_t out = (int8_t)v;
    *acc -= out;
    return out;
}

static void trackpad_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        s_acc_x = s_acc_y = 0;
    } else if (code == LV_EVENT_PRESSING) {
        lv_point_t v;
        lv_indev_get_vect(lv_indev_active(), &v);
        s_acc_x += v.x * TRACKPAD_GAIN;
        s_acc_y += v.y * TRACKPAD_GAIN;
        int8_t dx = take_int8(&s_acc_x), dy = take_int8(&s_acc_y);
        if (dx || dy) {
            pc_link_mouse(0, dx, dy, 0);
        }
    } else if (code == LV_EVENT_SHORT_CLICKED) {
        pc_link_click(1);
    } else if (code == LV_EVENT_LONG_PRESSED) {
        pc_link_click(2);
    }
}

static void pc_btn_cb(lv_event_t *e)
{
    app_post(EV_PC_MODE, 0);
}

static void type_btn_cb(lv_event_t *e)
{
    app_post(EV_TYPE_REPLY, 0);
}

static void air_btn_cb(lv_event_t *e)
{
    // tap = toggle air mouse, long-press = recalibrate (hold the hand still).
    // CLICKED (also sent after a long press) is ignored on purpose.
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_SHORT_CLICKED) {
        app_post(EV_AIR_TOGGLE, 0);
    } else if (code == LV_EVENT_LONG_PRESSED) {
        app_post(EV_AIR_TOGGLE, 1);
    }
}

static lv_obj_t *small_button(lv_obj_t *parent, const char *symbol, lv_align_t align, int x, int y, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 58, 58);
    lv_obj_align(b, align, x, y);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x16202C), 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0xC9A227), 0);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, symbol);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
    lv_obj_center(l);
    return b;
}

static void title_long_press_cb(lv_event_t *e)
{
    app_post(EV_NEW_CHAT, 0);
}

void ui_init(void)
{
    bsp_display_start();
    bsp_display_lock(-1);

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    // status ring around the rim
    s_ring = lv_arc_create(scr);
    lv_obj_set_size(s_ring, 460, 460);
    lv_obj_center(s_ring);
    lv_arc_set_bg_angles(s_ring, 0, 360);
    lv_arc_set_angles(s_ring, 0, 360);
    lv_obj_remove_style(s_ring, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(s_ring, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_ring, 10, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_ring, 10, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_ring, lv_color_hex(0x101820), LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_ring, lv_color_hex(STATE_COLORS[ST_IDLE]), LV_PART_INDICATOR);

    // title (long-press = new conversation)
    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "AI GAUNTLET");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xC9A227), 0);
    lv_obj_set_style_text_letter_space(title, 3, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 38);
    lv_obj_add_flag(title, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(title, title_long_press_cb, LV_EVENT_LONG_PRESSED, NULL);

    // indicator row (Wi-Fi / Bluetooth / keyboard / bridge)
    s_icons = lv_label_create(scr);
    lv_obj_set_style_text_font(s_icons, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_icons, lv_color_hex(0x8899AA), 0);
    lv_label_set_text(s_icons, "");
    lv_obj_align(s_icons, LV_ALIGN_TOP_MID, 0, 66);

    // status line
    s_status = lv_label_create(scr);
    lv_obj_set_style_text_font(s_status, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_status, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text(s_status, "Starting...");
    lv_obj_align(s_status, LV_ALIGN_TOP_MID, 0, 92);

    // scrollable text area (kept inside the round safe zone)
    s_text_box = lv_obj_create(scr);
    lv_obj_set_size(s_text_box, 330, 190);
    lv_obj_align(s_text_box, LV_ALIGN_CENTER, 0, -6);
    lv_obj_set_style_bg_opa(s_text_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_text_box, 0, 0);
    lv_obj_set_style_pad_all(s_text_box, 4, 0);
    lv_obj_set_scroll_dir(s_text_box, LV_DIR_VER);
    s_text = lv_label_create(s_text_box);
    lv_obj_set_width(s_text, lv_pct(100));
    lv_label_set_long_mode(s_text, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(s_text, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_text, lv_color_hex(0xE8EEF5), 0);
    lv_obj_set_style_text_align(s_text, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_text, "Hold the gem and speak,\nor type on your keyboard.");

    // typed-input line
    s_input = lv_label_create(scr);
    lv_obj_set_width(s_input, 300);
    lv_label_set_long_mode(s_input, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(s_input, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_input, lv_color_hex(0xC9A227), 0);
    lv_obj_set_style_text_align(s_input, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_input, LV_ALIGN_BOTTOM_MID, 0, -128);
    lv_obj_add_flag(s_input, LV_OBJ_FLAG_HIDDEN);

    // TALK gem
    s_talk = lv_button_create(scr);
    lv_obj_set_size(s_talk, 104, 104);
    lv_obj_align(s_talk, LV_ALIGN_BOTTOM_MID, 0, -22);
    lv_obj_set_style_radius(s_talk, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_talk, lv_color_hex(STATE_COLORS[ST_IDLE]), 0);
    lv_obj_set_style_bg_grad_color(s_talk, lv_color_hex(0x0B1E3A), 0);
    lv_obj_set_style_bg_grad_dir(s_talk, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_color(s_talk, lv_color_hex(0xC9A227), 0);
    lv_obj_set_style_border_width(s_talk, 3, 0);
    lv_obj_set_style_shadow_width(s_talk, 30, 0);
    lv_obj_set_style_shadow_color(s_talk, lv_color_hex(STATE_COLORS[ST_IDLE]), 0);
    lv_obj_add_event_cb(s_talk, talk_cb, LV_EVENT_ALL, NULL);
    lv_obj_t *mic = lv_label_create(s_talk);
    lv_label_set_text(mic, LV_SYMBOL_AUDIO);
    lv_obj_set_style_text_font(mic, &lv_font_montserrat_28, 0);
    lv_obj_center(mic);

    // PC mode controls
    s_trackpad = lv_obj_create(scr);
    lv_obj_set_size(s_trackpad, 330, 200);
    lv_obj_align(s_trackpad, LV_ALIGN_CENTER, 0, -6);
    lv_obj_set_style_radius(s_trackpad, 28, 0);
    lv_obj_set_style_bg_color(s_trackpad, lv_color_hex(0x0E1620), 0);
    lv_obj_set_style_border_color(s_trackpad, lv_color_hex(0x3A7BD5), 0);
    lv_obj_set_style_border_width(s_trackpad, 2, 0);
    lv_obj_remove_flag(s_trackpad, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_trackpad, trackpad_cb, LV_EVENT_ALL, NULL);
    lv_obj_t *hint = lv_label_create(s_trackpad);
    lv_label_set_text(hint, "TRACKPAD
drag  -  tap = click  -  hold = right click
hold the gem to dictate");
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x5A6B80), 0);
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_16, 0);
    lv_obj_center(hint);
    lv_obj_add_flag(s_trackpad, LV_OBJ_FLAG_HIDDEN);

    s_pc_btn = small_button(scr, LV_SYMBOL_USB, LV_ALIGN_LEFT_MID, 34, 70, pc_btn_cb);
    s_type_btn = small_button(scr, LV_SYMBOL_KEYBOARD, LV_ALIGN_RIGHT_MID, -34, 70, type_btn_cb);
    lv_obj_add_flag(s_type_btn, LV_OBJ_FLAG_HIDDEN);

    s_air_btn = small_button(scr, "AIR", LV_ALIGN_LEFT_MID, 34, -40, air_btn_cb);   // its CLICKED is ignored
    lv_obj_add_event_cb(s_air_btn, air_btn_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(s_air_btn, air_btn_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_flag(s_air_btn, LV_OBJ_FLAG_HIDDEN);

    bsp_display_unlock();
}

void ui_set_pc_mode(bool on)
{
    bsp_display_lock(-1);
    if (on) {
        lv_obj_remove_flag(s_trackpad, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_type_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_air_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_text_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(s_pc_btn, lv_color_hex(0x3A7BD5), 0);
    } else {
        lv_obj_add_flag(s_trackpad, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_type_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_air_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_text_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(s_pc_btn, lv_color_hex(0x16202C), 0);
    }
    bsp_display_unlock();
}

void ui_set_state(app_state_t st, const char *status)
{
    bsp_display_lock(-1);
    lv_color_t c = lv_color_hex(STATE_COLORS[st]);
    lv_obj_set_style_arc_color(s_ring, c, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_talk, c, 0);
    lv_obj_set_style_shadow_color(s_talk, c, 0);
    if (status) {
        lv_label_set_text(s_status, status);
    }
    bsp_display_unlock();
}

void ui_set_text(const char *text)
{
    bsp_display_lock(-1);
    lv_label_set_text(s_text, text ? text : "");
    lv_obj_scroll_to_y(s_text_box, 0, LV_ANIM_OFF);
    bsp_display_unlock();
}

void ui_set_input(const char *typed)
{
    bsp_display_lock(-1);
    if (typed) {
        lv_label_set_text_fmt(s_input, "> %s_", typed);
        lv_obj_remove_flag(s_input, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_input, LV_OBJ_FLAG_HIDDEN);
    }
    bsp_display_unlock();
}

void ui_set_indicators(bool wifi, bool ble_connected, bool dongle, bool keyboard)
{
    char buf[96];
    snprintf(buf, sizeof(buf), "%s  %s  %s  %s",
             wifi ? LV_SYMBOL_WIFI : "-",
             dongle ? LV_SYMBOL_USB : "",
             ble_connected ? LV_SYMBOL_BLUETOOTH : "",
             keyboard ? LV_SYMBOL_KEYBOARD : "");
    bsp_display_lock(-1);
    lv_label_set_text(s_icons, buf);
    bsp_display_unlock();
}

void ui_set_air(bool on)
{
    bsp_display_lock(-1);
    lv_obj_set_style_bg_color(s_air_btn, lv_color_hex(on ? 0x25D3A0 : 0x16202C), 0);
    bsp_display_unlock();
}

void ui_scroll(int delta)
{
    bsp_display_lock(-1);
    lv_obj_scroll_by(s_text_box, 0, delta * 24, LV_ANIM_ON);
    bsp_display_unlock();
}
