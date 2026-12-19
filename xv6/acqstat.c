// ALETHEIA OS xv6 test: acqstat
// The diskreads() syscall reports cumulative buffer-cache miss reads.
// Create a file larger than the buffer cache (64 blocks > NBUF=30), then
// read it back: the counter must increase by the number of miss reads.
#include "types.h"
#include "stat.h"
#include "user.h"
#include "fcntl.h"

static void
fail(char *why)
{
  printf(1, "acqstat: FAIL: %s\n", why);
  exit();
}

int
main(void)
{
  static char buf[512];
  int fd, i, before, after;

  unlink("acqtest");
  fd = open("acqtest", O_CREATE | O_RDWR);
  if(fd < 0)
    fail("cannot create acqtest");
  for(i = 0; i < 64; i++){
    memset(buf, 'A' + (i % 26), sizeof(buf));
    if(write(fd, buf, sizeof(buf)) != sizeof(buf))
      fail("write failed");
  }
  close(fd);

  fd = open("acqtest", O_RDONLY);
  if(fd < 0)
    fail("cannot reopen acqtest");
  before = diskreads();
  for(i = 0; i < 64; i++){
    if(read(fd, buf, sizeof(buf)) != sizeof(buf))
      fail("read failed");
  }
  after = diskreads();
  close(fd);
  unlink("acqtest");

  printf(1, "acqstat: before=%d after=%d delta=%d\n", before, after, after - before);
  if(after <= before)
    fail("diskreads() did not count cache-miss reads");
  printf(1, "acqstat: PASS\n");
  exit();
}
