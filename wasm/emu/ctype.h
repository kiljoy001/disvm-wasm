/* The small part of <ctype.h> lib9's float formatter needs. */
#ifndef WASM_CTYPE_H
#define WASM_CTYPE_H
#define isdigit(c)	((c) >= '0' && (c) <= '9')
#define isupper(c)	((c) >= 'A' && (c) <= 'Z')
#define islower(c)	((c) >= 'a' && (c) <= 'z')
#define isalpha(c)	(isupper(c) || islower(c))
#define isalnum(c)	(isalpha(c) || isdigit(c))
#define isspace(c)	((c) == ' ' || (c) == '\t' || (c) == '\n' || (c) == '\r')
#define toupper(c)	(islower(c) ? (c) - 'a' + 'A' : (c))
#define tolower(c)	(isupper(c) ? (c) - 'A' + 'a' : (c))
#endif
