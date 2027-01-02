// Host adapter. Exercise the same parser, archive reader and transaction as the SELF.
#include "update.h"
#include "archive.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *fault;
static int moves, flushes;
static int move_file(const char *from, const char *to) {
    printf("move %s %s\n", from, to);
    if (++moves == atoi(fault)) return -1;
    if (!strcmp(fault, "recovery") && strstr(from, "old") && !strcmp(to, "app/LICENSE")) return -1;
    return rename(from, to);
}
static int flush(int meta) {
    (void)meta;
    if (++flushes == 2) {
        if (!strcmp(fault, "flush") || !strcmp(fault, "recovery")) return 0;
        if (!strncmp(fault, "damage=", 7)) {
            FILE *f = fopen(fault+7, "r+b");
            if (!f || fputc('!', f) == EOF || fclose(f)) abort();
        }
    }
    return 1;
}
static int fetch(const Release *r, const char *path) {
    (void)r;
    return link("release.vpk", path) == 0;
}
static int space(int meta, uint64_t bytes) {
    return bytes && strcmp(fault, meta ? "ur0" : "ux0");
}
static int unmount(void) { return 1; }
static void progress(int value) { (void)value; }

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    if (!strcmp(argv[1], "version")) printf("%d\n", up_version(argv[2]));
    else if (!strcmp(argv[1], "url")) printf("%d\n", up_allowed(argv[2]));
    else if (!strcmp(argv[1], "redirect")) printf("%d\n", up_redirect(302, argv[2]));
    else if (!strcmp(argv[1], "directory")) {
        Member members[UP_RECORDS];
        FILE *f = fopen(argv[2], "rb");
        if (!f) return 2;
        printf("%d\n", up_directory(f, members, UP_RECORDS));
        fclose(f);
    } else if (!strcmp(argv[1], "feed")) {
        char buf[16384];
        size_t n = fread(buf, 1, sizeof buf, stdin);
        Release r;
        if (up_select(buf, n, 3, &r) &&
            (*r.hash || up_checksum(r.asset, argv[2], strlen(argv[2]), r.hash)))
            printf("%s %s %s\n", r.tag, r.asset, r.hash);
    } else if (argc == 7 && !strcmp(argv[1], "install")) {
        Release r = {0};
        fault = argv[2];
        strcpy(r.hash, argv[3]);
        r.bytes = strtoul(argv[4], NULL, 10);
        strcpy(r.tag, argv[5]);
        r.version = up_version(r.tag);
        const Install fs = {"app", "data/updater_tmp", "data/updater_bak", "meta", "meta_tmp",
                            space, fetch, unmount, move_file, flush, progress};
        int result = up_install(&fs, &r, up_version(argv[6]));
        const char *notice = up_install_message(result, 0);
        if (notice) puts(notice);
        printf("%d\n", result);
    } else return 2;
    return 0;
}
