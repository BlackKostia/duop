/* include/duop_sftp.h - the built-in sftp:// (src/fs/sftp_*.c): SFTP version 3 over the ssh program of the system. Freestanding C23.
 *
 * It is a VFS provider like those of the packages, only inside Duop: Duop starts itself under the name duop-vfs-sftp (pkg_vfs_job.c), so a
 * server, whatever it sends, is dealt with in a process of its own. Login, keys and known hosts are ssh's. */
#pragma once
#include "duop_abi.h"
#include "duop_config.h"

#define SFTP_PROGRAM "duop-vfs-sftp"       /* argv[0] that makes Duop the provider */

/* why a call failed, on stderr as "sftp:<code>:<detail>\n"; SFTP_HIDDEN comes with a listing that is there */
typedef enum SftpWhy {
    SFTP_OK, SFTP_ERRNO,                   /* detail: the errno */
    SFTP_ADDRESS, SFTP_NO_SSH, SFTP_ENDED, /* detail: the last words of ssh */
    SFTP_PROTO, SFTP_REFUSED,              /* detail: the words of the server */
    SFTP_NOT_FILE, SFTP_TOO_BIG,           /* detail: the limit in MiB */
    SFTP_CHANGED, SFTP_HIDDEN,             /* detail: how many entries */
    SFTP_LOGIN                             /* ssh has a question; detail: its words */
} SftpWhy;

int sftp_main(int argc, char **argv, char **envp);                             /* duop-vfs-sftp LIST <uri> | READ <uri> <file> | LOGIN <uri> <hello> <bye>: the exit status */
bool sftp_builtin(char **envp, const char *uri);                               /* sftp://..., and DUOP_SFTP=package is not set */
SftpWhy sftp_say(const char *line, char *out, size_t cap);                     /* the line above for the user; SFTP_OK: it is no such line */

/* ---- sftp_proto.c: packets. Everything read is bounds-checked: past the end the reader gives zeros and is `bad` ---- */
enum { SSH_FXP_INIT = 1, SSH_FXP_VERSION = 2, SSH_FXP_OPEN = 3, SSH_FXP_READ = 5, SSH_FXP_OPENDIR = 11, SSH_FXP_READDIR = 12, SSH_FXP_STAT = 17,
       SSH_FXP_STATUS = 101, SSH_FXP_HANDLE = 102, SSH_FXP_DATA = 103, SSH_FXP_NAME = 104, SSH_FXP_ATTRS = 105 };
enum { SSH_FX_OK = 0, SSH_FX_EOF = 1, SSH_FX_NO_FILE = 2, SSH_FX_DENIED = 3 };
enum { SFTP_PACKET_MAX = 1 << 20 };        /* a longer packet is none */

typedef struct SftpIn { const uint8_t *p; size_t left; bool bad; } SftpIn;
typedef struct SftpStr { const uint8_t *p; size_t n; } SftpStr;
typedef struct SftpAttrs { uint64_t size; uint32_t mode, mtime; } SftpAttrs;   /* 0: not said */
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
    char said[200];                        /* ssh's last line, without control characters */
    uint32_t said_n;
    bool said_all, login;                  /* login: that line says that ssh would have asked */
} SftpConn;
SftpWhy sftp_connect(SftpConn *c, const SftpUri *to, char **envp);
uint32_t sftp_ask(SftpConn *c, uint8_t type);                                  /* begins a request: its number. Then sftp_put_*, sftp_end(&c->out) */
SftpWhy sftp_answer(SftpConn *c, uint8_t *type, uint32_t *id, SftpIn *body);   /* waits; body is valid until the next call */
