#pragma once
typedef unsigned long size_t_;
void *memcpy(void *, const void *, unsigned);
void *memmove(void *, const void *, unsigned);
void *memset(void *, int, unsigned);
int memcmp(const void *, const void *, unsigned);
unsigned strlen(const char *);
int strcmp(const char *, const char *);
int strncmp(const char *, const char *, unsigned);
char *strncpy(char *, const char *, unsigned);
