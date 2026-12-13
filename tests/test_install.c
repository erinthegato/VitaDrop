/*
 * Tests the parts of the .vpk installer that don't need a Vita:
 * unzipping, reading param.sfo and writing head.bin.
 *
 * Usage: test_install <file.vpk> <scratch dir>
 * Prints the title ID and title, and leaves the unzipped app in the scratch dir.
 */
#include <stdio.h>
#include "vpk_install.h"

static void progress(uint64_t done, uint64_t total)
{
    (void)done; (void)total;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s file.vpk scratch_dir\n", argv[0]);
        return 2;
    }
    VpkInfo info;
    int res = vpk_install(argv[1], argv[2], "VDRP00001", progress, &info);
    if (res != VPK_OK) {
        printf("FAIL %d %s\n", res, vpk_error_text(res));
        return 1;
    }
    printf("OK %s %s\n", info.title_id, info.title);
    return 0;
}
