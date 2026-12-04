/* ha.h — Home Assistant over MQTT: the node id, the topics, one retained discovery config per
 * entity (from the hsc941 table) plus "Controller link", the "CMM relay" switch, the "CMM
 * input 1" and "CMM input 2" binary sensors, and on the CMM366A device the "USB power" switch
 * and the cmm table's entities; and what to publish when. After each connect, each `online`
 * from Home Assistant and each change of polling (on or off): the relay's state first (while
 * its control is on), then the USB power's, then each input's (while it is on), then every
 * config (the controller's empty while polling is off, and then its last state cleared), then
 * the controller link (from the polls, or from the gateway's traffic while polling is off),
 * then the controller's state (while polling; on change, and at least every 60 s), then the
 * CMM's state (at once when a slow field changes, and at least every 60 s). The USB power's
 * state also goes out at once when it changes, and an input's config when its use changes. One
 * message per call. Pure C. */
#ifndef HA_H
#define HA_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hsc941.h"
#include "mqtt.h"
#include "poll.h"
#include "relay.h"
#include "inputs.h"
#include "cmm.h"

#define HA_ENTITIES    (HSC_COUNT + 5 + CMM_COUNT)   /* the hsc941 table's, "Controller link",
                                            "CMM relay", "CMM input 1", "CMM input 2", "USB
                                            power" and the cmm table's */
#define HA_LINK        HSC_COUNT         /* "Controller link" */
#define HA_RELAY       (HSC_COUNT + 1)   /* "CMM relay": its config while relay_control is on, an
                                            empty one (which removes it) while off */
#define HA_INPUT1      (HSC_COUNT + 2)   /* "CMM input 1", "CMM input 2": each one's config while */
#define HA_INPUT2      (HSC_COUNT + 3)   /* its input is on, an empty one while off */
#define HA_USB         (HSC_COUNT + 4)   /* "USB power": a switch on the CMM366A device, whatever
                                            the settings */
#define HA_CMM         (HSC_COUNT + 5)   /* the cmm table's: HA_CMM + k is cmm_entities[k] */
#define HA_CMM_EXPIRE_S 180              /* their exp_aft: unavailable 3 minutes after the last
                                            CMM state (it goes out at least every 60 s) */
#define HA_NODE_MAX    16                /* "cmm366a_" + 6 hex digits + NUL */
#define HA_PREFIX_MAX  33                /* config's CFG_PREFIX_MAX + 1 */
#define HA_CONFIG_MAX  640               /* the longest config is about 440 bytes */
#define HA_STATE_MS    60000

typedef struct {
    char     node[HA_NODE_MAX];
    char     base[8 + HA_NODE_MAX];      /* "cmm366a/<node>" */
    char     prefix[HA_PREFIX_MAX];
    uint16_t next;                       /* the next config to send; HA_ENTITIES: all sent */
    bool     link_due;                   /* send the controller link (after a connect) */
    bool     link_sent, link_online;     /* what was last sent for it */
    bool     relay_due;                  /* send the relay's state (after a connect) */
    bool     relay_sent, relay_sent_on;  /* what was last sent for it */
    bool     relay_control;              /* as ha_tick last saw it: the switch is announced */
    bool     usb_due;                    /* send the USB power's state (after a connect) */
    bool     usb_sent, usb_sent_on;      /* what was last sent for it */
    uint8_t  in_use[INPUTS];             /* each input's use as ha_tick last saw it */
    bool     in_cfg_due[INPUTS];         /* send its config: its use changed since discovery */
    bool     in_due[INPUTS];             /* send its state (after a connect, or its use changed) */
    bool     in_sent[INPUTS], in_sent_on[INPUTS];   /* what was last sent for each */
    bool     state_due;
    bool     poll_on;                    /* p->on as ha_tick last saw it */
    bool     link_none;                  /* the last link sent was None (unknown: polling off
                                            and the gateway hasn't heard the controller lately) */
    bool     clear_due;                  /* clear ~/state (polling off, after the configs) */
    bool     cmm_due;                    /* send the CMM's state (after a connect) */
    cmm_state_t cmm_last;                /* the last CMM state sent */
    uint32_t t_cmm;
    hsc_snapshot_t last;                 /* the last state sent */
    uint32_t t_state;
} ha_t;

/* "cmm366a_" + the low 24 bits of FNV-1a 32 over the chip's 12 UID bytes, in hex. */
void   ha_node_id(const uint8_t uid[12], char out[HA_NODE_MAX]);
void   ha_init(ha_t *h, const char *node, const char *prefix);
/* "cmm366a/<node>/<leaf>". Each returns the length, 0 if cap is too small. */
size_t ha_topic(const ha_t *h, const char *leaf, char *out, size_t cap);
/* "<prefix>/sensor|binary_sensor|switch/<node>/<key>/config"; i in 0..HA_ENTITIES-1. */
size_t ha_config_topic(const ha_t *h, int i, char *out, size_t cap);
/* Entity i's discovery config (JSON, NUL-terminated). */
size_t ha_config(const ha_t *h, int i, char *out, size_t cap);
/* Call every pass: publishes at most one message through m. r: the relay (its state goes out
 * while its control is on). in: the inputs (each one's state goes out while it is on). cs: the
 * CMM's own state (and, while polling is off, the controller link from the gateway), and the
 * USB port's power (its state goes out always). */
void   ha_tick(ha_t *h, mqtt_t *m, const poll_t *p, const relay_t *r, const inputs_t *in,
               const cmm_state_t *cs, uint32_t now);
/* Discovery's progress, for display: configs sent and the entities Home Assistant gets (110
 * with polling on, plus 1 for the link, 1 for the USB power's switch, 1 with the relay's
 * switch, 1 for each input on and the CMM366A's 23). Configs sent empty don't count. */
void   ha_progress(const ha_t *h, unsigned *sent, unsigned *total);

#endif
