# lazybox 命令分层

对照 BusyBox 1.38.0。当前已有启动、文件、文本、救援和管理命令。其余命令按使用顺序分层，每一层单独实现、测试和提交。

约束：上层不直接调用系统接口。新接口放在 `include/lb_pal.h`。Linux、Android 和 macOS 的实现放在 `src/pal/pal_posix.c`。Windows 上能对应的操作照做，其余返回不支持。命令返回状态码。路径相对当前虚拟目录。

别名跟在对应实现所在的层：`egrep` 和 `fgrep` 跟 `grep`，`netcat` 跟 `nc`，`hd` 跟 `hexdump`，`linuxrc` 跟 `init`，`run-init` 跟 `switch_root`，`mkfs.ext2` 跟 `mke2fs`，`mkdosfs` 跟 `mkfs.vfat`。

## 第 1 层：常用小工具

路径和文件：`pwd`、`printenv`、`test`、`install`、`mkfifo`、`unlink`、`link`、`truncate`、`fsync`。

文本：`tac`、`nl`、`paste`、`fold`、`expand`、`unexpand`、`rev`、`comm`、`split`、`cmp`、`strings`。

转储和校验：`od`、`hexdump`、`hd`、`cksum`、`sum`、`sha1sum`、`sha512sum`。

编码：`base64`、`base32`、`uuencode`、`uudecode`、`dos2unix`、`unix2dos`。

其他：`usleep`、`nproc`、`arch`、`hostid`、`logname`、`clear`、`getopt`。

## 第 2 层：文件和归档补齐

`patch`、`unzip`、`bunzip2`、`bzcat`、`bzip2`、`xz`、`unxz`、`xzcat`、`lzma`、`unlzma`、`lzcat`、`lzop`、`unlzop`、`lzopcat`、`uncompress`、`tree`、`ar`、`rpm`、`rpm2cpio`、`dpkg`、`dpkg-deb`、`fallocate`、`shred`。

## 第 3 层：交互查看和编辑

`less`、`more`、`vi`、`ed`。

## 第 4 层：进程、身份和调度

`top`、`renice`、`killall5`、`fuser`、`lsof`、`watch`、`pstree`、`pwdx`、`iostat`、`vmstat`、`mpstat`、`pmap`、`taskset`、`ionice`、`chrt`、`sysctl`、`who`、`w`、`users`、`last`。

## 第 5 层：登录、日志和设备管理

`getty`、`login`、`syslogd`、`klogd`、`logread`、`mdev`、`uevent`、`depmod`、`modinfo`、`run-parts`、`start-stop-daemon`、`linuxrc`、`run-init`、`bootchartd`。

## 第 6 层：账号

`adduser`、`addgroup`、`deluser`、`delgroup`、`passwd`、`su`、`sulogin`、`chpasswd`、`cryptpw`、`mkpasswd`、`vlock`、`nologin`、`add-shell`、`remove-shell`。

## 第 7 层：磁盘和文件系统

`lsblk`、`fdisk`、`mke2fs`、`mkfs.ext2`、`mkfs.vfat`、`mkdosfs`、`mkswap`、`swapon`、`swapoff`、`fsck`、`fsck.minix`、`mkfs.minix`、`blockdev`、`findfs`、`mountpoint`、`fstrim`、`blkdiscard`、`tune2fs`、`chattr`、`lsattr`、`eject`、`freeramdisk`。

## 第 8 层：网络补齐

`netstat`、`nslookup`、`traceroute`、`traceroute6`、`ping6`、`ipaddr`、`iplink`、`iproute`、`iprule`、`iptunnel`、`ipneigh`、`ifup`、`ifdown`、`nameif`、`telnet`、`tftp`、`ftpget`、`ftpput`、`httpd`、`ntpd`、`rdate`、`arp`、`arping`、`ssl_client`、`ssl_server`、`dnsdomainname`、`whois`、`ipcalc`、`udhcpc6`、`udhcpd`、`netcat`。

## 第 9 层：Shell 交互

行编辑、历史和补全。内建命令：`:`、`[[`、`history`、`help`、`let`、`times`、`ulimit`、`chdir`。shell 名称：`ash`、`bash`、`hush`。

## 第 10 层：守护进程和服务

`crond`、`crontab`、`inetd`、`telnetd`、`tftpd`、`ftpd`、`acpid`、`watchdog`、`inotifyd`、`chpst`、`envdir`、`envuidgid`、`runsv`、`runsvdir`、`setuidgid`、`softlimit`、`sv`、`svc`、`svlogd`、`svok`。

## 第 11 层：控制台和设备

`chvt`、`deallocvt`、`dumpkmap`、`fgconsole`、`kbd_mode`、`loadfont`、`loadkmap`、`openvt`、`reset`、`resize`、`setconsole`、`setfont`、`setkeycodes`、`setlogcons`、`showkey`、`fbset`、`hdparm`、`setserial`、`microcom`、`beep`、`conspy`。

## 第 12 层：专用硬件和服务

闪存、UBI、NAND、I2C、SELinux、打印和邮件命令，以及其余别名和杂项：`ascii`、`bbconfig`、`bc`、`dc`、`cal`、`factor`、`shuf`、`tsort`、`makedevs`、`man`、`lpd`、`lpq`、`lpr`、`makemime`、`reformime`、`sendmail`、`popmaildir`。

## 第 13 层：已有命令的选项补齐

补齐 `ls`、`tar`、`awk`、`grep`、`sed`、`find`、`ps`、`ip` 以及其余已有命令尚未覆盖的常用选项。`egrep` 和 `fgrep` 在这一层作为 `grep` 的别名提供。

## 长程扩充与逐命令对齐

补齐尚未注册的 BusyBox 和 busybox-w32 名字，并实现其公开功能。压缩命令读写标准格式，同时继续读取旧的 lazybox 存储格式。已有命令按功能、选项、输出和退出码对齐。平台做不到的操作返回非 0 并说明原因。验收脚本是 `tests/align.sh`。
