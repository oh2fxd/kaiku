#ifndef KAIKU_UI_EVENT_LOGIC_H
#define KAIKU_UI_EVENT_LOGIC_H

#include <stdint.h>

enum {
    UI_BUTT_EV_SHORT = 1u << 0,
    UI_BUTT_EV_LONG = 1u << 1,
    UI_BUTT_EV_UP = 1u << 2,
    UI_BUTT_EV_DOWN = 1u << 3,
    UI_BUTT_EV_CONFIRM = 1u << 4,
    UI_BUTT_EV_ALL = (1u << 5) - 1
};

typedef enum {
    UI_BUTTON_NONE,
    UI_BUTTON_LONG,
    UI_BUTTON_UP,
    UI_BUTTON_DOWN,
    UI_BUTTON_SHORT,
    UI_BUTTON_CONFIRM
} ui_button_action_t;

static inline ui_button_action_t ui_button_action(uint32_t events)
{
    if (events & UI_BUTT_EV_LONG) return UI_BUTTON_LONG;
    if (events & UI_BUTT_EV_UP) return UI_BUTTON_UP;
    if (events & UI_BUTT_EV_DOWN) return UI_BUTTON_DOWN;
    if (events & UI_BUTT_EV_SHORT) return UI_BUTTON_SHORT;
    if (events & UI_BUTT_EV_CONFIRM) return UI_BUTTON_CONFIRM;
    return UI_BUTTON_NONE;
}

static inline uint8_t ui_squelch_adjust(uint8_t current, int direction)
{
    if (current > 8) current = 8;
    if (direction > 0 && current < 8) current++;
    else if (direction < 0 && current > 0) current--;
    return current;
}

#endif
