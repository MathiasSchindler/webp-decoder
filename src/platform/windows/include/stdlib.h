#pragma once

#include <stddef.h>

void* malloc(size_t size);
void* calloc(size_t count, size_t size);
void* realloc(void* ptr, size_t size);
void free(void* ptr);
long strtol(const char* text, char** end, int base);
unsigned long strtoul(const char* text, char** end, int base);
char* getenv(const char* name);
