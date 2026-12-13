#include <prizma/proc.h>
#include <prizma/drivers.h>
#include <prizma/lib.h>
#include <prizma/log.h>

/* Canonical-mode console input: the kernel edits a line (echo, UTF-8 aware backspace, Ctrl+C,
 * Ctrl+L) and hands it to readers. A line longer than a read stays buffered for the next one. */

#define LINE_MAX 512

static char line[LINE_MAX];
static size_t line_len, line_pos; /* bytes ready to hand out: line[line_pos..line_len) */

static void edit_line(void) {
    size_t len = 0;
    for (;;) {
        char c = input_getc();
        if (c == '\n') {
            kputc('\n');
            line[len++] = '\n';
            break;
        }
        if (c == '\b') {
            if (!len) continue;
            while (len && ((uint8_t)line[len - 1] & 0xC0) == 0x80) len--;
            if (len) len--;
            kputs("\b \b");
        } else if (c == 0x03) {
            kputs("^C\n");
            len = 0;
            line[len++] = '\n';
            break;
        } else if (c == 0x0C) {
            kputs("\x1b[2J\x1b[H");
        } else if (((uint8_t)c >= 0x20 && c != 0x7F) && len < LINE_MAX - 5) {
            line[len++] = c;
            kputc(c);
        }
    }
    line_len = len;
    line_pos = 0;
}

int64_t tty_read(char *buf, uint64_t len) {
    if (len == 0) return 0;
    if (line_pos >= line_len) edit_line();
    uint64_t n = line_len - line_pos;
    if (n > len) n = len;
    memcpy(buf, line + line_pos, n);
    line_pos += n;
    return (int64_t)n;
}
