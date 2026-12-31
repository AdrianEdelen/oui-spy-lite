/**
 * code_seq.c - see code_seq.h.
 */
#include "code_seq.h"

#include <string.h>

void code_seq_reset(code_seq_t *s) { s->n = 0; }

code_seq_res_t code_seq_press(code_seq_t *s, char key, const char *code)
{
    size_t len = code ? strlen(code) : 0;
    if (!len || len > 255 || s->n >= len || key != code[s->n]) {
        s->n = 0;                               /* a slip: from the first key again, this one not counted */
        return CODE_SEQ_WRONG;
    }
    if (++s->n < len) return CODE_SEQ_RIGHT;
    s->n = 0;
    return CODE_SEQ_DONE;
}
