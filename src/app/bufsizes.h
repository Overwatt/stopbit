#pragma once
/* The sizes of the buffers that carry the longest replies, in one place (pure C: http.c, api.c and the
 * host tests include it). Each is what it must hold at its worst plus its spare (SPARE_MIN; /api/state on the
 * N580 STATE_SPARE), rounded up to 512. */

#define REPLY_HEADER 256    /* http.c keeps this much of RESP_MAX for a reply's HTTP headers: bodies are js[RESP_MAX - REPLY_HEADER] */
#define PART_HEADER 10      /* and this much around each part of a reply made in parts, its headers sent before:
                             * the chunk's size line (GEN_HEAD) and its CRLF */
#define EXPORT_HEADER 190   /* the most api.c writes ahead of the settings lines in the export's text[]: two comment lines,
                             * 120 + 70 bytes with the longest name, host name, version and date */
#define SPARE_MIN 512       /* room kept beyond the worst case measured */

#ifdef BOARD_N580
/* STATE_REST: what /api/state (api.c) carries besides the ports' part, which tests/test_bridge.c measures. At
 * 8 ports, counted from api.c with every value at its longest:
 *   its first part, to "clock": 266 bytes of text and 269 of values (version 23, host name 15, three
 *     addresses 15 each, MQTT error 63, the rest at their type's widest) = 535
 *   the clock 117 (a time server's name 47), ",\"ports\":" 9, the devices 63 (one port with all 16),
 *   the extra addresses 321 (7, each 43 at its longest, and commas), "}\n" 2 and the NUL 1 = 1048
 * STATE_SPARE: /api/state's spare, less than SPARE_MIN: 512 more in each of http.c's 3 reply buffers would
 * not fit in ITCM.
 * 8 ports. Worst cases, every text at its longest and doubled by the JSON's escapes, every number at its longest:
 *   /api/state, 8 Modbus ports       6502 + 1048 + 256 + 384 = 8190 -> 8192 (the largest: 386 to spare)
 *   settings JSON (GET /api/config)  6704 + 256 + 512 = 7472
 *   the export's first part, escaped 7450 + 3 + 10 + 512 = 7975
 *   settings lines (the export)      6232 + 190 + 512 = 6934 -> 7168 */
#define STATE_REST  1048
#define STATE_SPARE 384
#define RESP_MAX    8192
#define EXPORT_MAX  7168
#else
/* 4 ports: the sizes the N540 has always had. By the same count /api/state's rest is at most 848 bytes
 * (3 extra addresses 145, the devices 39), under STATE_REST. */
#define STATE_REST 900
#define RESP_MAX   5632
#define EXPORT_MAX 3456
#endif
