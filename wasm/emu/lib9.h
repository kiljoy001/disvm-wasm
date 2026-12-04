/*
 * lib9.h for the wasm runner.
 *
 * The emu sources expect lib9.h to provide the Plan 9 kernel's C
 * library surface.  Inferno's include/kern.h is exactly that surface
 * and is freestanding, so use it, then add the host calls libc.c
 * implements.
 */
#include <u.h>

/* kern.h defines size_t, Fmt, Dir and the fmt/string/memory API. */
#include <kern.h>
#include <libc.h>

/* libc.c owns the error string on this host. */
extern	char*	wasm_errstr(void);
#define	errstr	wasm_errstr

/*
 * One heap: allocation through lib9.h lands in purgatorio's pool
 * (emu/port/alloc.c defines emu_malloc and friends because these macros
 * are in force when it is compiled).  This is the same arrangement the
 * ARM64 runner uses, and it keeps a pointer allocated by fmt or devmnt
 * freeable by the interpreter.
 */
#define	malloc		emu_malloc
#define	free		emu_free
#define	realloc		emu_realloc
#define	mallocz		emu_mallocz
#define	msize		emu_msize
#define	calloc		emu_calloc
#define	strdup		emu_strdup
extern	void*	emu_malloc(ulong);
extern	void	emu_free(void*);
extern	void*	emu_realloc(void*, ulong);
extern	void*	emu_mallocz(ulong, int);
extern	ulong	emu_msize(void*);
extern	void*	emu_calloc(ulong, ulong);
extern	char*	emu_strdup(const char*);

/* interp.h declares a hook with a different signature than a host
 * cache flush would have; there is no cache on wasm. */
#define	segflush	emu_segflush

/* emu declares a coherence hook; no cache to keep coherent. */
#define	coherence	emu_coherence
