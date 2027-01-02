// Opening a sample file of the test organ takes seconds, as from a very slow disk: the loading window stays up long enough to look at.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
static void hold(const char* p) { if (p && strstr(p, "/000001/") && strstr(p, ".wav")) usleep(6000000); }
#define WRAP(name) int name(const char* p, int flags, ...) { static int (*real)(const char*, int, ...); va_list a; int mode; \
  if (!real) real = (int (*)(const char*, int, ...))dlsym(RTLD_NEXT, #name); va_start(a, flags); mode = va_arg(a, int); va_end(a); hold(p); return real(p, flags, mode); }
WRAP(open)
WRAP(open64)
