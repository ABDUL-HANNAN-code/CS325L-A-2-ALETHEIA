// ALETHEIA OS xv6 syscall (Member 2): protect(path)
//
// Marks a regular file read-only for this boot session by adding its inode
// number to an in-kernel table.  sys_write(), sys_open() with O_TRUNC and
// sys_unlink() reject listed inodes with -1.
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

#define NPROTECTED 64

static struct {
  struct spinlock lock;
  uint inums[NPROTECTED];
  int n;
} ptab;

void
protectinit(void)
{
  initlock(&ptab.lock, "ptab");
  ptab.n = 0;
}

// Add an inode number to the protected table.  Returns 0 when the inode is
// listed (newly added or already present), -1 when the table is full.
int
protect_inum(uint inum)
{
  int i, rc = 0;

  acquire(&ptab.lock);
  for(i = 0; i < ptab.n; i++){
    if(ptab.inums[i] == inum){
      release(&ptab.lock);
      return 0;
    }
  }
  if(ptab.n >= NPROTECTED)
    rc = -1;
  else
    ptab.inums[ptab.n++] = inum;
  release(&ptab.lock);
  return rc;
}

int
is_protected_inum(uint inum)
{
  int i, found = 0;

  acquire(&ptab.lock);
  for(i = 0; i < ptab.n; i++){
    if(ptab.inums[i] == inum){
      found = 1;
      break;
    }
  }
  release(&ptab.lock);
  return found;
}

// sys_protect(path): mark a regular file as write-protected.
int
sys_protect(void)
{
  char *path;
  struct inode *ip;
  int rc;

  if(argstr(0, &path) < 0)
    return -1;
  if((ip = namei(path)) == 0)
    return -1;
  ilock(ip);
  if(ip->type != T_FILE){
    iunlockput(ip);
    return -1;
  }
  rc = protect_inum(ip->inum);
  iunlockput(ip);
  return rc;
}
