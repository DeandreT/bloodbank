// SPDX-License-Identifier: MIT
#include "stream.h"
#include <arpa/inet.h>
#include <openssl/err.h>
#include <openssl/sslerr.h>
#include <openssl/x509v3.h>
#include <string.h>

#if OPENSSL_VERSION_MAJOR != 4
#error "tunica.native requires OpenSSL 4"
#endif

void tn_free(tn_stream *s) {
    if (!s) return;
    SSL_free(s->ssl);
    BIO_free(s->wire);
    OPENSSL_clear_free(s, sizeof *s);
}

// The SSL owns the internal half and retains the context. No transport
// address or Blood-owned buffer survives any FFI call.
static tn_stream *tn_attach(SSL_CTX *ctx, tn_stream *s, int server) {
    BIO *inside = NULL;
    s->ssl = SSL_new(ctx);
    if (!s->ssl || !BIO_new_bio_pair(&inside, 4096, &s->wire, 4096)) return NULL;
    SSL_set_bio(s->ssl, inside, inside);
    if (server) SSL_set_accept_state(s->ssl);
    else SSL_set_connect_state(s->ssl);
    return s;
}

// OpenSSL does not call its ALPN selection callback for an absent extension.
static int require_offer(SSL *ssl, int *alert, void *arg) {
    tn_stream *s = arg;
    const unsigned char *offer = NULL;
    size_t n = 0;
    if (SSL_client_hello_get0_ext(ssl, TLSEXT_TYPE_application_layer_protocol_negotiation,
                                  &offer, &n) && n) return SSL_CLIENT_HELLO_SUCCESS;
    s->no_protocol = 1;
    *alert = SSL_AD_NO_APPLICATION_PROTOCOL;
    return SSL_CLIENT_HELLO_ERROR;
}

static int select_protocol(SSL *ssl, const unsigned char **out, unsigned char *len,
                           const unsigned char *in, unsigned int n, void *arg) {
    const unsigned char *local;
    unsigned int size;
    unsigned char *choice = NULL;
    SSL_CTX_get0_alpn_protos(SSL_get_SSL_CTX(ssl), &local, &size);
    // The helper also supplies a fallback on NO_OVERLAP. Never accept it.
    if (SSL_select_next_proto(&choice, len, local, size, in, n) != OPENSSL_NPN_NEGOTIATED) {
        tn_stream *s = arg;
        s->no_protocol = 1;
        return SSL_TLSEXT_ERR_ALERT_FATAL;
    }
    *out = choice;
    return SSL_TLSEXT_ERR_OK;
}

static int accepts_protocol(tn_stream *s) {
    const unsigned char *local, *selected;
    unsigned int size, n;
    SSL_get0_alpn_selected(s->ssl, &selected, &n);
    if (!n) return s->allow_absent;
    SSL_CTX_get0_alpn_protos(SSL_get_SSL_CTX(s->ssl), &local, &size);
    while (size) {
        unsigned int k = *local++;
        if (!k || k > --size) return 0;
        if (k == n && !memcmp(local, selected, n)) return 1;
        local += k;
        size -= k;
    }
    return 0;
}

static int certificates(SSL_CTX *ctx, const unsigned char *p, size_t n, int anchors) {
    if (!p || !n || n > 262144) return 0;
    const unsigned char *end = p + n;
    for (int i = 0; p < end; ++i) {
        if (i >= (anchors ? 64 : 10)) return 0;
        X509 *x = d2i_X509(NULL, &p, (long)(end - p));
        if (!x) return 0;
        int ok;
        if (anchors)
            ok = X509_check_ca(x) == 1 && X509_STORE_add_cert(SSL_CTX_get_cert_store(ctx), x);
        else if (i == 0)
            ok = !X509_check_ca(x) && SSL_CTX_use_certificate(ctx, x);
        else
            ok = X509_check_ca(x) == 1 && SSL_CTX_add1_chain_cert(ctx, x);
        X509_free(x);
        if (!ok) return 0;
    }
    return 1;
}

static int credential(SSL_CTX *ctx, const unsigned char *p, size_t n) {
    if (!p || !n || n > 65536) return 0;
    const unsigned char *end = p + n;
    PKCS8_PRIV_KEY_INFO *info = d2i_PKCS8_PRIV_KEY_INFO(NULL, &p, (long)n);
    if (!info) return 0;
    EVP_PKEY *key = p == end ? EVP_PKCS82PKEY(info) : NULL;
    PKCS8_PRIV_KEY_INFO_free(info);
    int ok = key && SSL_CTX_use_PrivateKey(ctx, key) == 1 &&
             SSL_CTX_check_private_key(ctx) == 1;
    EVP_PKEY_free(key);
    return ok;
}

static int peer_name(SSL *ssl, const unsigned char *name, size_t n, int server) {
    char host[254];
    unsigned char ip[16];
    if (!n || n >= sizeof host || !name || memchr(name, 0, n)) return 0;
    memcpy(host, name, n);
    host[n] = 0;
    if (inet_pton(AF_INET, host, ip) == 1 || inet_pton(AF_INET6, host, ip) == 1)
        return SSL_set1_ipaddr(ssl, host) == 1;
    if (host[0] == '.' || host[n-1] == '.' || strchr(host, '*') ||
        strspn(host, "0123456789.") == n) return 0;
    SSL_set_hostflags(ssl, X509_CHECK_FLAG_NEVER_CHECK_SUBJECT |
                           X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    return SSL_set1_dnsname(ssl, host) == 1 &&
           (server || SSL_set_tlsext_host_name(ssl, host) == 1);
}

enum { TN_MUTUAL_CLIENT, TN_MUTUAL_SERVER, TN_VERIFY_SERVER, TN_SERVER_ONLY };

tn_stream *tn_open(uint32_t role, uint32_t mode, uint32_t allow_absent,
                   const unsigned char *roots, size_t nr,
                   const unsigned char *chain, size_t nc,
                   const unsigned char *key, size_t nk,
                   const unsigned char *peer, size_t np,
                   const unsigned char *alpn, size_t na, int32_t *status) {
    ERR_clear_error();
    *status = TN_CONFIG;
    if (role > TN_SERVER_ONLY || mode > 2 || allow_absent > 1 || (!na && !allow_absent) ||
        na > 4096 || (na && !alpn)) return NULL;
    if ((role == TN_VERIFY_SERVER && (nc || nk)) ||
        (role == TN_SERVER_ONLY && (nr || np))) return NULL;
    int server = role == TN_MUTUAL_SERVER || role == TN_SERVER_ONLY;
    *status = TN_PROVIDER;
    SSL_CTX *ctx = SSL_CTX_new(server ? TLS_server_method() : TLS_client_method());
    tn_stream *s = OPENSSL_zalloc(sizeof *s);
    if (!ctx || !s) goto done;
    X509_STORE *store = X509_STORE_new();
    if (!store) goto done;
    SSL_CTX_set_cert_store(ctx, store);
    s->verify_peer = role != TN_SERVER_ONLY;
    s->allow_absent = (int)allow_absent;
    // The per-connection context copies the length-prefixed vector.
    if (na && SSL_CTX_set_alpn_protos(ctx, alpn, (unsigned int)na) != 0) {
        *status = TN_CONFIG;
        goto done;
    }
    if (!SSL_CTX_set_min_proto_version(ctx, mode == 1 ? TLS1_3_VERSION : TLS1_2_VERSION) ||
        !SSL_CTX_set_max_proto_version(ctx, mode == 0 ? TLS1_2_VERSION : TLS1_3_VERSION) ||
        !SSL_CTX_set_max_early_data(ctx, 0) ||
        (server && !SSL_CTX_set_num_tickets(ctx, 0)) ||
        !SSL_CTX_set_purpose(ctx, server ? X509_PURPOSE_SSL_CLIENT : X509_PURPOSE_SSL_SERVER))
        goto done;
    SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_OFF);
    SSL_CTX_set_options(ctx, SSL_OP_NO_TICKET | SSL_OP_NO_RENEGOTIATION | SSL_OP_NO_COMPRESSION);
    SSL_CTX_set_mode(ctx, SSL_MODE_NO_AUTO_CHAIN);
    SSL_CTX_clear_mode(ctx, SSL_MODE_ENABLE_PARTIAL_WRITE);
    SSL_CTX_clear_options(ctx, SSL_OP_IGNORE_UNEXPECTED_EOF);
    SSL_CTX_set_quiet_shutdown(ctx, 0);
    SSL_CTX_set_verify_depth(ctx, 9);
    SSL_CTX_set_max_cert_list(ctx, 262144);
    if (s->verify_peer) {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER |
                          (server ? SSL_VERIFY_FAIL_IF_NO_PEER_CERT : 0), NULL);
        *status = TN_TRUST;
        if (!certificates(ctx, roots, nr, 1)) goto done;
    }
    if (server && na) {
        if (!allow_absent) SSL_CTX_set_client_hello_cb(ctx, require_offer, s);
        SSL_CTX_set_alpn_select_cb(ctx, select_protocol, s);
    }
    if (role != TN_VERIFY_SERVER) {
        *status = TN_IDENTITY;
        if (!certificates(ctx, chain, nc, 0) || !credential(ctx, key, nk)) goto done;
    }
    *status = TN_PROVIDER;
    if (!tn_attach(ctx, s, server)) goto done;
    *status = TN_NAME;
    if (s->verify_peer && !peer_name(s->ssl, peer, np, server)) goto done;
    *status = TN_OK;
done:
    SSL_CTX_free(ctx);
    if (*status != TN_OK) {
        tn_free(s);
        s = NULL;
    }
    ERR_clear_error();
    return s;
}

static int fail_stream(tn_stream *s, int code) {
    OPENSSL_cleanse(s->pending, sizeof s->pending);
    s->pending_len = 0;
    s->failure = code;
    ERR_clear_error();
    return code;
}

static int verification(long code) {
    switch (code) {
    case X509_V_OK: return TN_OK;
    case X509_V_ERR_HOSTNAME_MISMATCH:
    case X509_V_ERR_IP_ADDRESS_MISMATCH: return TN_NAME;
    case X509_V_ERR_INVALID_PURPOSE: return TN_PURPOSE;
    case X509_V_ERR_CERT_HAS_EXPIRED:
    case X509_V_ERR_CERT_NOT_YET_VALID: return TN_TIME;
    default: return TN_TRUST;
    }
}

static int classify(tn_stream *s, int result) {
    int error = SSL_get_error(s->ssl, result);
    if (error == SSL_ERROR_WANT_READ) return TN_READ;
    if (error == SSL_ERROR_WANT_WRITE) return TN_WRITE;
    if (s->no_protocol) return fail_stream(s, TN_ALPN);
    if (error == SSL_ERROR_ZERO_RETURN && s->ready && !s->pending_len) {
        s->peer_closed = 1;
        return TN_PEER;
    }
    unsigned long detail = ERR_peek_last_error();
    int reason = ERR_GET_LIB(detail) == ERR_LIB_SSL ? ERR_GET_REASON(detail) : 0;
    int check = verification(SSL_get_verify_result(s->ssl));
    if (check != TN_OK) return fail_stream(s, check);
    switch (reason) {
    case SSL_R_PEER_DID_NOT_RETURN_A_CERTIFICATE:
    case SSL_R_TLSV13_ALERT_CERTIFICATE_REQUIRED: return fail_stream(s, TN_MISSING);
    case SSL_R_NO_APPLICATION_PROTOCOL:
    case SSL_R_TLSV1_ALERT_NO_APPLICATION_PROTOCOL: return fail_stream(s, TN_ALPN);
    case SSL_R_UNSUPPORTED_PROTOCOL:
    case SSL_R_VERSION_TOO_HIGH:
    case SSL_R_VERSION_TOO_LOW:
    case SSL_R_TLSV1_ALERT_PROTOCOL_VERSION: return fail_stream(s, TN_VERSION);
    case SSL_R_UNEXPECTED_EOF_WHILE_READING: return fail_stream(s, TN_TRUNCATED);
    default: return fail_stream(s, s->eof && error == SSL_ERROR_SYSCALL ?
                                TN_TRUNCATED : TN_PROTOCOL);
    }
}

int32_t tn_handshake(tn_stream *s) {
    if (s->failure) return s->failure;
    if (s->closing || s->peer_closed || s->retry_read || s->pending_len) return TN_STATE;
    if (s->ready) return TN_OK;
    ERR_clear_error();
    int result = SSL_do_handshake(s->ssl);
    if (result != 1) return classify(s, result);
    if (s->verify_peer && !SSL_get0_peer_certificate(s->ssl)) return fail_stream(s, TN_MISSING);
    int check = verification(SSL_get_verify_result(s->ssl));
    if (check) return fail_stream(s, check);
    if (!accepts_protocol(s)) return fail_stream(s, TN_ALPN);
    if (SSL_session_reused(s->ssl)) return fail_stream(s, TN_PROTOCOL);
    s->ready = 1;
    return TN_OK;
}

int32_t tn_feed(tn_stream *s, const unsigned char *p, size_t n) {
    if (s->failure) return s->failure;
    if (s->eof || s->finished || s->peer_closed) return TN_STATE;
    if (!n) return 0;
    size_t count = 0;
    if (BIO_write_ex(s->wire, p, n > 4096 ? 4096 : n, &count)) return (int32_t)count;
    return BIO_should_retry(s->wire) ? 0 : fail_stream(s, TN_PROVIDER);
}

// Alerts and the last shutdown flight remain drainable after a terminal result.
int32_t tn_drain(tn_stream *s, unsigned char *p, size_t n) {
    if (!n || !BIO_ctrl_pending(s->wire)) return 0;
    size_t count = 0;
    if (BIO_read_ex(s->wire, p, n > 4096 ? 4096 : n, &count)) return (int32_t)count;
    return BIO_should_retry(s->wire) ? 0 : fail_stream(s, TN_PROVIDER);
}

int32_t tn_eof(tn_stream *s) {
    if (s->failure) return s->failure;
    if (!s->eof && !BIO_shutdown_wr(s->wire)) return fail_stream(s, TN_PROVIDER);
    s->eof = 1;
    return TN_OK;
}

int32_t tn_queue(tn_stream *s, const unsigned char *p, size_t n) {
    if (s->failure) return s->failure;
    if (!s->ready || s->closing || s->peer_closed || s->pending_len || s->eof ||
        s->retry_read) return TN_STATE;
    if (n > sizeof s->pending) n = sizeof s->pending;
    if (n) memcpy(s->pending, p, n);
    s->pending_len = n;
    return (int32_t)n;
}

int32_t tn_flush(tn_stream *s) {
    if (s->failure) return s->failure;
    if (!s->ready || s->closing || s->peer_closed || s->retry_read) return TN_STATE;
    if (!s->pending_len) return TN_OK;
    size_t written = 0;
    ERR_clear_error();
    int result = SSL_write_ex(s->ssl, s->pending, s->pending_len, &written);
    if (result != 1) return classify(s, result);
    if (written != s->pending_len) return fail_stream(s, TN_PROVIDER);
    OPENSSL_cleanse(s->pending, written);
    s->pending_len = 0;
    return TN_OK;
}

int32_t tn_read(tn_stream *s, unsigned char *p, size_t n, size_t *count) {
    *count = 0;
    if (s->failure) return s->failure;
    if (!s->ready || !n || s->pending_len || s->closing) return TN_STATE;
    if (s->peer_closed) return TN_PEER;
    ERR_clear_error();
    int result = SSL_read_ex(s->ssl, p, n > 16384 ? 16384 : n, count);
    int outcome = result == 1 ? TN_OK : classify(s, result);
    // A read can drive protocol output. Give it exclusive retry ownership
    // until it finishes that work or needs ordinary input.
    s->retry_read = outcome == TN_WRITE;
    return outcome;
}

int32_t tn_shutdown(tn_stream *s) {
    if (s->failure) return s->failure;
    if (!s->ready || s->pending_len || s->retry_read) return TN_STATE;
    if (s->finished) return TN_OK;
    s->closing = 1;
    ERR_clear_error();
    int result = SSL_shutdown(s->ssl);
    if (result < 0) return classify(s, result);
    // Zero is incomplete, including when close_notify is already buffered.
    // Retry once immediately; never classify zero as an SSL error.
    if (result == 0) {
        ERR_clear_error();
        result = SSL_shutdown(s->ssl);
        if (result < 0) return classify(s, result);
        if (result == 0) return TN_AGAIN;
    }
    s->finished = 1;
    return TN_OK;
}

int32_t tn_version(tn_stream *s) {
    if (!s->ready || s->failure) return TN_STATE;
    return SSL_version(s->ssl);
}

int32_t tn_protocol(tn_stream *s, unsigned char *out, size_t n) {
    if (!s->ready || s->failure) return TN_STATE;
    const unsigned char *selected;
    unsigned int size;
    SSL_get0_alpn_selected(s->ssl, &selected, &size);
    if (size > n) return TN_STATE;
    if (size) memcpy(out, selected, size);
    return (int32_t)size;
}

int32_t tn_sni(tn_stream *s, unsigned char *out, size_t cap) {
    if (!s->ready || s->failure || !SSL_is_server(s->ssl)) return TN_STATE;
    const char *name = SSL_get_servername(s->ssl, TLSEXT_NAMETYPE_host_name);
    if (!name) return 0;
    size_t n = strlen(name);
    if (n > cap) return TN_NAME;
    memcpy(out, name, n);
    return (int32_t)n;
}
