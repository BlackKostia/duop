/* src/app/main.c - Duop process entry point (called from src/os/<os>/<arch>/pal_start.s, freestanding C23). */
#include "duop_abi.h"
#include "duop_app_int.h"
#include "duop_cli.h"
#include "duop_oop.h"
#include "duop_pkg.h"
#include "duop_root.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"

static int main_run_tui(const char *left, const char *right, char **envp,
                        int lang_override, const char *choosedir)
{
    if (input_probe_eof()) return 0;
    signals_install();
    App *app = app_start(left, right, envp, lang_override);
    if (!app) return 1;
    App_run(app);
    App_write_choosedir(app, choosedir);
    Object_free((Object *)app);
    term_exit_raw();
    return 0;
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)auxv;
    g_envp = envp;
    if (argc == 2 && !str_cmp(argv[1], ROOT_FLAG)) return root_main();                                  /* started by task_root.c through sudo */
    if (argc && !str_cmp(path_basename(argv[0]), SFTP_PROGRAM)) return sftp_main(argc, argv, envp);     /* started by pkg_vfs_job.c */
#ifdef MEMCHECK
    mc_init(envp);
#endif
    i18n_load(envp);
    CliArgs args;
    cli_parse(argc, argv, &args);
    int rc = 0;
    if (args.pkg) rc = pkg_cli_dispatch(argc, argv, envp);
    else if (args.arc) rc = cli_arc_main(argc, argv, envp);
    else if (!cli_print_info(&args, envp))
        rc = main_run_tui(args.left, args.right, envp, args.lang, args.choosedir);
#ifdef MEMCHECK
    mc_report();
#endif
    return rc;
}
