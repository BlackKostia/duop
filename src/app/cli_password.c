/* src/app/cli_password.c - the password of an encrypted archive on the command line (freestanding C23; include/duop_cli.h).
 * It comes from the terminal, unseen, or from a descriptor - never from the arguments, which every user of the machine can read. */
#include "duop_cli.h"
#include "duop_crypto.h"
#include "duop_pal.h"
#include "duop_secret.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "i18n_slots.h"

enum { ENOTTY_ = 25, CTRL_C = 3, CTRL_D = 4, BACKSPACE = 8, CTRL_U = 21, DEL = 127, TCGETS_ = 0x5401 };

/* the bytes of a line typed or read from fd into b: its length, -ECANCELED, -EINVAL (too long, nothing) or the read error */
static intptr_t read_line(int fd, bool typed, uint8_t *b)
{
    size_t n = 0;
    for (;;) {
        uint8_t c;
        intptr_t r = os_read(fd, &c, 1);
        if (r == -EINTR && !g_sigterm) continue;
        if (r == -EINTR || (typed && r == 1 && (c == CTRL_C || c == CTRL_D))) return -ECANCELED;
        if (r < 0) return r;
        if (r == 0 || c == '\n' || (typed && c == '\r')) break;
        if (typed && (c == DEL || c == BACKSPACE)) {
            while (n && (b[--n] & 0xC0) == 0x80) {}
        } else if (typed && c == CTRL_U) {
            n = 0;
        } else {
            if (n == SECRET_MAX) return -EINVAL;
            b[n++] = c;
        }
    }
    if (!typed && n && b[n - 1] == '\r') n--;
    return n ? (intptr_t)n : -EINVAL;
}

static int take(int fd, bool typed)
{
    uint8_t b[SECRET_MAX];
    intptr_t n = read_line(fd, typed, b);
    int r = n < 0 ? (int)n : secret_set(b, (size_t)n);
    secret_wipe(b, sizeof b);
    return r;
}

int cli_password_fd(int fd) { return take(fd, false); }

int cli_password_ask(const char *archive)
{
    uint8_t termios[64];
    if (os_ioctl(STDIN_FD, TCGETS_, termios) < 0) return -ENOTTY_;
    const char *part[3] = {i18n_get()->s[LS_cli_arc_password], archive, ": "};
    int r = os_term_save_and_raw();                                    /* no echo; Ctrl+C arrives as a byte */
    if (r < 0) return r;                                               /* a password is never typed in the open */
    for (int i = 0; i < 3; i++) (void)sys_write_all(STDERR_FD, part[i], str_len(part[i]));
    r = take(STDIN_FD, true);
    (void)os_term_restore();
    (void)sys_write_all(STDERR_FD, "\n", 1);
    return r;
}
