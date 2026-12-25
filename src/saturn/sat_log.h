/*
 * hode_sat's log: a ring of text in RAM, g_satLog, that tools/kronos.py
 * reads ("log"), since the Saturn has nowhere else to print. stdout and
 * stderr come here too (system_saturn.cpp, _write).
 */

#ifndef SAT_LOG_H__
#define SAT_LOG_H__

#include <stdint.h>

enum { kSatLogSize = 4096 };	/* high work RAM is tight */

extern "C" {
extern char g_satLog[kSatLogSize];
extern uint32_t g_satLogPos;	/* bytes written so far; wraps the ring */
}

void satLogWrite(const char *s, int len);
void satLogf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif /* SAT_LOG_H__ */
