// ALETHEIA OS xv6 syscall (Member 3): diskreads()
//
// Returns the cumulative number of buffer-cache miss disk reads counted in
// bio.c (bread() under bcache.lock).
#include "types.h"
#include "defs.h"
#include "param.h"

int
sys_diskreads(void)
{
  return (int)diskreads_total();
}
