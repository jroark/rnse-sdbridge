/* src/btstart.h. */
#include <stdio.h>
#include <string.h>
#include "btstack.h"
#include "btstart.h"
#include "aawifi.h"

#define AA_CHANNEL 8
#define HSP_CHANNEL 2
#define RETRY_MS 20000

/* The AA Wireless service's UUID, 4de17a00-52cb-11e6-bdf4-0800200c9a66. */
static const uint8_t aa_uuid[16] = {0x4d, 0xe1, 0x7a, 0x00, 0x52, 0xcb, 0x11, 0xe6,
    0xbd, 0xf4, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66};

static const struct btstart_wifi *wifi;
static uint8_t aa_record[200], hsp_record[150];
static btstack_packet_callback_registration_t hci_cb;
static btstack_timer_source_t retry;
static int radio_asked;
static uint16_t aa_cid;
static int session_up, hsp_up, starts, powered;
static unsigned last_id;

/* What is to go out on the AA channel, a frame at a time. */
static uint8_t out[256];
static uint16_t out_len;

/* The phone's frames, gathered. */
static uint8_t in[512];
static uint16_t in_len;

/* A frame made by src/aawifi.c to send (one at a time). */
static void queue(size_t n, const char *what)
{
    if (!n || out_len) {
        printf("bt: %s dropped (%s)\n", what, out_len ? "one waiting" : "too long");
        return;
    }
    out_len = (uint16_t)n;
    rfcomm_request_can_send_now_event(aa_cid);
}

static void send_start_request(void)
{
    queue(aawifi_start_request(out, sizeof out, wifi->ip, wifi->port), "WifiStartRequest");
    printf("bt: -> WifiStartRequest %s:%u\n", wifi->ip, wifi->port);
}

static void send_info_response(void)
{
    queue(aawifi_info_response(out, sizeof out, wifi->ssid, wifi->key, wifi->bssid), "WifiInfoResponse");
    printf("bt: -> WifiInfoResponse ssid %s bssid %s\n", wifi->ssid, wifi->bssid);
}

static void on_frame(unsigned id, const uint8_t *p, size_t n)
{
    char text[160];
    last_id = id;
    aawifi_describe(p, n, text, sizeof text);
    printf("bt: <- %u (%u bytes): %s [", id, (unsigned)n, text);
    for (size_t i = 0; i < n && i < 48; i++)
        printf("%s%02x", i ? " " : "", p[i]);
    printf("]\n");
    switch (id) {
    case AAWIFI_INFO_REQUEST:
        send_info_response();
        break;
    case AAWIFI_CONNECT_STATUS:
        starts++;
        break;
    default:
        break;
    }
}

static void on_aa_data(const uint8_t *p, uint16_t n)
{
    if (n > sizeof in - in_len) {
        printf("bt: %u bytes too many from the phone, dropped\n", n);
        in_len = 0;
        return;
    }
    memcpy(in + in_len, p, n);
    in_len += n;
    for (;;) {
        unsigned id;
        const uint8_t *body;
        size_t bn, k = aawifi_frame(in, in_len, &id, &body, &bn);
        if (!k) {
            if (in_len >= 2 && ((size_t)in[0] << 8 | in[1]) + 4 > sizeof in) {
                printf("bt: a frame longer than we keep\n");
                in_len = 0;
            }
            return;
        }
        on_frame(id, body, bn);
        memmove(in, in + k, in_len - k);
        in_len = (uint16_t)(in_len - k);
    }
}

/* Headset connections out to each paired phone: that is what makes a
 * phone look for the head unit's AA service. */
static void connect_phones(void)
{
    if (session_up || hsp_up || aa_cid || !powered)
        return;
    btstack_link_key_iterator_t it;
    bd_addr_t a;
    link_key_t key;
    link_key_type_t type;
    if (!gap_link_key_iterator_init(&it))
        return;
    /* hsp_hs takes one connection at a time: the first paired phone. */
    if (gap_link_key_iterator_get_next(&it, a, key, &type)) {
        printf("bt: headset connection to %s\n", bd_addr_to_str(a));
        hsp_hs_connect(a);
    }
    gap_link_key_iterator_done(&it);
}

static void on_retry(btstack_timer_source_t *t)
{
    connect_phones();
    btstack_run_loop_set_timer(t, RETRY_MS);
    btstack_run_loop_add_timer(t);
}

static void on_packet(uint8_t type, uint16_t channel, uint8_t *p, uint16_t n)
{
    (void)channel;
    if (type == RFCOMM_DATA_PACKET) {
        if (channel == aa_cid)
            on_aa_data(p, n);
        return;
    }
    if (type != HCI_EVENT_PACKET)
        return;
    bd_addr_t a;
    switch (hci_event_packet_get_type(p)) {
    case BTSTACK_EVENT_STATE:
        if (btstack_event_state_get_state(p) == HCI_STATE_WORKING) {
            gap_local_bd_addr(a);
            printf("bt: up, %s\n", bd_addr_to_str(a));
            powered = 1;
            radio_asked = 0;
            connect_phones();
        }
        break;
    case HCI_EVENT_USER_CONFIRMATION_REQUEST:
        hci_event_user_confirmation_request_get_bd_addr(p, a);
        printf("bt: pairing with %s, code %06lu (accepted)\n", bd_addr_to_str(a),
            (unsigned long)hci_event_user_confirmation_request_get_numeric_value(p));
        break;
    case HCI_EVENT_PIN_CODE_REQUEST:
        hci_event_pin_code_request_get_bd_addr(p, a);
        printf("bt: legacy PIN asked by %s: 0000\n", bd_addr_to_str(a));
        gap_pin_code_response(a, "0000");
        break;
    case HCI_EVENT_SIMPLE_PAIRING_COMPLETE:
        hci_event_simple_pairing_complete_get_bd_addr(p, a);
        printf("bt: paired with %s, status %u\n", bd_addr_to_str(a), hci_event_simple_pairing_complete_get_status(p));
        break;
    case RFCOMM_EVENT_INCOMING_CONNECTION:
        if (rfcomm_event_incoming_connection_get_server_channel(p) == AA_CHANNEL) {
            rfcomm_event_incoming_connection_get_bd_addr(p, a);
            uint16_t cid = rfcomm_event_incoming_connection_get_rfcomm_cid(p);
            printf("bt: the phone %s opens the AA channel\n", bd_addr_to_str(a));
            rfcomm_accept_connection(cid);
        }
        break;
    case RFCOMM_EVENT_CHANNEL_OPENED:
        if (rfcomm_event_channel_opened_get_server_channel(p) != AA_CHANNEL)
            break;
        if (rfcomm_event_channel_opened_get_status(p)) {
            printf("bt: AA channel failed, status %u\n", rfcomm_event_channel_opened_get_status(p));
            break;
        }
        aa_cid = rfcomm_event_channel_opened_get_rfcomm_cid(p);
        in_len = out_len = 0;
        printf("bt: AA channel open, frames up to %u\n", rfcomm_event_channel_opened_get_max_frame_size(p));
        send_start_request();
        break;
    case RFCOMM_EVENT_CAN_SEND_NOW:
        if (out_len && rfcomm_event_can_send_now_get_rfcomm_cid(p) == aa_cid) {
            rfcomm_send(aa_cid, out, out_len);
            out_len = 0;
        }
        break;
    case RFCOMM_EVENT_CHANNEL_CLOSED:
        if (rfcomm_event_channel_closed_get_rfcomm_cid(p) == aa_cid) {
            printf("bt: AA channel closed\n");
            aa_cid = 0;
        }
        break;
    case HCI_EVENT_HSP_META:
        switch (hci_event_hsp_meta_get_subevent_code(p)) {
        case HSP_SUBEVENT_RFCOMM_CONNECTION_COMPLETE:
            if (hsp_subevent_rfcomm_connection_complete_get_status(p)) {
                printf("bt: headset connection failed, status %u\n", hsp_subevent_rfcomm_connection_complete_get_status(p));
            } else {
                hsp_up = 1;
                printf("bt: headset connected\n");
            }
            break;
        case HSP_SUBEVENT_RFCOMM_DISCONNECTION_COMPLETE:
            hsp_up = 0;
            printf("bt: headset disconnected\n");
            break;
        case HSP_SUBEVENT_AUDIO_CONNECTION_COMPLETE:
            printf("bt: the phone opened headset audio (ignored)\n");
            break;
        default:
            break;
        }
        break;
    default:
        break;
    }
}

void btstart_init(const char *name, const struct btstart_wifi *w)
{
    wifi = w;
    l2cap_init();
    rfcomm_init();
    sdp_init();

    memset(aa_record, 0, sizeof aa_record);
    spp_create_custom_sdp_record(aa_record, sdp_create_service_record_handle(), aa_uuid, AA_CHANNEL, "AA Wireless");
    sdp_register_service(aa_record);
    rfcomm_register_service(on_packet, AA_CHANNEL, 0xffff);

    memset(hsp_record, 0, sizeof hsp_record);
    hsp_hs_create_sdp_record(hsp_record, sdp_create_service_record_handle(), HSP_CHANNEL, "Headset", 0);
    sdp_register_service(hsp_record);
    hsp_hs_init(HSP_CHANNEL);
    hsp_hs_register_packet_handler(on_packet);

    hci_cb.callback = on_packet;
    hci_add_event_handler(&hci_cb);

    gap_set_local_name(name);
    /* Major class audio/video, minor car audio; services audio and
     * telephony. */
    gap_set_class_of_device(0x600408);
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    gap_ssp_set_auto_accept(1);
    gap_set_bondable_mode(1);
    gap_discoverable_control(1);
    gap_connectable_control(1);

    btstack_run_loop_set_timer_handler(&retry, on_retry);
    btstack_run_loop_set_timer(&retry, RETRY_MS);
    btstack_run_loop_add_timer(&retry);

    hci_power_control(HCI_POWER_ON);
}

/* A session that ended leaves the phone's headset link and AA channel
 * open, and the phone does not start again over them (bench 193,
 * 2026-11-28: "the phone closed the connection", then nothing): both are
 * closed here and the phone is called again soon, which starts it anew,
 * as WirelessAndroidAutoDongle starts its Bluetooth over after each
 * session. */
#define AGAIN_MS 3000

/* The Bluetooth radio off, or on again.  An experiment (2026-11-29):
 * the CYW43 carries Bluetooth over the same bus as Wi-Fi, and on a
 * bench 193 that bus gave a frame wrong every few minutes of a session,
 * at seconds of the clock five apart every time it was seen (18, 43,
 * 43, 43).  With the radio off while the session runs over Wi-Fi,
 * nothing of Bluetooth is on the bus.  On: the stack comes up and calls
 * the phones as at the start. */
void btstart_radio(int on)
{
    if (on) {
        if (powered || radio_asked)
            return;
        radio_asked = 1;
        printf("bt: the radio on again\n");
        hci_power_control(HCI_POWER_ON);
    } else if (powered) {
        printf("bt: the radio off while the session runs (the CYW43's bus to Wi-Fi alone)\n");
        powered = 0;
        radio_asked = 0;
        hsp_up = 0;
        aa_cid = 0;
        hci_power_control(HCI_POWER_OFF);
    }
}

void btstart_session(int up)
{
    int was = session_up;
    session_up = up;
    if (!was || up)
        return;
    if (!powered) {
        /* It was switched off for the session: on, and the stack's
         * start calls the phones. */
        printf("bt: the session ended\n");
        btstart_radio(1);
        return;
    }
    printf("bt: the session ended: the AA channel and the headset link are closed, the phone called again in %u s\n",
        AGAIN_MS / 1000);
    if (aa_cid)
        rfcomm_disconnect(aa_cid);
    if (hsp_up)
        hsp_hs_disconnect();
    btstack_run_loop_remove_timer(&retry);
    btstack_run_loop_set_timer(&retry, AGAIN_MS);
    btstack_run_loop_add_timer(&retry);
}

void btstart_stats(struct btstart_stats *s)
{
    btstack_link_key_iterator_t it;
    bd_addr_t a;
    link_key_t key;
    link_key_type_t type;
    s->paired = 0;
    if (gap_link_key_iterator_init(&it)) {
        while (gap_link_key_iterator_get_next(&it, a, key, &type))
            s->paired++;
        gap_link_key_iterator_done(&it);
    }
    s->starts = starts;
    s->hsp_up = hsp_up;
    s->aa_up = aa_cid != 0;
    s->last_id = last_id;
}
