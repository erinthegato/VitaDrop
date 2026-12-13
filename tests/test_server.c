/*
 * Runs VitaDrop's web server on a computer, so uploads can be tested with curl.
 * Usage: test_server <save dir> <port> <auto-install 0/1>
 * Build: link src/server.c, github_update.c, vpk_install.c, sha1.c with -lcurl -lcjson -lz -lpthread
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "server.h"
#include "github_update.h"

int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    gh_start(argv[1], "VDRP00001");
    server_set_auto_install(atoi(argv[3]));
    if (server_start(argv[1], atoi(argv[2])) != 0) return 1;
    for (;;) sleep(1);
}
