#include "sds.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void *default_malloc(void *context, size_t size) {
    (void)context;
    return malloc(size);
}
static void *default_realloc(void *context, void *ptr, size_t size) {
    (void)context;
    return realloc(ptr, size);
}
static void default_free(void *context, void *ptr) {
    (void)context;
    free(ptr);
}
static const sds_allocator default_allocator = {
    default_malloc, default_realloc, default_free, NULL
};
static int allocator_valid(const sds_allocator *allocator) {
    return allocator != NULL && allocator->malloc_fn != NULL &&
           allocator->realloc_fn != NULL && allocator->free_fn != NULL;
}
sds sdsnewlen_with_allocator(const void *init, size_t initlen,
                             const sds_allocator *allocator) {
    struct sdshdr8 *header;
    const size_t header_size = offsetof(struct sdshdr8, buf);
    if (initlen > UINT8_MAX || initlen > SIZE_MAX - header_size - 1U ||
        !allocator_valid(allocator)) return NULL;
    header = allocator->malloc_fn(allocator->context,
                                  header_size + initlen + 1U);
    if (header == NULL) return NULL;
    header->len = (uint8_t)initlen;
    header->alloc = (uint8_t)initlen;
    header->flags = 0;
    header->allocator = *allocator;
    if (init != NULL && initlen != 0U) memcpy(header->buf, init, initlen);
    else if (initlen != 0U) memset(header->buf, 0, initlen);
    header->buf[initlen] = '\0';
    return header->buf;
}
sds sdsnewlen(const void *init, size_t initlen) {
    return sdsnewlen_with_allocator(init, initlen, &default_allocator);
}
sds sdsnew(const char *init) {
    return init == NULL ? sdsnewlen(NULL, 0U) : sdsnewlen(init, strlen(init));
}
void sdsfree(sds value) {
    struct sdshdr8 *header;
    sds_allocator allocator;
    if (value == NULL) return;
    header = SDS_HDR(value);
    allocator = header->allocator;
    allocator.free_fn(allocator.context, header);
}
size_t sdslen(const sds value) {
    return value == NULL ? 0U : (size_t)SDS_HDR(value)->len;
}
size_t sdsavail(const sds value) {
    struct sdshdr8 *header;
    if (value == NULL) return 0U;
    header = SDS_HDR(value);
    return (size_t)header->alloc - (size_t)header->len;
}
sds sdsMakeRoomFor(sds value, size_t addlen) {
    struct sdshdr8 *header;
    struct sdshdr8 *grown;
    size_t required, capacity;
    const size_t header_size = offsetof(struct sdshdr8, buf);
    if (value == NULL) return NULL;
    header = SDS_HDR(value);
    if (addlen <= (size_t)header->alloc - (size_t)header->len) return value;
    if (addlen > (size_t)UINT8_MAX - (size_t)header->len) return NULL;
    required = (size_t)header->len + addlen;
    capacity = header->alloc == 0U ? 1U : (size_t)header->alloc * 2U;
    if (capacity < required) capacity = required;
    if (capacity > UINT8_MAX) capacity = UINT8_MAX;
    grown = header->allocator.realloc_fn(
        header->allocator.context, header, header_size + capacity + 1U);
    if (grown == NULL) return NULL;
    grown->alloc = (uint8_t)capacity;
    return grown->buf;
}
static int source_overlaps_allocation(const sds value, const void *source,
                                      size_t length) {
    uintptr_t source_begin, source_end, allocation_begin, allocation_end;
    size_t allocation_size;
    if (source == NULL || length == 0U) return 0;
    source_begin = (uintptr_t)source;
    if (length > UINTPTR_MAX - source_begin) return 1;
    source_end = source_begin + length;
    allocation_begin = (uintptr_t)SDS_HDR(value);
    allocation_size = offsetof(struct sdshdr8, buf) +
                      (size_t)SDS_HDR(value)->alloc + 1U;
    if (allocation_size > UINTPTR_MAX - allocation_begin) return 1;
    allocation_end = allocation_begin + allocation_size;
    return source_begin < allocation_end && allocation_begin < source_end;
}
sds sdscatlen(sds value, const void *source, size_t length) {
    struct sdshdr8 *header;
    size_t old_length;
    void *snapshot = NULL;
    const void *append_source = source;
    sds result;
    if (value == NULL || (source == NULL && length != 0U)) return NULL;
    if (length == 0U) return value;
    header = SDS_HDR(value);
    old_length = header->len;
    if (length > (size_t)UINT8_MAX - old_length) return NULL;
    if (source_overlaps_allocation(value, source, length)) {
        snapshot = header->allocator.malloc_fn(header->allocator.context, length);
        if (snapshot == NULL) return NULL;
        memcpy(snapshot, source, length);
        append_source = snapshot;
    }
    result = sdsMakeRoomFor(value, length);
    if (result == NULL) {
        if (snapshot != NULL)
            header->allocator.free_fn(header->allocator.context, snapshot);
        return NULL;
    }
    header = SDS_HDR(result);
    memmove(result + old_length, append_source, length);
    header->len = (uint8_t)(old_length + length);
    result[header->len] = '\0';
    if (snapshot != NULL)
        header->allocator.free_fn(header->allocator.context, snapshot);
    return result;
}
sds sdscat(sds value, const char *source) {
    if (value == NULL || source == NULL) return NULL;
    return sdscatlen(value, source, strlen(source));
}
