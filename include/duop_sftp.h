/* include/duop_sftp.h - the built-in sftp:// (src/fs/sftp_*.c): SFTP version 3 over the ssh program of the system. Freestanding C23.
 *
 * It is a VFS provider like those of the packages, only inside Duop: Duop starts itself under the name duop-vfs-sftp (pkg_vfs_job.c), so a
 * server, whatever it sends, is dealt with in a process of its own. Login, keys and known hosts are ssh's. */
#pragma once
#include "duop_abi.h"
#include "duop_config.h"
#include "duop_task.h"

#define SFTP_PROGRAM "duop-vfs-sftp"       /* argv[0] that makes Duop the provider */

/* why a call failed, on stderr as "sftp:<code>:<detail>\n"; SFTP_HIDDEN comes with a listing that is there */
typedef enum SftpWhy {
    SFTP_OK, SFTP_ERRNO,                   /* detail: the errno */
    SFTP_ADDRESS, SFTP_NO_SSH, SFTP_ENDED, /* detail: the last words of ssh */
    SFTP_PROTO, SFTP_REFUSED,              /* detail: the words of the server */
    SFTP_NOT_FILE, SFTP_TOO_BIG,           /* detail: the limit in MiB */
    SFTP_CHANGED, SFTP_HIDDEN,             /* detail: how many entries */
    SFTP_LOGIN,                            /* ssh has a question; detail: its words */
    SFTP_CANCELLED, SFTP_NO_REPLACE,       /* the server cannot put a new file in the place of an old one in one step */
    SFTP_NO_FLUSH,                         /* all is there, but the server never said that it is on its disk */
    SFTP_OTHER,                            /* the file is not the one that was opened */
    SFTP_OWNER,                            /* saved, but it belongs to somebody else now or has other rights */
    SFTP_PART                              /* the connection ended, what is there stays for the next time (sftp_part.c); detail: the last words of ssh */
} SftpWhy;

int sftp_main(int argc, char **argv, char **envp);                             /* duop-vfs-sftp LIST <uri> | READ <uri> <file> | LOGIN <uri> <hello> <bye>: the exit status */
bool sftp_builtin(char **envp, const char *uri);                               /* sftp://..., and DUOP_SFTP=package is not set */
SftpWhy sftp_say(const char *line, char *out, size_t cap);                     /* the line above for the user; SFTP_OK: it is no such line */

/* ---- sftp_proto.c: packets. Everything read is bounds-checked: past the end the reader gives zeros and is `bad` ---- */
enum { SSH_FXP_INIT = 1, SSH_FXP_VERSION = 2, SSH_FXP_OPEN = 3, SSH_FXP_CLOSE = 4, SSH_FXP_READ = 5, SSH_FXP_WRITE = 6, SSH_FXP_LSTAT = 7,
       SSH_FXP_SETSTAT = 9, SSH_FXP_FSETSTAT = 10, SSH_FXP_OPENDIR = 11, SSH_FXP_READDIR = 12, SSH_FXP_REMOVE = 13, SSH_FXP_MKDIR = 14,
       SSH_FXP_RMDIR = 15, SSH_FXP_REALPATH = 16, SSH_FXP_STAT = 17, SSH_FXP_RENAME = 18, SSH_FXP_READLINK = 19, SSH_FXP_SYMLINK = 20,
       SSH_FXP_STATUS = 101, SSH_FXP_HANDLE = 102, SSH_FXP_DATA = 103, SSH_FXP_NAME = 104, SSH_FXP_ATTRS = 105, SSH_FXP_EXTENDED = 200 };
enum { SFTP_HAS_IDS = 2, SFTP_HAS_MODE = 4, SFTP_HAS_TIMES = 8 };
#define SFTP_REPLACE "posix-rename@openssh.com"
#define SFTP_FLUSH "fsync@openssh.com"
enum { SSH_FX_OK = 0, SSH_FX_EOF = 1, SSH_FX_NO_FILE = 2, SSH_FX_DENIED = 3 };
enum { SFTP_PACKET_MAX = 1 << 20 };        /* a longer packet is none */

typedef struct SftpIn { const uint8_t *p; size_t left; bool bad; } SftpIn;
typedef struct SftpStr { const uint8_t *p; size_t n; } SftpStr;
typedef struct SftpAttrs { uint64_t size; uint32_t mode, mtime, uid, gid; bool ids; } SftpAttrs;       /* 0: not said; ids: uid and gid are */
typedef struct SftpOut { uint8_t *p; size_t len, cap, start; bool bad; } SftpOut;

int sftp_frame(const uint8_t *buf, size_t len, SftpIn *packet);                /* bytes of the first packet with its length, 0: not all there, -1: no packet */
uint8_t sftp_u8(SftpIn *in);
uint32_t sftp_u32(SftpIn *in);
uint64_t sftp_u64(SftpIn *in);
SftpStr sftp_str(SftpIn *in);
SftpAttrs sftp_attrs(SftpIn *in);
void sftp_begin(SftpOut *out, uint8_t type, uint32_t id);                      /* one packet: begin, its fields, end */
void sftp_put_u32(SftpOut *out, uint32_t v);
void sftp_put_u64(SftpOut *out, uint64_t v);
void sftp_put_str(SftpOut *out, const void *s, size_t n);
void sftp_end(SftpOut *out);

/* ---- sftp_uri.c: sftp://[user@]host[:port]/path; %XX in the path is a byte, /~/ the home folder ---- */
typedef struct SftpUri { char user[128], host[256], port[8], path[PATH_MAX]; } SftpUri;
bool sftp_uri_parse(const char *uri, SftpUri *out);                            /* false: no address. host "" and path "/": sftp:// itself */
bool sftp_host_ok(const char *host);                                           /* a name or address that cannot be an option of ssh */
size_t sftp_name_encode(const uint8_t *name, size_t n, char *out, size_t cap); /* as listings hold it; 0: no name of an entry, or too long */

/* ---- sftp_login.c: ssh asks on the terminal, the connection stays for what follows ---- */
char **sftp_env(char **envp);                                                  /* what provider and login get: both find the same socket */
bool sftp_login(char **envp, const char *uri, const char *hello, const char *bye);   /* gives the terminal away and waits; false: no login. bye: after a failure, before Enter */
int sftp_login_main(const SftpUri *to, char **envp, const char *hello, const char *bye);

/* ---- sftp_conn.c: the ssh process and the packets on their way ---- */
typedef struct SftpArgs { const char *a[40]; uint32_t n; char control[128]; } SftpArgs;
void sftp_args(SftpArgs *a, const SftpUri *to, char **envp, bool login);       /* the command line of ssh; control "": no shared connection */
typedef struct SftpConn {
    int32_t to, from, words;               /* stdin, stdout and stderr of ssh */
    uint8_t *in;
    size_t in_at, in_len;
    SftpOut out;
    size_t out_at;
    uint32_t last_id;
    char place[416];                       /* user@host:port */
    char said[200];                        /* ssh's last line, without control characters */
    uint32_t said_n;
    bool can_replace, can_flush;           /* the extensions above */
    uint32_t stray;                        /* answers on their way that nobody waits for */
    SftpWhy (*heard)(void);                /* after every answer; not SFTP_OK: give up */
    bool (*stop)(void);                    /* looked at while waiting: true ends it with SFTP_CANCELLED */
    bool said_all, login;                  /* login: that line says that ssh would have asked */
} SftpConn;
SftpWhy sftp_connect(SftpConn *c, const SftpUri *to, char **envp);
uint32_t sftp_ask(SftpConn *c, uint8_t type);                                  /* begins a request: its number. Then sftp_put_*, sftp_end(&c->out) */
SftpWhy sftp_answer(SftpConn *c, uint8_t *type, uint32_t *id, SftpIn *body);   /* waits; body is valid until the next call */
size_t sftp_room(const SftpConn *c);                                            /* bytes of requests that still fit */

/* ---- sftp_client.c: one request and its answer ---- */
enum { SFTP_READ = 1, SFTP_OLD = 2, SFTP_NEW = 0x2A };                         /* to read; to write into a file that is there, or a new one (0600) */
typedef struct SftpHandle { uint32_t n; uint8_t b[256]; } SftpHandle;
extern int g_sftp_errno;                                                       /* of the last SFTP_ERRNO */
extern SftpConn *g_sftp_last;                                                  /* waited for last: its `said` goes with SFTP_ENDED, _LOGIN and _REFUSED */
SftpWhy sftp_fail(intptr_t err);                                               /* SFTP_ERRNO of a -errno */
void sftp_line(char *out, size_t cap, SftpWhy why, uint64_t detail);           /* "sftp:<code>:<detail>": for the codes with words those of g_sftp_last */
SftpWhy sftp_status(SftpConn *c, SftpIn *in, bool *end);                       /* a STATUS: SFTP_OK also at the end of a file or folder */
SftpWhy sftp_wait(SftpConn *c, uint8_t want, SftpIn *in);                      /* the answer to the last request, of this type */
void sftp_calm(SftpConn *c);                                                   /* after a cancel: a while to tidy up, as long as the server answers */
SftpWhy sftp_open(SftpConn *c, uint8_t type, const char *path, uint32_t how, SftpHandle *h);    /* OPENDIR, or OPEN: SFTP_OLD.. */
void sftp_ask_handle(SftpConn *c, uint8_t type, const SftpHandle *h);          /* begins a request about it */
void sftp_close(SftpConn *c, const SftpHandle *h);
SftpWhy sftp_stat(SftpConn *c, const char *path, bool follow, SftpAttrs *a);
SftpWhy sftp_do(SftpConn *c, uint8_t type, const char *path, const char *second);       /* requests of one or two names; EXTENDED: SFTP_REPLACE */
void sftp_put_attrs(SftpOut *out, uint32_t mode, uint32_t mtime);
SftpWhy sftp_mkdir(SftpConn *c, const char *path, uint32_t mode);
SftpWhy sftp_set(SftpConn *c, const char *path, uint32_t has, uint32_t a, uint32_t b, uint32_t d);      /* IDS: uid, gid; MODE: mode; MODE | TIMES: mode, atime, mtime */
SftpWhy sftp_name_of(SftpConn *c, uint8_t type, const char *path, char *out, size_t cap);        /* READLINK, REALPATH */
SftpWhy sftp_each(SftpConn *c, const char *path, SftpWhy (*take)(void *ctx, SftpStr name, SftpStr text, SftpAttrs a), void *ctx);

/* ---- sftp_xfer.c: the bytes of a file; fd has to be seekable ---- */
typedef enum SftpGet { SFTP_WRITE, SFTP_COMPARE, SFTP_TAIL } SftpGet;          /* into fd; with what fd has (-EBADMSG); the same, but only up to size */
SftpWhy sftp_get(SftpConn *c, const char *path, int fd, SftpGet how, uint64_t *at, uint64_t size, uint64_t max);
                                                                               /* *at, or NULL for 0: where to begin; afterwards: all before it is there */
SftpWhy sftp_put(SftpConn *c, int fd, const char *path, SftpAttrs a, uint64_t *at);     /* with the rights and time of a, flushed. *at: 0 for a new file, or where
                                                                                * to go on; afterwards its size, after a failure what surely arrived */

/* ---- sftp_task.c: jobs of the background worker ---- */
enum { SFTP_OP_MKDIR = 4, SFTP_OP_NEWFILE = 5, SFTP_OP_RENAME = 6, SFTP_OP_CHMOD = 7,
       SFTP_OP_SAVE = 8, SFTP_OP_COMPARE = 9, SFTP_OP_SYNC = 10 };                 /* or this + one of these: src_dir the address, dst the new one or SftpRights; SAVE: dst the edited file, names
                                            * the copy as it was opened, or "" to replace whatever is there. COMPARE, SYNC: src_dir and dst the folders, count the
                                            * descriptor of the rows (duop_sync.h), join_dst: COMPARE looks at the bytes of files of one size */
typedef struct SftpRights { uint32_t mode, uid, gid, own; } SftpRights;        /* own: uid and gid too */
typedef struct SftpReport { char line[320]; uint32_t side; uint32_t copied, deleted, changed, failed; } SftpReport;       /* line: for sftp_say, "" when the result says it all; side: 1 when it is about dst; the counts are of SYNC */
const SftpReport *sftp_task_prepare(char **envp);                              /* before the job starts; NULL without memory */
intptr_t sftp_task_run(const TaskJob *job, TaskShared *shm);                   /* g_task_remote_hook. -EREMOTEIO: see the report */
