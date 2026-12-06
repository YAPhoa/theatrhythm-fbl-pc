#ifndef THEATRHYTHM_HOST_H
#define THEATRHYTHM_HOST_H
#include <stddef.h>
/* Host helpers the runtime, cloud sync and the ISA table check share (runtime_host.c).
 * runtime_make_dirs: the folder and its missing parents, 0 or -1. runtime_read_file: the whole file
 * in malloc'd memory (the caller frees it), NULL when it is missing, unreadable or larger than `cap`. */
void runtime_sha1(const void *data, size_t size, unsigned char out[20]);
void runtime_sha256(const void *data, size_t size, unsigned char out[32]);
int runtime_make_dirs(const char *path);
unsigned char *runtime_read_file(const char *path, size_t *size, size_t cap);
#endif
