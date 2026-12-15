/*
 * VitaDrop - send files from a phone to the PS Vita.
 *
 * 1. Connects to Wi-Fi and finds the Vita's IP address.
 * 2. Starts a small web server (see server.c).
 * 3. Shows a QR code with the address, e.g. http://192.168.1.25:8080/
 * 4. The phone scans it, opens the page in its browser, and uploads files.
 *
 * Buttons: CIRCLE music on/off, TRIANGLE screen off, SQUARE open VitaShell,
 * SELECT get a game from GitHub (see github.c), START exit.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/stat.h>

#include <psp2/appmgr.h>
#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/power.h>
#include <psp2/sysmodule.h>
#include <vita2d.h>

#include "qrcodegen.h"
#include "github.h"
#include "mdns.h"
#include "music.h"
#include "server.h"
#include "ui.h"

#define PORT       8080
#define SAVE_DIR   "ux0:data/VitaDrop"
#define NET_MEMORY (1 * 1024 * 1024)
#define VITASHELL_ID "VITASHELL"

/* 1 if VitaShell is installed on this Vita. */
static int have_vitashell(void)
{
    struct stat st;
    return stat("ux0:app/" VITASHELL_ID, &st) == 0;
}

static void start_network(void)
{
    static char net_memory[NET_MEMORY];
    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);

    SceNetInitParam param;
    param.memory = net_memory;
    param.size = sizeof(net_memory);
    param.flags = 0;
    sceNetInit(&param);
    sceNetCtlInit();
}

/* Fills ip with the Vita's address. Returns 1 if connected to Wi-Fi. */
static int get_ip(char *ip, size_t size)
{
    int state = 0;
    if (sceNetCtlInetGetState(&state) < 0 || state != SCE_NETCTL_STATE_CONNECTED)
        return 0;

    SceNetCtlInfo info;
    if (sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_IP_ADDRESS, &info) < 0)
        return 0;
    snprintf(ip, size, "%s", info.ip_address);
    return 1;
}

int main(void)
{
    vita2d_init();
    vita2d_set_clear_color(UI_CLEAR_COLOR);
    vita2d_pgf *font = vita2d_load_default_pgf();

    sceCtrlSetSamplingMode(SCE_CTRL_MODE_DIGITAL);
    start_network();
    music_start();
    mdns_start();

    char ip[32] = "";
    char url[64] = "";
    int have_qr = 0;
    int server_started = 0;
    static uint8_t qr[qrcodegen_BUFFER_LEN_MAX];
    static uint8_t qr_temp[qrcodegen_BUFFER_LEN_MAX];

    SceCtrlData pad;
    unsigned int previous_buttons = 0;
    int screen_off = 0;
    int frame = 0;
    int github_mode = 0;       /* showing the "Get from GitHub" screen */
    int github_selected = 0;
    int open_vitashell = 0;    /* set when SQUARE is pressed: close and open VitaShell */

    while (1) {
        sceCtrlPeekBufferPositive(0, &pad, 1);
        unsigned int pressed = pad.buttons & ~previous_buttons;
        previous_buttons = pad.buttons;

        /*
         * Stop the Vita from going to sleep on its own while the app is open.
         * (The screen can still turn off; transfers keep going.)
         */
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);

        if (screen_off) {
            /* Screen-off mode: any button turns the screen back on. */
            if (pressed) {
                scePowerRequestDisplayOn();
                screen_off = 0;
            } else {
                sceKernelDelayThread(100 * 1000);   /* draw nothing, save battery */
                continue;
            }
        } else if (github_mode) {
            if (pressed & SCE_CTRL_START) break;
            if (!ip[0]) github_mode = 0;             /* Wi-Fi dropped: back to the main screen */
            if (github_busy()) {
                if (pressed & SCE_CTRL_CIRCLE) github_cancel();
            } else {
                int count = github_repo_count();
                if ((pressed & SCE_CTRL_UP) && github_selected > 0) github_selected--;
                if ((pressed & SCE_CTRL_DOWN) && github_selected < count - 1) github_selected++;
                if (pressed & SCE_CTRL_CROSS) github_start(github_selected);
                if ((pressed & SCE_CTRL_SQUARE) && have_vitashell()) { open_vitashell = 1; break; }
                if (pressed & SCE_CTRL_CIRCLE) github_mode = 0;
            }
        } else {
            if (pressed & SCE_CTRL_START) break;
            if (pressed & SCE_CTRL_CIRCLE) music_set_enabled(!music_is_enabled());
            if ((pressed & SCE_CTRL_SQUARE) && have_vitashell()) { open_vitashell = 1; break; }
            if ((pressed & SCE_CTRL_SELECT) && ip[0]) {
                github_load_repos(SAVE_DIR);       /* re-read github.txt every time */
                if (github_selected >= github_repo_count()) github_selected = 0;
                github_mode = 1;
            }
            if ((pressed & SCE_CTRL_TRIANGLE) && ip[0]) {
                scePowerRequestDisplayOff();
                screen_off = 1;
                continue;
            }
        }

        /* Check Wi-Fi about twice a second (it can drop, or change after sleep). */
        if (frame++ % 30 == 0) {
            char new_ip[32];
            if (get_ip(new_ip, sizeof(new_ip))) {
                if (strcmp(new_ip, ip) != 0) {
                    snprintf(ip, sizeof(ip), "%s", new_ip);
                    mdns_set_ip(ip);   /* answer "vitadrop.local" with this address */
                    snprintf(url, sizeof(url), "http://%s:%d/", ip, PORT);
                    have_qr = qrcodegen_encodeText(url, qr_temp, qr, qrcodegen_Ecc_MEDIUM,
                                                   qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                                                   qrcodegen_Mask_AUTO, true);
                }
                if (!server_started) {
                    server_start(SAVE_DIR, PORT);
                    server_started = 1;
                }
            } else {
                ip[0] = '\0';   /* show the "Waiting for Wi-Fi" screen */
                mdns_set_ip("");
            }
        }

        ServerStatus st;
        server_get_status(&st);

        vita2d_start_drawing();
        vita2d_clear_screen();

        if (!ip[0]) {
            ui_draw_waiting(font, music_is_enabled());
        } else if (github_mode) {
            const char *repos[GITHUB_MAX_REPOS];
            int count = github_repo_count();
            for (int i = 0; i < count; i++) repos[i] = github_repo(i);
            GithubStatus gs;
            github_get_status(&gs);
            ui_draw_github(font, repos, count, github_selected, &gs, github_busy(), SAVE_DIR,
                           have_vitashell());
        } else
            ui_draw_main(font, url, qr, have_qr, &st, SAVE_DIR, music_is_enabled(),
                         mdns_is_active());

        vita2d_end_drawing();
        vita2d_swap_buffers();
    }

    github_cancel();
    for (int i = 0; i < 50 && github_busy(); i++) sceKernelDelayThread(100 * 1000);
    server_stop();
    music_stop();
    mdns_stop();
    vita2d_fini();
    vita2d_free_pgf(font);
    sceNetCtlTerm();
    sceNetTerm();
    sceSysmoduleUnloadModule(SCE_SYSMODULE_NET);
    if (open_vitashell)
        sceAppMgrLaunchAppByUri(0xFFFFF, "psgm:play?titleid=" VITASHELL_ID);
    sceKernelExitProcess(0);
    return 0;
}
