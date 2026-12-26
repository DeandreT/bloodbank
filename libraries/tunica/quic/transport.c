/* Packet transport only. All QUIC state and TLS operations belong to the providers. */
#include <arpa/inet.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ngtcp2/ngtcp2.h>
#include <ngtcp2/ngtcp2_crypto.h>
#include <ngtcp2/ngtcp2_crypto_ossl.h>
#include <openssl/rand.h>
#include <openssl/x509v3.h>

enum { CONFIG = -1, CREDENTIAL = -2, PEER = -3, ALPN = -4, TLS = -5,
       TRANSPORT = -6, PENDING = -7, LIMIT = -8, TIMEOUT = -9, CLOCK_BACK = -10,
       CLOSED = -11, BLOCKED = -12, STREAM = -13, UNSUPPORTED = -14, PROVIDER = -15,
       STORAGE_EXHAUSTED = -16, RETRY_REQUIRED = -17 };
enum { PACKET = 1200, RX_PACKET = 1500, CHUNK = 16384, EVENTS = 128, STORAGE = 262144 };
enum { DATA = 1, FIN = 2, DATAGRAM = 3, RESET = 4 };

typedef struct {
    uint64_t kind, id, offset, size;
} result;

typedef struct item {
    struct item *next;
    result meta;
    uint8_t bytes[];
} item;

typedef struct {
    ngtcp2_crypto_conn_ref ref;
    ngtcp2_crypto_ossl_ctx *adapter;
    ngtcp2_conn *conn;
    ngtcp2_path_storage path;
    SSL_CTX *context;
    SSL *ssl;
    uint64_t now, deadline;
    int server, require_peer, verified, confirmed, fault, callback_error;
    uint8_t protocol[256];
    item *first, *last;
    size_t count, queued, used;
    /* Stable addresses until conn_del, including retransmissions. */
    uint8_t sent[STORAGE];
} session;

void tq_destroy(session *s) {
    if (!s) return;
    if (s->ssl) SSL_set_app_data(s->ssl, NULL);
    if (s->conn) ngtcp2_conn_del(s->conn);
    SSL_free(s->ssl);
    if (s->adapter) ngtcp2_crypto_ossl_ctx_del(s->adapter);
    SSL_CTX_free(s->context);
    while (s->first) {
        item *p = s->first;
        s->first = p->next;
        OPENSSL_clear_free(p, sizeof(*p) + p->meta.size);
    }
    OPENSSL_clear_free(s, sizeof(*s));
}

static ngtcp2_conn *connection(ngtcp2_crypto_conn_ref *ref) {
    return ((session *)ref->user_data)->conn;
}

static int reject(session *s, int error) {
    s->callback_error = error;
    return NGTCP2_ERR_CALLBACK_FAILURE;
}

static void random_bytes(uint8_t *dst, size_t n, const ngtcp2_rand_ctx *ctx) {
    if (RAND_bytes_ex(NULL, dst, n, 0) != 1) {
        memset(dst, 0, n);
        ((session *)ctx->native_handle)->callback_error = PROVIDER;
    }
}

static int issue_id(ngtcp2_conn *c, ngtcp2_cid *cid, ngtcp2_stateless_reset_token *token,
                    size_t n, void *user) {
    (void)c;
    if (n > sizeof(cid->data) || RAND_bytes_ex(NULL, cid->data, n, 0) != 1 ||
        RAND_bytes(token->data, sizeof(token->data)) != 1) return reject(user, PROVIDER);
    cid->datalen = n;
    return 0;
}

static int select_protocol(SSL *ssl, const unsigned char **out, unsigned char *len,
                           const unsigned char *offered, unsigned int size, void *user) {
    (void)ssl;
    session *s = user;
    unsigned char *choice = NULL;
    if (SSL_select_next_proto(&choice, len, s->protocol, 1u + s->protocol[0],
                              offered, size) != OPENSSL_NPN_NEGOTIATED) {
        s->callback_error = ALPN;
        return SSL_TLSEXT_ERR_ALERT_FATAL;
    }
    *out = choice;
    return SSL_TLSEXT_ERR_OK;
}

static int completed(ngtcp2_conn *c, void *user) {
    (void)c;
    session *s = user;
    const unsigned char *protocol = NULL;
    unsigned int n = 0;
    if (SSL_version(s->ssl) != TLS1_3_VERSION) return reject(s, TLS);
    if (s->require_peer && (!SSL_get0_peer_certificate(s->ssl) ||
                            SSL_get_verify_result(s->ssl) != X509_V_OK)) return reject(s, PEER);
    SSL_get0_alpn_selected(s->ssl, &protocol, &n);
    if (!protocol || n != s->protocol[0] || memcmp(protocol, s->protocol + 1, n))
        return reject(s, ALPN);
    s->verified = 1;
    if (s->server) s->confirmed = 1;
    return 0;
}

static int confirmed(ngtcp2_conn *c, void *user) {
    (void)c;
    ((session *)user)->confirmed = 1;
    return 0;
}

static int queue(session *s, uint64_t kind, int64_t id, uint64_t offset,
                 const uint8_t *bytes, size_t n) {
    if (s->count == EVENTS || n > CHUNK || n > STORAGE - s->queued)
        return reject(s, STORAGE_EXHAUSTED);
    item *p = OPENSSL_malloc(sizeof(*p) + n);
    if (!p) return reject(s, PROVIDER);
    p->next = NULL;
    p->meta = (result){kind, (uint64_t)id, offset, n};
    if (n) memcpy(p->bytes, bytes, n);
    if (s->last) s->last->next = p;
    else s->first = p;
    s->last = p;
    s->count++;
    s->queued += n;
    return 0;
}

static int receive_stream(ngtcp2_conn *c, uint32_t flags, int64_t id, uint64_t offset,
                          const uint8_t *data, size_t n, void *user, void *stream) {
    (void)c; (void)stream;
    if (flags & NGTCP2_STREAM_DATA_FLAG_0RTT) return reject(user, TLS);
    return queue(user, flags & NGTCP2_STREAM_DATA_FLAG_FIN ? FIN : DATA, id, offset, data, n);
}

static int receive_datagram(ngtcp2_conn *c, uint32_t flags, const uint8_t *data,
                            size_t n, void *user) {
    (void)c;
    if (flags & NGTCP2_DATAGRAM_FLAG_0RTT) return reject(user, TLS);
    return queue(user, DATAGRAM, 0, 0, data, n);
}

static int reset_stream(ngtcp2_conn *c, int64_t id, uint64_t size, uint64_t code,
                        void *user, void *stream) {
    (void)c; (void)size; (void)stream;
    return queue(user, RESET, id, code, NULL, 0);
}

static const ngtcp2_callbacks callbacks = {
    .client_initial = ngtcp2_crypto_client_initial_cb,
    .recv_client_initial = ngtcp2_crypto_recv_client_initial_cb,
    .recv_retry = ngtcp2_crypto_recv_retry_cb,
    .recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb,
    .encrypt = ngtcp2_crypto_encrypt_cb,
    .decrypt = ngtcp2_crypto_decrypt_cb,
    .hp_mask = ngtcp2_crypto_hp_mask_cb,
    .update_key = ngtcp2_crypto_update_key_cb,
    .delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb,
    .delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb,
    .get_path_challenge_data2 = ngtcp2_crypto_get_path_challenge_data2_cb,
    .version_negotiation = ngtcp2_crypto_version_negotiation_cb,
    .rand = random_bytes,
    .get_new_connection_id2 = issue_id,
    .handshake_completed = completed,
    .handshake_confirmed = confirmed,
    .recv_stream_data = receive_stream,
    .recv_datagram = receive_datagram,
    .stream_reset = reset_stream
};

static int credential(SSL_CTX *ctx, const uint8_t *cert, size_t cn,
                      const uint8_t *key, size_t kn) {
    if (!cn || !kn || cn > 65536 || kn > 65536) return CREDENTIAL;
    const uint8_t *p = cert, *k = key;
    X509 *leaf = d2i_X509(NULL, &p, (long)cn);
    EVP_PKEY *secret = d2i_AutoPrivateKey(NULL, &k, (long)kn);
    int ok = leaf && secret && p == cert + cn && k == key + kn &&
             SSL_CTX_use_cert_and_key(ctx, leaf, secret, NULL, 1) == 1 &&
             SSL_CTX_check_private_key(ctx) == 1;
    EVP_PKEY_free(secret);
    X509_free(leaf);
    return ok ? 0 : CREDENTIAL;
}

static int reference(SSL *ssl, int dns, int sni, const uint8_t *name, size_t nn) {
    if (!nn || nn > 253 || memchr(name, 0, nn)) return CONFIG;
    char peer[254];
    memcpy(peer, name, nn);
    peer[nn] = 0;
    SSL_set_hostflags(ssl, X509_CHECK_FLAG_NEVER_CHECK_SUBJECT |
                           X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    if (dns) {
        uint8_t addr[16];
        if (peer[0] == '.' || strchr(peer, '*') ||
            inet_pton(AF_INET, peer, addr) == 1 || inet_pton(AF_INET6, peer, addr) == 1 ||
            !SSL_set1_dnsname(ssl, peer) || (sni && !SSL_set_tlsext_host_name(ssl, peer)))
            return CONFIG;
    } else if (!SSL_set1_ipaddr(ssl, peer)) return CONFIG;
    return 0;
}

static int configure(session *s, uint32_t mode, const uint8_t *name, size_t nn,
                     const uint8_t *ca, size_t an, const uint8_t *cert, size_t cn,
                     const uint8_t *key, size_t kn) {
    SSL_CTX *ctx = SSL_CTX_new(s->server ? TLS_server_method() : TLS_client_method());
    s->context = ctx;
    if (!ctx || !SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION) ||
        !SSL_CTX_set_max_proto_version(ctx, TLS1_3_VERSION) ||
        !SSL_CTX_set_max_early_data(ctx, 0)) return PROVIDER;
    SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_OFF);
    if (s->server) {
        if (!SSL_CTX_set_num_tickets(ctx, 0)) return PROVIDER;
        SSL_CTX_set_alpn_select_cb(ctx, select_protocol, s);
    }
    if (s->require_peer) {
        if (!an || an > 65536) return CREDENTIAL;
        const uint8_t *p = ca;
        X509 *root = d2i_X509(NULL, &p, (long)an);
        int ok = root && p == ca + an && X509_check_ca(root) > 0 &&
                 X509_STORE_add_cert(SSL_CTX_get_cert_store(ctx), root) == 1;
        X509_free(root);
        if (!ok) return CREDENTIAL;
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER |
                           (s->server ? SSL_VERIFY_FAIL_IF_NO_PEER_CERT : 0), NULL);
    }
    if ((s->server || cn || kn) && credential(ctx, cert, cn, key, kn)) return CREDENTIAL;
    s->ssl = SSL_new(ctx);
    if (!s->ssl || !SSL_set_app_data(s->ssl, &s->ref)) return PROVIDER;
    if (s->server) {
        SSL_set_accept_state(s->ssl);
        if (ngtcp2_crypto_ossl_configure_server_session(s->ssl)) return PROVIDER;
        if (mode >= 5 && reference(s->ssl, mode == 5, 0, name, nn)) return CONFIG;
    } else {
        SSL_set_connect_state(s->ssl);
        if (ngtcp2_crypto_ossl_configure_client_session(s->ssl)) return PROVIDER;
        if (reference(s->ssl, mode == 1, 1, name, nn)) return CONFIG;
        if (SSL_set_alpn_protos(s->ssl, s->protocol, 1u + s->protocol[0])) return ALPN;
    }
    if (ngtcp2_crypto_ossl_ctx_new(&s->adapter, s->ssl)) return PROVIDER;
    return 0;
}

static int ready(const session *s) { return s->verified && s->confirmed; }

static int check(session *s, int rc) {
    if (s->callback_error) return s->fault = s->callback_error;
    if (!rc) return 0;
    if (rc == NGTCP2_ERR_HANDSHAKE_TIMEOUT || rc == NGTCP2_ERR_IDLE_CLOSE)
        return s->fault = TIMEOUT;
    if (rc == NGTCP2_ERR_CLOSING || rc == NGTCP2_ERR_DRAINING) return s->fault = CLOSED;
    if (rc == NGTCP2_ERR_CRYPTO) {
        uint8_t alert = ngtcp2_conn_get_tls_alert2(s->conn);
        if (alert == SSL_AD_NO_APPLICATION_PROTOCOL) return s->fault = ALPN;
        if (SSL_get_verify_result(s->ssl) != X509_V_OK ||
            alert == SSL_AD_CERTIFICATE_REQUIRED) return s->fault = PEER;
        return s->fault = TLS;
    }
    return s->fault = TRANSPORT;
}

static int advance(session *s, uint64_t now) {
    if (s->fault) return s->fault;
    if (now < s->now) return CLOCK_BACK;
    if (now > UINT64_MAX / 2) return CONFIG;
    s->now = now;
    if (!ready(s) && now >= s->deadline) return s->fault = TIMEOUT;
    return 0;
}

static int setup(session *s, const uint8_t *packet, size_t n, int datagrams,
                 uint64_t receive_window) {
    ngtcp2_settings settings;
    ngtcp2_transport_params params;
    ngtcp2_settings_default(&settings);
    ngtcp2_transport_params_default(&params);
    settings.initial_ts = s->now;
    settings.handshake_timeout = s->deadline - s->now;
    settings.max_tx_udp_payload_size = PACKET;
    settings.no_pmtud = 1;
    settings.rand_ctx.native_handle = s;
    params.initial_max_streams_bidi = params.initial_max_streams_uni = 4;
    params.initial_max_stream_data_bidi_local = CHUNK;
    params.initial_max_stream_data_bidi_remote = CHUNK;
    params.initial_max_stream_data_uni = CHUNK;
    params.initial_max_data = receive_window;
    params.max_idle_timeout = 30000000000ULL;
    params.disable_active_migration = 1;
    params.max_udp_payload_size = RX_PACKET;
    params.max_datagram_frame_size = datagrams ? 1024 : 0;
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(40001),
                            .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    struct sockaddr_in b = a;
    b.sin_port = htons(40002);
    ngtcp2_path_storage_init(&s->path, (ngtcp2_sockaddr *)(s->server ? &b : &a), sizeof(a),
                            (ngtcp2_sockaddr *)(s->server ? &a : &b), sizeof(b), NULL);
    ngtcp2_cid local = {.datalen = 16}, remote = {.datalen = 16};
    if (RAND_bytes(local.data, 16) != 1) return PROVIDER;
    int rc;
    if (s->server) {
        ngtcp2_pkt_hd hd;
        if (n < PACKET || n > RX_PACKET || ngtcp2_accept(&hd, packet, n) != 0 ||
            hd.version != NGTCP2_PROTO_VER_V1 || hd.type != NGTCP2_PKT_INITIAL ||
            hd.dcid.datalen < 8) return CONFIG;
        params.original_dcid = hd.dcid;
        params.original_dcid_present = 1;
        rc = ngtcp2_conn_server_new(&s->conn, &hd.scid, &local, &s->path.path,
               hd.version, &callbacks, &settings, &params, NULL, s);
    } else {
        if (RAND_bytes(remote.data, 16) != 1) return PROVIDER;
        rc = ngtcp2_conn_client_new(&s->conn, &remote, &local, &s->path.path,
               NGTCP2_PROTO_VER_V1, &callbacks, &settings, &params, NULL, s);
    }
    if (rc || s->callback_error) return PROVIDER;
    ngtcp2_conn_set_tls_native_handle(s->conn, s->adapter);
    if (s->server) {
        rc = ngtcp2_conn_read_pkt(s->conn, &s->path.path, NULL, packet, n, s->now);
        /* tq_create destroys the provisional connection on failed admission. */
        if (rc == NGTCP2_ERR_RETRY && !s->callback_error) return RETRY_REQUIRED;
        return check(s, rc);
    }
    return 0;
}

session *tq_create(uint32_t mode, const uint8_t *name, size_t nn, const uint8_t *ca, size_t an,
                   const uint8_t *cert, size_t cn, const uint8_t *key, size_t kn,
                   const uint8_t *alpn, size_t pn, const uint8_t *packet, size_t n,
                   uint64_t now, uint64_t deadline, uint32_t datagrams,
                   uint64_t receive_window, int32_t *error) {
    *error = CONFIG;
    if (!receive_window || receive_window > STORAGE ||
        mode < 1 || mode > 6 || !pn || pn > 255 || deadline <= now ||
        deadline > UINT64_MAX / 2 || (mode == 3 && an) || (mode < 3 && n)) return NULL;
    session *s = OPENSSL_zalloc(sizeof(*s));
    if (!s) { *error = PROVIDER; return NULL; }
    s->now = now;
    s->deadline = deadline;
    s->server = mode >= 3;
    s->require_peer = mode != 3;
    s->protocol[0] = (uint8_t)pn;
    memcpy(s->protocol + 1, alpn, pn);
    s->ref.get_conn = connection;
    s->ref.user_data = s;
    *error = configure(s, mode, name, nn, ca, an, cert, cn, key, kn);
    if (!*error) *error = setup(s, packet, n, datagrams, receive_window);
    if (*error) { tq_destroy(s); return NULL; }
    return s;
}

int32_t tq_status(session *s) {
    if (s->fault) return s->fault;
    return ready(s) ? (s->require_peer ? 2 : 1) : 0;
}

uint64_t tq_expiry(session *s) {
    if (s->fault) return UINT64_MAX;
    uint64_t at = ngtcp2_conn_get_expiry2(s->conn);
    return !ready(s) && s->deadline < at ? s->deadline : at;
}

int32_t tq_tick(session *s, uint64_t now) {
    int rc = advance(s, now);
    if (rc || now < tq_expiry(s)) return rc;
    return check(s, ngtcp2_conn_handle_expiry(s->conn, now));
}

int32_t tq_input(session *s, const uint8_t *packet, size_t n, uint64_t now) {
    int rc = advance(s, now);
    if (rc) return rc;
    if (!n || n > RX_PACKET) return LIMIT;
    return check(s, ngtcp2_conn_read_pkt(s->conn, &s->path.path, NULL, packet, n, now));
}

int32_t tq_open(session *s, uint32_t uni, int64_t *id) {
    if (s->fault) return s->fault;
    if (!ready(s)) return PENDING;
    int rc = uni ? ngtcp2_conn_open_uni_stream(s->conn, id, NULL)
                 : ngtcp2_conn_open_bidi_stream(s->conn, id, NULL);
    return rc == NGTCP2_ERR_STREAM_ID_BLOCKED ? BLOCKED : check(s, rc);
}

/* kind 0: transport, 1: stream, 2: stream with FIN, 3: datagram, 4: close. */
int32_t tq_write(session *s, uint32_t kind, int64_t id, const uint8_t *data, size_t n,
                 uint64_t now, uint8_t *out, size_t cap, result *r) {
    int rc = advance(s, now);
    if (rc) return rc;
    if (cap < PACKET || kind > 4) return CONFIG;
    if (kind && !ready(s)) return PENDING;
    *r = (result){0};
    ngtcp2_ssize written;
    if (kind == 0) {
        written = ngtcp2_conn_write_pkt(s->conn, NULL, NULL, out, PACKET, now);
    } else if (kind == 4) {
        ngtcp2_ccerr error;
        ngtcp2_ccerr_default(&error);
        ngtcp2_ccerr_set_application_error(&error, 0, NULL, 0);
        written = ngtcp2_conn_write_connection_close(s->conn, NULL, NULL, out, PACKET, &error, now);
        if (written > 0) s->fault = CLOSED;
    } else if (kind == 3) {
        const ngtcp2_transport_params *peer = ngtcp2_conn_get_remote_transport_params2(s->conn);
        if (!peer || !peer->max_datagram_frame_size) return UNSUPPORTED;
        if (n > 1000) return LIMIT;
        int accepted = 0;
        written = ngtcp2_conn_write_datagram(s->conn, NULL, NULL, out, PACKET, &accepted,
                                            0, 0, data, n, now);
        if (written == NGTCP2_ERR_INVALID_ARGUMENT) return LIMIT;
        if (written == NGTCP2_ERR_INVALID_STATE) return UNSUPPORTED;
        r->kind = accepted != 0;
        r->offset = accepted ? n : 0;
    } else {
        if (id < 0 || id >= (INT64_C(1) << 62) || (!n && kind == 1) ||
            (!ngtcp2_is_bidi_stream(id) && !ngtcp2_conn_is_local_stream2(s->conn, id)))
            return STREAM;
        if (n > CHUNK) return LIMIT;
        /* The arena is append-only; waiting for an ACK cannot restore this budget. */
        if (n > STORAGE - s->used) return s->fault = STORAGE_EXHAUSTED;
        uint8_t *stable = s->sent + s->used;
        if (n) memcpy(stable, data, n);
        ngtcp2_ssize used = -1;
        written = ngtcp2_conn_write_stream(s->conn, NULL, NULL, out, PACKET, &used,
                  kind == 2 ? NGTCP2_WRITE_STREAM_FLAG_FIN : 0, id, stable, n, now);
        if (written == NGTCP2_ERR_STREAM_DATA_BLOCKED) return BLOCKED;
        if (written == NGTCP2_ERR_STREAM_SHUT_WR || written == NGTCP2_ERR_STREAM_NOT_FOUND)
            return STREAM;
        if (written > 0 && used >= 0) {
            s->used += (size_t)used;
            r->offset = (uint64_t)used;
            r->kind = (size_t)used == n;
        }
    }
    if (written < 0 || s->callback_error) return check(s, (int)written);
    if (written > 0 && kind != 4) ngtcp2_conn_update_pkt_tx_time(s->conn, now);
    r->size = (uint64_t)written;
    return 0;
}

int32_t tq_event(session *s, uint8_t *out, size_t cap, result *r) {
    if (s->fault) return s->fault;
    if (!ready(s) || !s->first) return 0;
    item *p = s->first;
    if (p->meta.size > cap) return LIMIT;
    /* The application has taken this event. Do not credit queued bytes, reset
       codes, datagrams or a zero-length FIN. A retired stream is a no-op. */
    if ((p->meta.kind == DATA || p->meta.kind == FIN) && p->meta.size) {
        int rc = ngtcp2_conn_extend_max_stream_offset(s->conn, (int64_t)p->meta.id,
                                                      p->meta.size);
        if (rc) return check(s, rc);
        ngtcp2_conn_extend_max_offset(s->conn, p->meta.size);
    }
    *r = p->meta;
    if (r->size) memcpy(out, p->bytes, r->size);
    s->first = p->next;
    if (!s->first) s->last = NULL;
    s->queued -= r->size;
    s->count--;
    OPENSSL_clear_free(p, sizeof(*p) + r->size);
    return 1;
}
