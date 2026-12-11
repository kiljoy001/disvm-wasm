#ifndef P9_SELECT_H
#define P9_SELECT_H
struct timeval { long tv_sec; long tv_usec; };
typedef struct { int fd; } fd_set;
#endif
