#include "../src/ops/hw_top.h"

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char *capture_stdout(int argc, char **argv, int *rc_out) {
    int pfd[2] = {-1, -1};
    if (pipe(pfd) != 0) abort();
    fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    if (saved < 0) abort();
    if (dup2(pfd[1], STDOUT_FILENO) < 0) abort();
    close(pfd[1]);

    *rc_out = hw_ops_top(argc, argv);
    fflush(stdout);

    if (dup2(saved, STDOUT_FILENO) < 0) abort();
    close(saved);

    size_t cap = 65536;
    size_t len = 0;
    char *buf = malloc(cap);
    if (!buf) abort();
    for (;;) {
        if (len + 4096 >= cap) {
            cap *= 2;
            buf = realloc(buf, cap);
            if (!buf) abort();
        }
        ssize_t n = read(pfd[0], buf + len, cap - 1 - len);
        if (n <= 0) {
            break;
        }
        len += (size_t)n;
    }
    close(pfd[0]);
    buf[len] = '\0';
    return buf;
}

static void check_balanced_json(const char *s) {
    int braces = 0;
    int brackets = 0;
    bool in_str = false;
    bool esc = false;
    for (const char *p = s; *p; p++) {
        if (in_str) {
            if (esc) {
                esc = false;
            } else if (*p == '\\') {
                esc = true;
            } else if (*p == '"') {
                in_str = false;
            }
            continue;
        }
        if (*p == '"') {
            in_str = true;
        } else if (*p == '{') {
            braces++;
        } else if (*p == '}') {
            braces--;
            if (braces < 0) abort();
        } else if (*p == '[') {
            brackets++;
        } else if (*p == ']') {
            brackets--;
            if (brackets < 0) abort();
        }
    }
    if (in_str || braces != 0 || brackets != 0) abort();
}

static void check_ascii_frame_geometry(const char *out, int expect_cols, int expect_rows) {
    int rows = 0;
    const char *p = out;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        if (len > 0 && p[len - 1] == '\r') {
            len--;
        }
        if ((int)len != expect_cols) {
            fprintf(stderr, "row %d width mismatch: got %zu, expected %d\n", rows, len, expect_cols);
            abort();
        }
        rows++;
        if (!eol) {
            break;
        }
        p = eol + 1;
    }
    if (rows != expect_rows) {
        fprintf(stderr, "row count mismatch: got %d, expected %d\n", rows, expect_rows);
        abort();
    }
}

static void test_delta_cpu_calc(void) {
    if (hw_top_calc_cpu_pct(0, 0) != 0.0) abort();
    if (hw_top_calc_cpu_pct(100, 100) != 0.0) abort();
    if (hw_top_calc_cpu_pct(100, 120) != 0.0) abort();
    if (fabs(hw_top_calc_cpu_pct(200, 50) - 75.0) >= 0.01) abort();
    if (fabs(hw_top_calc_cpu_pct(100, 0) - 100.0) >= 0.01) abort();
}

static void test_help(void) {
    char a0[] = "top", a1[] = "--help";
    char *argv[] = {a0, a1};
    int rc = -1;
    char *out = capture_stdout(2, argv, &rc);
    if (rc != 0 || !strstr(out, "--once") || !strstr(out, "--json") ||
        !strstr(out, "--interval") || !strstr(out, "--all")) {
        abort();
    }
    free(out);
}

static void test_once_renders_btop_panels(void) {
    setenv("COLUMNS", "120", 1);
    setenv("LINES", "36", 1);

    char a0[] = "top", a1[] = "--once", a2[] = "--ascii", a3[] = "--limit", a4[] = "5";
    char *argv[] = {a0, a1, a2, a3, a4};
    int rc = -1;
    char *out = capture_stdout(5, argv, &rc);
    if (rc != 0 ||
        !strstr(out, "1 cpu") ||
        !strstr(out, "2 mem") ||
        !strstr(out, "disks") ||
        !strstr(out, "3 net") ||
        !strstr(out, "4 holywisp") ||
        !strstr(out, "Total:") ||
        !strstr(out, "Used:") ||
        !strstr(out, "Avail:") ||
        !strstr(out, "Cached:") ||
        !strstr(out, "Free:") ||
        !strstr(out, "Swap:") ||
        !strstr(out, "download") ||
        !strstr(out, "upload") ||
        !strstr(out, "up/dn") ||
        !strstr(out, "q quit") ||
        strstr(out, "keys:") != NULL) {
        fprintf(stderr, "missing expected btop panel content:\n%s\n", out);
        abort();
    }
    check_ascii_frame_geometry(out, 120, 36);
    free(out);
}

static void test_once_all_procs_and_utf8(void) {
    setenv("TERM", "xterm-256color", 1);
    setenv("COLUMNS", "132", 1);
    setenv("LINES", "40", 1);

    char a0[] = "top", a1[] = "--once", a2[] = "--all", a3[] = "--limit", a4[] = "6";
    char *argv[] = {a0, a1, a2, a3, a4};
    int rc = -1;
    char *out = capture_stdout(5, argv, &rc);
    if (rc != 0 ||
        !strstr(out, " proc (") ||
        !strstr(out, "[all]") ||
        !strstr(out, "\xe2\x95\xad") ||
        !strstr(out, "\xe2\x95\xae") ||
        !strstr(out, "\xe2\x95\xb0") ||
        !strstr(out, "\xe2\x95\xaf") ||
        !strstr(out, "Pid:") ||
        !strstr(out, "Program") ||
        !strstr(out, "Command")) {
        fprintf(stderr, "missing expected utf8/--all panel content\n");
        abort();
    }
    free(out);
}

static void test_json_snapshot(void) {
    char a0[] = "top", a1[] = "--json", a2[] = "--limit", a3[] = "5", a4[] = "--sort", a5[] = "mem";
    char *argv[] = {a0, a1, a2, a3, a4, a5};
    int rc = -1;
    char *out = capture_stdout(6, argv, &rc);
    if (rc != 0 || out[0] != '{') abort();
    check_balanced_json(out);
    if (!strstr(out, "\"cpu\":") || !strstr(out, "\"mem\":") || !strstr(out, "\"swap\":") ||
        !strstr(out, "\"disks\":") || !strstr(out, "\"net\":") || !strstr(out, "\"containers\":") ||
        !strstr(out, "\"lobbies\":") || !strstr(out, "\"procs\":")) {
        abort();
    }
    free(out);
}

int main(void) {
    test_delta_cpu_calc();
    test_help();
    test_once_renders_btop_panels();
    test_once_all_procs_and_utf8();
    test_json_snapshot();
    printf("test_hw_top: all tests passed\n");
    return 0;
}
