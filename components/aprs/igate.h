

 uint32_t igate_icount(void);
 uint32_t igate_rxcount(void);
 uint32_t igate_tr_count(void);
 bool igate_is_on(void);
 void igate_activate(bool on);
 /* Enable the iGate role; clears TRACKER.on. Never both roles at once. */
 void hdl_igate(bool on);
 void igate_init(void);
 void igate_login(char* user, uint16_t pass, char* filter);
 /* Upload the stored position to APRS-IS on demand; false if not connected. */
 bool igate_send_position(void);
