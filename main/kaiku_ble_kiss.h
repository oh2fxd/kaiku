#pragma once
#include "fbuf.h"

static inline bool kaiku_ble_frame_current(const FBUF *frame, bool authorized, uint32_t session)
{
    return frame->tag != SRC_BLE ||
        (authorized && frame->ble_generation == session);
}

#if defined(CONFIG_T_TWR_21) && !defined(ARCTIC4_UHF)
bool kaiku_ble_discard_stale_frame(FBUF *frame);
#else
static inline bool kaiku_ble_discard_stale_frame(FBUF *frame)
{
    if (frame->tag != SRC_BLE) return false;
    fbuf_release(frame);
    return true;
}
#endif

/* Start Kaiku's BLE KISS peripheral. Available on the LilyGo T-TWR 2.1 build. */
void kaiku_ble_kiss_start(void);
