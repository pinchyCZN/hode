/*
 * Forced include for hode_mon, after msvc_compat.h.
 *
 * Redirects the C allocation and stdio file calls the engine makes to
 * the counting layer, so upstream sources are measured unmodified
 * (CLAUDE.md rule 22). The CRT headers are included first: their
 * declarations must be parsed before the function-like macros exist,
 * and their include guards stop a later #include from reparsing them.
 *
 * mon_track.cpp is built with MON_NO_HOOKS and calls the real CRT.
 * Global operator new/delete are replaced there as well, so C++
 * allocations are counted without a macro.
 */

#ifndef MON_HOOKS_H__
#define MON_HOOKS_H__

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#ifdef __cplusplus
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#endif

#ifdef __cplusplus
extern "C" {
#endif
void *mon_malloc(size_t size, const char *file, int line);
void *mon_calloc(size_t count, size_t size, const char *file, int line);
void *mon_realloc(void *ptr, size_t size, const char *file, int line);
void mon_free(void *ptr);
char *mon_strdup(const char *s, const char *file, int line);
FILE *mon_fopen(const char *path, const char *mode);
size_t mon_fread(void *ptr, size_t size, size_t count, FILE *fp);
int mon_fclose(FILE *fp);
#ifdef __cplusplus
}
#endif

#ifndef MON_NO_HOOKS
#define malloc(n)		mon_malloc((n), __FILE__, __LINE__)
#define calloc(n, s)		mon_calloc((n), (s), __FILE__, __LINE__)
#define realloc(p, n)		mon_realloc((p), (n), __FILE__, __LINE__)
#define free(p)			mon_free(p)
#define strdup(s)		mon_strdup((s), __FILE__, __LINE__)
#define fopen(p, m)		mon_fopen((p), (m))
#define fread(p, s, n, f)	mon_fread((p), (s), (n), (f))
#define fclose(f)		mon_fclose(f)
#endif

#endif /* MON_HOOKS_H__ */
