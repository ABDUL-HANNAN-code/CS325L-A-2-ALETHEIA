// ALETHEIA OS xv6 test: ptest
// protect(path) must cause write(), open(O_TRUNC) and unlink() to fail for
// the listed inode while leaving the contents intact.
#include "types.h"
#include "stat.h"
#include "user.h"
#include "fcntl.h"

static void
fail(char *why)
{
  printf(1, "ptest: FAIL: %s\n", why);
  exit();
}

int
main(void)
{
  int fd, r, wrc;
  char buf[16];

  unlink("ptestfile");
  unlink("otherfile");

  fd = open("ptestfile", O_CREATE | O_RDWR);
  if(fd < 0)
    fail("cannot create ptestfile");
  if(write(fd, "original", 8) != 8)
    fail("cannot seed ptestfile");
  close(fd);

  if(protect("ptestfile") < 0)
    fail("protect syscall failed");

  // write() to the protected inode must be rejected
  fd = open("ptestfile", O_WRONLY);
  if(fd < 0)
    fail("plain O_WRONLY open should still succeed");
  r = write(fd, "HACKED", 6);
  close(fd);
  if(r != -1)
    fail("write to protected inode succeeded");
  wrc = r;

  // open with O_TRUNC must be rejected
  fd = open("ptestfile", O_TRUNC | O_WRONLY);
  if(fd >= 0){
    close(fd);
    fail("open(O_TRUNC) on protected inode succeeded");
  }

  // unlink must be rejected
  if(unlink("ptestfile") >= 0)
    fail("unlink of protected inode succeeded");

  // contents must be unchanged
  memset(buf, 0, sizeof(buf));
  fd = open("ptestfile", O_RDONLY);
  if(fd < 0)
    fail("protected file disappeared");
  r = read(fd, buf, 8);
  close(fd);
  if(r != 8 || strcmp(buf, "original") != 0)
    fail("protected content changed");

  // unprotected files keep normal write/truncate/unlink behaviour
  fd = open("otherfile", O_CREATE | O_RDWR);
  if(fd < 0)
    fail("cannot create otherfile");
  if(write(fd, "abcdef", 6) != 6)
    fail("cannot write otherfile");
  close(fd);
  fd = open("otherfile", O_TRUNC | O_WRONLY);
  if(fd < 0)
    fail("O_TRUNC on unprotected file failed");
  if(write(fd, "xy", 2) != 2)
    fail("write after truncate failed");
  close(fd);
  if(unlink("otherfile") < 0)
    fail("unlink of unprotected file failed");

  printf(1, "ptest: protect enforced write=%d O_TRUNC=rejected unlink=rejected\n", wrc);
  printf(1, "ptest: PASS\n");
  exit();
}
