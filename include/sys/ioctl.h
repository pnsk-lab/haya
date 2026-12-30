#ifndef HAYA_SYS_IOCTL_H
#define HAYA_SYS_IOCTL_H

/* Linux x86-64 request encoding and common terminal controls. */
#define _IOC_NONE 0U
#define _IOC_WRITE 1U
#define _IOC_READ 2U
#define _IOC(dir,type,n,size) (((unsigned)(dir) << 30) | ((unsigned)(size) << 16) | \
                               ((unsigned)(type) << 8) | (unsigned)(n))
#define _IO(type,n) _IOC(_IOC_NONE,type,n,0)
#define _IOR(type,n,t) _IOC(_IOC_READ,type,n,sizeof(t))
#define _IOW(type,n,t) _IOC(_IOC_WRITE,type,n,sizeof(t))
#define _IOWR(type,n,t) _IOC(_IOC_READ | _IOC_WRITE,type,n,sizeof(t))
#define _IOC_DIR(x) (((x) >> 30) & 3U)
#define _IOC_SIZE(x) (((x) >> 16) & 0x3fffU)
#define _IOC_TYPE(x) (((x) >> 8) & 255U)
#define _IOC_NR(x) ((x) & 255U)

#define TCGETS 0x5401
#define TCSETS 0x5402
#define TCSETSW 0x5403
#define TCSETSF 0x5404
#define TIOCGPGRP 0x540f
#define TIOCSPGRP 0x5410
#define TIOCOUTQ 0x5411
#define TIOCGWINSZ 0x5413
#define TIOCSWINSZ 0x5414
#define FIONREAD 0x541b
#define TIOCINQ FIONREAD
#define FIONBIO 0x5421
#define FIONCLEX 0x5450
#define FIOCLEX 0x5451

struct winsize { unsigned short ws_row, ws_col, ws_xpixel, ws_ypixel; };
int ioctl(int, unsigned long, ...);

#endif
