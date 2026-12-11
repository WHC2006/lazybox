#include "internal.h"

#include <string.h>

static const lb_applet_ent_t applets[] = {
    {"echo", lb_applet_echo},
    {"printf", lb_applet_printf},
    {"seq", lb_applet_seq},
    {"sleep", lb_applet_sleep},
    {"tee", lb_applet_tee},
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
    {"md5sum", lb_applet_md5sum},
    {"true", lb_applet_true},
    {"false", lb_applet_false},
    {"yes", lb_applet_yes},
    {"date", lb_applet_date},
    {"uname", lb_applet_uname},
    {"rmdir", lb_applet_rmdir},
    {"expr", lb_applet_expr},
    {"time", lb_applet_time},
    {"diff", lb_applet_diff},
    {"gzip", lb_applet_gzip},
    {"gunzip", lb_applet_gzip},
    {"zcat", lb_applet_gzip},
    {"tar", lb_applet_tar},
    {"awk", lb_applet_awk},
    {"mount", lb_applet_mount},
    {"umount", lb_applet_umount},
    {"chroot", lb_applet_chroot},
    {"pivot_root", lb_applet_pivot_root},
    {"switch_root", lb_applet_switch_root},
    {"mknod", lb_applet_mknod},
    {"insmod", lb_applet_insmod},
    {"modprobe", lb_applet_modprobe},
    {"rmmod", lb_applet_rmmod},
    {"losetup", lb_applet_losetup},
    {"sync", lb_applet_sync},
    {"init", lb_applet_init},
    {"ps", lb_applet_ps},
    {"kill", lb_applet_kill},
    {"killall", lb_applet_killall},
    {"pidof", lb_applet_pidof},
    {"reboot", lb_applet_reboot},
    {"poweroff", lb_applet_poweroff},
    {"halt", lb_applet_halt},
    {"dmesg", lb_applet_dmesg},
    {"chmod", lb_applet_chmod},
    {"chown", lb_applet_chown},
    {"chgrp", lb_applet_chgrp},
    {"ln", lb_applet_ln},
    {"hostname", lb_applet_hostname},
    {"free", lb_applet_free},
    {"uptime", lb_applet_uptime},
    {"ifconfig", lb_applet_ifconfig},
    {"ip", lb_applet_ip},
    {"udhcpc", lb_applet_udhcpc},
    {"ping", lb_applet_ping},
    {"dd", lb_applet_dd},
    {"df", lb_applet_df},
    {"stat", lb_applet_stat},
    {"readlink", lb_applet_readlink},
    {"realpath", lb_applet_realpath},
    {"mktemp", lb_applet_mktemp},
    {"id", lb_applet_id},
    {"whoami", lb_applet_whoami},
    {"tty", lb_applet_tty},
    {"stty", lb_applet_stty},
    {"setsid", lb_applet_setsid},
    {"cttyhack", lb_applet_cttyhack},
    {"groups", lb_applet_groups},
    {"nohup", lb_applet_nohup},
    {"nice", lb_applet_nice},
    {"timeout", lb_applet_timeout},
    {"pgrep", lb_applet_pgrep},
    {"pkill", lb_applet_pkill},
    {"lsmod", lb_applet_lsmod},
    {"du", lb_applet_du},
    {"blkid", lb_applet_blkid},
    {"cpio", lb_applet_cpio},
    {"hwclock", lb_applet_hwclock},
    {"logger", lb_applet_logger},
    {"route", lb_applet_route},
    {"wget", lb_applet_wget},
    {"nc", lb_applet_nc},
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
