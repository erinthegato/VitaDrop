/*
 * Checks the GitHub updater's pieces that don't need the internet:
 * reading a release from GitHub's answer, and checking repo names.
 * Usage: test_github <release.json>
 * With a 2nd argument (a save folder) it also runs a real check + update
 * against the repo saved there, for testing by hand.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "github_update.h"

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL line %d: %s\n", __LINE__, #cond); failures++; } } while (0)

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return NULL; }
    b[n] = '\0';
    fclose(f);
    return b;
}

static GhState wait_until_not(GhState a, GhState b, GhState c)
{
    GhStatus s;
    for (int i = 0; i < 600; i++) {
        gh_get_status(&s);
        if (s.state != a && s.state != b && s.state != c) break;
        usleep(100000);
    }
    printf("  -> %s\n", s.message);
    return s.state;
}

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    char *json = read_file(argv[1]);
    CHECK(json != NULL);

    char tag[64], url[512], name[128];
    uint64_t size = 0;
    CHECK(gh_parse_release(json, tag, sizeof(tag), url, sizeof(url), name, sizeof(name), &size) == 0);
    CHECK(strcmp(tag, "v0.2") == 0);
    CHECK(strcmp(name, "My-Game.VPK") == 0);                 /* skips .txt and the wrong host */
    CHECK(strcmp(url, "https://api.github.com/repos/someone/my-game/releases/assets/12") == 0);
    CHECK(size == 532322);

    CHECK(gh_parse_release("{\"tag_name\":\"v1\",\"assets\":[]}", tag, sizeof(tag), url,
                           sizeof(url), name, sizeof(name), &size) == -2);
    CHECK(gh_parse_release("not json", tag, sizeof(tag), url, sizeof(url), name, sizeof(name), &size) == -1);
    CHECK(gh_parse_release("{\"message\":\"Not Found\"}", tag, sizeof(tag), url, sizeof(url), name,
                           sizeof(name), &size) == -1);

    CHECK(gh_valid_repo("erinthegato/LSPDFR-Vita-Edition"));
    CHECK(gh_valid_repo("a/b.c_d"));
    CHECK(!gh_valid_repo("noslash"));
    CHECK(!gh_valid_repo("a/b/c"));
    CHECK(!gh_valid_repo("/b"));
    CHECK(!gh_valid_repo("a/"));
    CHECK(!gh_valid_repo("a/../b"));
    CHECK(!gh_valid_repo("a/b?x=1"));
    CHECK(!gh_valid_repo("a b/c"));
    free(json);

    if (argc >= 3) {
        /* Live run, by hand: needs ux0-style folder with a .github file. */
        if (gh_start(argv[2], "VDRP00001") != 0) return 1;
        gh_check();
        GhState s = wait_until_not(GH_IDLE, GH_CHECKING, GH_CHECKING);
        if (s == GH_AVAILABLE || s == GH_UP_TO_DATE) {
            gh_update();
            usleep(300000);
            s = wait_until_not(GH_AVAILABLE, GH_DOWNLOADING, GH_INSTALLING);
            CHECK(s == GH_DONE);
            gh_check();
            usleep(300000);
            s = wait_until_not(GH_DONE, GH_CHECKING, GH_CHECKING);
            CHECK(s == GH_UP_TO_DATE);
        } else {
            CHECK(0 && "check failed");
        }
        gh_stop();
    }

    if (failures) { printf("%d check(s) failed\n", failures); return 1; }
    printf("All GitHub updater checks passed\n");
    return 0;
}
