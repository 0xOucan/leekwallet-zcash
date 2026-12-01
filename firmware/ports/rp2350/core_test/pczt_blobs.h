/* The vectors/pczt files, embedded by core_test/CMakeLists.txt. */
#ifndef PCZT_BLOBS_H
#define PCZT_BLOBS_H
#include <stddef.h>
#include <stdint.h>
typedef struct { const char *name; const uint8_t *data; size_t len; } pczt_blob;
extern const pczt_blob PCZT_BLOBS[];
extern const unsigned PCZT_BLOB_COUNT;
#endif
