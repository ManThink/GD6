#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/wg_blake2s.h"
#include "crypto/wg_chachapoly.h"
#include "crypto/wg_crypto_util.h"
#include "crypto/wg_x25519.h"
#include "wireguard_proto.h"

static int g_fails = 0;

/* Deterministic PRNG for host testing (xorshift64*). */
static uint64_t g_rng_state = 0x2545F4914F6CDD1DULL;

void wg_random_bytes(uint8_t *out, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        uint64_t x = g_rng_state;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        g_rng_state = x;
        out[i] = (uint8_t)((x * 0x2545F4914F6CDD1DULL) >> 56);
    }
}

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_fails++;
    }
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static size_t from_hex(uint8_t *out, const char *hex)
{
    size_t n = strlen(hex) / 2;
    for (size_t i = 0; i < n; i++) {
        out[i] = (uint8_t)((hex_nibble(hex[i * 2]) << 4) | hex_nibble(hex[i * 2 + 1]));
    }
    return n;
}

/* RFC 7748 Section 6.1 X25519 official test vectors */
static void test_x25519_rfc7748(void)
{
    uint8_t alice_priv[32], alice_pub[32], exp_alice_pub[32];
    uint8_t bob_priv[32], bob_pub[32], exp_bob_pub[32];
    uint8_t shared_ab[32], shared_ba[32], exp_shared[32];

    from_hex(alice_priv, "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    from_hex(exp_alice_pub, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
    from_hex(bob_priv, "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
    from_hex(exp_bob_pub, "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
    from_hex(exp_shared, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");

    wg_x25519_base(alice_pub, alice_priv);
    wg_x25519_base(bob_pub, bob_priv);
    expect(memcmp(alice_pub, exp_alice_pub, 32) == 0, "RFC7748 Alice pubkey");
    expect(memcmp(bob_pub, exp_bob_pub, 32) == 0, "RFC7748 Bob pubkey");

    expect(wg_x25519(shared_ab, alice_priv, bob_pub), "RFC7748 Alice->Bob DH");
    expect(wg_x25519(shared_ba, bob_priv, alice_pub), "RFC7748 Bob->Alice DH");
    expect(memcmp(shared_ab, exp_shared, 32) == 0, "RFC7748 shared AB matches vector");
    expect(memcmp(shared_ba, exp_shared, 32) == 0, "RFC7748 shared BA matches vector");

    /* Low-order zero point must be rejected */
    uint8_t zero_point[32];
    memset(zero_point, 0, sizeof(zero_point));
    expect(!wg_x25519(shared_ab, alice_priv, zero_point), "X25519 rejects all-zero point");
}

/* RFC 7693 Appendix A BLAKE2s-256("abc") official vector */
static void test_blake2s_rfc7693(void)
{
    uint8_t digest[32], expected[32];
    from_hex(expected, "508c5e8c327c14e2e1a72ba34eeb452f37458b209ed63a294d999b4c86675982");
    wg_blake2s(digest, 32, NULL, 0, (const uint8_t *)"abc", 3);
    expect(memcmp(digest, expected, 32) == 0, "RFC7693 BLAKE2s-256('abc')");

    /* Empty input BLAKE2s-256("") */
    from_hex(expected, "69217a3079908094e11121d042354a7c1f55b6482ca1a51e1b250dfd1ed0eef9");
    wg_blake2s(digest, 32, NULL, 0, (const uint8_t *)"", 0);
    expect(memcmp(digest, expected, 32) == 0, "RFC7693 BLAKE2s-256('')");
}

/* RFC 8439 Section 2.8.2 ChaCha20-Poly1305 official AEAD vector + XChaCha20 */
static void test_chachapoly_rfc8439(void)
{
    uint8_t key[32], nonce[12], aad[12];
    const char *pt_str =
        "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    size_t pt_len = strlen(pt_str);

    from_hex(key, "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    from_hex(nonce, "070000004041424344454647");
    from_hex(aad, "50515253c0c1c2c3c4c5c6c7");

    uint8_t exp_ct[128], exp_tag[16];
    from_hex(exp_ct,
             "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
             "3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b36"
             "92ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc"
             "3ff4def08e4b7a9de576d26586cec64b6116");
    from_hex(exp_tag, "1ae10b594f09e26a7e902ecbd0600691");

    uint8_t out[160], dec[160];
    wg_chacha20poly1305_encrypt(out, (const uint8_t *)pt_str, pt_len, aad, sizeof(aad), nonce, key);
    expect(memcmp(out, exp_ct, pt_len) == 0, "RFC8439 AEAD ciphertext");
    expect(memcmp(out + pt_len, exp_tag, 16) == 0, "RFC8439 AEAD tag");

    expect(wg_chacha20poly1305_decrypt(dec, out, pt_len + 16, aad, sizeof(aad), nonce, key),
           "RFC8439 AEAD decrypt valid");
    expect(memcmp(dec, pt_str, pt_len) == 0, "RFC8439 AEAD plaintext match");

    /* Tamper ciphertext -> decrypt must fail */
    out[5] ^= 0x01;
    expect(!wg_chacha20poly1305_decrypt(dec, out, pt_len + 16, aad, sizeof(aad), nonce, key),
           "RFC8439 AEAD tamper rejected");

    /* XChaCha20-Poly1305 round-trip */
    uint8_t xnonce[24];
    for (int i = 0; i < 24; i++) xnonce[i] = (uint8_t)(i + 1);
    uint8_t xct[48], xpt[32];
    wg_xaead_encrypt(xct, (const uint8_t *)"cookie-test-data", 16, aad, sizeof(aad), xnonce, key);
    expect(wg_xaead_decrypt(xpt, xct, 32, aad, sizeof(aad), xnonce, key), "XChaCha20 decrypt valid");
    expect(memcmp(xpt, "cookie-test-data", 16) == 0, "XChaCha20 plaintext match");
    xct[0] ^= 0x80;
    expect(!wg_xaead_decrypt(xpt, xct, 32, aad, sizeof(aad), xnonce, key), "XChaCha20 tamper rejected");
}

static void test_base64_and_keygen(void)
{
    char priv_b64[WG_KEY_B64_LEN + 1];
    char pub_b64[WG_KEY_B64_LEN + 1];
    char derived_b64[WG_KEY_B64_LEN + 1];

    expect(wg_proto_generate_keypair(priv_b64, pub_b64), "generate_keypair succeeds");
    expect(wg_key_validate_b64(priv_b64), "generated priv key valid b64");
    expect(wg_key_validate_b64(pub_b64), "generated pub key valid b64");
    expect(wg_proto_derive_public_key(priv_b64, derived_b64), "derive_public_key succeeds");
    expect(strcmp(pub_b64, derived_b64) == 0, "derived pubkey matches generated pubkey");

    expect(!wg_key_validate_b64(""), "reject empty key");
    expect(!wg_key_validate_b64("short"), "reject short key");
    /* Non-canonical trailing bits on char 42 ('B' has low bit 1) */
    expect(!wg_key_validate_b64("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAB="),
           "reject non-canonical base64 tail bits");
    expect(!wg_key_validate_b64("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA!"),
           "reject missing '=' padding");
}

static void run_noise_loopback(bool use_psk)
{
    uint8_t a_priv[32], a_pub[32], b_priv[32], b_pub[32], psk[32];
    wg_random_bytes(a_priv, 32);
    wg_x25519_clamp(a_priv);
    wg_x25519_base(a_pub, a_priv);

    wg_random_bytes(b_priv, 32);
    wg_x25519_clamp(b_priv);
    wg_x25519_base(b_pub, b_priv);

    wg_random_bytes(psk, 32);

    wg_session_t init_s, resp_s;
    expect(wg_session_init(&init_s, a_priv, b_pub, use_psk ? psk : NULL), "init initiator");
    expect(wg_session_init(&resp_s, b_priv, a_pub, use_psk ? psk : NULL), "init responder");

    uint8_t msg1[WG_HANDSHAKE_INIT_LEN];
    uint8_t msg2[WG_HANDSHAKE_RESP_LEN];

    expect(wg_session_create_initiation(&init_s, msg1, 1000, 1764204900, 123456),
           "create Type 1 initiation");
    expect(wg_session_process_initiation_and_respond(&resp_s, msg1, sizeof(msg1), msg2, 1010, 1764204900),
           "responder processes Type 1 and creates Type 2");
    expect(wg_session_consume_response(&init_s, msg2, sizeof(msg2), 1020, 1764204900),
           "initiator consumes Type 2 response");

    expect(wg_session_is_up(&init_s, 1020), "initiator session UP");
    expect(wg_session_is_up(&resp_s, 1020), "responder session UP");
    expect(init_s.handshake_count == 1 && resp_s.handshake_count == 1, "handshake_count == 1");

    /* Transport data A -> B */
    const uint8_t payload[] = "hello-gd6-wireguard-payload!";
    uint8_t wire[128], plain[128];
    size_t wire_len = 0, plain_len = 0;
    bool need_rekey = false;

    expect(wg_session_encrypt_transport(&init_s, wire, sizeof(wire), &wire_len,
                                        payload, sizeof(payload), 1050, &need_rekey),
           "encrypt A->B");
    expect(!need_rekey, "no rekey needed right after handshake");
    expect(wg_session_decrypt_transport(&resp_s, plain, sizeof(plain), &plain_len,
                                        wire, wire_len, 1060),
           "decrypt A->B");
    expect(plain_len >= sizeof(payload) && memcmp(plain, payload, sizeof(payload)) == 0,
           "decrypted payload matches A->B");

    /* Replay of identical packet must fail */
    expect(!wg_session_decrypt_transport(&resp_s, plain, sizeof(plain), &plain_len,
                                         wire, wire_len, 1070),
           "anti-replay rejects duplicate counter");

    /* Transport data B -> A (keepalive + data) */
    expect(wg_session_encrypt_transport(&resp_s, wire, sizeof(wire), &wire_len,
                                        NULL, 0, 1080, &need_rekey),
           "encrypt empty keepalive B->A");
    expect(wg_session_decrypt_transport(&init_s, plain, sizeof(plain), &plain_len,
                                        wire, wire_len, 1090),
           "decrypt empty keepalive B->A");
    expect(plain_len == 0, "keepalive decrypted length == 0");

    /* Advance counter > 128 and check old counter rejected */
    uint8_t old_pkt[128];
    size_t old_len = 0;
    expect(wg_session_encrypt_transport(&init_s, old_pkt, sizeof(old_pkt), &old_len,
                                        payload, 8, 1100, &need_rekey),
           "encrypt counter 1 (held back)");
    for (int i = 0; i < 140; i++) {
        expect(wg_session_encrypt_transport(&init_s, wire, sizeof(wire), &wire_len,
                                            payload, 8, 1200 + (uint64_t)i, &need_rekey),
               "encrypt burst");
    }
    expect(wg_session_decrypt_transport(&resp_s, plain, sizeof(plain), &plain_len,
                                        wire, wire_len, 1400),
           "decrypt high counter advances window");
    expect(!wg_session_decrypt_transport(&resp_s, plain, sizeof(plain), &plain_len,
                                         old_pkt, old_len, 1410),
           "anti-replay rejects packet older than 128 window");

    /* Cookie Reply (Type 3) -> next initiation fills non-zero MAC2 */
    uint8_t msg1_rekey[WG_HANDSHAKE_INIT_LEN];
    expect(wg_session_create_initiation(&init_s, msg1_rekey, 2000, 1764204800, 0),
           "TAI64N monotonic even when wall clock steps backward");
    uint8_t cookie[WG_COOKIE_LEN] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    uint8_t msg3[WG_COOKIE_REPLY_LEN];
    expect(wg_session_create_cookie_reply(&resp_s, init_s.hs.local_index,
                                          msg1_rekey + 116, cookie, msg3),
           "create Type 3 cookie reply");
    expect(wg_session_consume_cookie_reply(&init_s, msg3, sizeof(msg3), 2010),
           "consume Type 3 cookie reply");

    uint8_t msg1_with_cookie[WG_HANDSHAKE_INIT_LEN];
    expect(wg_session_create_initiation(&init_s, msg1_with_cookie, 2020, 1764204800, 0),
           "create initiation with cookie");
    expect(!wg_is_zero(msg1_with_cookie + 132, 16), "MAC2 populated after cookie reply");
    expect(wg_session_process_initiation_and_respond(&resp_s, msg1_with_cookie,
                                                     sizeof(msg1_with_cookie),
                                                     msg2, 2030, 1764204905),
           "responder accepts monotonic rekey initiation");

    /* Expiry after REJECT_AFTER_TIME_MS */
    expect(!wg_session_is_up(&init_s, 1020 + WG_REJECT_AFTER_TIME_MS + 1),
           "session expires after REJECT_AFTER_TIME");

    wg_session_destroy(&init_s);
    wg_session_destroy(&resp_s);
}

int main(void)
{
    test_x25519_rfc7748();
    test_blake2s_rfc7693();
    test_chachapoly_rfc8439();
    test_base64_and_keygen();
    run_noise_loopback(false);
    run_noise_loopback(true);

    if (g_fails) {
        fprintf(stderr, "%d test(s) failed\n", g_fails);
        return 1;
    }
    printf("ok\n");
    return 0;
}
