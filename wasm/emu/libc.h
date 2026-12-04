/*
 * Host C library declarations for the wasm runner.
 *
 * There is no operating system here: the only host is the browser
 * bridge (devbridge.c) and the small support code in libc.c.  The
 * declarations keep the Plan 9 shapes the emu sources expect.
 */
#ifndef WASM_LIBC_H
#define WASM_LIBC_H

/* locks: Plan 9 libc.h provides these; emu/port/lock.c implements them. */
typedef struct Lock Lock;
struct Lock { int val; };
typedef struct QLock QLock;
struct QLock { Lock use; struct Proc *head; struct Proc *tail; int locked; };
typedef struct RWLock RWlock;
struct RWLock { QLock x; QLock k; Lock l; int readers; };
void	lock(Lock*);
int	canlock(Lock*);
void	unlock(Lock*);
void	qlock(QLock*);
int	canqlock(QLock*);
void	qunlock(QLock*);
void	rlock(RWlock*);
int	canrlock(RWlock*);
void	runlock(RWlock*);
void	wlock(RWlock*);
void	wunlock(RWlock*);

/* memory and strings */
void*	memccpy(void*, void*, int, ulong);
void*	memset(void*, int, ulong);
int	memcmp(void*, void*, ulong);
void*	memcpy(void*, void*, ulong);
void*	memmove(void*, void*, ulong);
void*	memchr(void*, int, ulong);

char*	strcat(char*, char*);
char*	strchr(char*, int);
int	strcmp(char*, char*);
char*	strcpy(char*, char*);
char*	strecpy(char*, char*, char*);
char*	strdup(char*);
char*	strncat(char*, char*, long);
char*	strncpy(char*, char*, long);
int	strncmp(char*, char*, long);
char*	strpbrk(char*, char*);
char*	strrchr(char*, int);
char*	strtok(char*, char*);
long	strlen(char*);
long	strspn(char*, char*);
long	strcspn(char*, char*);
char*	strstr(char*, char*);
int	cistrncmp(char*, char*, int);
int	cistrcmp(char*, char*);
char*	cistrstr(char*, char*);
int	tokenize(char*, char**, int);

/* runes */
int	runetochar(char*, Rune*);
int	chartorune(Rune*, char*);
int	runelen(long);
int	runenlen(Rune*, int);
int	fullrune(char*, int);
int	utflen(char*);
int	utfnlen(char*, long);
char*	utfrune(char*, long);
char*	utfrrune(char*, long);
char*	utfutf(char*, char*);
char*	utfecpy(char*, char*, char*);

/* allocation is emu's pool (alloc.c renames malloc through lib9.h) */
void*	malloc(ulong);
void*	mallocz(ulong, int);
void	free(void*);
ulong	msize(void*);
void*	calloc(ulong, ulong);
void*	realloc(void*, ulong);
void	setmalloctag(void*, ulong);
void	setrealloctag(void*, ulong);
ulong	getmalloctag(void*);
ulong	getrealloctag(void*);

/* printing */
typedef struct Fmt Fmt;		/* completed by kern.h */
int	print(char*, ...);
int	fprint(int, char*, ...);
int	sprint(char*, char*, ...);
int	snprint(char*, int, char*, ...);
int	vfprint(int, char*, va_list);
int	vsnprint(char*, int, char*, va_list);
char*	seprint(char*, char*, char*, ...);
char*	vseprint(char*, char*, char*, va_list);
int	fmtinstall(int, int (*)(Fmt*));
int	dofmt(Fmt*, char*);
int	fmtprint(Fmt*, char*, ...);
int	fmtvprint(Fmt*, char*, va_list);

/* process and time */
void	exits(char*);
void	_exits(char*);
int	getpid(void);
int	getppid(void);
vlong	nsec(void);
int	sleep(long);
void	abort(void);
char*	getuser(void);
int	getuid(void);
int	getgid(void);
void	werrstr(char*, ...);
void	rerrstr(char*, uint);
char*	strerror(int);

/* host file calls: #D does not use these, but some emu code mentions
 * them; libc.c supplies the few that are reachable. */
int	open(char*, int);
int	create(char*, int, ulong);
long	read(int, void*, long);
long	write(int, void*, long);
long	pread(int, void*, long, vlong);
long	pwrite(int, void*, long, vlong);
vlong	seek(int, vlong, int);
int	close(int);
int	dup(int, int);
int	pipe(int*);
int	remove(char*);
long	dirread(int, Dir**);
Dir*	dirstat(char*);
Dir*	dirfstat(int);
int	dirwstat(char*, Dir*);
int	dirfwstat(int, Dir*);
long	readn(int, void*, long);
int	getfields(char*, char**, int, int, char*);
void	qsort(void*, long, long, int (*)(void*, void*));

/* memory for the pool allocator: a fixed wasm heap */
void*	sbrk(ulong);

/* setjmp/longjmp are the WebAssembly SjLj ABI (rt.c, tag.S). */
int	setjmp(jmp_buf) __attribute__((returns_twice));
void	longjmp(jmp_buf, int) __attribute__((noreturn));

#endif
