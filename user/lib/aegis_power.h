#ifndef LORICA_AEGIS_POWER_H
#define LORICA_AEGIS_POWER_H

#include <unistd.h>

/* Aegis uses a one-argument POWER call on both supported architectures.
 * Linux SYS_reboot uses a different protocol, including on x86-64. */
enum aegis_power_action { AEGIS_POWER_OFF = 0, AEGIS_REBOOT = 1 };

static inline long aegis_power(enum aegis_power_action action)
{
    return syscall(169, (long)action);
}

#endif
