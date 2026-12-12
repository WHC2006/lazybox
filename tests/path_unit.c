#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

static void expect_eq(const char *name, const char *got, const char *want) {
    if (strcmp(got, want) != 0) {
        fprintf(stderr, "FAIL %s: got [%s] want [%s]\n", name, got, want);
        fails++;
    }
}

static void expect_ok(const char *name, int rc) {
    if (rc != 0) {
        fprintf(stderr, "FAIL %s: rc=%d\n", name, rc);
        fails++;
    }
}

static void expect_fail(const char *name, int rc) {
    if (rc == 0) {
        fprintf(stderr, "FAIL %s: expected failure\n", name);
        fails++;
    }
}

int main(void) {
    char out[LB_PATH_MAX];
    lb_ctx_t ctx;

    memset(&ctx, 0, sizeof(ctx));
    snprintf(ctx.cwd, sizeof(ctx.cwd), "%s", "D:/work");
    expect_ok("seed D", lb_drive_cwd_set(&ctx, "D:/work"));
    expect_ok("seed C", lb_drive_cwd_set(&ctx, "C:/Users"));

    expect_ok("norm D:/", lb_path_normalize("D:/", out, sizeof(out)));
    expect_eq("norm D:/", out, "D:/");

    expect_ok("norm D:\\", lb_path_normalize("D:\\", out, sizeof(out)));
    expect_eq("norm D:\\", out, "D:/");

    expect_ok("norm D:/a/../b", lb_path_normalize("D:/a/../b", out, sizeof(out)));
    expect_eq("norm D:/a/../b", out, "D:/b");

    expect_ok("norm D:foo", lb_path_normalize("D:foo", out, sizeof(out)));
    expect_eq("norm D:foo", out, "D:foo");

    expect_ok("norm D:a/../b", lb_path_normalize("D:a/../b", out, sizeof(out)));
    expect_eq("norm D:a/../b", out, "D:b");

    expect_ok("norm UNC", lb_path_normalize("//server/share/a/../b", out, sizeof(out)));
    expect_eq("norm UNC", out, "//server/share/b");

    expect_fail("norm half UNC", lb_path_normalize("//server", out, sizeof(out)));
    expect_fail("norm half UNC slash", lb_path_normalize("//server/", out, sizeof(out)));

    expect_ok("norm long", lb_path_normalize("//?/C:/Windows/./System32", out, sizeof(out)));
    expect_eq("norm long", out, "//?/C:/Windows/System32");

    expect_ok("norm device", lb_path_normalize("//./pipe/foo/../bar", out, sizeof(out)));
    expect_eq("norm device", out, "//./pipe/bar");

    expect_ok("norm unix root", lb_path_normalize("/", out, sizeof(out)));
    expect_eq("norm unix root", out, "/");

    expect_ok("norm unix /tmp/../x", lb_path_normalize("/tmp/../x", out, sizeof(out)));
    expect_eq("norm unix /tmp/../x", out, "/x");

    expect_ok("norm ///tmp", lb_path_normalize("///tmp", out, sizeof(out)));
    expect_eq("norm ///tmp", out, "/tmp");

    expect_ok("join D:/ foo", lb_path_join("D:/", "foo", out, sizeof(out)));
    expect_eq("join D:/ foo", out, "D:/foo");

    expect_fail("drive_cwd_set /", lb_drive_cwd_set(&ctx, "/"));
    expect_fail("drive_cwd_set D:rel", lb_drive_cwd_set(&ctx, "D:foo"));

#if defined(_WIN32)
    expect_ok("resolve /tmp", lb_path_resolve(&ctx, "/tmp", out, sizeof(out)));
    expect_eq("resolve /tmp", out, "D:/tmp");

    expect_ok("resolve ///tmp", lb_path_resolve(&ctx, "///tmp", out, sizeof(out)));
    expect_eq("resolve ///tmp", out, "D:/tmp");

    expect_ok("resolve D:/a/../b", lb_path_resolve(&ctx, "D:/a/../b", out, sizeof(out)));
    expect_eq("resolve D:/a/../b", out, "D:/b");

    expect_ok("resolve D:foo", lb_path_resolve(&ctx, "D:foo", out, sizeof(out)));
    expect_eq("resolve D:foo", out, "D:/work/foo");

    expect_ok("resolve D:", lb_path_resolve(&ctx, "D:", out, sizeof(out)));
    expect_eq("resolve D:", out, "D:/work");

    expect_ok("resolve C:bar", lb_path_resolve(&ctx, "C:bar", out, sizeof(out)));
    expect_eq("resolve C:bar", out, "C:/Users/bar");

    expect_ok("resolve E:foo fallback", lb_path_resolve(&ctx, "E:foo", out, sizeof(out)));
    expect_eq("resolve E:foo fallback", out, "E:/foo");

    expect_fail("resolve half UNC", lb_path_resolve(&ctx, "//server", out, sizeof(out)));
#else
    expect_ok("resolve /tmp posix", lb_path_resolve(&ctx, "/tmp", out, sizeof(out)));
    expect_eq("resolve /tmp posix", out, "/tmp");

    expect_ok("resolve ///tmp posix", lb_path_resolve(&ctx, "///tmp", out, sizeof(out)));
    expect_eq("resolve ///tmp posix", out, "/tmp");
#endif

    expect_ok("resolve rel", lb_path_resolve(&ctx, "x", out, sizeof(out)));
    expect_eq("resolve rel", out, "D:/work/x");

    expect_ok("resolve unc", lb_path_resolve(&ctx, "//server/share", out, sizeof(out)));
    expect_eq("resolve unc", out, "//server/share");

    lb_drive_cwd_clear(&ctx);
    if (fails) {
        fprintf(stderr, "%d path unit failures\n", fails);
        return 1;
    }
    printf("path_unit ok\n");
    return 0;
}
