#ifndef LOTD_EH_H
#define LOTD_EH_H
#include <stdint.h>
/* Run a translated routine that contains a recovering catch block. */
void lotd_eh_call(void (*body)(void));
#endif
