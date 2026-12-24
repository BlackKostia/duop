/* src/fs/sftp_text.c - what the built-in sftp:// says, in the language of the interface (freestanding C23; include/duop_sftp.h). */
#include "duop_fs.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "i18n_slots.h"

static uint32_t number(const char **p)
{
    uint32_t v = 0;
    for (; (uint8_t)(**p - '0') <= 9; (*p)++)
        if (v < 100000000) v = v * 10 + (uint32_t)(**p - '0');
    return v;
}

/* text with the detail in the place of %1 */
static void fill(char *out, size_t cap, const char *text, const char *detail)
{
    size_t n = 0;
    for (; *text && n + 1 < cap; text++) {
        if (text[0] != '%' || text[1] != '1') {
            out[n++] = *text;
            continue;
        }
        n += str_copy(out + n, detail, cap - n);
        text++;
    }
    out[n] = 0;
}

SftpWhy sftp_say(const char *line, char *out, size_t cap)
{
    const char *p = line + 5;
    if (!str_starts_with(line, "sftp:") || (uint8_t)(*p - '0') > 9) return SFTP_OK;
    uint32_t why = number(&p);
    if (*p++ != ':' || !why || why > SFTP_PART || why == SFTP_CANCELLED) return SFTP_OK;
    static const uint16_t slot[] = {
        [SFTP_ADDRESS] = LS_sftp_e_addr, [SFTP_NO_SSH] = LS_ssh_no_program, [SFTP_ENDED] = LS_sftp_e_ended, [SFTP_PROTO] = LS_sftp_e_proto,
        [SFTP_REFUSED] = LS_sftp_e_refused, [SFTP_NOT_FILE] = LS_sftp_e_notfile, [SFTP_TOO_BIG] = LS_sftp_e_big, [SFTP_CHANGED] = LS_sftp_e_changed,
        [SFTP_HIDDEN] = LS_sftp_hidden, [SFTP_NO_REPLACE] = LS_sftp_e_replace, [SFTP_NO_FLUSH] = LS_sftp_noflush,
        [SFTP_OTHER] = LS_edit_other, [SFTP_OWNER] = LS_edit_owner, [SFTP_PART] = LS_sftp_e_part,
    };
    if (why == SFTP_ERRNO) (void)str_copy(out, fs_errno_message(-(int)number(&p)), cap);
    else if ((why == SFTP_ENDED && *p) || why == SFTP_LOGIN) (void)str_copy(out, p, cap);     /* ssh knows best */
    else fill(out, cap, i18n_get()->s[slot[why]], p);
    return (SftpWhy)why;
}

bool sftp_builtin(char **envp, const char *uri)
{
    const char *which = env_getenv(envp, "DUOP_SFTP");
    return str_starts_with(uri, "sftp://") && (!which || str_cmp(which, "package"));
}
