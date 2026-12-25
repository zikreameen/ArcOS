#ifndef ARC_CONFIG_H
#define ARC_CONFIG_H

#include <arc/kv.h>

/* The persistent configuration store (flash KV), or NULL when it is disabled or failed to mount. */
arc_kv_t *arc_config_store(void);

#endif /* ARC_CONFIG_H */
