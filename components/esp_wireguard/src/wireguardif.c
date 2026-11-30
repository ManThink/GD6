#include "esp_wireguard.h"

#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "lwip/err.h"
#include "lwip/ip.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"
#include "lwip/timeouts.h"
#include "lwip/udp.h"

#include "crypto/wg_crypto_util.h"
#include "wireguard_proto.h"
#include "wireguard_route.h"

static const char *TAG = "esp_wg";

#define WG_TX_QUEUE_CAP      4
#define WG_SCRATCH_BUF_SIZE  1600u
#define WG_TMR_INTERVAL_MS   1000u

typedef struct esp_wireguard_dev {
    struct netif      netif;              /* Keep netif in internal RAM */
    struct udp_pcb   *udp_pcb;
    struct netif     *underlying_netif;

    ip4_addr_t        local_ip;
    ip4_addr_t        endpoint_ip;
    uint16_t          endpoint_port;
    uint16_t          listen_port;
    uint16_t          mtu;
    uint16_t          persistent_keepalive_s;

    bool              connected;
    bool              timer_armed;

    wg_session_t      session;
    wg_route_table_t  route_table;

    /* Bounded pending TX queue while initial handshake completes */
    struct pbuf      *tx_queue[WG_TX_QUEUE_CAP];
    size_t            tx_queue_len;

    /* Scratch buffers allocated outside tcpip_thread stack */
    uint8_t          *tx_buf;
    uint8_t          *rx_buf;

    /* Activity timestamps (monotonic ms) & counters */
    uint64_t          last_tx_ms;
    uint64_t          last_rx_ms;
    uint64_t          tx_bytes;
    uint64_t          rx_bytes;
    uint32_t          tx_packets;
    uint32_t          rx_packets;
} esp_wireguard_dev_t;

static uint64_t wg_now_ms(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000);
}

static void wg_wall_time(int64_t *sec, uint32_t *nsec)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (sec) *sec = (int64_t)tv.tv_sec;
    if (nsec) *nsec = (uint32_t)(tv.tv_usec * 1000);
}

static void tx_queue_clear(esp_wireguard_dev_t *dev)
{
    for (size_t i = 0; i < dev->tx_queue_len; i++) {
        if (dev->tx_queue[i]) {
            pbuf_free(dev->tx_queue[i]);
            dev->tx_queue[i] = NULL;
        }
    }
    dev->tx_queue_len = 0;
}

static void tx_queue_push(esp_wireguard_dev_t *dev, struct pbuf *q)
{
    struct pbuf *copy = pbuf_clone(PBUF_IP, PBUF_RAM, q);
    if (!copy) return;

    if (dev->tx_queue_len >= WG_TX_QUEUE_CAP) {
        pbuf_free(dev->tx_queue[0]);
        memmove(&dev->tx_queue[0], &dev->tx_queue[1],
                (WG_TX_QUEUE_CAP - 1) * sizeof(dev->tx_queue[0]));
        dev->tx_queue_len = WG_TX_QUEUE_CAP - 1;
    }
    dev->tx_queue[dev->tx_queue_len++] = copy;
}

static err_t send_outer_udp(esp_wireguard_dev_t *dev, const uint8_t *data, size_t len)
{
    if (!dev || !dev->udp_pcb || !dev->underlying_netif) return ERR_RTE;
    if (!netif_is_up(dev->underlying_netif) || !netif_is_link_up(dev->underlying_netif)) {
        return ERR_RTE;
    }
    if (ip4_addr_isany_val(dev->endpoint_ip) || dev->endpoint_port == 0) {
        return ERR_VAL;
    }

    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)len, PBUF_RAM);
    if (!p) return ERR_MEM;
    if (pbuf_take(p, data, (u16_t)len) != ERR_OK) {
        pbuf_free(p);
        return ERR_MEM;
    }

    ip_addr_t dst;
    ip_addr_copy_from_ip4(dst, dev->endpoint_ip);
    err_t err = udp_sendto_if(dev->udp_pcb, p, &dst, dev->endpoint_port, dev->underlying_netif);
    pbuf_free(p);
    return err;
}

static void send_handshake_initiation(esp_wireguard_dev_t *dev, uint64_t now_ms)
{
    if (!dev || !dev->connected || !dev->underlying_netif) return;
    int64_t unix_sec = 0;
    uint32_t unix_nsec = 0;
    wg_wall_time(&unix_sec, &unix_nsec);

    uint8_t msg[WG_HANDSHAKE_INIT_LEN];
    if (!wg_session_create_initiation(&dev->session, msg, now_ms, unix_sec, unix_nsec)) {
        ESP_LOGW(TAG, "failed to create handshake initiation");
        return;
    }
    err_t err = send_outer_udp(dev, msg, sizeof(msg));
    if (err == ERR_OK) {
        dev->last_tx_ms = now_ms;
    } else {
        ESP_LOGD(TAG, "handshake initiation send err=%d", (int)err);
    }
}

static err_t send_transport_packet(esp_wireguard_dev_t *dev, struct pbuf *q, uint64_t now_ms)
{
    size_t pt_len = q ? (size_t)q->tot_len : 0;
    if (pt_len + WG_TRANSPORT_OVERHEAD + 16u > WG_SCRATCH_BUF_SIZE) {
        return ERR_VAL;
    }
    if (pt_len > 0) {
        pbuf_copy_partial(q, dev->tx_buf + WG_TRANSPORT_HEADER_LEN, (u16_t)pt_len, 0);
    }

    size_t out_len = 0;
    bool need_rekey = false;
    if (!wg_session_encrypt_transport(&dev->session,
                                      dev->tx_buf, WG_SCRATCH_BUF_SIZE, &out_len,
                                      pt_len > 0 ? (dev->tx_buf + WG_TRANSPORT_HEADER_LEN) : NULL,
                                      pt_len, now_ms, &need_rekey)) {
        return ERR_CONN;
    }

    err_t err = send_outer_udp(dev, dev->tx_buf, out_len);
    if (err == ERR_OK) {
        dev->last_tx_ms = now_ms;
        if (pt_len > 0) {
            dev->tx_bytes += pt_len;
            dev->tx_packets++;
        }
    }

    if (need_rekey && (!dev->session.hs.active ||
                       (now_ms >= dev->session.hs.sent_ms &&
                        (now_ms - dev->session.hs.sent_ms) >= WG_REKEY_TIMEOUT_MS))) {
        send_handshake_initiation(dev, now_ms);
    }
    return err;
}

static void flush_tx_queue(esp_wireguard_dev_t *dev, uint64_t now_ms)
{
    for (size_t i = 0; i < dev->tx_queue_len; i++) {
        struct pbuf *q = dev->tx_queue[i];
        dev->tx_queue[i] = NULL;
        if (q) {
            (void)send_transport_packet(dev, q, now_ms);
            pbuf_free(q);
        }
    }
    dev->tx_queue_len = 0;
}

static void wireguardif_set_link_state(esp_wireguard_dev_t *dev, bool up)
{
    if (up) {
        if (!netif_is_link_up(&dev->netif)) {
            netif_set_link_up(&dev->netif);
            wg_route_set_active(true);
            ESP_LOGI(TAG, "wg0 link UP (endpoint " IPSTR ":%u)",
                     IP2STR(&dev->endpoint_ip), (unsigned)dev->endpoint_port);
        }
    } else {
        if (netif_is_link_up(&dev->netif)) {
            wg_route_set_active(false);
            netif_set_link_down(&dev->netif);
            ESP_LOGW(TAG, "wg0 link DOWN");
        }
    }
}

static err_t wireguardif_output(struct netif *netif, struct pbuf *q, const ip4_addr_t *ipaddr)
{
    esp_wireguard_dev_t *dev = (esp_wireguard_dev_t *)netif->state;
    if (!dev || !q || !ipaddr) return ERR_ARG;
    if (!wg_route_table_allows_ip(&dev->route_table, ipaddr->addr)) {
        return ERR_RTE;
    }

    uint64_t now_ms = wg_now_ms();
    if (wg_session_is_up(&dev->session, now_ms)) {
        return send_transport_packet(dev, q, now_ms);
    }

    if (dev->connected) {
        tx_queue_push(dev, q);
        if (!dev->session.hs.active ||
            (now_ms >= dev->session.hs.sent_ms &&
             (now_ms - dev->session.hs.sent_ms) >= WG_REKEY_TIMEOUT_MS)) {
            send_handshake_initiation(dev, now_ms);
        }
        return ERR_OK;
    }
    return ERR_CONN;
}

static void wireguardif_network_rx(void *arg, struct udp_pcb *pcb,
                                   struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    (void)pcb;
    esp_wireguard_dev_t *dev = (esp_wireguard_dev_t *)arg;
    if (!dev || !p) {
        if (p) pbuf_free(p);
        return;
    }

    if (p->tot_len == 0 || p->tot_len > WG_SCRATCH_BUF_SIZE) {
        pbuf_free(p);
        return;
    }

    size_t len = (size_t)p->tot_len;
    pbuf_copy_partial(p, dev->rx_buf, (u16_t)len, 0);
    pbuf_free(p);

    uint64_t now_ms = wg_now_ms();
    int64_t unix_sec = 0;
    wg_wall_time(&unix_sec, NULL);

    uint8_t msg_type = dev->rx_buf[0];

    if (msg_type == WG_MSG_HANDSHAKE_RESP && len == WG_HANDSHAKE_RESP_LEN) {
        if (wg_session_consume_response(&dev->session, dev->rx_buf, len, now_ms, unix_sec)) {
            dev->last_rx_ms = now_ms;
            if (addr && IP_IS_V4(addr)) {
                ip4_addr_copy(dev->endpoint_ip, *ip_2_ip4(addr));
                dev->endpoint_port = port;
                dev->route_table.endpoint_ip_be = dev->endpoint_ip.addr;
                wg_route_set_endpoint_ip(dev->endpoint_ip.addr);
            }
            wireguardif_set_link_state(dev, true);
            /* Send empty keepalive so responder immediately confirms session */
            (void)send_transport_packet(dev, NULL, now_ms);
            flush_tx_queue(dev, now_ms);
        }
        return;
    }

    if (msg_type == WG_MSG_HANDSHAKE_INIT && len == WG_HANDSHAKE_INIT_LEN) {
        uint8_t resp[WG_HANDSHAKE_RESP_LEN];
        if (wg_session_process_initiation_and_respond(&dev->session, dev->rx_buf, len,
                                                      resp, now_ms, unix_sec)) {
            dev->last_rx_ms = now_ms;
            if (addr && IP_IS_V4(addr)) {
                ip4_addr_copy(dev->endpoint_ip, *ip_2_ip4(addr));
                dev->endpoint_port = port;
                dev->route_table.endpoint_ip_be = dev->endpoint_ip.addr;
                wg_route_set_endpoint_ip(dev->endpoint_ip.addr);
            }
            if (send_outer_udp(dev, resp, sizeof(resp)) == ERR_OK) {
                dev->last_tx_ms = now_ms;
            }
            wireguardif_set_link_state(dev, true);
        }
        return;
    }

    if (msg_type == WG_MSG_COOKIE_REPLY && len == WG_COOKIE_REPLY_LEN) {
        if (wg_session_consume_cookie_reply(&dev->session, dev->rx_buf, len, now_ms)) {
            ESP_LOGD(TAG, "received valid cookie reply");
        }
        return;
    }

    if (msg_type == WG_MSG_TRANSPORT_DATA && len >= WG_TRANSPORT_OVERHEAD) {
        size_t pt_len = 0;
        if (!wg_session_decrypt_transport(&dev->session,
                                          dev->tx_buf, WG_SCRATCH_BUF_SIZE, &pt_len,
                                          dev->rx_buf, len, now_ms)) {
            return;
        }
        dev->last_rx_ms = now_ms;
        if (addr && IP_IS_V4(addr)) {
            ip4_addr_copy(dev->endpoint_ip, *ip_2_ip4(addr));
            dev->endpoint_port = port;
            dev->route_table.endpoint_ip_be = dev->endpoint_ip.addr;
            wg_route_set_endpoint_ip(dev->endpoint_ip.addr);
        }
        wireguardif_set_link_state(dev, true);

        if (pt_len == 0) {
            /* Keepalive packet */
            return;
        }
        if (pt_len < 20u) return;

        /* Only IPv4 inner packets are supported. */
        uint8_t version = (uint8_t)(dev->tx_buf[0] >> 4);
        if (version != 4u) return;

        uint16_t ip_total_len = (uint16_t)(((uint16_t)dev->tx_buf[2] << 8) | dev->tx_buf[3]);
        if (ip_total_len < 20u || ip_total_len > pt_len) return;

        /* Cryptokey Routing: verify inner IPv4 source address matches AllowedIPs. */
        uint32_t src_ip_be;
        memcpy(&src_ip_be, dev->tx_buf + 12, sizeof(src_ip_be));
        if (!wg_route_table_allows_ip(&dev->route_table, src_ip_be)) {
            ESP_LOGD(TAG, "drop inner packet: src IP outside AllowedIPs");
            return;
        }

        dev->rx_bytes += ip_total_len;
        dev->rx_packets++;

        struct pbuf *inp = pbuf_alloc(PBUF_IP, ip_total_len, PBUF_RAM);
        if (!inp) return;
        if (pbuf_take(inp, dev->tx_buf, ip_total_len) != ERR_OK) {
            pbuf_free(inp);
            return;
        }
        if (dev->netif.input(inp, &dev->netif) != ERR_OK) {
            pbuf_free(inp);
        }
    }
}

static void wireguardif_tmr(void *arg)
{
    esp_wireguard_dev_t *dev = (esp_wireguard_dev_t *)arg;
    if (!dev || !dev->timer_armed) return;

    uint64_t now_ms = wg_now_ms();
    bool up = wg_session_is_up(&dev->session, now_ms);

    if (!up) {
        wireguardif_set_link_state(dev, false);
        if (dev->connected) {
            bool retry_due = !dev->session.hs.active ||
                             (now_ms >= dev->session.hs.sent_ms &&
                              (now_ms - dev->session.hs.sent_ms) >= WG_REKEY_TIMEOUT_MS);
            if (retry_due) {
                send_handshake_initiation(dev, now_ms);
            }
        }
    } else {
        wireguardif_set_link_state(dev, true);
        if (dev->connected && wg_session_needs_rekey(&dev->session, now_ms)) {
            bool retry_due = !dev->session.hs.active ||
                             (now_ms >= dev->session.hs.sent_ms &&
                              (now_ms - dev->session.hs.sent_ms) >= WG_REKEY_TIMEOUT_MS);
            if (retry_due) {
                send_handshake_initiation(dev, now_ms);
            }
        }
        if (dev->persistent_keepalive_s > 0) {
            uint64_t ka_ms = (uint64_t)dev->persistent_keepalive_s * 1000ULL;
            if (now_ms >= dev->last_tx_ms && (now_ms - dev->last_tx_ms) >= ka_ms) {
                (void)send_transport_packet(dev, NULL, now_ms);
            }
        } else if (dev->last_rx_ms > dev->last_tx_ms &&
                   now_ms >= dev->last_rx_ms &&
                   (now_ms - dev->last_rx_ms) >= WG_KEEPALIVE_TIMEOUT_MS) {
            (void)send_transport_packet(dev, NULL, now_ms);
        }
    }

    sys_timeout(WG_TMR_INTERVAL_MS, wireguardif_tmr, dev);
}

static err_t wireguardif_netif_init(struct netif *netif)
{
    esp_wireguard_dev_t *dev = (esp_wireguard_dev_t *)netif->state;
    netif->name[0] = 'w';
    netif->name[1] = 'g';
    netif->output = wireguardif_output;
    netif->linkoutput = NULL;
    netif->mtu = dev->mtu;
    netif->flags = 0; /* Pure L3 point-to-point interface (no broadcast/ARP) */
    return ERR_OK;
}

/* ---- tcpip_thread marshaling helpers ---- */

typedef struct {
    esp_wireguard_dev_t *dev;
    struct netif        *new_uplink;
    const ip4_addr_t    *new_endpoint;
    esp_wireguard_stats_t *stats_out;
    esp_err_t            result;
} wg_tcpip_arg_t;

static void tcpip_do_init(void *ctx)
{
    wg_tcpip_arg_t *a = (wg_tcpip_arg_t *)ctx;
    esp_wireguard_dev_t *dev = a->dev;

    dev->udp_pcb = udp_new_ip_type(IPADDR_TYPE_V4);
    if (!dev->udp_pcb) {
        a->result = ESP_ERR_NO_MEM;
        return;
    }
    err_t err = udp_bind(dev->udp_pcb, IP_ADDR_ANY, dev->listen_port);
    if (err != ERR_OK) {
        udp_remove(dev->udp_pcb);
        dev->udp_pcb = NULL;
        a->result = ESP_FAIL;
        return;
    }
    udp_recv(dev->udp_pcb, wireguardif_network_rx, dev);

    /* Point-to-point /32 netmask; AllowedIPs routing handled cleanly by route hook. */
    ip4_addr_t mask32;
    ip4_addr_t gw0;
    IP4_ADDR(&mask32, 255, 255, 255, 255);
    ip4_addr_set_zero(&gw0);

    if (netif_add(&dev->netif, &dev->local_ip, &mask32, &gw0,
                  dev, wireguardif_netif_init, ip_input) == NULL) {
        udp_remove(dev->udp_pcb);
        dev->udp_pcb = NULL;
        a->result = ESP_FAIL;
        return;
    }

    netif_set_up(&dev->netif);
    netif_set_link_down(&dev->netif);
    wg_route_register_netif(&dev->netif, &dev->route_table);
    a->result = ESP_OK;
}

static void tcpip_do_connect(void *ctx)
{
    wg_tcpip_arg_t *a = (wg_tcpip_arg_t *)ctx;
    esp_wireguard_dev_t *dev = a->dev;

    dev->connected = true;
    uint64_t now_ms = wg_now_ms();
    send_handshake_initiation(dev, now_ms);
    if (!dev->timer_armed) {
        dev->timer_armed = true;
        sys_timeout(WG_TMR_INTERVAL_MS, wireguardif_tmr, dev);
    }
    a->result = ESP_OK;
}

static void tcpip_do_disconnect(void *ctx)
{
    wg_tcpip_arg_t *a = (wg_tcpip_arg_t *)ctx;
    esp_wireguard_dev_t *dev = a->dev;

    dev->connected = false;
    if (dev->timer_armed) {
        dev->timer_armed = false;
        sys_untimeout(wireguardif_tmr, dev);
    }
    tx_queue_clear(dev);
    wireguardif_set_link_state(dev, false);
    a->result = ESP_OK;
}

static void tcpip_do_update_uplink(void *ctx)
{
    wg_tcpip_arg_t *a = (wg_tcpip_arg_t *)ctx;
    esp_wireguard_dev_t *dev = a->dev;

    dev->underlying_netif = a->new_uplink;
    if (a->new_endpoint && !ip4_addr_isany_val(*a->new_endpoint)) {
        ip4_addr_copy(dev->endpoint_ip, *a->new_endpoint);
        dev->route_table.endpoint_ip_be = dev->endpoint_ip.addr;
        wg_route_set_endpoint_ip(dev->endpoint_ip.addr);
    }

    if (!dev->underlying_netif) {
        wireguardif_set_link_state(dev, false);
        a->result = ESP_OK;
        return;
    }

    if (dev->connected) {
        uint64_t now_ms = wg_now_ms();
        send_handshake_initiation(dev, now_ms);
    }
    a->result = ESP_OK;
}

static void tcpip_do_get_stats(void *ctx)
{
    wg_tcpip_arg_t *a = (wg_tcpip_arg_t *)ctx;
    esp_wireguard_dev_t *dev = a->dev;
    esp_wireguard_stats_t *st = a->stats_out;

    uint64_t now_ms = wg_now_ms();
    memset(st, 0, sizeof(*st));
    st->peer_up = wg_session_is_up(&dev->session, now_ms) && netif_is_link_up(&dev->netif);
    st->last_handshake_epoch = dev->session.last_handshake_epoch;
    if (dev->session.handshake_count > 0 && now_ms >= dev->session.last_handshake_ms) {
        st->last_handshake_age_s = (int32_t)((now_ms - dev->session.last_handshake_ms) / 1000ULL);
    } else {
        st->last_handshake_age_s = -1;
    }
    st->handshake_count = dev->session.handshake_count;
    st->tx_bytes = dev->tx_bytes;
    st->rx_bytes = dev->rx_bytes;
    st->tx_packets = dev->tx_packets;
    st->rx_packets = dev->rx_packets;
    ip4_addr_copy(st->endpoint_ip, dev->endpoint_ip);
    a->result = ESP_OK;
}

static void tcpip_do_deinit(void *ctx)
{
    wg_tcpip_arg_t *a = (wg_tcpip_arg_t *)ctx;
    esp_wireguard_dev_t *dev = a->dev;

    dev->connected = false;
    if (dev->timer_armed) {
        dev->timer_armed = false;
        sys_untimeout(wireguardif_tmr, dev);
    }
    tx_queue_clear(dev);
    wg_route_unregister_netif(&dev->netif);
    netif_set_link_down(&dev->netif);
    netif_set_down(&dev->netif);
    netif_remove(&dev->netif);

    if (dev->udp_pcb) {
        udp_recv(dev->udp_pcb, NULL, NULL);
        udp_remove(dev->udp_pcb);
        dev->udp_pcb = NULL;
    }
    a->result = ESP_OK;
}

static esp_err_t run_in_tcpip(tcpip_callback_fn fn, wg_tcpip_arg_t *arg)
{
    arg->result = ESP_FAIL;
    if (tcpip_callback_wait(fn, arg) != ERR_OK) {
        return ESP_FAIL;
    }
    return arg->result;
}

/* ---- Public API ---- */

bool esp_wireguard_generate_keypair(char priv_b64[ESP_WIREGUARD_KEY_B64_LEN + 1],
                                    char pub_b64[ESP_WIREGUARD_KEY_B64_LEN + 1])
{
    return wg_proto_generate_keypair(priv_b64, pub_b64);
}

bool esp_wireguard_derive_public_key(const char *priv_b64,
                                     char pub_b64[ESP_WIREGUARD_KEY_B64_LEN + 1])
{
    return wg_proto_derive_public_key(priv_b64, pub_b64);
}

bool esp_wireguard_key_valid(const char *b64)
{
    return wg_key_validate_b64(b64);
}

esp_err_t esp_wireguard_init(const esp_wireguard_config_t *cfg,
                             esp_wireguard_handle_t *out_handle)
{
    if (!cfg || !out_handle || !cfg->private_key || !cfg->peer_public_key) {
        return ESP_ERR_INVALID_ARG;
    }
    if (cfg->allowed_ip_count == 0 || cfg->allowed_ip_count > ESP_WIREGUARD_MAX_ALLOWED_IPS) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ip4_addr_isany_val(cfg->local_ip) || cfg->endpoint_port == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t priv[WG_KEY_LEN];
    uint8_t peer_pub[WG_KEY_LEN];
    uint8_t psk[WG_KEY_LEN];
    bool has_psk = false;

    if (!wg_base64_decode_key(cfg->private_key, priv) ||
        !wg_base64_decode_key(cfg->peer_public_key, peer_pub)) {
        wg_memzero(priv, sizeof(priv));
        wg_memzero(peer_pub, sizeof(peer_pub));
        return ESP_ERR_INVALID_ARG;
    }
    if (cfg->preshared_key && cfg->preshared_key[0] != '\0') {
        if (!wg_base64_decode_key(cfg->preshared_key, psk)) {
            wg_memzero(priv, sizeof(priv));
            wg_memzero(peer_pub, sizeof(peer_pub));
            return ESP_ERR_INVALID_ARG;
        }
        has_psk = true;
    }

    esp_wireguard_dev_t *dev = calloc(1, sizeof(*dev));
    if (!dev) {
        wg_memzero(priv, sizeof(priv));
        wg_memzero(peer_pub, sizeof(peer_pub));
        wg_memzero(psk, sizeof(psk));
        return ESP_ERR_NO_MEM;
    }

    /* Scratch buffers prefer PSRAM to keep internal DMA RAM clean. */
    dev->tx_buf = heap_caps_malloc(WG_SCRATCH_BUF_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!dev->tx_buf) dev->tx_buf = malloc(WG_SCRATCH_BUF_SIZE);
    dev->rx_buf = heap_caps_malloc(WG_SCRATCH_BUF_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!dev->rx_buf) dev->rx_buf = malloc(WG_SCRATCH_BUF_SIZE);

    if (!dev->tx_buf || !dev->rx_buf) {
        free(dev->tx_buf);
        free(dev->rx_buf);
        free(dev);
        wg_memzero(priv, sizeof(priv));
        wg_memzero(peer_pub, sizeof(peer_pub));
        wg_memzero(psk, sizeof(psk));
        return ESP_ERR_NO_MEM;
    }

    bool ok = wg_session_init(&dev->session, priv, peer_pub, has_psk ? psk : NULL);
    wg_memzero(priv, sizeof(priv));
    wg_memzero(peer_pub, sizeof(peer_pub));
    wg_memzero(psk, sizeof(psk));
    if (!ok) {
        free(dev->tx_buf);
        free(dev->rx_buf);
        free(dev);
        return ESP_ERR_INVALID_ARG;
    }

    ip4_addr_copy(dev->local_ip, cfg->local_ip);
    ip4_addr_copy(dev->endpoint_ip, cfg->endpoint_ip);
    dev->endpoint_port = cfg->endpoint_port;
    dev->listen_port = cfg->listen_port;
    dev->mtu = (cfg->mtu >= 1280 && cfg->mtu <= 1420) ? cfg->mtu : 1420;
    dev->persistent_keepalive_s = cfg->persistent_keepalive;
    dev->underlying_netif = cfg->underlying_netif;

    wg_route_table_reset(&dev->route_table);
    dev->route_table.endpoint_ip_be = dev->endpoint_ip.addr;
    for (size_t i = 0; i < cfg->allowed_ip_count; i++) {
        (void)wg_route_table_add_cidr(&dev->route_table,
                                      cfg->allowed_ips[i].ip.addr,
                                      cfg->allowed_ips[i].prefix);
    }

    wg_tcpip_arg_t arg = { .dev = dev };
    esp_err_t err = run_in_tcpip(tcpip_do_init, &arg);
    if (err != ESP_OK) {
        wg_session_destroy(&dev->session);
        free(dev->tx_buf);
        free(dev->rx_buf);
        free(dev);
        return err;
    }

    *out_handle = dev;
    return ESP_OK;
}

esp_err_t esp_wireguard_connect(esp_wireguard_handle_t handle)
{
    if (!handle) return ESP_ERR_INVALID_ARG;
    wg_tcpip_arg_t arg = { .dev = handle };
    return run_in_tcpip(tcpip_do_connect, &arg);
}

esp_err_t esp_wireguard_disconnect(esp_wireguard_handle_t handle)
{
    if (!handle) return ESP_ERR_INVALID_ARG;
    wg_tcpip_arg_t arg = { .dev = handle };
    return run_in_tcpip(tcpip_do_disconnect, &arg);
}

esp_err_t esp_wireguard_update_uplink(esp_wireguard_handle_t handle,
                                      struct netif *underlying_netif,
                                      const ip4_addr_t *endpoint_ip)
{
    if (!handle) return ESP_ERR_INVALID_ARG;
    wg_tcpip_arg_t arg = {
        .dev = handle,
        .new_uplink = underlying_netif,
        .new_endpoint = endpoint_ip,
    };
    return run_in_tcpip(tcpip_do_update_uplink, &arg);
}

esp_err_t esp_wireguard_get_stats(esp_wireguard_handle_t handle,
                                  esp_wireguard_stats_t *out)
{
    if (!handle || !out) return ESP_ERR_INVALID_ARG;
    wg_tcpip_arg_t arg = { .dev = handle, .stats_out = out };
    return run_in_tcpip(tcpip_do_get_stats, &arg);
}

esp_err_t esp_wireguard_deinit(esp_wireguard_handle_t handle)
{
    if (!handle) return ESP_OK;
    wg_tcpip_arg_t arg = { .dev = handle };
    esp_err_t err = run_in_tcpip(tcpip_do_deinit, &arg);
    wg_session_destroy(&handle->session);
    if (handle->tx_buf) {
        wg_memzero(handle->tx_buf, WG_SCRATCH_BUF_SIZE);
        free(handle->tx_buf);
    }
    if (handle->rx_buf) {
        wg_memzero(handle->rx_buf, WG_SCRATCH_BUF_SIZE);
        free(handle->rx_buf);
    }
    wg_memzero(handle, sizeof(*handle));
    free(handle);
    return err;
}
