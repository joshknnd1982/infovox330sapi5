/* SPDX-License-Identifier: MIT
 * winload.h: loads a few 32-bit Windows libraries into a 32-bit Linux program,
 * so that they run without Windows and without Wine. winload.c has the few
 * Windows functions these libraries call, and nothing else. */
#ifndef WINLOAD_H
#define WINLOAD_H
#include <stdint.h>

#define WL_STDCALL __attribute__((stdcall, force_align_arg_pointer))

/* The folder that the libraries know as C:\infovox. Upper and lower case are
 * the same in it. Call it once. 0, or -1 when it can't be read. */
int wl_folder(const char *folder);
/* A Windows path under C:\infovox as a file here, or NULL. */
const char *wl_file(const char *winpath);

/* Runs fn(arg) as Windows code may run: with a thread block, 53-bit
 * arithmetic, and a way back should the code fail. 0, or -1 when it failed;
 * wl_error() then says how. Everything below is only for use inside it. */
int wl_run(void (*fn)(void *), void *arg);
const char *wl_error(void);

void *wl_load(const char *winpath);      /* the library's address, or NULL */
void *wl_symbol(void *library, const char *name);
int wl_timers(void);                     /* runs the timers that are set; how many there were */
void wl_forget(void);                    /* no library and no timer is known any more */

void *wl_alloc(uint32_t n);              /* zeroed; the libraries may free it */
void wl_free(void *p);
uint16_t wl_unicode(unsigned char c);    /* a character of code page 1252 */
#endif
