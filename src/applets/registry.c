#include "internal.h"

#include <string.h>

static const lb_applet_ent_t applets[] = {
    {"echo", lb_applet_echo},
    {"cat", lb_applet_cat},
    {"ls", lb_applet_ls},
    {"grep", lb_applet_grep},
    {"mkdir", lb_applet_mkdir},
    {"touch", lb_applet_touch},
    {"cp", lb_applet_cp},
    {"mv", lb_applet_mv},
    {"rm", lb_applet_rm},
    {"head", lb_applet_head},
    {"tail", lb_applet_tail},
    {"wc", lb_applet_wc},
    {"sed", lb_applet_sed},
    {"find", lb_applet_find},
    {"xargs", lb_applet_xargs},
    {"sort", lb_applet_sort},
    {"uniq", lb_applet_uniq},
    {"cut", lb_applet_cut},
    {"tr", lb_applet_tr},
    {"env", lb_applet_env},
    {"which", lb_applet_which},
    {"dirname", lb_applet_dirname},
    {"basename", lb_applet_basename},
    {"sha256sum", lb_applet_sha256sum},
};

const lb_applet_ent_t *lb_applet_lookup(const char *name) {
    size_t i;
    if (!name) return NULL;
    for (i = 0; i < sizeof(applets) / sizeof(applets[0]); i++) {
        if (strcmp(applets[i].name, name) == 0) return &applets[i];
    }
    return NULL;
}

int lb_applet_known(const char *name) {
    return lb_applet_lookup(name) != NULL;
}

int lb_applet_count(void) {
    return (int)(sizeof(applets) / sizeof(applets[0]));
}

const char *lb_applet_name(int index) {
    if (index < 0 || index >= lb_applet_count()) return NULL;
    return applets[index].name;
}
