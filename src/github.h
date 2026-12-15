#ifndef VITADROP_GITHUB_H
#define VITADROP_GITHUB_H

#include <stdint.h>

/*
 * "Get from GitHub": downloads the newest .vpk from a GitHub repo's Releases
 * straight onto the Vita, so you don't need the phone.
 *
 * The repos to offer are listed in github.txt in the save folder, one per line
 * (like owner/name). Send a new github.txt with VitaDrop to change the list.
 */

#define GITHUB_MAX_REPOS 8

enum {
    GH_IDLE = 0,
    GH_CHECKING,     /* asking GitHub for the newest release */
    GH_DOWNLOADING,  /* downloading the .vpk */
    GH_DONE,         /* saved */
    GH_ERROR         /* something went wrong, see message */
};

typedef struct {
    int state;
    char repo[96];
    char release[64];    /* e.g. "v0.1" */
    char file[96];       /* e.g. "fs2d.vpk" */
    uint64_t done;       /* bytes downloaded so far */
    uint64_t total;      /* total size, 0 if not known yet */
    char message[160];
    char detail[96];     /* the technical reason, e.g. "curl error 35: ..." */
} GithubStatus;

/* Reads (or creates) github.txt in save_dir. Call again to reload the list. */
void github_load_repos(const char *save_dir);
int github_repo_count(void);
const char *github_repo(int index);

/* Starts downloading the newest .vpk of repo number index in the background. */
int github_start(int index);
/* Asks a running download to stop. */
void github_cancel(void);
int github_busy(void);
void github_get_status(GithubStatus *out);

#endif
