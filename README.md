# lazybox

lazybox is a busybox-shaped multi-call binary written in C11: one executable that
also answers to `sh`, `ls`, `grep`, `sed`, `awk`, `diff`, `tar`, `gzip` and 446
registered names. It is layered as a platform adaptation layer (`lb_pal`), a shell
(`lb_sh`) and in-process applets, so the same source builds for Linux, Windows
and Android from one Makefile and can also be embedded as a library. The
utilities are in-process applets: DEFLATE/`gzip` uses vendored **zlib**, HTTPS uses
vendored **mbedTLS**, regex uses vendored TRE; `awk` and `diff` remain in-tree.
`make check` runs the slice, shell, corpus, and end-to-end suites on the host;
GitHub Actions also runs a native **windows-latest** job (not wine-only).

License: MIT. See [LICENSE](LICENSE). Third-party notices: [vendor/NOTICE.md](vendor/NOTICE.md).
Applet layout: [CONTRIBUTING.md](CONTRIBUTING.md) (one applet per `.c`, shared code in `src/common/`).
Compatibility backlog is driven by the real-script heatmap: [tests/corpus/HEATMAP.md](tests/corpus/HEATMAP.md).
Cold / Linux-privileged applets outside that heatmap are frozen at honest failure — deepen shell, PAL, and high-heat tools first.

## Build

```sh
make                 # lazybox and liblazybox.a
make windows         # lazybox.exe and liblazybox-win.a via x86_64-w64-mingw32-gcc
make android         # lazybox-android and liblazybox-android.a when the NDK is present
make check           # host suites including tests/corpus_real.sh
make corpus-fetch    # download raw install scripts (gitignored) for heatmap mining
make corpus-heatmap  # regenerate tests/corpus/heatmap.json and HEATMAP.md
make core            # smallest command set, without the shell
make shell           # core commands plus lazyshell
make basic           # shell plus everyday file, text, and process commands
make full            # every registered command; this is also the default
make check-profiles  # build each preset and check its command list
make docker          # scratch image with static lazybox as /bin/* (BusyBox-style)
STATIC=1 make        # statically link the host binary (used inside the Docker build)
```

`PROFILE` selects the preset for `make`, `make windows`, and `make android`. The default is `full`. `LB_WITH_SHELL` can override whether the shell is included. `core` keeps `echo`, `printf`, `true`, `false`, `pwd`, `cat`, `ls`, `mkdir`, `rm`, `cp`, `mv`, `touch`, `test`, `basename`, `dirname`, `env`, `printenv`, `yes`, `sleep`, `head`, `tail`, and `wc`. `shell` adds the shell to that set. `basic` adds everyday commands such as `grep`, `sed`, `find`, `sort`, `tar`, and `gzip`. `full` keeps every registered name. A command left out of the current preset returns 127.

```sh
./lazybox -c "ls -la | grep .c > out.txt"
LB_RUN=wine sh tests/slice.sh ./lazybox.exe
LB_RUN=wine sh tests/shell.sh ./lazybox.exe
```

### Docker userspace

`make docker` (or `docker build -t lazybox:local .`) builds a multi-stage image: Alpine compiles a static `PROFILE=full` binary, then a `scratch` rootfs gets `/bin/lazybox` plus applet symlinks. Override the preset with `--build-arg PROFILE=basic` or `make docker PROFILE=basic`. `make check-docker` rebuilds and smokes the image. `make docker-multi` uses `docker buildx` for `linux/amd64,linux/arm64` (needs qemu/binfmt for cross builds).

```sh
docker build -t lazybox:local .
docker run --rm -it lazybox:local
docker run --rm lazybox:local sh -c 'ls /bin | wc -l'
```

The image runs **BusyBox-style PID1**: `ENTRYPOINT ["/bin/init"]` and `CMD ["/bin/sh"]`. When CMD (or `docker run … command`) is present, `init` supervises that process, reaps zombies, forwards `SIGTERM`/`SIGINT`, and exits with the command status. Inside the container, `reboot`/`halt`/`poweroff` signal PID1 (`SIGTERM` / `SIGUSR1` / `SIGUSR2`) so the container stops without needing `reboot(2)`. `switch_root` follows BusyBox initramfs semantics (must be PID1, current `/` ramfs/tmpfs, `NEW_ROOT` a mountpoint): wipe the old rootfs, `mount --move`, then exec the new init. With no arguments, `init` loads `/etc/inittab` or a built-in default table (`sysinit`, `askfirst`, `ctrlaltdel`, `shutdown`, `restart`). The rootfs includes `/sbin/init` plus common `/sbin` links (`reboot`, `umount`, `switch_root`, `ip`, `hwclock`, `sysctl`, `depmod`, `telinit`, `runlevel`, …), `/bin/[` (same as `test`), `/bin/busybox`, `HOME=/root`, and sticky `/tmp`. Default inittab shutdown runs `umount -a -r` then halt/reboot/poweroff (or exit in a container). In inittab mode, `telinit`/`init N` requests a runlevel via `/var/run/runlevel.req` + `SIGWINCH`; `runlevel` reads `/var/run/runlevel`; `SIGHUP` reloads inittab. Docker mounts `/proc`, `/sys`, and `/dev` at runtime.

`make check` builds the host binary and library, then runs `tests/slice.sh`, `tests/stage1.sh`, `tests/p1.sh`, `tests/p2.sh`, `tests/stage2.sh`, `tests/embed.sh`, `tests/shell.sh`, `tests/sys.sh`, `tests/sysshell.sh`, `tests/admin.sh`, `tests/small.sh`, `tests/pack.sh`, `tests/edit.sh`, `tests/proc.sh`, `tests/bootacct.sh`, `tests/disk.sh`, `tests/net.sh`, `tests/shellsvc.sh`, `tests/consolehw.sh`, `tests/opts.sh`, and `tests/align.sh`.

## Invocation

```sh
lazybox -c command
lazybox --applet name [args...]
lazybox name [args...]
lazybox sh
lazybox sh -c command [name [args...]]
lazybox sh -s [args...]
lazybox sh file [args...]
lazybox file
lazybox --list
lazybox --help
```

- `-c` runs one command string.
- `--applet` runs a registered applet in the current process. The same happens when the executable basename, or the first argument, is an applet name.
- `sh` with no script reads standard input. A terminal starts interactive mode. `PS1` defaults to `$ `, and `PS2` defaults to `> `.
- `sh -c` runs a string. The optional name becomes `$0`, and the following arguments become positional parameters.
- `sh -s` reads standard input and sets positional parameters from the remaining arguments.
- `sh file` runs a script and sets positional parameters from the remaining arguments.
- The shell is ash-oriented with a common bash subset (`set -o pipefail`, `[[ =~ ]]`, `(( ))`, `function name`, `/bin/bash` multicall link). It is not a full bash.
- A first argument that names an existing file, and is not a directory, runs that file as a script.
- `--list` prints the registered applet names, one per line.
- `--help` and `-h` print the invocation summary and the applet names.

If the executable basename is `busybox` or `busybox.exe`, the same multi-call rules apply, including `busybox sh -c`.

## Commands

Applets:

`echo` (`-n`, `-e`), `printf`, `seq` (`-s`, `-w`), `sleep`, `tee` (`-a`), `cat` (`-n`), `ls` (`-l`, `-a`, `-A`, `-1`, `-d`, `-R`, `-h`, `-i`, `-n`, `-r`, `-t`, `-S`, `-F`),
`grep` (`-i`, `-n`, `-v`, `-r`, `-E`, `-F`, `-c`, `-l`, `-q`, `-o`, `-w`, `-x`, `-H`, `-h`, `-e`, `-s`, `-m`),
`egrep`, `fgrep`, `mkdir`, `touch` (`-c`), `cp` (`-r`, `-R`, `-a`, `-f`), `mv` (`-f`), `rm` (`-r`, `-R`, `-f`, `-d`), `rmdir`,
`head` (`-n`, `-c`), `tail` (`-n`, `-c`), `wc` (`-l`, `-w`, `-c`, `-m`), `sed` (`-n`, `-e`, `-f`, `-i`, `-r`),
`find` (`-name`, `-iname`, `-path`, `-maxdepth`, `-mindepth`, `-exec`, `-type`, `-regex`, `-print`, `-print0`, `-empty`),
`xargs` (`-n`, `-I`, `-0`, `-r`), `sort` (`-r`, `-n`, `-u`, `-k`, `-t`), `uniq` (`-c`, `-d`, `-u`), `cut` (`-d`, `-f`, `-c`, `-s`), `tr`, `env` (`-i`), `which` (`-a`), `dirname`, `basename`,
`sha256sum`, `md5sum`, `true`, `false`, `yes`, `date` (`-u`, `-s`, `-d`), `uname`, `expr`, `time`,
`diff` (`-u`, `-q`, `-r`), `gzip` / `gunzip` / `zcat`, `tar` (`c`/`x`/`t`, `-f`, `-z`, `-v`, `-C`, `-O`, `-k`),
`awk` (`-F`, `-v`, `-f`, `-e`),
`mount`, `umount`, `chroot`, `pivot_root`, `switch_root`, `mknod`, `insmod`, `modprobe`, `rmmod`, `losetup`, `sync`,
`init`, `ps` (`-e`, `-A`, `-f`, `-w`), `kill`, `killall`, `pidof`, `reboot`, `poweroff`, `halt`, `dmesg`,
`chmod` (`-R`), `chown` (`-R`), `chgrp`, `ln` (`-s`, `-f`), `hostname`, `free` (`-m`, `-h`), `uptime`,
`ifconfig`, `ip` (`addr`, `link`, `route`, `neigh`, `rule`, `a`, `l`, `r`, `n`), `udhcpc`, `ping`,
`dd`, `df` (`-h`), `stat` (`-c`), `readlink` (`-f`), `realpath`, `mktemp`, `id` (`-u`, `-g`, `-n`), `whoami`, `tty`,
`stty`, `setsid`, `cttyhack`, `groups`, `nohup`, `nice`, `timeout`, `pgrep`, `pkill`,
`lsmod`, `du` (`-h`, `-s`, `-a`), `blkid`, `cpio` (`-i`, `-t`, `-o`), `hwclock`, `logger`, `route`, `wget` (`-O`, `-q`), `curl` (`-o`, `-O`, `-s`, `-H`), `nc`,
`pwd`, `printenv`, `test`, `install` (`-d`, `-m`, `-D`), `mkfifo`, `unlink`, `link`, `truncate`, `fsync`,
`tac`, `nl` (`-b a`), `paste` (`-d`), `fold` (`-w`), `expand`, `unexpand`, `rev`, `comm`, `split` (`-l`, `-b`), `cmp`, `strings` (`-n`),
`od` (`-c`, `-x`), `hexdump`, `hd`, `cksum`, `sum`, `sha1sum`, `sha512sum`,
`base64`, `base32`, `uuencode`, `uudecode`, `dos2unix`, `unix2dos`,
`usleep`, `nproc`, `arch`, `hostid`, `logname`, `clear`, `getopt`,
`tree` (`-a`, `-L`), `patch`, `unzip`, `bzip2`, `bunzip2`, `bzcat`, `xz`, `unxz`, `xzcat`,
`lzma`, `unlzma`, `lzcat`, `lzop`, `unlzop`, `lzopcat`, `uncompress`,
`ar`, `rpm`, `rpm2cpio`, `dpkg`, `dpkg-deb`, `fallocate`, `shred`,
`more`, `less`, `ed`, `vi`,
`top`, `renice`, `killall5`, `fuser`, `lsof`, `watch`, `pstree`, `pwdx`,
`iostat`, `vmstat`, `mpstat`, `pmap`, `taskset`, `ionice`, `chrt`, `sysctl`,
`who`, `w`, `users`, `last`,
`getty`, `login`, `syslogd`, `klogd`, `logread`, `mdev`, `uevent`, `depmod`, `modinfo`,
`run-parts`, `start-stop-daemon`, `linuxrc`, `run-init`, `bootchartd`,
`adduser`, `addgroup`, `deluser`, `delgroup`, `passwd`, `su`, `sulogin`, `chpasswd`,
`cryptpw`, `mkpasswd`, `vlock`, `nologin`, `add-shell`, `remove-shell`,
`lsblk`, `fdisk`, `mke2fs`, `mkfs.ext2`, `mkfs.vfat`, `mkdosfs`, `mkswap`, `swapon`, `swapoff`,
`fsck`, `fsck.minix`, `mkfs.minix`, `blockdev`, `findfs`, `mountpoint`, `fstrim`, `blkdiscard`,
`tune2fs`, `chattr`, `lsattr`, `eject`, `freeramdisk`,
`netstat` (`-l`, `-t`, `-u`, `-n`), `nslookup`, `traceroute`, `traceroute6`, `ping6`, `ipaddr`, `iplink`, `iproute`,
`iprule`, `iptunnel`, `ipneigh`, `ifup`, `ifdown`, `nameif`, `telnet`, `tftp`, `ftpget`, `ftpput`,
`httpd`, `ntpd`, `rdate`, `arp`, `arping`, `ssl_client`, `ssl_server`, `dnsdomainname`, `whois`,
`ipcalc`, `udhcpc6`, `udhcpd`, `netcat`,
`crontab`, `crond`, `inetd`, `telnetd`, `tftpd`, `ftpd`, `acpid`, `watchdog`, `inotifyd`,
`chpst`, `envdir`, `envuidgid`, `runsv`, `runsvdir`, `setuidgid`, `softlimit`, `sv`, `svc`,
`svlogd`, `svok`,
`chvt`, `deallocvt`, `dumpkmap`, `fgconsole`, `kbd_mode`, `loadfont`, `loadkmap`, `openvt`,
`reset`, `resize`, `setconsole`, `setfont`, `setkeycodes`, `setlogcons`, `showkey`, `fbset`,
`hdparm`, `setserial`, `microcom`, `beep`, `conspy`,
`flashcp`, `flash_eraseall`, `flash_erase`, `flash_lock`, `flash_unlock`,
`ubiattach`, `ubidetach`, `ubimkvol`, `ubirmvol`, `ubirsvol`, `ubiupdatevol`,
`nandwrite`, `nanddump`, `i2cdetect`, `i2cdump`, `i2cget`, `i2cset`, `i2ctransfer`,
`getenforce`, `setenforce`, `getsebool`, `setsebool`, `sestatus`, `chcon`, `restorecon`,
`runcon`, `matchpathcon`, `selinuxenabled`, `load_policy`, `setfiles`,
`ascii`, `bbconfig`, `bc`, `dc`, `cal`, `factor`, `shuf`, `tsort`, `makedevs`, `man`,
`lpd`, `lpq`, `lpr`, `makemime`, `reformime`, `sendmail`, `popmaildir`.

`lazybox --install DIR` creates `sh`, `init`, and command links in `DIR`.
A binary named `sh`, `-sh`, `ash`, or `-ash` starts the shell. A binary named `init` runs `init`.

`awk` supports fields and `NF`/`NR`, arithmetic, comparisons, `&&`/`||`/`!`,
string concatenation, `~`/`!~` and `/re/` patterns, string and number functions
(`length`, `substr`, `index`, `split`, `sprintf`, `tolower`, `toupper`, `int`,
`sqrt`, `exp`, `log`, `sin`, `cos`, `atan2`), `print`/`printf`, assignments,
`if`/`else`, `while`, `for`, `next`, `exit`, `BEGIN`/`END`, `-F`, `-v` and `-f`.
It also supports arrays, `for (key in array)`, `delete`, `getline`, `sub`, `gsub`,
`match`, `split` into an array, user functions with `return`, and assignment to
`$0` and `$n`.

`head` and `tail` take `-n N` or the shorthand `-N`. `gzip` compresses with its own
DEFLATE encoder and reads both its own output and streams written by GNU gzip;
`tar -z` uses the same codec. `gzip` accepts levels `-1` through `-9`, plus `-l`,
`-t`, `-f`, and `-r`.

`bzip2`, `xz`, `lzma`, and `lzop` write standard streams that external tools can
decode, and they still read the older lazybox stored format. `ssl_client` and
`ssl_server` carry connection data as TLS 1.2.

This alignment round also adds `crc32`, `sha384sum`, `sha3sum`, `xxd`, `iconv`,
`join`, `ts`, `ttysize`, `pipe_progress`, `uuidgen`, `hexedit`, `flock`,
`fatlabel`, `swaplabel`, `e2label`, `fatattr`, `nuke`, `getfattr`, `setfattr`,
`volname`, `make`, `pdpmake`, `mim`, `lash`, `jn`, `drop`, `cdrop`, `pdrop`,
and the remaining device, namespace, and network names listed by `--list`.

Shell builtins:

`cd`, `pwd`, `export`, `unset`, `true`, `false`, `test`, `[`, `sh`, `exit`, `break`, `continue`, `return`, `shift`, `set`, `.`, `source`, `eval`, `exec`, `read`, `readonly`, `wait`, `trap`, `umask`, `getopts`, `command`, `alias`, `unalias`, `jobs`, `fg`, `bg`, `local`, `type`, `hash`,
`:`, `[[`, `history`, `help`, `let`, `times`, `ulimit`, `chdir`.
Shell names `ash`, `bash`, and `hush` start the same shell.

The shell covers pipelines, redirections, `;`, `&&`, `||`, variables, `if`, `for`, `while`, `until`, `case`, functions, command substitution, grouping, subshells, here-documents, background jobs, field splitting, tilde expansion, arithmetic expansion, and parameter expansion.

## Embedding

Public headers are [include/lazybox.h](include/lazybox.h) and [include/lb_pal.h](include/lb_pal.h).
Build `liblazybox.a` (host), `liblazybox-win.a` (`make windows`), or `liblazybox-android.a` (`make android`), then `make install-lib PREFIX=…` to install headers and libraries.

- `lb_shell_new` creates a shell. `opts->cwd` sets the initial virtual directory.
- `lb_shell_run` captures stdout and stderr separately (non-interactive single command).
- `lb_shell_capture` runs a command in a directory and returns stdout and stderr together, in write order. `max_out` of 0 means 512 KiB. Output past the limit is discarded and `truncated` is set. Non-interactive.
- `lb_shell_run_fds` runs a command on explicit descriptors (non-interactive single command).
- `lb_shell_run_argv` / `lb_shell_run_file` run a shell argv vector or script (covers `sh -c`, `-s`, and interactive stdin when the fd is a tty).
- `lb_dispatch_main(argc, argv)` is the multicall entry used by the standalone binary. Hosts that want a single-file PTY slave can exec themselves and forward to this (for example `hermit --lazybox-sh …`).
- `lb_applet_run` runs one registered applet.
- `lb_shell_free` releases the shell.

### Concurrency

Each `lb_shell_t` is independent. Call `lb_pal_init()` once per process before other PAL use (`lb_dispatch_main` does this). Do not share one `lb_shell_t` across threads. Parallel embedders should create one shell (or one `lb_dispatch_main` process) per concurrent job. Interactive PTY job control belongs in a **separate process** with a real tty slave — do not run an interactive REPL on the agent thread via `lb_shell_run_fds`.

Paths at the platform boundary are UTF-8 and use `/`. On Windows, the path layer keeps drive roots (`D:/`), UNC/`\\?\` prefixes, binds root-absolute paths like `/tmp` to the current logical drive, and tracks per-drive cwd for `D:foo` forms. Applets return a status code and write through the descriptors bound to the current shell context. Library initialization does not change the host standard streams. The standalone program sets binary standard streams itself.
