// What the 32-bit test programs use of the system, declared here: there is no 32-bit SDK at hand, and none is needed.
#pragma once
typedef unsigned long size_t;  // four bytes
typedef long ssize_t;
typedef long long off_t;
typedef unsigned uint32_t;
typedef unsigned long long uint64_t;
typedef __builtin_va_list va_list;
#define NULL ((void*)0)
_Static_assert(sizeof(long) == 4 && sizeof(void*) == 4, "an i386 program");

int printf(const char*, ...);
int snprintf(char*, size_t, const char*, ...);
int vsnprintf(char*, size_t, const char*, va_list);
int sscanf(const char*, const char*, ...);
int puts(const char*);
ssize_t write(int, const void*, size_t);
void exit(int) __attribute__((noreturn));
void* malloc(size_t);
void* calloc(size_t, size_t);
void* realloc(void*, size_t);
void free(void*);
size_t strlen(const char*);
int strcmp(const char*, const char*);
void* memset(void*, int, size_t);
void* memcpy(void*, const void*, size_t);

#include "start.h"
