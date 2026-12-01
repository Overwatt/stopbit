#pragma once
/* The sizes of the buffers that carry the longest replies, in one place (pure C: http.c, api.c and the
 * host tests include it). Each is what it must hold at its worst plus SPARE_MIN, rounded up to 512. */

#define REPLY_HEADER 256    /* http.c keeps this much of RESP_MAX for a reply's HTTP headers: bodies are js[RESP_MAX - 256] */
#define EXPORT_HEADER 190   /* the most api.c writes ahead of the settings lines in the export's text[]: two comment lines,
                             * 120 + 70 bytes with the longest name, host name, version and date */
#define STATE_REST 900      /* what /api/state carries besides the ports' part, at most */
#define SPARE_MIN 512       /* room kept beyond the worst case measured */

#ifdef BOARD_N580
/* 8 ports. Worst cases, every text at its longest and doubled by the JSON's escapes, every number at its longest:
 *   settings JSON (GET /api/config)  6704 bytes + 256 + 512 = 7472  -> 7680
 *   /api/state, 8 Modbus ports       6502 bytes + 900 + 256 + 512 = 8170 -> 8192 (the larger)
 *   settings lines (the export)      6232 bytes + 190 + 512 = 6934  -> 7168 */
#define RESP_MAX   8192
#define EXPORT_MAX 7168
#else
/* 4 ports: the sizes the N540 has always had. */
#define RESP_MAX   5632
#define EXPORT_MAX 3456
#endif
