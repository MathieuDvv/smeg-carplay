#pragma once
static inline int atoi(const char *s) { int v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return v; }
typedef __SIZE_TYPE__ size_t;
void *malloc(unsigned);
void free(void *);
#ifndef NULL
#define NULL ((void*)0)
#endif
