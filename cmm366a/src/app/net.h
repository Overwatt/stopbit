/* net.h — drives the WiFi module: power, setup, joining, two TCP servers, the client table, one
 * TCP client socket to the MQTT broker, and a send queue. Pure C: bytes and power go through net_io_t, time comes in as now_ms.
 * net_rx only takes in what the module says (it writes nothing but a send's payload, when the
 * module asks for it); net_poll decides and writes. One command or send is in flight at a time. */
#ifndef NET_H
#define NET_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "at.h"

#define NET_CLIENTS   8          /* the module's limit */
#define NET_EARLY     AT_DATA_MAX /* bytes kept for a client whose CONNECTED hasn't come (one data event) */
#define NET_TXBUF     6144       /* queued outgoing data, all clients */
#define NET_PIECE     1024       /* the most one AT+CIPSEND carries */
#define NET_BROKER_ID 3          /* the module's socket id for the MQTT broker (a tcp_client) */
#define NET_LINGER_MS 3000       /* net_finish: how long the peer has to close its end */
#define NET_RESERVE   1280       /* queue room for Modbus TCP replies: 4 x 260 bytes and record headers */
#define NET_BROKER_KEEP (NET_RESERVE + 2304)   /* free room broker data leaves: Modbus replies and
                                                  a page reply (web.c's REPLY_MAX, 1600) or piece */
enum { NET_OFF, NET_POWERING, NET_PROBING, NET_SETUP, NET_JOINING, NET_SERVERS, NET_UP, NET_RESTART };
enum { NET_KIND_UNKNOWN, NET_KIND_MODBUS, NET_KIND_HTTP };
enum { NET_BROKER_IDLE, NET_BROKER_WANTED, NET_BROKER_OPENING, NET_BROKER_OPEN, NET_BROKER_CLOSING };
enum { NET_BEV_OPEN, NET_BEV_DATA, NET_BEV_CLOSED };             /* broker events */
enum { NET_BFAIL_CLOSED, NET_BFAIL_CONNECT, NET_BFAIL_NAME };      /* why CLOSED came; NAME: not reported by this module (NOTES) */
typedef struct {
    size_t (*write)(void *ctx, const uint8_t *d, size_t n);   /* to the module: all or 0 */
    size_t (*room)(void *ctx);                                 /* bytes write would take now (mod_uart_room) */
    void   (*power)(void *ctx, bool on);                       /* PB0 */
    void   (*baud)(void *ctx, uint32_t baud);                  /* USART2 speed */
    void   (*data)(void *ctx, int kind, uint16_t rport, uint32_t ip, const uint8_t *d, size_t n);
    void   (*closed)(void *ctx, int kind, uint16_t rport);     /* gone, whoever closed it */
    /* The broker socket: OPEN; DATA (d, n); CLOSED (why: NET_BFAIL_*), when it failed or the
     * broker or the module ended it, never after net_broker_close. May be NULL. */
    void   (*broker)(void *ctx, int ev, int why, const uint8_t *d, size_t n);
    void   *ctx;
} net_io_t;
typedef struct {
    int      state;
    int8_t   rssi;           /* dBm, 0 = unknown */
    uint32_t ip;             /* network order, 0 = none */
    uint8_t  clients;        /* connected now */
    uint32_t restarts, cmd_errors, send_errors;
    uint32_t send_fails;     /* sends the module refused or lost, each try (send_errors: the clients
                                and broker sessions given up on after them) */
    uint32_t dropped;        /* clients net closed itself: no CONNECTED within 2 s, early data
                                overflowed, neither Modbus nor HTTP, no kind 10 s after CONNECTED,
                                or the table was full */
    bool     no_ssid;        /* no WiFi settings (state stays JOINING, nothing is joined) */
} net_status_t;
typedef struct net net_t;    /* defined in net.h so callers can allocate it statically */
void net_init(net_t *n, const net_io_t *io);
/* Settings: WiFi, ports, wanted module baud. Takes effect at the next (re)start; WiFi, port and
 * module baud changes trigger one (the module off for 1 s; not counted in restarts). ssid "" =
 * don't join (module stays up, servers not opened). */
void net_configure(net_t *n, const char *ssid, const char *pass, uint16_t mb_port,
                   uint16_t http_port, uint32_t module_baud);
void net_start(net_t *n, uint32_t now_ms);           /* power on and go */
void net_rx(net_t *n, const uint8_t *d, size_t len, uint32_t now_ms);
void net_poll(net_t *n, uint32_t now_ms);
/* Queue data for a client (any length; sent in <=1024-byte pieces). False: unknown client or
 * not enough room for all of it (nothing queued). */
bool   net_send(net_t *n, uint16_t rport, const uint8_t *d, size_t len);
size_t net_room(const net_t *n);                      /* bytes net_send would take now */
void   net_close(net_t *n, uint16_t rport);           /* after its queued data has gone */
/* A reply that ends with "Connection: close": after its queued data has gone, wait up to
 * NET_LINGER_MS for the peer to close its end, then close it as net_close does. */
void   net_finish(net_t *n, uint16_t rport);
void   net_status(const net_t *n, net_status_t *s);
int    net_kind(const net_t *n, uint16_t rport);
/* The AT parser is inside a DATA payload (the debug build's module trace follows it). */
bool   net_rx_in_data(const net_t *n);
/* No command and no send in flight. A flash erase now, which stalls everything for up to 2 s,
 * leaves no reply due and no timeout to fire (fwup.c erases only then). */
bool   net_idle(const net_t *n);

/* The broker socket (id 3). open: false if it isn't idle (a close still going on) or the host
 * is empty or too long; otherwise it opens once WiFi and the servers are up, and OPEN or CLOSED
 * follows. send: queues up to len bytes in order, leaving NET_BROKER_KEEP free; returns how
 * many it took (0 unless OPEN). close: ends it (after its queued bytes); no event follows. */
bool   net_broker_open(net_t *n, const char *host, uint16_t port);
size_t net_broker_send(net_t *n, const uint8_t *d, size_t len);
void   net_broker_close(net_t *n);
int    net_broker_state(const net_t *n);

/* ---- Private: the fields below are for net.c only. ---- */
struct net_client {
    bool     used;
    bool     connected;          /* CONNECTED came: ip is known */
    bool     closing;            /* net_close, a drop or a failed send: AT+CIPSTOP once its queue
                                    is empty and the stop list has room; its data is ignored */
    bool     finish;             /* ... net_finish: first the peer has NET_LINGER_MS to close */
    bool     lingering;          /* ... its queue is empty, since t_wait */
    uint8_t  kind;
    uint16_t rport;
    uint32_t ip;
    uint32_t t_wait;             /* first DATA (CONNECTED due in 2 s), then CONNECTED (kind due in 10 s) */
    uint16_t early_n;
    uint8_t  early[NET_EARLY];   /* bytes held until both ip and kind are known */
};
struct net {
    net_io_t io;
    at_rx_t  rx;
    char     ssid[33], pass[65];
    uint16_t mb_port, http_port;
    uint32_t module_baud;
    int      state;
    uint8_t  step;               /* where SETUP, JOINING or SERVERS is */
    uint8_t  srv;                /* SERVERS: the server being opened (1: Modbus, 2: HTTP) */
    uint32_t now, t_state;       /* t_state: when the state (or its wait) began */
    uint32_t off_ms;             /* RESTART: how long the module stays off */
    uint32_t backoff_ms;         /* off time at the next fault restart */
    uint32_t t_rx, t_poll, t_up; /* the module's last byte; last WJAPS or WJAP?; UP since */
    uint32_t baud;               /* USART2 now */
    uint8_t  probe_fails;        /* power-up: AT probes unanswered */
    bool     uart_tried;         /* AT+UART sent for this module_baud */
    uint8_t  tries;              /* SERVERS: failed starts for this server */
    uint32_t t_srv;              /* SERVERS: when its status may be asked (2 s after a start's OK) */
    /* AT+CIPSTATUS=<s_id>: "+CIPSTATUS:tcp_server,<clients>" (listening) and its local port */
    uint8_t  s_id;
    bool     s_listen;
    uint16_t s_port;
    uint8_t  checks;             /* UP: servers whose status is due (bit 0: 1, bit 1: 2) */
    uint32_t t_due;              /* UP: when this minute's checks fell due */
    bool     changed;            /* net_configure changed something: restart */
    /* the one command or send in flight */
    uint8_t  cmd;                /* what (net.c's C_ codes); 0 = none */
    uint8_t  result;             /* its OK or ERROR, taken in by net_rx, acted on by net_poll */
    uint8_t  fails;              /* commands answered ERROR in a row (not an accepted ERROR) */
    bool     got;                /* the reply line wanted came */
    bool     prompted;           /* a send's '>' came */
    bool     payload_due;        /* ... but its bytes were refused: nothing else goes until they do */
    bool     room_wait;          /* a send waits for UART room, since t_room */
    uint32_t t_room;
    bool     settle_after;       /* this command can stall the module: probe after it */
    bool     err_ok;             /* an ERROR is an answer, not a failure (CIPSTOP, MQTTAUTOSTART) */
    bool     settle;             /* probe with AT before the next command */
    bool     settle_slow;        /* ... after a send answered ERROR: one AT each 2.5 s, for 15 s */
    bool     quiet;              /* ... and send it no sooner than QUIET_MS after t_quiet */
    uint32_t t_quiet;            /* when the last server-level command that can stall it was answered */
    uint32_t t_cmd, cmd_ms;
    uint8_t  probes, answers;    /* AT probes sent and answered (OK or ERROR) */
    bool     probe_ok;
    uint32_t t_probe, t_ok;
    uint16_t cmd_rport;          /* the client an AT+CIPSTOP is for */
    /* clients, and those waiting for an AT+CIPSTOP */
    struct net_client cl[NET_CLIENTS];
    struct { uint16_t rport; uint8_t id, alt, tries, lost; } stops[NET_CLIENTS];   /* alt: the id to try on ERROR;
                                                                                      lost: unanswered once */
    uint8_t  nstops;
    bool     stopped;            /* the last of a stop and a piece was a stop: a queued piece goes next */
    /* the broker socket */
    char     b_host[65];
    uint16_t b_port;
    uint8_t  b_state;            /* NET_BROKER_* */
    bool     b_auto;             /* AT+CIPAUTOCONN=3,0 sent since the module started */
    uint32_t b_t;                /* OPENING: CIPSTART sent or answered */
    /* sending: records of rport (2), length (2), bytes; oldest first (rport 0: the broker's) */
    uint8_t  q[NET_TXBUF];
    size_t   qn;
    uint8_t  piece[NET_PIECE];   /* taken from the queue for the send in flight (and its retry) */
    uint16_t piece_n, piece_rport;
    uint8_t  piece_id, piece_tries;
    /* status */
    int8_t   rssi;
    uint32_t ip;
    uint32_t restarts, cmd_errors, send_errors, send_fails, dropped;
    uint32_t quiet_ms;                /* how long this quiet lasts */
    uint16_t quiet_rport;             /* the client whose CLOSED ends it early, or 0 */
};
#endif
