// SPDX-License-Identifier: MIT
// Private native test fixtures. All keys and certificates live only in memory.
#include <stdint.h>
#include <openssl/ssl.h>
#include <openssl/sslerr.h>
#include <openssl/x509v3.h>
#include <openssl/err.h>
#include <string.h>

enum { ROOT, OTHER, SERVICE, MEMBER, WRONG_USAGE, LAB_COUNT };
enum { HANDSHAKE, RECEIVE, SEND, FINISH, COMPLETE, ALERT };
enum { NORMAL, NO_IDENTITY, NO_OFFER, DISJOINT, OVERLAP };
enum { PAYLOAD = 12001 };
typedef struct {
    X509 *cert[LAB_COUNT];
    EVP_PKEY *key[LAB_COUNT];
    SSL *peer;
    int stage, server, version, scenario;
    size_t received;
    unsigned char data[PAYLOAD];
} tn_lab;

void tn_lab_free(tn_lab *lab) {
    if (!lab) return;
    SSL_free(lab->peer);
    for (unsigned i = 0; i < LAB_COUNT; ++i) {
        X509_free(lab->cert[i]);
        EVP_PKEY_free(lab->key[i]);
    }
    OPENSSL_clear_free(lab, sizeof *lab);
}

static int extension(X509 *x, X509 *issuer, int nid, const char *value) {
    X509V3_CTX ctx;
    X509V3_set_ctx(&ctx, issuer, x, NULL, NULL, 0);
    X509V3_set_ctx_nodb(&ctx);
    X509_EXTENSION *ext = X509V3_EXT_nconf_nid(NULL, &ctx, nid, value);
    if (!ext) return 0;
    int ok = X509_add_ext(x, ext, -1);
    X509_EXTENSION_free(ext);
    return ok;
}

static int issue(tn_lab *lab, unsigned i, const char *name) {
    int ca = i == ROOT || i == OTHER;
    unsigned signer = ca ? i : ROOT;
    EVP_PKEY *key = lab->key[i] = EVP_EC_gen("prime256v1");
    X509 *x = lab->cert[i] = X509_new();
    X509 *issuer = lab->cert[signer];
    if (!x || !key || !X509_set_version(x, 2) ||
        !ASN1_INTEGER_set(X509_get_serialNumber(x), i + 1) ||
        !X509_gmtime_adj(X509_getm_notBefore(x), -600) ||
        !X509_gmtime_adj(X509_getm_notAfter(x), 3600) ||
        !X509_set_pubkey(x, key) ||
        !X509_NAME_add_entry_by_txt(X509_get_subject_name(x), "CN", MBSTRING_ASC,
                                    (const unsigned char *)name, -1, -1, 0) ||
        !X509_set_issuer_name(x, X509_get_subject_name(issuer)) ||
        !extension(x, issuer, NID_basic_constraints, ca ? "critical,CA:TRUE" : "critical,CA:FALSE") ||
        !extension(x, issuer, NID_key_usage, ca ? "critical,keyCertSign,cRLSign" : "critical,digitalSignature") ||
        !extension(x, issuer, NID_subject_key_identifier, "hash")) return 0;
    if (!ca && (!extension(x, issuer, NID_authority_key_identifier, "keyid:always") ||
                !extension(x, issuer, NID_ext_key_usage, i == MEMBER ? "clientAuth" : "serverAuth") ||
                !extension(x, issuer, NID_subject_alt_name,
                           i == SERVICE ? "DNS:hub.test,IP:192.0.2.6,IP:2001:db8::6" :
                                          "DNS:member.test"))) return 0;
    return X509_sign(x, lab->key[signer], EVP_sha256()) > 0;
}

tn_lab *tn_lab_new(void) {
    tn_lab *lab = OPENSSL_zalloc(sizeof *lab);
    if (lab && issue(lab, ROOT, "Orchard") && issue(lab, OTHER, "Meadow") &&
        issue(lab, SERVICE, "Hub") && issue(lab, MEMBER, "Member") &&
        issue(lab, WRONG_USAGE, "Publisher")) return lab;
    tn_lab_free(lab);
    return NULL;
}

// IDs 0..4 are public certificates. IDs 12..14 are ephemeral leaf credentials.
int32_t tn_lab_der(tn_lab *lab, uint32_t id, unsigned char *out, size_t cap) {
    int n = -1;
    if (id < LAB_COUNT) {
        n = i2d_X509(lab->cert[id], NULL);
        if (n > 0 && (size_t)n <= cap) return i2d_X509(lab->cert[id], &out);
    } else if (id >= 12 && id < 10 + LAB_COUNT) {
        PKCS8_PRIV_KEY_INFO *p = EVP_PKEY2PKCS8(lab->key[id - 10]);
        if (!p) return -1;
        n = i2d_PKCS8_PRIV_KEY_INFO(p, NULL);
        if (n > 0 && (size_t)n <= cap) n = i2d_PKCS8_PRIV_KEY_INFO(p, &out);
        else n = -1;
        PKCS8_PRIV_KEY_INFO_free(p);
        if (n > 0) return n;
    }
    return -1;
}

static const unsigned char offer[] = { 4, 'i', 'n', 'k', '1' };
// The matching token comes second. Change only its final byte for rejection.
static const unsigned char common[] = { 4, 'i', 'n', 'k', '2', 4, 'i', 'n', 'k', '1' };
static const unsigned char disjoint[] = { 4, 'i', 'n', 'k', '2', 4, 'i', 'n', 'k', '3' };

static int choose(SSL *ssl, const unsigned char **selected, unsigned char *len,
                  const unsigned char *input, unsigned int n, void *arg) {
    (void)ssl;
    (void)arg;
    if (n != sizeof offer || memcmp(input, offer, n)) return SSL_TLSEXT_ERR_ALERT_FATAL;
    *selected = input + 1;
    *len = 4;
    return SSL_TLSEXT_ERR_OK;
}

// One independent OpenSSL endpoint. The lab owns both memory BIOs via SSL.
int32_t tn_lab_peer(tn_lab *lab, uint32_t server, uint32_t version, uint32_t scenario) {
    if (lab->peer || server > 1 || (version != 12 && version != 13) ||
        scenario > OVERLAP || (server && scenario != NORMAL)) return 0;
    lab->server = (int)server;
    lab->scenario = (int)scenario;
    lab->version = version == 12 ? TLS1_2_VERSION : TLS1_3_VERSION;
    unsigned id = server ? SERVICE : MEMBER;
    SSL_CTX *ctx = SSL_CTX_new(TLS_method());
    if (!ctx) return 0;
    int ok = 0;
    X509_STORE *roots = X509_STORE_new();
    if (!roots) goto done;
    SSL_CTX_set_cert_store(ctx, roots);
    if (!X509_STORE_add_cert(roots, lab->cert[ROOT]) ||
        !SSL_CTX_set_min_proto_version(ctx, lab->version) ||
        !SSL_CTX_set_max_proto_version(ctx, lab->version) ||
        !SSL_CTX_set_purpose(ctx, server ? X509_PURPOSE_SSL_CLIENT : X509_PURPOSE_SSL_SERVER))
        goto done;
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | (server ? SSL_VERIFY_FAIL_IF_NO_PEER_CERT : 0), NULL);
    if (scenario != NO_IDENTITY && (!SSL_CTX_use_certificate(ctx, lab->cert[id]) ||
                      !SSL_CTX_use_PrivateKey(ctx, lab->key[id]) ||
                      !SSL_CTX_check_private_key(ctx))) goto done;
    if (server) SSL_CTX_set_alpn_select_cb(ctx, choose, NULL);
    SSL *ssl = lab->peer = SSL_new(ctx);
    if (!ssl) goto done;
    SSL_set_hostflags(ssl, X509_CHECK_FLAG_NEVER_CHECK_SUBJECT | X509_CHECK_FLAG_NO_WILDCARDS);
    if (!SSL_set1_dnsname(ssl, server ? "member.test" : "hub.test")) goto done;
    if (server) SSL_set_accept_state(ssl);
    else {
        SSL_set_connect_state(ssl);
        if (!SSL_set_tlsext_host_name(ssl, "hub.test")) goto done;
        if (scenario == DISJOINT) {
            if (SSL_set_alpn_protos(ssl, disjoint, sizeof disjoint)) goto done;
        } else if (scenario == OVERLAP) {
            if (SSL_set_alpn_protos(ssl, common, sizeof common)) goto done;
        } else if (scenario != NO_OFFER && SSL_set_alpn_protos(ssl, offer, sizeof offer)) goto done;
    }
    BIO *input = BIO_new(BIO_s_mem());
    BIO *output = BIO_new(BIO_s_mem());
    if (!input || !output) {
        BIO_free(input);
        BIO_free(output);
        goto done;
    }
    BIO_set_mem_eof_return(input, -1);
    SSL_set_bio(ssl, input, output);
    ok = 1;
done:
    SSL_CTX_free(ctx);
    return ok;
}

static int checked(tn_lab *lab) {
    SSL *ssl = lab->peer;
    const unsigned char *name = NULL;
    unsigned int n = 0;
    SSL_get0_alpn_selected(ssl, &name, &n);
    if (SSL_version(ssl) != lab->version || !SSL_get0_peer_certificate(ssl) ||
        SSL_get_verify_result(ssl) != X509_V_OK || n != 4 || memcmp(name, "ink1", 4))
        return 0;
    const char *sni = SSL_get_servername(ssl, TLSEXT_NAMETYPE_host_name);
    return !lab->server || (sni && !strcmp(sni, "hub.test"));
}

// Run until stalled or complete with a fixed work budget. The peer reads
// the full binary request, checks each byte and sends its own response.
static int drive(tn_lab *lab) {
    SSL *ssl = lab->peer;
    for (unsigned i = 0; i < 32; ++i) {
        int rc;
        size_t n = 0;
        ERR_clear_error();
        switch (lab->stage) {
        case HANDSHAKE:
            rc = lab->server ? SSL_accept(ssl) : SSL_connect(ssl);
            if (rc == 1) {
                if (!checked(lab)) return 0;
                lab->stage = RECEIVE;
                continue;
            }
            break;
        case RECEIVE:
            rc = SSL_read_ex(ssl, lab->data + lab->received, PAYLOAD - lab->received, &n);
            if (rc == 1) {
                if (!n || (lab->scenario != NORMAL && lab->scenario != OVERLAP)) return 0;
                lab->received += n;
                if (lab->received == PAYLOAD) {
                    for (size_t j = 0; j < PAYLOAD; ++j) {
                        if (lab->data[j] != (unsigned char)j) return 0;
                        lab->data[j] = (unsigned char)(255 - (j % 256));
                    }
                    lab->stage = SEND;
                }
                continue;
            }
            break;
        case SEND:
            rc = SSL_write_ex(ssl, lab->data, PAYLOAD, &n);
            if (rc == 1) {
                if (n != PAYLOAD) return 0;
                lab->stage = FINISH;
                continue;
            }
            break;
        case FINISH:
            rc = SSL_shutdown(ssl);
            if (rc == 0) continue;
            if (rc == 1) {
                lab->stage = COMPLETE;
                return 1;
            }
            break;
        default: return 1;
        }
        int e = SSL_get_error(ssl, rc);
        if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) return 1;
        unsigned long detail = ERR_peek_last_error();
        int reason = ERR_GET_REASON(detail);
        if (e == SSL_ERROR_SSL && ERR_GET_LIB(detail) == ERR_LIB_SSL &&
            !lab->received &&
            ((lab->scenario == NO_IDENTITY && reason == SSL_R_TLSV13_ALERT_CERTIFICATE_REQUIRED) ||
             ((lab->scenario == NO_OFFER || lab->scenario == DISJOINT) &&
              reason == SSL_R_TLSV1_ALERT_NO_APPLICATION_PROTOCOL))) {
            lab->stage = ALERT;
            return 1;
        }
        return 0;
    }
    return 0;
}

// Return 1 after authenticated closure or 2 after the expected peer alert.
// Success accepts the entire input fragment. Output left in the memory BIO
// must be drained before a terminal result is reported.
int32_t tn_lab_step(tn_lab *lab, const unsigned char *in, size_t n,
                    unsigned char *out, size_t cap, size_t *used) {
    *used = 0;
    if (!lab->peer || n > 4096 || !cap || cap > 4096) return -1;
    BIO *reader = SSL_get_rbio(lab->peer);
    BIO *writer = SSL_get_wbio(lab->peer);
    if (BIO_ctrl_pending(reader) + n > 65536 || BIO_ctrl_pending(writer) > 65536) return -1;
    if (n && BIO_write(reader, in, (int)n) != (int)n) return -1;
    if (!drive(lab)) return -1;
    if (BIO_ctrl_pending(writer) && !BIO_read_ex(writer, out, cap, used)) return -1;
    if (BIO_ctrl_pending(writer)) return 0;
    return lab->stage == COMPLETE ? 1 : lab->stage == ALERT ? 2 : 0;
}
