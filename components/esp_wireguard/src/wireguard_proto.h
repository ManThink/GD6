#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "crypto/wg_crypto_util.h"

#ifdef __cplusplus
extern "C" {
#endif

/* WireGuard message types & wire sizes */
#define WG_MSG_HANDSHAKE_INIT     1u
#define WG_MSG_HANDSHAKE_RESP     2u
#define WG_MSG_COOKIE_REPLY       3u
#define WG_MSG_TRANSPORT_DATA     4u

#define WG_HANDSHAKE_INIT_LEN     148u
#define WG_HANDSHAKE_RESP_LEN     92u
#define WG_COOKIE_REPLY_LEN       64u
#define WG_TRANSPORT_HEADER_LEN   16u
#define WG_TRANSPORT_TAG_LEN      16u
#define WG_TRANSPORT_OVERHEAD     (WG_TRANSPORT_HEADER_LEN + WG_TRANSPORT_TAG_LEN)
#define WG_COOKIE_LEN             16u
#define WG_TAI64N_LEN             12u

/* WireGuard protocol timers (milliseconds) */
#define WG_REKEY_AFTER_TIME_MS    (120u * 1000u)
#define WG_REJECT_AFTER_TIME_MS   (180u * 1000u)
#define WG_REKEY_TIMEOUT_MS       (5u * 1000u)
#define WG_REKEY_ATTEMPT_TIME_MS  (90u * 1000u)
#define WG_KEEPALIVE_TIMEOUT_MS   (10u * 1000u)
#define WG_COOKIE_LIFETIME_MS     (120u * 1000u)

#define WG_REKEY_AFTER_MESSAGES   (1ULL << 60)
#define WG_REJECT_AFTER_MESSAGES  (UINT64_MAX - (1ULL << 13))

typedef struct {
    bool     valid;
    bool     is_initiator;
    uint32_t local_index;
    uint32_t remote_index;
    uint8_t  sending_key[WG_KEY_LEN];
    uint8_t  receiving_key[WG_KEY_LEN];
    uint64_t sending_counter;
    /* 128-bit sliding anti-replay window */
    bool     replay_initialized;
    uint64_t replay_top;
    uint64_t replay_bitmap[2];
    uint64_t created_ms;
} wg_keypair_t;

typedef struct {
    bool     active;
    uint32_t local_index;
    uint8_t  ephemeral_priv[WG_KEY_LEN];
    uint8_t  ephemeral_pub[WG_KEY_LEN];
    uint8_t  chaining_key[WG_KEY_LEN];
    uint8_t  hash[WG_KEY_LEN];
    uint64_t sent_ms;
} wg_handshake_t;

typedef struct {
    /* Local identity */
    uint8_t local_priv[WG_KEY_LEN];
    uint8_t local_pub[WG_KEY_LEN];
    uint8_t local_mac1_key[WG_KEY_LEN];

    /* Peer identity & precomputed values */
    uint8_t peer_pub[WG_KEY_LEN];
    uint8_t preshared_key[WG_KEY_LEN];
    uint8_t static_dh[WG_KEY_LEN];
    uint8_t peer_mac1_key[WG_KEY_LEN];
    uint8_t peer_cookie_key[WG_KEY_LEN];

    /* Handshake & keypair state */
    wg_handshake_t hs;
    wg_keypair_t   curr;
    wg_keypair_t   prev;

    /* Cookie reply state */
    bool     cookie_valid;
    uint8_t  cookie[WG_COOKIE_LEN];
    uint64_t cookie_ms;
    uint8_t  last_mac1_sent[16];
    bool     has_last_mac1;

    /* Monotonic TAI64N tracking */
    uint64_t last_tai_sec;
    uint32_t last_tai_nsec;
    uint8_t  peer_last_tai64n[WG_TAI64N_LEN];
    bool     peer_has_tai64n;

    /* Telemetry */
    uint32_t next_index_seed;
    uint64_t last_handshake_ms;
    int64_t  last_handshake_epoch;
    uint32_t handshake_count;
} wg_session_t;

/* Keypair utilities */
bool wg_proto_generate_keypair(char priv_b64[WG_KEY_B64_LEN + 1],
                               char pub_b64[WG_KEY_B64_LEN + 1]);
bool wg_proto_derive_public_key(const char *priv_b64,
                                char pub_b64[WG_KEY_B64_LEN + 1]);

/* Session lifecycle */
bool wg_session_init(wg_session_t *s,
                     const uint8_t local_priv[WG_KEY_LEN],
                     const uint8_t peer_pub[WG_KEY_LEN],
                     const uint8_t psk[WG_KEY_LEN] /* optional, NULL = zeros */);
void wg_session_destroy(wg_session_t *s);

/* Handshake creation & processing */
bool wg_session_create_initiation(wg_session_t *s,
                                  uint8_t out_msg[WG_HANDSHAKE_INIT_LEN],
                                  uint64_t now_ms,
                                  int64_t unix_sec,
                                  uint32_t unix_nsec);

bool wg_session_consume_response(wg_session_t *s,
                                 const uint8_t *msg, size_t len,
                                 uint64_t now_ms,
                                 int64_t unix_sec);

/* Responder path (used by loopback protocol tests and optional inbound handshakes) */
bool wg_session_process_initiation_and_respond(wg_session_t *s,
                                               const uint8_t *init_msg, size_t init_len,
                                               uint8_t out_resp[WG_HANDSHAKE_RESP_LEN],
                                               uint64_t now_ms,
                                               int64_t unix_sec);

/* Cookie Reply (Type 3) */
bool wg_session_consume_cookie_reply(wg_session_t *s,
                                     const uint8_t *msg, size_t len,
                                     uint64_t now_ms);

bool wg_session_create_cookie_reply(const wg_session_t *responder,
                                    uint32_t receiver_index,
                                    const uint8_t mac1[16],
                                    const uint8_t cookie[WG_COOKIE_LEN],
                                    uint8_t out_msg[WG_COOKIE_REPLY_LEN]);

/* Transport encryption / decryption */
bool wg_session_encrypt_transport(wg_session_t *s,
                                  uint8_t *dst, size_t dst_cap, size_t *out_len,
                                  const uint8_t *plaintext, size_t pt_len,
                                  uint64_t now_ms,
                                  bool *need_rekey);

bool wg_session_decrypt_transport(wg_session_t *s,
                                  uint8_t *dst, size_t dst_cap, size_t *out_len,
                                  const uint8_t *msg, size_t msg_len,
                                  uint64_t now_ms);

/* Liveness helpers */
bool wg_session_is_up(const wg_session_t *s, uint64_t now_ms);
bool wg_session_needs_rekey(const wg_session_t *s, uint64_t now_ms);

#ifdef __cplusplus
}
#endif
