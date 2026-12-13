#ifndef VITADROP_GITHUB_UPDATE_H
#define VITADROP_GITHUB_UPDATE_H

#include <stddef.h>
#include <stdint.h>

/*
 * Game updates straight from GitHub.
 *
 * VitaDrop asks GitHub for the newest release of one repo (for example
 * erinthegato/LSPDFR-Vita-Edition), downloads the release's .vpk over Wi-Fi and
 * installs it. Everything runs on a background thread; the screen just reads
 * the status.
 *
 * The repo and an optional GitHub token (needed for private repos) are kept in
 * ux0:data/VitaDrop/.github and set once from the upload page on a phone.
 */

typedef enum {
    GH_NOT_SET_UP,    /* no repo saved yet */
    GH_IDLE,          /* set up, hasn't checked yet */
    GH_CHECKING,
    GH_UP_TO_DATE,    /* newest release is the one VitaDrop installed last */
    GH_AVAILABLE,     /* a newer release is ready to install */
    GH_DOWNLOADING,
    GH_INSTALLING,
    GH_DONE,          /* just installed it */
    GH_ERROR
} GhState;

typedef struct {
    GhState state;
    char repo[100];           /* owner/name */
    char latest_tag[64];      /* e.g. "v0.3" */
    char installed_tag[64];   /* the last one VitaDrop installed, if any */
    char asset_name[128];     /* e.g. "LSPDFR-Vita.vpk" */
    uint64_t done, total;     /* download / install progress in bytes */
    char message[160];        /* what happened, for the screen */
} GhStatus;

/* Starts the background thread. data_dir is ux0:data/VitaDrop. */
int gh_start(const char *data_dir, const char *own_title_id);
void gh_stop(void);

/* Asks GitHub for the newest release (does nothing if busy). */
void gh_check(void);

/* Checks if needed, then downloads and installs the newest release. */
void gh_update(void);

void gh_get_status(GhStatus *out);

/* Saves the repo and token. An empty token keeps the saved one.
 * Returns 0, -1 bad repo, -2 bad token, -3 can't write, -4 busy updating. */
int gh_save_config(const char *repo, const char *token);

/* Tells the upload page what's saved (never the token itself). */
void gh_get_config(char *repo, size_t repo_size, int *has_token);

/*
 * Reads a GitHub "latest release" reply and picks the first .vpk asset.
 * Returns 0 on success. (Separate so it can be tested on a computer.)
 */
int gh_parse_release(const char *json, char *tag, size_t tag_size,
                     char *asset_url, size_t url_size,
                     char *asset_name, size_t name_size, uint64_t *asset_size);

/* Checks a repo looks like "owner/name". */
int gh_valid_repo(const char *repo);

#endif
