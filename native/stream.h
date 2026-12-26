// SPDX-License-Identifier: MIT
#ifndef TUNICA_STREAM_H
#define TUNICA_STREAM_H
#include <openssl/ssl.h>
#include <stdint.h>
#include <stddef.h>

enum {
    TN_OK = 0, TN_READ = 1, TN_WRITE = 2, TN_PEER = 3, TN_AGAIN = 4,
    TN_CONFIG = -1, TN_TRUST = -2, TN_IDENTITY = -3, TN_NAME = -4,
    TN_PURPOSE = -5, TN_MISSING = -6, TN_ALPN = -7, TN_VERSION = -8,
    TN_TRUNCATED = -9, TN_PROTOCOL = -10, TN_STATE = -11, TN_PROVIDER = -12,
    TN_TIME = -13
};

typedef struct {
    SSL *ssl;
    BIO *wire;
    int failure, ready, closing, finished, eof, peer_closed, no_protocol;
    int retry_read, verify_peer, allow_absent;
    unsigned char alpn[256];
    unsigned char pending[16384];
    size_t pending_len;
} tn_stream;

void tn_free(tn_stream *s);
#endif
