#include "internal.h"

#include <string.h>

void lb_getopt_init(lb_getopt_t *g, int argc, char **argv, const char *opts) {
    g->argc = argc;
    g->argv = argv;
    g->opts = opts;
    g->optind = 1;
    g->optopt = 0;
    g->optarg = NULL;
    g->optpos = 0;
}

/* Returns the option character, '?' on unknown option, or -1 when options end.
 * Supports combined short options, attached or separate arguments, and "--". */
int lb_getopt_next(lb_getopt_t *g) {
    const char *arg;
    const char *spec;
    char c;
    g->optarg = NULL;
    if (g->optpos == 0) {
        if (g->optind >= g->argc) return -1;
        arg = g->argv[g->optind];
        if (!arg || arg[0] != '-' || arg[1] == '\0') return -1;
        if (arg[1] == '-' && arg[2] == '\0') {
            g->optind++;
            return -1;
        }
        g->optpos = 1;
    }
    arg = g->argv[g->optind];
    c = arg[g->optpos++];
    g->optopt = (unsigned char)c;
    spec = strchr(g->opts, c);
    if (!spec || c == ':') {
        if (arg[g->optpos] == '\0') {
            g->optind++;
            g->optpos = 0;
        }
        return '?';
    }
    if (spec[1] == ':') {
        if (arg[g->optpos] != '\0') {
            g->optarg = g->argv[g->optind] + g->optpos;
            g->optind++;
            g->optpos = 0;
        } else if (g->optind + 1 < g->argc) {
            g->optind++;
            g->optarg = g->argv[g->optind];
            g->optind++;
            g->optpos = 0;
        } else {
            g->optind++;
            g->optpos = 0;
            return '?';
        }
        return (unsigned char)c;
    }
    if (arg[g->optpos] == '\0') {
        g->optind++;
        g->optpos = 0;
    }
    return (unsigned char)c;
}
