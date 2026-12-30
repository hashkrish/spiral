#include "spiral_compositor.h"
#include "spiral_auth.h"

#include <getopt.h>
#include <string.h>
#include "spiral_media.h"
#include <stdio.h>
#include <stdlib.h>

static void print_usage(const char *prog) {
    printf("Spiral — Archimedean-spiral Wayland window manager with hybrid AI learning\n\n"
           "Usage: %s [options]\n\n"
           "Options:\n"
           "  -m, --max-cells <N>    Max visible cells on Home spiral (1–81; presets 9, 25, 49, 81)\n"
           "  -c, --config <path>    Path to spiral.conf\n"
           "  -s, --startup <cmd>    Run command once compositor starts\n"
           "      --settings         Open directly into the Settings app\n"
           "  -a, --app <name>       Open essential app (clock, system, notes, media,\n"
           "                         network, files, apps, weather, web, notifications,\n"
           "                         settings)\n"
           "      --version          Print the version\n"
           "  -h, --help             Show this help\n\n"
           "Controls:\n"
           "  Arrows                 Move spatially\n"
           "  h j k l, gg/G, 0/^/$   Vim motions (off by default; vim_keys = true)\n"
           "  Ctrl+n/p / Tab         Next/previous cell along the spiral\n"
           "  Home / Esc             Return to the center (Esc cancels input)\n"
           "  Click / Enter / Space  Open or focus widget's application\n"
           "  Right click / P        Pin or unpin a widget\n"
           "  I                      Why is this tile here?\n"
           "  Middle click / D       Demote or restore a widget\n"
           "  + / -  or  [ / ]       Increase/decrease max visible cells\n"
           "  /                      Universal search (widgets, apps, settings, notes, files)\n"
           "  ?                      AI prompt (wrapped inside center cell)\n"
           "  , / Ctrl+,             Open Settings app (/ searches & hides mismatches)\n"
           "  Shift+L                Trigger async LLM sync\n"
           "  1..9                   Quick-launch by spiral rank (keycaps opt-in)\n"
           "  Alt+G / Super+G / F9   Toggle between Home spiral and active app\n"
           "  Alt+Tab                Switch windows (hold Alt for the spiral)\n"
           "  Super+L / Ctrl+Alt+L   Lock the screen\n"
           "  Super+N                Open notifications\n"
           "  Print                  Save a screenshot\n"
           "  Alt+C / Super+C        Close active application\n"
           "  Super+Shift+R          Reload the config file\n"
           "  Alt+Shift+Q            Quit Spiral\n"
           "  Ctrl+Alt+F1..F12       Switch to another TTY\n",
           prog);
}

int main(int argc, char **argv) {
    if (argc == 6 && !strcmp(argv[1], "--media-worker"))
        return spiral_media_worker(argv[2], atoi(argv[3]), atoi(argv[4]), atoi(argv[5]));

    if (argc == 2 && !strcmp(argv[1], "--auth-helper"))
        return spiral_auth_helper();

    const char *config_path = NULL;
    const char *startup_cmd = NULL;
    const char *initial_app = NULL;
    int max_cells_override = 0;
    int open_settings = 0;

    static struct option long_opts[] = {
        { "max-cells", required_argument, NULL, 'm' },
        { "config",    required_argument, NULL, 'c' },
        { "startup",   required_argument, NULL, 's' },
        { "app",       required_argument, NULL, 'a' },
        { "settings",  no_argument,       NULL, 1000 },
        { "help",      no_argument,       NULL, 'h' },
        { "version",   no_argument,       NULL, 1001 },
        { NULL,        0,                 NULL,  0  }
    };

    int opt;
    while ((opt = getopt_long(argc, argv, "m:c:s:a:h", long_opts, NULL)) != -1) {
        switch (opt) {
        case 1000:
            open_settings = 1;
            break;
        case 1001:
            printf("spiral %s\n", SPIRAL_VERSION);
            return 0;
        case 'a':
            initial_app = optarg;
            break;
        case 'm':
            max_cells_override = atoi(optarg);
            break;
        case 'c':
            config_path = optarg;
            break;
        case 's':
            startup_cmd = optarg;
            break;
        case 'h':
            print_usage(argv[0]);
            return 0;
        default:
            print_usage(argv[0]);
            return 1;
        }
    }

    /* Inherited by everything Spiral launches. */
    setenv("XDG_CURRENT_DESKTOP", "spiral", 1);
    setenv("XDG_SESSION_DESKTOP", "spiral", 1);
    setenv("XDG_SESSION_TYPE", "wayland", 1);

    struct spiral_server server;
    if (spiral_server_init(&server, config_path, max_cells_override, startup_cmd,
                           open_settings != 0, initial_app) != 0) {
        fprintf(stderr, "spiral: failed to initialize Wayland compositor\n");
        spiral_server_destroy(&server);
        return 1;
    }

    int rc = spiral_server_run(&server);
    spiral_server_destroy(&server);
    return rc;
}
