#include "wireguard_proto.h"

#include <string.h>

#include "crypto/wg_blake2s.h"
#include "crypto/wg_chachapoly.h"
#include "crypto/wg_x25519.h"

static const uint8_t k_construction[] = "Noise_IKpsk2_25519_ChaChaPoly_BLAKE2s";
static const uint8_t k_identifier[]   = "WireGuard v1 zx2c4 Jason@zx2c4.com";
static const uint8_t k_label_mac1[]   = "mac1----";
static const uint8_t k_label_cookie[] = "cookie--";

#define WG_TAI64_EPOCH_OFFSET  4611686018427387914ULL /* 2^62 + 10 */

static void mix_hash(uint8_t hash[32], const uint8_t *data, size_t len)
{
    wg_blake2s_ctx_t ctx;
    wg_blake2s_init(&ctx, 32, NULL, 0);
    wg_blake2s_update(&ctx, hash, 32);
    if (data && len > 0) {
        wg_blake2s_update(&ctx, data, len);
    }
    wg_blake2s_final(&ctx, hash);
}

static void derive_label_key(uint8_t out[32], const uint8_t label[8], const uint8_t pub[32])
{
    wg_blake2s_ctx_t ctx;
    wg_blake2s_init(&ctx, 32, NULL, 0);
    wg_blake2s_update(&ctx, label, 8);
    wg_blake2s_update(&ctx, pub, 32);
    wg_blake2s_final(&ctx, out);
}

static void init_chaining_and_hash(uint8_t ck[32], uint8_t h[32])
{
    wg_blake2s(ck, 32, NULL, 0, k_construction, sizeof(k_construction) - 1);
    wg_blake2s_ctx_t ctx;
    wg_blake2s_init(&ctx, 32, NULL, 0);
    wg_blake2s_update(&ctx, ck, 32);
    wg_blake2s_update(&ctx, k_identifier, sizeof(k_identifier) - 1);
    wg_blake2s_final(&ctx, h);
}

static void compute_mac16(uint8_t out[16], const uint8_t key[32], const uint8_t *msg, size_t len)
{
    wg_blake2s(out, 16, key, 32, msg, len);
}

static uint32_t alloc_local_index(wg_session_t *s)
{
    uint8_t rnd[4];
    wg_random_bytes(rnd, sizeof(rnd));
    uint32_t idx = wg_load_le32(rnd) ^ (++s->next_index_seed);
    if (idx == 0) idx = 1;
    return idx;
}

static void make_tai64n(wg_session_t *s, uint8_t out[WG_TAI64N_LEN],
                        int64_t unix_sec, uint32_t unix_nsec)
{
    uint64_t sec = (unix_sec > 0 ? (uint64_t)unix_sec : 0ULL) + WG_TAI64_EPOCH_OFFSET;
    uint32_t nsec = unix_nsec % 1000000000u;

    /* Enforce strict monotonicity across handshakes even if NTP steps backward. */
    if (sec < s->last_tai_sec || (sec == s->last_tai_sec && nsec <= s->last_tai_nsec)) {
        sec = s->last_tai_sec;
        nsec = s->last_tai_nsec + 1u;
        if (nsec >= 1000000000u) {
            nsec = 0;
            sec++;
        }
    }
    s->last_tai_sec = sec;
    s->last_tai_nsec = nsec;

    wg_store_be64(out, sec);
    wg_store_be32(out + 8, nsec);
}

static bool keypair_expired(const wg_keypair_t *kp, uint64_t now_ms)
{
    if (!kp || !kp->valid) return true;
    return (now_ms >= kp->created_ms) && ((now_ms - kp->created_ms) >= WG_REJECT_AFTER_TIME_MS);
}

static bool replay_check_only(const wg_keypair_t *kp, uint64_t counter)
{
    if (counter >= WG_REJECT_AFTER_MESSAGES) return false;
    if (!kp->replay_initialized) return true;
    if (counter > kp->replay_top) return true;
    uint64_t diff = kp->replay_top - counter;
    if (diff >= 128u) return false;
    uint64_t word = kp->replay_bitmap[diff >> 6];
    return ((word >> (diff & 63u)) & 1ULL) == 0ULL;
}

static void replay_commit(wg_keypair_t *kp, uint64_t counter)
{
    if (!kp->replay_initialized) {
        kp->replay_initialized = true;
        kp->replay_top = counter;
        kp->replay_bitmap[0] = 1ULL;
        kp->replay_bitmap[1] = 0ULL;
        return;
    }

    if (counter > kp->replay_top) {
        uint64_t shift = counter - kp->replay_top;
        if (shift >= 128u) {
            kp->replay_bitmap[0] = 0ULL;
            kp->replay_bitmap[1] = 0ULL;
        } else if (shift >= 64u) {
            kp->replay_bitmap[1] = kp->replay_bitmap[0] << (shift - 64u);
            kp->replay_bitmap[0] = 0ULL;
        } else {
            kp->replay_bitmap[1] = (kp->replay_bitmap[1] << shift) |
                                   (kp->replay_bitmap[0] >> (64u - shift));
            kp->replay_bitmap[0] <<= shift;
        }
        kp->replay_bitmap[0] |= 1ULL;
        kp->replay_top = counter;
    } else {
        uint64_t diff = kp->replay_top - counter;
        if (diff < 128u) {
            kp->replay_bitmap[diff >> 6] |= (1ULL << (diff & 63u));
        }
    }
}

bool wg_proto_generate_keypair(char priv_b64[WG_KEY_B64_LEN + 1],
                               char pub_b64[WG_KEY_B64_LEN + 1])
{
    if (!priv_b64 || !pub_b64) return false;
    uint8_t priv[WG_KEY_LEN];
    uint8_t pub[WG_KEY_LEN];

    wg_random_bytes(priv, sizeof(priv));
    wg_x25519_clamp(priv);
    wg_x25519_base(pub, priv);

    bool ok = wg_base64_encode_key(priv, priv_b64) &&
              wg_base64_encode_key(pub, pub_b64);
    wg_memzero(priv, sizeof(priv));
    wg_memzero(pub, sizeof(pub));
    return ok;
}

bool wg_proto_derive_public_key(const char *priv_b64,
                                char pub_b64[WG_KEY_B64_LEN + 1])
{
    if (!priv_b64 || !pub_b64) return false;
    uint8_t priv[WG_KEY_LEN];
    uint8_t pub[WG_KEY_LEN];
    if (!wg_base64_decode_key(priv_b64, priv)) {
        return false;
    }
    wg_x25519_base(pub, priv);
    bool ok = wg_base64_encode_key(pub, pub_b64);
    wg_memzero(priv, sizeof(priv));
    wg_memzero(pub, sizeof(pub));
    return ok;
}

bool wg_session_init(wg_session_t *s,
                     const uint8_t local_priv[WG_KEY_LEN],
                     const uint8_t peer_pub[WG_KEY_LEN],
                     const uint8_t psk[WG_KEY_LEN])
{
    if (!s || !local_priv || !peer_pub) return false;
    wg_memzero(s, sizeof(*s));

    memcpy(s->local_priv, local_priv, WG_KEY_LEN);
    wg_x25519_clamp(s->local_priv);
    wg_x25519_base(s->local_pub, s->local_priv);
    memcpy(s->peer_pub, peer_pub, WG_KEY_LEN);
    if (psk) {
        memcpy(s->preshared_key, psk, WG_KEY_LEN);
    }

    if (!wg_x25519(s->static_dh, s->local_priv, s->peer_pub)) {
        wg_memzero(s, sizeof(*s));
        return false;
    }

    derive_label_key(s->local_mac1_key, k_label_mac1, s->local_pub);
    derive_label_key(s->peer_mac1_key, k_label_mac1, s->peer_pub);
    derive_label_key(s->peer_cookie_key, k_label_cookie, s->peer_pub);
    return true;
}

void wg_session_destroy(wg_session_t *s)
{
    if (!s) return;
    wg_memzero(s, sizeof(*s));
}

bool wg_session_create_initiation(wg_session_t *s,
                                  uint8_t out_msg[WG_HANDSHAKE_INIT_LEN],
                                  uint64_t now_ms,
                                  int64_t unix_sec,
                                  uint32_t unix_nsec)
{
    if (!s || !out_msg) return false;

    uint8_t ck[32], h[32], k[32], dh[32], tai[WG_TAI64N_LEN];
    init_chaining_and_hash(ck, h);
    mix_hash(h, s->peer_pub, WG_KEY_LEN);

    wg_memzero(&s->hs, sizeof(s->hs));
    wg_random_bytes(s->hs.ephemeral_priv, WG_KEY_LEN);
    wg_x25519_clamp(s->hs.ephemeral_priv);
    wg_x25519_base(s->hs.ephemeral_pub, s->hs.ephemeral_priv);
    s->hs.local_index = alloc_local_index(s);

    memset(out_msg, 0, WG_HANDSHAKE_INIT_LEN);
    out_msg[0] = WG_MSG_HANDSHAKE_INIT;
    wg_store_le32(out_msg + 4, s->hs.local_index);
    memcpy(out_msg + 8, s->hs.ephemeral_pub, WG_KEY_LEN);

    wg_kdf1(ck, ck, s->hs.ephemeral_pub, WG_KEY_LEN);
    mix_hash(h, s->hs.ephemeral_pub, WG_KEY_LEN);

    if (!wg_x25519(dh, s->hs.ephemeral_priv, s->peer_pub)) {
        goto fail;
    }
    wg_kdf2(ck, k, ck, dh, WG_KEY_LEN);
    wg_aead_encrypt(out_msg + 40, s->local_pub, WG_KEY_LEN, h, 32, 0, k);
    mix_hash(h, out_msg + 40, WG_KEY_LEN + WG_AEAD_TAG_LEN);

    wg_kdf2(ck, k, ck, s->static_dh, WG_KEY_LEN);
    make_tai64n(s, tai, unix_sec, unix_nsec);
    wg_aead_encrypt(out_msg + 88, tai, WG_TAI64N_LEN, h, 32, 0, k);
    mix_hash(h, out_msg + 88, WG_TAI64N_LEN + WG_AEAD_TAG_LEN);

    /* MAC1 over bytes 0..115 */
    compute_mac16(out_msg + 116, s->peer_mac1_key, out_msg, 116);
    memcpy(s->last_mac1_sent, out_msg + 116, 16);
    s->has_last_mac1 = true;

    /* MAC2 over bytes 0..131 if fresh cookie available */
    if (s->cookie_valid && now_ms >= s->cookie_ms &&
        (now_ms - s->cookie_ms) < WG_COOKIE_LIFETIME_MS) {
        wg_blake2s(out_msg + 132, 16, s->cookie, WG_COOKIE_LEN, out_msg, 132);
    } else {
        memset(out_msg + 132, 0, 16);
    }

    memcpy(s->hs.chaining_key, ck, 32);
    memcpy(s->hs.hash, h, 32);
    s->hs.active = true;
    s->hs.sent_ms = now_ms;

    wg_memzero(ck, sizeof(ck));
    wg_memzero(h, sizeof(h));
    wg_memzero(k, sizeof(k));
    wg_memzero(dh, sizeof(dh));
    wg_memzero(tai, sizeof(tai));
    return true;

fail:
    wg_memzero(&s->hs, sizeof(s->hs));
    wg_memzero(ck, sizeof(ck));
    wg_memzero(h, sizeof(h));
    wg_memzero(k, sizeof(k));
    wg_memzero(dh, sizeof(dh));
    wg_memzero(tai, sizeof(tai));
    return false;
}

bool wg_session_consume_response(wg_session_t *s,
                                 const uint8_t *msg, size_t len,
                                 uint64_t now_ms,
                                 int64_t unix_sec)
{
    if (!s || !msg || len != WG_HANDSHAKE_RESP_LEN) return false;
    if (msg[0] != WG_MSG_HANDSHAKE_RESP || msg[1] != 0 || msg[2] != 0 || msg[3] != 0) return false;
    if (!s->hs.active) return false;

    uint8_t expected_mac1[16];
    compute_mac16(expected_mac1, s->local_mac1_key, msg, 60);
    if (!wg_consttime_eq(expected_mac1, msg + 60, 16)) {
        return false;
    }

    uint32_t remote_index = wg_load_le32(msg + 4);
    uint32_t receiver_index = wg_load_le32(msg + 8);
    if (receiver_index != s->hs.local_index) {
        return false;
    }

    const uint8_t *peer_eph = msg + 12;
    const uint8_t *enc_empty = msg + 44;

    uint8_t ck[32], h[32], dh[32], tau[32], k[32];
    memcpy(ck, s->hs.chaining_key, 32);
    memcpy(h, s->hs.hash, 32);

    wg_kdf1(ck, ck, peer_eph, WG_KEY_LEN);
    mix_hash(h, peer_eph, WG_KEY_LEN);

    if (!wg_x25519(dh, s->hs.ephemeral_priv, peer_eph)) goto fail;
    wg_kdf1(ck, ck, dh, WG_KEY_LEN);

    if (!wg_x25519(dh, s->local_priv, peer_eph)) goto fail;
    wg_kdf1(ck, ck, dh, WG_KEY_LEN);

    wg_kdf3(ck, tau, k, ck, s->preshared_key, WG_KEY_LEN);
    mix_hash(h, tau, 32);

    if (!wg_aead_decrypt(NULL, enc_empty, WG_AEAD_TAG_LEN, h, 32, 0, k)) {
        goto fail;
    }
    mix_hash(h, enc_empty, WG_AEAD_TAG_LEN);

    /* Promote old current keypair to prev and install new transport keys */
    wg_keypair_t next_kp;
    wg_memzero(&next_kp, sizeof(next_kp));
    wg_kdf2(next_kp.sending_key, next_kp.receiving_key, ck, NULL, 0);
    next_kp.valid = true;
    next_kp.is_initiator = true;
    next_kp.local_index = s->hs.local_index;
    next_kp.remote_index = remote_index;
    next_kp.created_ms = now_ms;

    wg_memzero(&s->prev, sizeof(s->prev));
    if (s->curr.valid) {
        s->prev = s->curr;
    }
    s->curr = next_kp;
    s->last_handshake_ms = now_ms;
    s->last_handshake_epoch = unix_sec;
    s->handshake_count++;

    wg_memzero(&s->hs, sizeof(s->hs));
    wg_memzero(&next_kp, sizeof(next_kp));
    wg_memzero(ck, sizeof(ck));
    wg_memzero(h, sizeof(h));
    wg_memzero(dh, sizeof(dh));
    wg_memzero(tau, sizeof(tau));
    wg_memzero(k, sizeof(k));
    return true;

fail:
    wg_memzero(ck, sizeof(ck));
    wg_memzero(h, sizeof(h));
    wg_memzero(dh, sizeof(dh));
    wg_memzero(tau, sizeof(tau));
    wg_memzero(k, sizeof(k));
    return false;
}

bool wg_session_process_initiation_and_respond(wg_session_t *s,
                                               const uint8_t *init_msg, size_t init_len,
                                               uint8_t out_resp[WG_HANDSHAKE_RESP_LEN],
                                               uint64_t now_ms,
                                               int64_t unix_sec)
{
    if (!s || !init_msg || init_len != WG_HANDSHAKE_INIT_LEN || !out_resp) return false;
    if (init_msg[0] != WG_MSG_HANDSHAKE_INIT || init_msg[1] != 0 || init_msg[2] != 0 || init_msg[3] != 0) {
        return false;
    }

    uint8_t expected_mac1[16];
    compute_mac16(expected_mac1, s->local_mac1_key, init_msg, 116);
    if (!wg_consttime_eq(expected_mac1, init_msg + 116, 16)) {
        return false;
    }

    uint32_t init_sender = wg_load_le32(init_msg + 4);
    const uint8_t *init_eph = init_msg + 8;
    const uint8_t *enc_static = init_msg + 40;
    const uint8_t *enc_ts = init_msg + 88;

    uint8_t ck[32], h[32], k[32], dh[32], tau[32];
    uint8_t peer_static[32], ts[WG_TAI64N_LEN];
    uint8_t resp_eph_priv[32], resp_eph_pub[32];

    init_chaining_and_hash(ck, h);
    mix_hash(h, s->local_pub, WG_KEY_LEN);
    wg_kdf1(ck, ck, init_eph, WG_KEY_LEN);
    mix_hash(h, init_eph, WG_KEY_LEN);

    if (!wg_x25519(dh, s->local_priv, init_eph)) goto fail;
    wg_kdf2(ck, k, ck, dh, WG_KEY_LEN);
    if (!wg_aead_decrypt(peer_static, enc_static, WG_KEY_LEN + WG_AEAD_TAG_LEN, h, 32, 0, k)) {
        goto fail;
    }
    if (!wg_consttime_eq(peer_static, s->peer_pub, WG_KEY_LEN)) {
        goto fail;
    }
    mix_hash(h, enc_static, WG_KEY_LEN + WG_AEAD_TAG_LEN);

    wg_kdf2(ck, k, ck, s->static_dh, WG_KEY_LEN);
    if (!wg_aead_decrypt(ts, enc_ts, WG_TAI64N_LEN + WG_AEAD_TAG_LEN, h, 32, 0, k)) {
        goto fail;
    }
    if (s->peer_has_tai64n && memcmp(ts, s->peer_last_tai64n, WG_TAI64N_LEN) <= 0) {
        goto fail;
    }
    mix_hash(h, enc_ts, WG_TAI64N_LEN + WG_AEAD_TAG_LEN);

    /* Build Type 2 Handshake Response */
    wg_random_bytes(resp_eph_priv, WG_KEY_LEN);
    wg_x25519_clamp(resp_eph_priv);
    wg_x25519_base(resp_eph_pub, resp_eph_priv);
    uint32_t local_idx = alloc_local_index(s);

    memset(out_resp, 0, WG_HANDSHAKE_RESP_LEN);
    out_resp[0] = WG_MSG_HANDSHAKE_RESP;
    wg_store_le32(out_resp + 4, local_idx);
    wg_store_le32(out_resp + 8, init_sender);
    memcpy(out_resp + 12, resp_eph_pub, WG_KEY_LEN);

    wg_kdf1(ck, ck, resp_eph_pub, WG_KEY_LEN);
    mix_hash(h, resp_eph_pub, WG_KEY_LEN);

    if (!wg_x25519(dh, resp_eph_priv, init_eph)) goto fail;
    wg_kdf1(ck, ck, dh, WG_KEY_LEN);

    if (!wg_x25519(dh, resp_eph_priv, s->peer_pub)) goto fail;
    wg_kdf1(ck, ck, dh, WG_KEY_LEN);

    wg_kdf3(ck, tau, k, ck, s->preshared_key, WG_KEY_LEN);
    mix_hash(h, tau, 32);

    wg_aead_encrypt(out_resp + 44, NULL, 0, h, 32, 0, k);
    mix_hash(h, out_resp + 44, WG_AEAD_TAG_LEN);

    compute_mac16(out_resp + 60, s->peer_mac1_key, out_resp, 60);
    memset(out_resp + 76, 0, 16);

    memcpy(s->peer_last_tai64n, ts, WG_TAI64N_LEN);
    s->peer_has_tai64n = true;

    /* Responder transport keys are reversed relative to initiator */
    wg_keypair_t next_kp;
    wg_memzero(&next_kp, sizeof(next_kp));
    wg_kdf2(next_kp.receiving_key, next_kp.sending_key, ck, NULL, 0);
    next_kp.valid = true;
    next_kp.is_initiator = false;
    next_kp.local_index = local_idx;
    next_kp.remote_index = init_sender;
    next_kp.created_ms = now_ms;

    wg_memzero(&s->prev, sizeof(s->prev));
    if (s->curr.valid) {
        s->prev = s->curr;
    }
    s->curr = next_kp;
    s->last_handshake_ms = now_ms;
    s->last_handshake_epoch = unix_sec;
    s->handshake_count++;

    wg_memzero(&next_kp, sizeof(next_kp));
    wg_memzero(ck, sizeof(ck));
    wg_memzero(h, sizeof(h));
    wg_memzero(k, sizeof(k));
    wg_memzero(dh, sizeof(dh));
    wg_memzero(tau, sizeof(tau));
    wg_memzero(peer_static, sizeof(peer_static));
    wg_memzero(resp_eph_priv, sizeof(resp_eph_priv));
    return true;

fail:
    wg_memzero(ck, sizeof(ck));
    wg_memzero(h, sizeof(h));
    wg_memzero(k, sizeof(k));
    wg_memzero(dh, sizeof(dh));
    wg_memzero(tau, sizeof(tau));
    wg_memzero(peer_static, sizeof(peer_static));
    wg_memzero(resp_eph_priv, sizeof(resp_eph_priv));
    return false;
}

bool wg_session_consume_cookie_reply(wg_session_t *s,
                                     const uint8_t *msg, size_t len,
                                     uint64_t now_ms)
{
    if (!s || !msg || len != WG_COOKIE_REPLY_LEN) return false;
    if (msg[0] != WG_MSG_COOKIE_REPLY || msg[1] != 0 || msg[2] != 0 || msg[3] != 0) return false;
    if (!s->has_last_mac1) return false;

    uint32_t receiver_index = wg_load_le32(msg + 4);
    if (s->hs.active && receiver_index != s->hs.local_index) {
        return false;
    }

    uint8_t decrypted[WG_COOKIE_LEN];
    if (!wg_xaead_decrypt(decrypted, msg + 32, WG_COOKIE_LEN + WG_AEAD_TAG_LEN,
                          s->last_mac1_sent, 16, msg + 8, s->peer_cookie_key)) {
        wg_memzero(decrypted, sizeof(decrypted));
        return false;
    }

    memcpy(s->cookie, decrypted, WG_COOKIE_LEN);
    s->cookie_ms = now_ms;
    s->cookie_valid = true;
    wg_memzero(decrypted, sizeof(decrypted));
    return true;
}

bool wg_session_create_cookie_reply(const wg_session_t *responder,
                                    uint32_t receiver_index,
                                    const uint8_t mac1[16],
                                    const uint8_t cookie[WG_COOKIE_LEN],
                                    uint8_t out_msg[WG_COOKIE_REPLY_LEN])
{
    if (!responder || !mac1 || !cookie || !out_msg) return false;
    uint8_t cookie_key[32];
    derive_label_key(cookie_key, k_label_cookie, responder->local_pub);

    memset(out_msg, 0, WG_COOKIE_REPLY_LEN);
    out_msg[0] = WG_MSG_COOKIE_REPLY;
    wg_store_le32(out_msg + 4, receiver_index);
    wg_random_bytes(out_msg + 8, WG_XAEAD_NONCE_LEN);
    wg_xaead_encrypt(out_msg + 32, cookie, WG_COOKIE_LEN, mac1, 16, out_msg + 8, cookie_key);

    wg_memzero(cookie_key, sizeof(cookie_key));
    return true;
}

bool wg_session_encrypt_transport(wg_session_t *s,
                                  uint8_t *dst, size_t dst_cap, size_t *out_len,
                                  const uint8_t *plaintext, size_t pt_len,
                                  uint64_t now_ms,
                                  bool *need_rekey)
{
    if (need_rekey) *need_rekey = false;
    if (!s || !dst || !out_len) return false;
    if (keypair_expired(&s->curr, now_ms)) return false;
    if (s->curr.sending_counter >= WG_REJECT_AFTER_MESSAGES) return false;

    /* WireGuard pads non-empty transport payloads to a multiple of 16 bytes. */
    size_t padded_len = (pt_len + 15u) & ~15u;
    size_t total_len = WG_TRANSPORT_HEADER_LEN + padded_len + WG_TRANSPORT_TAG_LEN;
    if (total_len > dst_cap) return false;

    uint64_t counter = s->curr.sending_counter++;

    dst[0] = WG_MSG_TRANSPORT_DATA;
    dst[1] = 0;
    dst[2] = 0;
    dst[3] = 0;
    wg_store_le32(dst + 4, s->curr.remote_index);
    wg_store_le64(dst + 8, counter);

    /* Copy plaintext + zero padding into dst+16 (allow in-place), then encrypt. */
    if (pt_len > 0 && plaintext && plaintext != (dst + WG_TRANSPORT_HEADER_LEN)) {
        memcpy(dst + WG_TRANSPORT_HEADER_LEN, plaintext, pt_len);
    }
    if (padded_len > pt_len) {
        memset(dst + WG_TRANSPORT_HEADER_LEN + pt_len, 0, padded_len - pt_len);
    }

    wg_aead_encrypt(dst + WG_TRANSPORT_HEADER_LEN,
                    dst + WG_TRANSPORT_HEADER_LEN, padded_len,
                    NULL, 0, counter, s->curr.sending_key);

    *out_len = total_len;
    if (need_rekey) {
        if (counter >= WG_REKEY_AFTER_MESSAGES ||
            (now_ms >= s->curr.created_ms &&
             (now_ms - s->curr.created_ms) >= WG_REKEY_AFTER_TIME_MS)) {
            *need_rekey = true;
        }
    }
    return true;
}

bool wg_session_decrypt_transport(wg_session_t *s,
                                  uint8_t *dst, size_t dst_cap, size_t *out_len,
                                  const uint8_t *msg, size_t msg_len,
                                  uint64_t now_ms)
{
    if (!s || !msg || !out_len) return false;
    if (msg_len < WG_TRANSPORT_OVERHEAD) return false;
    if (msg[0] != WG_MSG_TRANSPORT_DATA || msg[1] != 0 || msg[2] != 0 || msg[3] != 0) return false;

    uint32_t receiver_index = wg_load_le32(msg + 4);
    uint64_t counter = wg_load_le64(msg + 8);
    size_t ct_len = msg_len - WG_TRANSPORT_HEADER_LEN;
    size_t pt_len = ct_len - WG_TRANSPORT_TAG_LEN;
    if (pt_len > dst_cap) return false;

    wg_keypair_t *kp = NULL;
    if (s->curr.valid && s->curr.local_index == receiver_index) {
        kp = &s->curr;
    } else if (s->prev.valid && s->prev.local_index == receiver_index) {
        kp = &s->prev;
    }
    if (!kp || keypair_expired(kp, now_ms)) return false;
    if (!replay_check_only(kp, counter)) return false;

    if (!wg_aead_decrypt(dst, msg + WG_TRANSPORT_HEADER_LEN, ct_len,
                         NULL, 0, counter, kp->receiving_key)) {
        return false;
    }

    replay_commit(kp, counter);
    *out_len = pt_len;
    return true;
}

bool wg_session_is_up(const wg_session_t *s, uint64_t now_ms)
{
    if (!s) return false;
    return !keypair_expired(&s->curr, now_ms);
}

bool wg_session_needs_rekey(const wg_session_t *s, uint64_t now_ms)
{
    if (!s || !s->curr.valid) return true;
    if (s->curr.sending_counter >= WG_REKEY_AFTER_MESSAGES) return true;
    return (now_ms >= s->curr.created_ms) &&
           ((now_ms - s->curr.created_ms) >= WG_REKEY_AFTER_TIME_MS);
}
