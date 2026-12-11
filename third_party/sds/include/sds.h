#ifndef SDS_H
#define SDS_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef void *(*sds_malloc_fn)(void *context, size_t size);
typedef void *(*sds_realloc_fn)(void *context, void *ptr, size_t size);
typedef void (*sds_free_fn)(void *context, void *ptr);
typedef struct sds_allocator {
    sds_malloc_fn malloc_fn;
    sds_realloc_fn realloc_fn;
    sds_free_fn free_fn;
    void *context;
} sds_allocator;
typedef char *sds;
#ifndef __cplusplus
struct sdshdr8 {
    uint8_t len;
    uint8_t alloc;
    unsigned char flags;
    sds_allocator allocator;
    char buf[];
};
#define SDS_HDR(s) ((struct sdshdr8 *)((unsigned char *)(s) - offsetof(struct sdshdr8, buf)))
#endif
sds sdsnewlen(const void *init, size_t initlen);
sds sdsnew(const char *init);
sds sdsnewlen_with_allocator(const void *init, size_t initlen, const sds_allocator *allocator);
void sdsfree(sds s);
size_t sdslen(const sds s);
size_t sdsavail(const sds s);
/* On failure the original value remains valid and unchanged. */
sds sdsMakeRoomFor(sds s, size_t addlen);
sds sdscatlen(sds s, const void *t, size_t len);
sds sdscat(sds s, const char *t);
#ifdef __cplusplus
}
#endif
#endif
