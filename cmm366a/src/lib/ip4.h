/* From Overwatt/stopbit (Apache-2.0). */
/* ip4.h — dotted IPv4 text <-> uint32_t in network byte order (as acl.c expects). */
#ifndef IP4_H
#define IP4_H
#include <stdbool.h>
#include <stdint.h>
bool ip4_parse(const char *s, uint32_t *out);   /* "a.b.c.d", each 0-255, no extras */
void ip4_fmt(uint32_t ip, char out[16]);
#endif
