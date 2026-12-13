#ifndef VITADROP_VPK_INSTALL_H
#define VITADROP_VPK_INSTALL_H

#include <stddef.h>
#include <stdint.h>

/*
 * Installs a .vpk (a homebrew app package) the same way VitaShell does:
 *   1. unzip it into work_dir
 *   2. read the app's title ID from sce_sys/param.sfo
 *   3. write the small sce_sys/package/head.bin file the Vita needs
 *   4. ask the Vita's own installer (the "promoter") to install the folder
 * Installing a newer build over an older one keeps the old one's save data.
 */

/* Called now and then while unzipping, with bytes done out of total. */
typedef void (*VpkProgress)(uint64_t done, uint64_t total);

#define VPK_OK              0
#define VPK_ERR_OPEN       -1   /* couldn't read the .vpk */
#define VPK_ERR_NOT_ZIP    -2   /* not a .vpk / zip file, or it's damaged */
#define VPK_ERR_BAD_PATH   -3   /* a file inside tries to escape the folder */
#define VPK_ERR_WRITE      -4   /* couldn't write (memory card full?) */
#define VPK_ERR_DATA       -5   /* a file inside is damaged */
#define VPK_ERR_NO_SFO     -6   /* no sce_sys/param.sfo, so not an app */
#define VPK_ERR_TITLE_ID   -7   /* the title ID isn't 9 capital letters/digits */
#define VPK_ERR_SELF       -8   /* it's VitaDrop itself, which can't replace itself */
#define VPK_ERR_PROMOTE    -9   /* the Vita's installer said no */
#define VPK_ERR_MEMORY    -10
#define VPK_ERR_BUSY      -11   /* another install is already running */

typedef struct {
    char title_id[12];      /* e.g. "LSPD00001" */
    char content_id[48];    /* optional; most homebrew leaves it empty */
    char title[64];         /* the name shown on the home screen */
    int promoter_result;    /* raw error code from the Vita, if it said no */
} VpkInfo;

/*
 * Installs vpk_path. work_dir is a scratch folder that gets wiped first
 * (e.g. "ux0:data/VitaDrop_pkg"). own_title_id is refused, so VitaDrop never
 * tries to replace itself while running. Returns VPK_OK or a VPK_ERR_ code.
 */
int vpk_install(const char *vpk_path, const char *work_dir, const char *own_title_id,
                VpkProgress progress, VpkInfo *info);

/* A short, friendly explanation of an error code. */
const char *vpk_error_text(int code);

/* The pieces, exposed so they can be tested on a computer. */
int vpk_extract(const char *vpk_path, const char *dest_dir, VpkProgress progress);
int vpk_read_sfo(const char *sfo_path, VpkInfo *info);
int vpk_make_head_bin(const char *app_dir, const VpkInfo *info);
void vpk_remove_tree(const char *path);

#endif
