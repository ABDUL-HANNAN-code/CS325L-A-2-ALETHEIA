// ALETHEIA OS xv6 syscall (Member 1): fcrc(path, *crc)
//
// Computes the CRC32 (IEEE 802.3, reflected polynomial 0xEDB88320) of the
// whole file inside the kernel by reading its blocks with readi(), then
// returns the result through copyout().
#include "types.h"
#include "defs.h"
#include "param.h"
#include "stat.h"
#include "mmu.h"
#include "proc.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "buf.h"
#include "file.h"

// CRC32 update for one byte.
static uint
crc32_byte(uint crc, uchar b)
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

// sys_fcrc(path, *crc): CRC32 of a file computed inside the kernel.
int
sys_fcrc(void)
{
  char *path;
  uint *ucrc;
  struct inode *ip;
  uchar buf[512];
  uint crc = 0xFFFFFFFFu;
  uint off = 0, n, i;
  int r;

  if(argstr(0, &path) < 0)
    return -1;
  if(argint(1, (int*)&ucrc) < 0)
    return -1;
  if((ip = namei(path)) == 0)
    return -1;
  ilock(ip);
  if(ip->type != T_FILE){
    iunlockput(ip);
    return -1;
  }
  while(off < ip->size){
    n = ip->size - off;
    if(n > sizeof(buf))
      n = sizeof(buf);
    r = readi(ip, (char*)buf, off, n);
    if(r <= 0){
      iunlockput(ip);
      return -1;
    }
    for(i = 0; i < (uint)r; i++)
      crc = crc32_byte(crc, buf[i]);
    off += r;
  }
  iunlockput(ip);
  crc = ~crc;
  if(copyout(myproc()->pgdir, (uint)ucrc, &crc, sizeof(crc)) < 0)
    return -1;
  return 0;
}
