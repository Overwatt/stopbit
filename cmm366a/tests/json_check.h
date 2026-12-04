/* tests/json_check.h — a strict JSON checker for the host tests (RFC 8259): exactly one value,
 * nothing after it but whitespace. Strings: no control characters; escapes \" \\ \/ \b \f \n
 * \r \t \uXXXX only. Numbers: -?(0|[1-9][0-9]*)(.[0-9]+)?([eE][+-]?[0-9]+)?. Header only. */
#ifndef JSON_CHECK_H
#define JSON_CHECK_H
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

typedef struct { const char *s; size_t n, i; int depth; } json_in_t;

static bool json_value(json_in_t *j);
static bool json_more(const json_in_t *j) { return j->i < j->n; }
static char json_at(const json_in_t *j) { return j->i < j->n ? j->s[j->i] : 0; }
static void json_ws(json_in_t *j)
{
    while (json_more(j) && strchr(" \t\r\n", j->s[j->i]) && j->s[j->i]) j->i++;
}
static bool json_word(json_in_t *j, const char *w)
{
    size_t k = strlen(w);
    if (j->n - j->i < k || memcmp(j->s + j->i, w, k)) return false;
    j->i += k;
    return true;
}
static bool json_digits(json_in_t *j)
{
    size_t a = j->i;
    while (json_at(j) >= '0' && json_at(j) <= '9') j->i++;
    return j->i > a;
}
static bool json_number(json_in_t *j)
{
    if (json_at(j) == '-') j->i++;
    if (json_at(j) == '0') j->i++;
    else if (!(json_at(j) >= '1' && json_at(j) <= '9') || !json_digits(j)) return false;
    if (json_at(j) == '.') { j->i++; if (!json_digits(j)) return false; }
    if (json_at(j) == 'e' || json_at(j) == 'E') {
        j->i++;
        if (json_at(j) == '+' || json_at(j) == '-') j->i++;
        if (!json_digits(j)) return false;
    }
    return true;
}
static bool json_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static bool json_string(json_in_t *j)
{
    if (json_at(j) != '"') return false;
    j->i++;
    while (json_more(j)) {
        unsigned char c = (unsigned char)j->s[j->i++];
        if (c == '"') return true;
        if (c < 0x20) return false;
        if (c != '\\') continue;
        char e = json_at(j);
        j->i++;
        if (e == 'u') {
            for (int k = 0; k < 4; k++, j->i++) if (!json_hex(json_at(j))) return false;
        } else if (!e || !strchr("\"\\/bfnrt", e)) return false;
    }
    return false;
}
static bool json_members(json_in_t *j, char close, bool keys)
{
    j->i++;                                         /* the '{' or '[' */
    json_ws(j);
    if (json_at(j) == close) { j->i++; return true; }
    for (;;) {
        json_ws(j);
        if (keys) {
            if (!json_string(j)) return false;
            json_ws(j);
            if (json_at(j) != ':') return false;
            j->i++;
        }
        if (!json_value(j)) return false;
        json_ws(j);
        if (json_at(j) == ',') { j->i++; continue; }
        if (json_at(j) != close) return false;
        j->i++;
        return true;
    }
}
static bool json_value(json_in_t *j)
{
    json_ws(j);
    if (!json_more(j) || ++j->depth > 32) return false;
    bool ok;
    switch (json_at(j)) {
    case '{': ok = json_members(j, '}', true); break;
    case '[': ok = json_members(j, ']', false); break;
    case '"': ok = json_string(j); break;
    case 't': ok = json_word(j, "true"); break;
    case 'f': ok = json_word(j, "false"); break;
    case 'n': ok = json_word(j, "null"); break;
    default:  ok = json_number(j); break;
    }
    j->depth--;
    return ok;
}
/* True if s[0..n) is one JSON value. */
static bool json_ok(const char *s, size_t n)
{
    json_in_t j = { s, n, 0, 0 };
    if (!json_value(&j)) return false;
    json_ws(&j);
    return j.i == n;
}
#endif
