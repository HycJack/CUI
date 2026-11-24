/* json: enough to read a streamed completion, and to write a config file.
 *
 * A full parser would be more code than the example. This walks objects by
 * hand: find a key, read the value after it, skip over what does not matter.
 * It never allocates, so it is safe to call from the worker thread. */
#ifndef LOOM_JSON_H
#define LOOM_JSON_H

/* Where the value after `key` starts, or NULL. */
const char *loom_j_field(const char *obj, const char *key);

/* The first element of an array. */
const char *loom_j_first(const char *arr);

/* Reads the string at p (which points at the opening quote) into out. */
const char *loom_j_string(const char *p, char *out, int cap);

/* Whitespace, and the end of one value: both are needed to walk an array. */
const char *loom_j_ws(const char *p);
const char *loom_j_skip(const char *p);

/* A small string builder: a buffer, a length and a capacity. */
typedef struct loom_sb { char *p; int len, cap; } loom_sb;

void loom_sb_raw(loom_sb *b, const char *s, int n);
void loom_sb_puts(loom_sb *b, const char *s);
void loom_sb_printf(loom_sb *b, const char *fmt, ...);

/* A JSON string literal: quotes and escapes included. */
void loom_sb_json(loom_sb *b, const char *s);

#endif /* LOOM_JSON_H */
