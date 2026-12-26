/* Fresh in-memory identities for the standalone consumer. */
#include <stdint.h>
#include <string.h>
#include <openssl/evp.h>
#include <openssl/x509v3.h>

typedef struct {
    uint64_t root, server, server_key, client, client_key;
} sizes;

static int extension(X509 *cert, X509 *issuer, int id, const char *text) {
    X509V3_CTX ctx;
    X509V3_set_ctx(&ctx, issuer, cert, NULL, NULL, 0);
    X509V3_set_ctx_nodb(&ctx);
    X509_EXTENSION *ext = X509V3_EXT_conf_nid(NULL, &ctx, id, text);
    if (!ext) return 0;
    int ok = X509_add_ext(cert, ext, -1);
    X509_EXTENSION_free(ext);
    return ok;
}

static X509 *issue(EVP_PKEY *key, X509 *root, EVP_PKEY *signer, int serial, const char *name) {
    X509 *cert = X509_new();
    X509_NAME *subject = X509_NAME_new();
    X509 *issuer = root ? root : cert;
    int ok = cert && subject && X509_set_version(cert, X509_VERSION_3) &&
        ASN1_INTEGER_set(X509_get_serialNumber(cert), serial) &&
        X509_gmtime_adj(X509_getm_notBefore(cert), -60) &&
        X509_gmtime_adj(X509_getm_notAfter(cert), 3600) &&
        X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_ASC,
                                   (const unsigned char *)name, -1, -1, 0) &&
        X509_set_subject_name(cert, subject) &&
        X509_set_issuer_name(cert, X509_get_subject_name(issuer)) &&
        X509_set_pubkey(cert, key) &&
        extension(cert, issuer, NID_basic_constraints,
                  root ? "critical,CA:FALSE" : "critical,CA:TRUE,pathlen:0") &&
        extension(cert, issuer, NID_key_usage,
                  root ? "critical,digitalSignature" : "critical,keyCertSign,cRLSign") &&
        extension(cert, issuer, NID_subject_key_identifier, "hash");
    if (ok && root)
        ok = extension(cert, issuer, NID_authority_key_identifier, "keyid:always") &&
             extension(cert, issuer, NID_ext_key_usage, serial == 2 ? "serverAuth" : "clientAuth") &&
             extension(cert, issuer, NID_subject_alt_name,
                       serial == 2 ? "DNS:unit.test,IP:192.0.2.5" : "DNS:sender.test");
    X509_NAME_free(subject);
    if (!ok || X509_sign(cert, signer, EVP_sha256()) <= 0) {
        X509_free(cert);
        return NULL;
    }
    return cert;
}

static int certificate(X509 *cert, uint8_t *dst, size_t cap, uint64_t *size) {
    int n = i2d_X509(cert, NULL);
    if (n <= 0 || (size_t)n > cap || i2d_X509(cert, &dst) != n) return 0;
    *size = (uint64_t)n;
    return 1;
}

static int private_der(EVP_PKEY *key, uint8_t *dst, size_t cap, uint64_t *size) {
    int n = i2d_PrivateKey(key, NULL);
    if (n <= 0 || (size_t)n > cap || i2d_PrivateKey(key, &dst) != n) return 0;
    *size = (uint64_t)n;
    return 1;
}

int32_t tq_fixture(uint8_t *ca, size_t a, uint8_t *server, size_t b, uint8_t *sk, size_t c,
                   uint8_t *client, size_t d, uint8_t *ck, size_t e, sizes *out) {
    EVP_PKEY *authority = EVP_EC_gen("prime256v1");
    EVP_PKEY *host = EVP_EC_gen("prime256v1");
    EVP_PKEY *sender = EVP_EC_gen("prime256v1");
    X509 *root = authority ? issue(authority, NULL, authority, 1, "Ephemeral CA") : NULL;
    X509 *one = root && host ? issue(host, root, authority, 2, "unit.test") : NULL;
    X509 *two = root && sender ? issue(sender, root, authority, 3, "sender.test") : NULL;
    int ok = root && one && two &&
             certificate(root, ca, a, &out->root) &&
             certificate(one, server, b, &out->server) &&
             certificate(two, client, d, &out->client) &&
             private_der(host, sk, c, &out->server_key) &&
             private_der(sender, ck, e, &out->client_key);
    if (!ok) {
        OPENSSL_cleanse(sk, c);
        OPENSSL_cleanse(ck, e);
    }
    X509_free(one);
    X509_free(two);
    X509_free(root);
    EVP_PKEY_free(host);
    EVP_PKEY_free(sender);
    EVP_PKEY_free(authority);
    return ok;
}
