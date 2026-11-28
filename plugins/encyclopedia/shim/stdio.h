/* Minimal stdio.h for the freestanding plugin build.
 *
 * cimgui.h includes <stdio.h> only to declare FILE for ImFileHandle. The plugin
 * is linked -nostdlib and never touches stdio, so an incomplete FILE is enough.
 * Some arm-none-eabi distributions ship no newlib headers at all. */
#ifndef ENCYCLOPEDIA_SHIM_STDIO_H
#define ENCYCLOPEDIA_SHIM_STDIO_H

#include <stddef.h>

typedef struct _ENCYCLOPEDIA_SHIM_FILE FILE;

#endif
