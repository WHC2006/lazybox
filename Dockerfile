# BusyBox-style userspace: static lazybox + PID1 init supervising CMD.
FROM alpine:3.20 AS build
RUN apk add --no-cache build-base make linux-headers
WORKDIR /src
COPY . .
ARG PROFILE=full
# Bust layer cache when init/rootfs sources change without relying on mtime alone.
ARG LB_SRC_ID=
RUN echo "LB_SRC_ID=${LB_SRC_ID}" && make PROFILE=${PROFILE} STATIC=1 lazybox
RUN mkdir -p /rootfs/bin /rootfs/sbin /rootfs/tmp /rootfs/var/tmp \
             /rootfs/root /rootfs/etc/init.d \
             /rootfs/proc /rootfs/sys /rootfs/dev /rootfs/var/run /rootfs/var/log \
 && cp lazybox /rootfs/bin/lazybox \
 && ./lazybox --list | while read -r name; do \
      [ -n "$name" ] && ln -sf lazybox "/rootfs/bin/$name"; \
    done \
 && ln -sf lazybox /rootfs/bin/sh \
 && ln -sf lazybox /rootfs/bin/busybox \
 && ln -sf lazybox '/rootfs/bin/[' \
 && ln -sf ../bin/lazybox /rootfs/sbin/init \
 && for n in reboot halt poweroff mount umount \
             switch_root pivot_root getty sulogin \
             insmod modprobe losetup ip fsck swapon \
             hwclock sysctl depmod telinit runlevel; do \
      ln -sf ../bin/lazybox "/rootfs/sbin/$n"; \
    done \
 && chmod 1777 /rootfs/tmp /rootfs/var/tmp \
 && printf 'root:x:0:0:root:/root:/bin/sh\n' > /rootfs/etc/passwd \
 && printf 'root:x:0:\n' > /rootfs/etc/group \
 && cp docker/rootfs/etc/init.d/rcS /rootfs/etc/init.d/rcS \
 && chmod 755 /rootfs/etc/init.d/rcS \
 && cp docker/rootfs/etc/inittab.example /rootfs/etc/inittab.example

FROM scratch
COPY --from=build /rootfs /
ENV PATH=/bin:/sbin
ENV HOME=/root
WORKDIR /root
ENTRYPOINT ["/bin/init"]
CMD ["/bin/sh"]
