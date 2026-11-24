/* The two systems' include dance, in one place. The order matters: LEAN_AND_MEAN
 * before windows.h, or it drags in winsock and the build gets slower for
 * nothing. Anything that needs the Win32 API includes this first. */
#ifndef LOOM_PLATFORM_H
#define LOOM_PLATFORM_H

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#endif /* LOOM_PLATFORM_H */
