#ifndef _WCC_DARWIN_SYS_IOCTL_H
#define _WCC_DARWIN_SYS_IOCTL_H

struct winsize {
  unsigned short ws_row;
  unsigned short ws_col;
  unsigned short ws_xpixel;
  unsigned short ws_ypixel;
};

#define FIOCLEX    0x20006601
#define FIONCLEX   0x20006602
#define FIONREAD   0x4004667fUL
#define FIONBIO    0x8004667eUL
#define FIOASYNC   0x8004667dUL
#define TIOCSCTTY  0x20007461
#define TIOCNOTTY  0x20007471
#define TIOCGPGRP  0x40047477UL
#define TIOCSPGRP  0x80047476UL
#define TIOCOUTQ   0x40047473UL
#define TIOCSTI    0x80017472UL
#define TIOCGWINSZ 0x40087468UL
#define TIOCSWINSZ 0x80087467UL

int ioctl(int fd, unsigned long request, ...);

#endif
