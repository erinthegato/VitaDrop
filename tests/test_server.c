/*
 * Runs VitaDrop's web server on a computer, so uploads can be tested with curl.
 * Usage: test_server <save dir> <port> <auto-install 0/1>
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "server.h"

int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    server_set_auto_install(atoi(argv[3]));
    if (server_start(argv[1], atoi(argv[2])) != 0) return 1;
    for (;;) sleep(1);
}
