// ALETHEIA OS xv6 test: vcheck FILE
// Computes CRC32 in userspace and compares it with the kernel fcrc() syscall.
#include "types.h"
#include "stat.h"
#include "user.h"
#include "fcntl.h"

static uint
crc_update(uint crc, uchar b)
{
  int k;
  crc ^= b;
  for(k = 0; k < 8; k++){
    if(crc & 1)
      crc = (crc >> 1) ^ 0xEDB88320u;
    else
      crc = crc >> 1;
  }
  return crc;
}

int
main(int argc, char **argv)
{
  int fd, n, i;
  uint crc = 0xFFFFFFFFu;
  uint user_crc, kern_crc = 0;
  uchar buf[512];

  if(argc != 2){
    printf(1, "usage: vcheck FILE\n");
    exit();
  }
  fd = open(argv[1], O_RDONLY);
  if(fd < 0){
    printf(1, "vcheck: cannot open %s\n", argv[1]);
    exit();
  }
  while((n = read(fd, buf, sizeof(buf))) > 0)
    for(i = 0; i < n; i++)
      crc = crc_update(crc, buf[i]);
  close(fd);
  if(n < 0){
    printf(1, "vcheck: read error\n");
    exit();
  }
  user_crc = ~crc;

  if(fcrc(argv[1], &kern_crc) < 0){
    printf(1, "vcheck: fcrc syscall failed\n");
    exit();
  }
  printf(1, "vcheck: %s user=%x kernel=%x\n", argv[1], user_crc, kern_crc);
  if(user_crc != kern_crc){
    printf(1, "vcheck: FAIL\n");
    exit();
  }
  printf(1, "vcheck: PASS\n");
  exit();
}
