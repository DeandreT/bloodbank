#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <stdint.h>
#include <stdlib.h>

typedef struct {
    EVP_MD *method;
    EVP_MD_CTX *ctx;
    size_t width;
    int active;
} stream;

void crossmatch_close(uint8_t *handle) {
    stream *s = (stream *)handle;
    if (s == NULL) return;
    EVP_MD_CTX_free(s->ctx);
    EVP_MD_free(s->method);
    free(s);
}

// Takes ownership of one method reference, even on failure.
static stream *allocate_stream(EVP_MD *method, size_t width) {
    stream *s = calloc(1, sizeof(*s));
    if (s == NULL) {
        EVP_MD_free(method);
        return NULL;
    }
    s->method = method;
    s->width = width;
    s->ctx = EVP_MD_CTX_new();
    if (s->ctx == NULL) {
        crossmatch_close((uint8_t *)s);
        return NULL;
    }
    return s;
}

int32_t crossmatch_reset(uint8_t *handle) {
    stream *s = (stream *)handle;
    s->active = EVP_DigestInit_ex2(s->ctx, s->method, NULL) == 1;
    return s->active;
}

uint8_t *crossmatch_open(uint32_t kind, uint8_t *status, size_t length) {
    if (length != 1) return NULL;
    *status = 1;
    const char *name;
    size_t width;
    switch (kind) {
        case 1: name = OSSL_DIGEST_NAME_SHA2_224; width = 28; break;
        case 2: name = OSSL_DIGEST_NAME_SHA2_512_224; width = 28; break;
        case 3: name = OSSL_DIGEST_NAME_SHA2_512_256; width = 32; break;
        default: return NULL;
    }
    EVP_MD *method = EVP_MD_fetch(NULL, name, NULL);
    if (method == NULL) return NULL;
    *status = 2;
    if (EVP_MD_get_size(method) != (int)width) {
        EVP_MD_free(method);
        return NULL;
    }
    stream *s = allocate_stream(method, width);
    if (s == NULL) return NULL;
    if (!crossmatch_reset((uint8_t *)s)) {
        crossmatch_close((uint8_t *)s);
        return NULL;
    }
    *status = 0;
    return (uint8_t *)s;
}

uint8_t *crossmatch_copy(uint8_t *handle) {
    const stream *src = (const stream *)handle;
    if (!src->active || EVP_MD_up_ref(src->method) != 1) return NULL;
    stream *dst = allocate_stream(src->method, src->width);
    if (dst == NULL) return NULL;
    if (EVP_MD_CTX_copy_ex(dst->ctx, src->ctx) != 1) {
        crossmatch_close((uint8_t *)dst);
        return NULL;
    }
    dst->active = 1;
    return (uint8_t *)dst;
}

int32_t crossmatch_update(uint8_t *handle, const uint8_t *data, size_t length) {
    stream *s = (stream *)handle;
    if (!s->active) return 0;
    if (length != 0) s->active = EVP_DigestUpdate(s->ctx, data, length) == 1;
    return s->active;
}

int32_t crossmatch_finish(uint8_t *handle, uint8_t *out, size_t length) {
    stream *s = (stream *)handle;
    if (!s->active || length != s->width) return 0;
    s->active = 0;
    unsigned int written = 0;
    return EVP_DigestFinal_ex(s->ctx, out, &written) == 1 && written == length;
}
