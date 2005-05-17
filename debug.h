#ifndef fat_debug_h
#define fat_debug_h

#include "types.h"

// Sends memory out of the parallel port, for debugging
void dump_lpt(char *location, size_t length);

#endif
