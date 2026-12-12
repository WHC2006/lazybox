# BusyBox-style userspace: static lazybox + PID1 init supervising CMD.
FROM alpine:3.20 AS build
# ca-certificates: real Mozilla bundle for scratch rootfs (hermit/mbedtls, curl clients).
RUN apk add --no-cache build-base make linux-headers ca-certificates
WORKDIR /src
COPY . .
ARG PROFILE=full
# Bust layer cache when init/rootfs sources change without relying on mtime alone.
ARG LB_SRC_ID=
RUN echo "LB_SRC_ID=${LB_SRC_ID}" && make PROFILE=${PROFILE} STATIC=1 lazybox
RUN mkdir -p /rootfs/bin /rootfs/sbin /rootfs/tmp /rootfs/var/tmp \
             /rootfs/root /rootfs/etc/init.d /rootfs/etc/ssl/certs \
             /rootfs/proc /rootfs/sys /rootfs/dev /rootfs/var/run /rootfs/var/log \
 && cp lazybox /rootfs/bin/lazybox \
 && ./lazybox --list | while read -r name; do \
      [ -n "$name" ] && ln -sf lazybox "/rootfs/bin/$name"; \
    done \
 && ln -sf lazybox /rootfs/bin/sh \
 && ln -sf lazybox /rootfs/bin/bash \
 && ln -sf lazybox /rootfs/bin/ash \
 && ln -sf lazybox /rootfs/bin/hush \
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
 && printf 'hosts: files dns\n' > /rootfs/etc/nsswitch.conf \
 && printf 'https\t443/tcp\nhttp\t80/tcp\n' > /rootfs/etc/services \
 && cp /etc/ssl/certs/ca-certificates.crt /rootfs/etc/ssl/certs/ca-certificates.crt \
 && printf 'nameserver 8.8.8.8\nnameserver 1.1.1.1\n' > /rootfs/etc/resolv.conf \
 && cp docker/rootfs/etc/init.d/rcS /rootfs/etc/init.d/rcS \
 && chmod 755 /rootfs/etc/init.d/rcS \
 && cp docker/rootfs/etc/inittab.example /rootfs/etc/inittab.example

FROM scratch
COPY --from=build /rootfs /
ENV PATH=/bin:/sbin
ENV HOME=/root
ENV SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt
WORKDIR /root
ENTRYPOINT ["/bin/init"]
CMD ["/bin/sh"]
