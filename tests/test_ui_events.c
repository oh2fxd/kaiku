#include <assert.h>
#include "ui_event_logic.h"

int main(void)
{
    assert(ui_button_action(UI_BUTT_EV_LONG | UI_BUTT_EV_CONFIRM) == UI_BUTTON_LONG);
    assert(ui_button_action(UI_BUTT_EV_UP | UI_BUTT_EV_LONG) == UI_BUTTON_LONG);
    assert(ui_button_action(UI_BUTT_EV_CONFIRM) == UI_BUTTON_CONFIRM);
    assert(ui_squelch_adjust(4, 1) == 5);
    assert(ui_squelch_adjust(4, -1) == 3);
    assert(ui_squelch_adjust(0, -1) == 0);
    assert(ui_squelch_adjust(8, 1) == 8);
    return 0;
}
