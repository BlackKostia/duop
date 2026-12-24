/* include/duop_cli.h - command line of the duop binary (src/app/cli_args.c, license.c). Freestanding C23.
 *
 * Same grammar as the assembly entry point (src/main.s): -h/--help, -v/-V/--version, -L/--license, --lang ID | -l ID | --lang=ID,
 * --choosedir FILE | --choosedir=FILE, up to two positional directories, and `pkg ...` as the first argument. `x`, `t`, `l` or `a` as the first
 * of at least two arguments is an archive command (cli_arc.c): the terminal UI never starts then (a folder named like that opens as ./x). */
#pragma once
#include "duop_abi.h"

typedef struct CliArgs {
    int lang;                      /* language index from --lang (i18n_find, English when unknown), -1 = detect from the environment */
    bool help, version, license;   /* print-and-exit requests; help wins over version over license */
    bool pkg;                      /* argv[1] == "pkg": the package manager sub-command owns the rest of argv */
    char arc;                      /* 'x', 't', 'l', 'a': argv[1] of an archive command (cli_arc_main owns argv), else 0; 'c': --check-config, 's': ssh */
    const char *choosedir;         /* file that receives the directory the user leaves in, or nullptr */
    const char *left, *right;      /* start directories (first two positionals), or nullptr */
} CliArgs;

extern const char duop_license_text[];   /* the MIT license, byte-identical to the LICENSE file */

/* Parse argv (i18n_load must have run: --lang looks the id up). Never fails; unknown options are positionals. */
void cli_parse(int argc, char **argv, CliArgs *out);

/* Print the text a help / version / license request asks for (language: --lang, else LC_ALL/LC_MESSAGES/LANG) to stdout.
 * Returns true when the request was one of those, false when the program should run normally. */
bool cli_print_info(const CliArgs *args, char **envp);

/* `duop x|t|l|a ...` without the terminal UI (src/app/cli_arc.c): the exit status - 0 done, 1 done but members were skipped, kept or damaged,
 * 2 failed, 64 wrong usage, 130 interrupted */
int cli_arc_main(int argc, char **argv, char **envp);

/* cli_config.c: `duop --check-config` - 0 when duoprc and its keymap are understood to the last line, 1 when not; one line of text about one problem */
struct CfgDiag;
int cli_config_check(char **envp);
void cli_config_text(char *out, size_t cap, const struct CfgDiag *d);

/* cli_ssh.c: `duop ssh [user@]host [path]` - the exit status of Duop on the server, 255 without a connection, 2 when Duop cannot run there,
 * 64 wrong usage, 130 interrupted. A folder named ssh opens as ./ssh */
int cli_ssh_main(int argc, char **argv);

/* cli_arc.c: a LangStrings slot with %1..%9 replaced by arg[], and a newline */
void cli_say(int fd, uint32_t slot, const char *const *arg, int n);

/* cli_password.c: the password of an encrypted archive into duop_secret.h - 0, -EINVAL (nothing there, too long), the read error;
 * ask: typed unseen on standard input, -ECANCELED (Ctrl+C), -ENOTTY when that is no terminal */
int cli_password_fd(int fd);
int cli_password_ask(const char *archive);
