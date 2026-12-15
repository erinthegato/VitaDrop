/*
 * "Get from GitHub": downloads the newest .vpk attached to a repo's Releases.
 *
 * 1. Asks the GitHub API for the repo's releases (newest first).
 * 2. Finds the first release that has a file ending in .vpk.
 * 3. Downloads it to the save folder (first as name.vpk.part, then renamed).
 *
 * Works with public repos only, because it doesn't sign in to GitHub.
 * Uses libcurl with OpenSSL. The list of trusted certificates (cacert.pem)
 * is packed into the app, because the Vita's own list is too old for GitHub.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <curl/curl.h>

#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#define CA_FILE "app0:cacert.pem"
#else
#include <pthread.h>
#endif

#include "github.h"

#define DEFAULT_REPO "erinthegato/fs2d"
#define USER_AGENT   "VitaDrop"
#define API_MAX      (512 * 1024)   /* the releases list is a few KB; this is plenty */

static char g_dir[256];
static char g_repos[GITHUB_MAX_REPOS][96];
static int g_repo_count;
static int g_index;
static volatile int g_busy;
static volatile int g_cancel;
static GithubStatus g_status;

/* ---------- repo list ---------- */

static void trim(char *s)
{
    char *start = s;
    while (*start == ' ' || *start == '\t') start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = '\0';
}

/* Accepts "owner/name" and also a pasted link like https://github.com/owner/name */
static int clean_repo(char *s)
{
    const char *prefix[] = { "https://github.com/", "http://github.com/", "github.com/" };
    for (int i = 0; i < 3; i++) {
        size_t n = strlen(prefix[i]);
        if (strncmp(s, prefix[i], n) == 0) { memmove(s, s + n, strlen(s + n) + 1); break; }
    }
    size_t n = strlen(s);
    while (n > 0 && s[n - 1] == '/') s[--n] = '\0';
    if (n > 4 && strcmp(s + n - 4, ".git") == 0) s[n - 4] = '\0';

    char *slash = strchr(s, '/');
    if (!slash || slash == s || !slash[1] || strchr(slash + 1, '/')) return 0;
    for (char *p = s; *p; p++) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '_' || c == '.' || c == '/'))
            return 0;
    }
    return 1;
}

void github_load_repos(const char *save_dir)
{
    snprintf(g_dir, sizeof(g_dir), "%s", save_dir);
    mkdir(g_dir, 0777);

    char path[300];
    snprintf(path, sizeof(path), "%s/github.txt", g_dir);
    FILE *f = fopen(path, "r");
    if (!f) {
        f = fopen(path, "w");
        if (f) {
            fprintf(f, "# Repos VitaDrop can download games from, one per line (owner/name).\n");
            fprintf(f, "# Edit this file and send it back with VitaDrop to change the list.\n");
            fprintf(f, "%s\n", DEFAULT_REPO);
            fclose(f);
        }
        f = fopen(path, "r");
    }

    g_repo_count = 0;
    if (f) {
        char line[256];
        while (g_repo_count < GITHUB_MAX_REPOS && fgets(line, sizeof(line), f)) {
            trim(line);
            if (!line[0] || line[0] == '#') continue;
            size_t len = strlen(line);
            if (len >= sizeof(g_repos[0])) continue;
            if (!clean_repo(line)) continue;
            memcpy(g_repos[g_repo_count++], line, strlen(line) + 1);
        }
        fclose(f);
    }
    if (g_repo_count == 0)
        snprintf(g_repos[g_repo_count++], sizeof(g_repos[0]), "%s", DEFAULT_REPO);
}

int github_repo_count(void) { return g_repo_count; }

const char *github_repo(int index)
{
    if (index < 0 || index >= g_repo_count) return "";
    return g_repos[index];
}

/* ---------- curl helpers ---------- */

typedef struct { char *data; size_t len; } Buffer;

static size_t to_buffer(void *ptr, size_t size, size_t nmemb, void *user)
{
    Buffer *b = (Buffer *)user;
    size_t n = size * nmemb;
    if (b->len + n + 1 > API_MAX) return 0;   /* too big: stop */
    char *grown = realloc(b->data, b->len + n + 1);
    if (!grown) return 0;
    b->data = grown;
    memcpy(b->data + b->len, ptr, n);
    b->len += n;
    b->data[b->len] = '\0';
    return n;
}

static size_t to_file(void *ptr, size_t size, size_t nmemb, void *user)
{
    return fwrite(ptr, size, nmemb, (FILE *)user) * size;
}

static int progress(void *user, curl_off_t dltotal, curl_off_t dlnow,
                    curl_off_t ultotal, curl_off_t ulnow)
{
    (void)user; (void)ultotal; (void)ulnow;
#ifdef __vita__
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
#endif
    if (dltotal > 0) g_status.total = (uint64_t)dltotal;
    g_status.done = (uint64_t)dlnow;
    return g_cancel ? 1 : 0;
}

static CURL *new_request(const char *url)
{
    CURL *c = curl_easy_init();
    if (!c) return NULL;
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);     /* give up if stalled */
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);     /* for 30 seconds */
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
#ifdef CA_FILE
    curl_easy_setopt(c, CURLOPT_CAINFO, CA_FILE);
#endif
    return c;
}

/* Copies the JSON string value that starts right after key, e.g. "tag_name": "v1" */
static int json_string_after(const char *from, const char *key, char *out, size_t size)
{
    const char *p = strstr(from, key);
    if (!p) return 0;
    p += strlen(key);
    while (*p == ' ' || *p == ':' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != '"') return 0;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < size) {
        if (*p == '\\' && p[1]) p++;
        out[n++] = *p++;
    }
    out[n] = '\0';
    return *p == '"';
}

/*
 * Finds the first .vpk download link in the releases list (newest release first),
 * and the tag of the release it belongs to.
 */
static int find_vpk(const char *json, char *url, size_t url_size, char *tag, size_t tag_size)
{
    const char *key = "\"browser_download_url\"";
    const char *p = json;
    while ((p = strstr(p, key)) != NULL) {
        char link[512];
        if (json_string_after(p, key, link, sizeof(link))) {
            size_t n = strlen(link);
            if (n > 4 && strcasecmp(link + n - 4, ".vpk") == 0 &&
                strncmp(link, "https://github.com/", 19) == 0) {
                snprintf(url, url_size, "%s", link);
                /* the tag_name nearest before this link is its release's tag */
                const char *best = NULL, *q = json;
                while ((q = strstr(q, "\"tag_name\"")) != NULL && q < p) { best = q; q++; }
                tag[0] = '\0';
                if (best) json_string_after(best, "\"tag_name\"", tag, tag_size);
                return 1;
            }
        }
        p += strlen(key);
    }
    return 0;
}

static void set_error(const char *msg)
{
    snprintf(g_status.message, sizeof(g_status.message), "%s", msg);
    g_status.state = GH_ERROR;
}

/* ---------- the download itself ---------- */

static void run_download(void)
{
    char url[512], api[256];
    snprintf(api, sizeof(api), "https://api.github.com/repos/%s/releases?per_page=10", g_status.repo);

    /* 1. ask for the releases */
    g_status.state = GH_CHECKING;
    snprintf(g_status.message, sizeof(g_status.message), "Checking GitHub...");
    Buffer b = { NULL, 0 };
    CURL *c = new_request(api);
    if (!c) { set_error("Couldn't start the download."); return; }
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_buffer);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &b);
    struct curl_slist *headers = curl_slist_append(NULL, "Accept: application/vnd.github+json");
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
    CURLcode res = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(c);

    if (res != CURLE_OK || !b.data) {
        free(b.data);
        if (code == 404)
            set_error("Repo not found. Is it public, and spelled right in github.txt?");
        else if (code == 403 || code == 429)
            set_error("GitHub says to wait a bit (too many checks). Try again later.");
        else if (res == CURLE_SSL_CACERT || res == CURLE_PEER_FAILED_VERIFICATION)
            set_error("Secure connection failed. Check the Vita's date and time.");
        else
            set_error("Couldn't reach GitHub. Check the Wi-Fi.");
        return;
    }

    char tag[64];
    int found = find_vpk(b.data, url, sizeof(url), tag, sizeof(tag));
    free(b.data);
    if (!found) { set_error("No .vpk found in this repo's Releases yet."); return; }
    if (g_cancel) { set_error("Stopped."); return; }

    snprintf(g_status.release, sizeof(g_status.release), "%s", tag);
    const char *name = strrchr(url, '/');
    name = name ? name + 1 : "download.vpk";
    snprintf(g_status.file, sizeof(g_status.file), "%s", name);

    /* 2. download the file */
    char final_path[400], part_path[420];
    snprintf(final_path, sizeof(final_path), "%s/%s", g_dir, g_status.file);
    snprintf(part_path, sizeof(part_path), "%s.part", final_path);
    FILE *f = fopen(part_path, "wb");
    if (!f) { set_error("Couldn't write to the memory card."); return; }

    g_status.state = GH_DOWNLOADING;
    snprintf(g_status.message, sizeof(g_status.message), "Downloading %s...", g_status.file);
    c = new_request(url);
    if (!c) { fclose(f); remove(part_path); set_error("Couldn't start the download."); return; }
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_file);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, f);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progress);
    curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 256L * 1024);
    res = curl_easy_perform(c);
    curl_easy_cleanup(c);
    int write_ok = (fclose(f) == 0);

    if (res != CURLE_OK || !write_ok) {
        remove(part_path);
        if (g_cancel) set_error("Stopped.");
        else if (!write_ok || res == CURLE_WRITE_ERROR) set_error("Couldn't save the file. Is the memory card full?");
        else set_error("The download stopped. Check the Wi-Fi and try again.");
        return;
    }

    /* 3. swap the finished file in */
    remove(final_path);
    if (rename(part_path, final_path) != 0) { set_error("Couldn't save the file."); return; }

    snprintf(g_status.message, sizeof(g_status.message), "Saved %s", g_status.file);
    g_status.state = GH_DONE;
}

#ifdef __vita__
static int github_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    run_download();
    g_busy = 0;
    sceKernelExitDeleteThread(0);
    return 0;
}
#else
static void *github_thread(void *arg)
{
    (void)arg;
    run_download();
    g_busy = 0;
    return NULL;
}
#endif

int github_start(int index)
{
    static int curl_ready = 0;
    if (g_busy || index < 0 || index >= g_repo_count) return -1;
    if (!curl_ready) {
        if (curl_global_init(CURL_GLOBAL_ALL) != CURLE_OK) return -1;
        curl_ready = 1;
    }

    g_index = index;
    memset(&g_status, 0, sizeof(g_status));
    snprintf(g_status.repo, sizeof(g_status.repo), "%s", g_repos[g_index]);
    g_status.state = GH_CHECKING;
    snprintf(g_status.message, sizeof(g_status.message), "Checking GitHub...");
    g_cancel = 0;
    g_busy = 1;

#ifdef __vita__
    /* OpenSSL needs a roomy stack */
    SceUID thid = sceKernelCreateThread("vitadrop_github", github_thread,
                                        0x10000100, 0x40000, 0, 0, NULL);
    if (thid < 0) { g_busy = 0; set_error("Couldn't start the download."); return -1; }
    sceKernelStartThread(thid, 0, NULL);
#else
    pthread_t t;
    if (pthread_create(&t, NULL, github_thread, NULL) != 0) { g_busy = 0; return -1; }
    pthread_detach(t);
#endif
    return 0;
}

void github_cancel(void) { g_cancel = 1; }
int github_busy(void) { return g_busy; }

void github_get_status(GithubStatus *out)
{
    *out = g_status;
}
