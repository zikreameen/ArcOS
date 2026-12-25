#ifndef ARC_SECURITY_H
#define ARC_SECURITY_H

#include <arc/lock.h>

/* Board-level security services (Z-Lock). The state lives in the flash config store. */
arc_status_t arc_security_init(void);                 /* call after arc_config_init() */
arc_status_t arc_security_start(void);                /* start the admin console task (UART0) */
bool arc_security_allows(uint32_t caps);              /* ARC_CAP_* mask: may these run right now? */
arc_lock_state_t arc_security_state(void);
const char *arc_security_board_id(void);
const char *arc_security_tower_id(void);              /* stable pointer; empty string = no tower id set */              /* e.g. ARC-ESP32-AABBCCDDEEFF */

#endif /* ARC_SECURITY_H */
