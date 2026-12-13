/*
 * Game updates straight from GitHub. See github_update.h for the overview.
 *
 * Uses libcurl (with OpenSSL) for HTTPS. The Vita's own certificate list is too
 * old for GitHub, so we bring our own root certificates (certs/roots.pem),
 * written to ux0:data/VitaDrop/.cacert.pem the first time it's needed.
 */
#include "github_update.h"
#include "vpk_install.h"
#include "cJSON.h"
#include "ca_roots.h"     /* generated at build time from certs/roots.pem */

#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#else
#include <pthread.h>
#endif

#define USER_AGENT "VitaDrop"
#define MAX_JSON   (512 * 1024)

static char g_dir[256];
static char g_own_title_id[16];
static char g_token[256];
static char g_cafile[300];
static volatile int g_cmd = 0;          /* 0 nothing, 1 check, 2 update */
static volatile int g_running = 0;
static GhStatus g_st;

/* What the last check found, so an update doesn't need to ask again. */
static char g_asset_url[512];
static uint64_t g_asset_size;

/* ---------- small helpers ---------- */

static void set_msg(GhState state, const char *msg)
{
    snprintf(g_st.message, sizeof(g_st.message), "%s", msg);
    g_st.state = state;
}

static void sleep_ms(int ms)
{
#ifdef __vita__
    sceKernelDelayThread((SceUInt)ms * 1000);
#else
    usleep((useconds_t)ms * 1000);
#endif
}

static void keep_awake(void)
{
#ifdef __vita__
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
#endif
}

int gh_valid_repo(const char *repo)
{
    const char *slash = strchr(repo, '/');
    if (!slash || slash == repo || slash[1] == '\0' || strchr(slash + 1, '/')) return 0;
    if (strlen(repo) >= sizeof(g_st.repo)) return 0;
    for (const char *p = repo; *p; p++) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '_' || c == '.' || c == '/'))
            return 0;
    }
    return strstr(repo, "..") == NULL;
}

static int valid_token(const char *t)
{
    for (const char *p = t; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_'))
            return 0;
    return 1;
}

static void read_line_file(const char *path, char *out, size_t size)
{
    out[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (fgets(out, (int)size, f)) out[strcspn(out, "\r\n")] = '\0';
    fclose(f);
}

static void write_line_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%s\n", text);
    fclose(f);
}

/* ---------- the saved settings ---------- */

static void config_path(char *out, size_t size) { snprintf(out, size, "%s/.github", g_dir); }
static void installed_path(char *out, size_t size) { snprintf(out, size, "%s/.github_installed", g_dir); }

static void load_config(void)
{
    char path[300], line[400];
    config_path(path, sizeof(path));
    g_st.repo[0] = '\0';
    g_token[0] = '\0';
    FILE *f = fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = '\0';
            if (strncmp(line, "repo=", 5) == 0 && gh_valid_repo(line + 5))
                snprintf(g_st.repo, sizeof(g_st.repo), "%.99s", line + 5);
            else if (strncmp(line, "token=", 6) == 0 && valid_token(line + 6))
                snprintf(g_token, sizeof(g_token), "%.255s", line + 6);
        }
        fclose(f);
    }
    installed_path(path, sizeof(path));
    read_line_file(path, g_st.installed_tag, sizeof(g_st.installed_tag));
}

static int busy(void);

int gh_save_config(const char *repo, const char *token)
{
    if (busy()) return -4;
    if (!gh_valid_repo(repo)) return -1;
    if (token && token[0] && (!valid_token(token) || strlen(token) >= sizeof(g_token))) return -2;

    char new_token[256];
    snprintf(new_token, sizeof(new_token), "%s", token && token[0] ? token : g_token);

    char path[300];
    config_path(path, sizeof(path));
    mkdir(g_dir, 0777);
    FILE *f = fopen(path, "w");
    if (!f) return -3;
    fprintf(f, "repo=%s\n", repo);
    if (new_token[0]) fprintf(f, "token=%s\n", new_token);
    fclose(f);

    /* A different repo means the "last installed" note no longer applies. */
    if (strcmp(repo, g_st.repo) != 0) {
        installed_path(path, sizeof(path));
        remove(path);
    }
    load_config();
    g_asset_url[0] = '\0';
    g_st.latest_tag[0] = '\0';
    set_msg(GH_IDLE, "Saved. Checking GitHub...");
    g_cmd = 1;
    return 0;
}

void gh_get_config(char *repo, size_t repo_size, int *has_token)
{
    snprintf(repo, repo_size, "%s", g_st.repo);
    *has_token = g_token[0] != '\0';
}

/* ---------- reading GitHub's reply ---------- */

static int ends_with_vpk(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && strcasecmp(name + n - 4, ".vpk") == 0;
}

int gh_parse_release(const char *json, char *tag, size_t tag_size,
                     char *asset_url, size_t url_size,
                     char *asset_name, size_t name_size, uint64_t *asset_size)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) return -1;
    int result = -2;                        /* no .vpk in the release */

    const cJSON *t = cJSON_GetObjectItemCaseSensitive(root, "tag_name");
    const cJSON *assets = cJSON_GetObjectItemCaseSensitive(root, "assets");
    if (!cJSON_IsString(t) || !cJSON_IsArray(assets)) {
        cJSON_Delete(root);
        return -1;
    }
    snprintf(tag, tag_size, "%s", t->valuestring);

    const cJSON *a;
    cJSON_ArrayForEach(a, assets) {
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(a, "name");
        const cJSON *url = cJSON_GetObjectItemCaseSensitive(a, "url");
        const cJSON *size = cJSON_GetObjectItemCaseSensitive(a, "size");
        if (!cJSON_IsString(name) || !cJSON_IsString(url) || !ends_with_vpk(name->valuestring)) continue;
        /* Only download from GitHub's own API address. */
        if (strncmp(url->valuestring, "https://api.github.com/", 23) != 0) continue;
        snprintf(asset_url, url_size, "%s", url->valuestring);
        snprintf(asset_name, name_size, "%s", name->valuestring);
        *asset_size = cJSON_IsNumber(size) ? (uint64_t)size->valuedouble : 0;
        result = 0;
        break;
    }
    cJSON_Delete(root);
    return result;
}

/* ---------- HTTPS with curl ---------- */

/* Writes our root certificates to the memory card once, for curl to use. */
static void prepare_cafile(void)
{
    const char *override = getenv("VITADROP_CAFILE");   /* for testing on a computer */
    if (override && override[0]) {
        snprintf(g_cafile, sizeof(g_cafile), "%s", override);
        return;
    }
    snprintf(g_cafile, sizeof(g_cafile), "%s/.cacert.pem", g_dir);
    size_t len = strlen((const char *)CA_ROOTS);
    struct stat st;
    if (stat(g_cafile, &st) == 0 && (size_t)st.st_size == len) return;
    FILE *f = fopen(g_cafile, "wb");
    if (!f) return;
    fwrite(CA_ROOTS, 1, len, f);
    fclose(f);
}

typedef struct { char *data; size_t len; } Buffer;

static size_t write_buffer(char *ptr, size_t size, size_t n, void *userdata)
{
    Buffer *b = (Buffer *)userdata;
    size_t add = size * n;
    if (b->len + add > MAX_JSON) return 0;
    char *grown = (char *)realloc(b->data, b->len + add + 1);
    if (!grown) return 0;
    b->data = grown;
    memcpy(b->data + b->len, ptr, add);
    b->len += add;
    b->data[b->len] = '\0';
    return add;
}

static size_t write_file(char *ptr, size_t size, size_t n, void *userdata)
{
    return fwrite(ptr, size, n, (FILE *)userdata) * size;
}

static int on_progress(void *p, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ult, curl_off_t ulnow)
{
    (void)p; (void)ult; (void)ulnow;
    if (dltotal > 0) g_st.total = (uint64_t)dltotal;
    g_st.done = (uint64_t)dlnow;
    keep_awake();
    return g_running ? 0 : 1;      /* stop if the app is closing */
}

static CURL *new_request(const char *url, struct curl_slist **headers, const char *accept)
{
    CURL *c = curl_easy_init();
    if (!c) return NULL;
    char line[320];
    snprintf(line, sizeof(line), "Accept: %s", accept);
    *headers = curl_slist_append(NULL, line);
    *headers = curl_slist_append(*headers, "X-GitHub-Api-Version: 2022-11-28");
    if (g_token[0]) {
        snprintf(line, sizeof(line), "Authorization: Bearer %s", g_token);
        *headers = curl_slist_append(*headers, line);
    }
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, *headers);
    curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);
    /* Downloads redirect to GitHub's file servers. curl doesn't send the token there. */
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, (long)CURLPROTO_HTTPS);
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS, (long)CURLPROTO_HTTPS);
#endif
    curl_easy_setopt(c, CURLOPT_CAINFO, g_cafile);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 100L);    /* give up if stuck for 30 s */
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    return c;
}

/* Turns a failed request into a short message for the screen. */
static void request_error(CURLcode code, long http, char *out, size_t size)
{
    if (code == CURLE_COULDNT_RESOLVE_HOST || code == CURLE_COULDNT_CONNECT)
        snprintf(out, size, "Can't reach GitHub. Is the Wi-Fi on the internet?");
    else if (code == CURLE_PEER_FAILED_VERIFICATION || code == CURLE_SSL_CACERT_BADFILE)
        snprintf(out, size, "GitHub's security certificate wasn't accepted (check the Vita's date)");
    else if (code == CURLE_OPERATION_TIMEDOUT)
        snprintf(out, size, "GitHub stopped answering. Try again.");
    else if (code != CURLE_OK)
        snprintf(out, size, "Download error: %s", curl_easy_strerror(code));
    else if (http == 401)
        snprintf(out, size, "GitHub said the token is wrong or expired");
    else if (http == 404)
        snprintf(out, size, "No release found (or the token can't see this repo)");
    else if (http == 403 || http == 429)
        snprintf(out, size, "GitHub said no (too many checks?). Try again later.");
    else
        snprintf(out, size, "GitHub answered with error %ld", http);
}

/* ---------- the two jobs ---------- */

static int do_check(void)
{
    if (!g_st.repo[0]) { set_msg(GH_NOT_SET_UP, "Not set up yet"); return -1; }
    set_msg(GH_CHECKING, "Checking GitHub...");
    g_st.done = g_st.total = 0;

    char url[256];
    snprintf(url, sizeof(url), "https://api.github.com/repos/%s/releases/latest", g_st.repo);
    struct curl_slist *headers = NULL;
    CURL *c = new_request(url, &headers, "application/vnd.github+json");
    if (!c) { set_msg(GH_ERROR, "Out of memory"); return -1; }

    Buffer b = { NULL, 0 };
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_buffer);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &b);
    CURLcode code = curl_easy_perform(c);
    long http = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &http);
    curl_easy_cleanup(c);
    curl_slist_free_all(headers);

    if (code != CURLE_OK || http != 200 || !b.data) {
        char msg[160];
        request_error(code, http, msg, sizeof(msg));
        set_msg(GH_ERROR, msg);
        free(b.data);
        return -1;
    }

    char tag[64];
    int res = gh_parse_release(b.data, tag, sizeof(tag), g_asset_url, sizeof(g_asset_url),
                               g_st.asset_name, sizeof(g_st.asset_name), &g_asset_size);
    free(b.data);
    if (res == -2) { set_msg(GH_ERROR, "The newest release has no .vpk file"); return -1; }
    if (res != 0)  { set_msg(GH_ERROR, "Couldn't read GitHub's answer"); return -1; }

    snprintf(g_st.latest_tag, sizeof(g_st.latest_tag), "%s", tag);
    char msg[160];
    if (strcmp(tag, g_st.installed_tag) == 0) {
        snprintf(msg, sizeof(msg), "%s is installed and up to date", tag);
        set_msg(GH_UP_TO_DATE, msg);
    } else {
        snprintf(msg, sizeof(msg), "%s is ready to install", tag);
        set_msg(GH_AVAILABLE, msg);
    }
    return 0;
}

static void do_update(void)
{
    if (g_st.state != GH_AVAILABLE && g_st.state != GH_UP_TO_DATE) {
        if (do_check() != 0) return;
    }
    if (!g_asset_url[0]) return;

    /* Keep only a safe file name. */
    char name[128];
    snprintf(name, sizeof(name), "%s", g_st.asset_name);
    for (char *p = name; *p; p++)
        if (*p == '/' || *p == '\\' || *p == ':' || (unsigned char)*p < 32) *p = '_';

    char path[400], temp[420];
    snprintf(path, sizeof(path), "%s/%s", g_dir, name[0] == '.' ? "update.vpk" : name);
    snprintf(temp, sizeof(temp), "%s/.download.tmp", g_dir);

    char msg[160];
    snprintf(msg, sizeof(msg), "Downloading %s...", g_st.latest_tag);
    set_msg(GH_DOWNLOADING, msg);
    g_st.done = 0;
    g_st.total = g_asset_size;

    FILE *f = fopen(temp, "wb");
    if (!f) { set_msg(GH_ERROR, "Couldn't write to the memory card"); return; }

    struct curl_slist *headers = NULL;
    CURL *c = new_request(g_asset_url, &headers, "application/octet-stream");
    if (!c) { fclose(f); remove(temp); set_msg(GH_ERROR, "Out of memory"); return; }
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_file);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, f);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
    CURLcode code = curl_easy_perform(c);
    long http = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &http);
    curl_easy_cleanup(c);
    curl_slist_free_all(headers);
    int closed = fclose(f);

    if (code != CURLE_OK || http != 200 || closed != 0) {
        remove(temp);
        if (code == CURLE_WRITE_ERROR || closed != 0)
            snprintf(msg, sizeof(msg), "Couldn't save the download (memory card full?)");
        else
            request_error(code, http, msg, sizeof(msg));
        set_msg(GH_ERROR, msg);
        return;
    }
    remove(path);
    if (rename(temp, path) != 0) { remove(temp); set_msg(GH_ERROR, "Couldn't save the download"); return; }

    snprintf(msg, sizeof(msg), "Installing %s...", g_st.latest_tag);
    set_msg(GH_INSTALLING, msg);
    g_st.done = g_st.total = 0;

    char work[300];
    snprintf(work, sizeof(work), "%s_pkg", g_dir);
    VpkInfo info;
    int res = vpk_install(path, work, g_own_title_id, NULL, &info);
    if (res != VPK_OK) {
        snprintf(msg, sizeof(msg), "Install failed: %s", vpk_error_text(res));
        set_msg(GH_ERROR, msg);
        return;
    }
    remove(path);

    char ipath[300];
    installed_path(ipath, sizeof(ipath));
    write_line_file(ipath, g_st.latest_tag);
    snprintf(g_st.installed_tag, sizeof(g_st.installed_tag), "%s", g_st.latest_tag);
    snprintf(msg, sizeof(msg), "Installed %s %s", info.title, g_st.latest_tag);
    set_msg(GH_DONE, msg);
}

/* ---------- the background thread ---------- */

static void worker(void)
{
    curl_global_init(CURL_GLOBAL_DEFAULT);
    prepare_cafile();
    while (g_running) {
        int cmd = g_cmd;
        g_cmd = 0;
        if (cmd == 1) do_check();
        else if (cmd == 2) do_update();
        else sleep_ms(100);
    }
    curl_global_cleanup();
}

#ifdef __vita__
static int worker_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    worker();
    return sceKernelExitDeleteThread(0);
}
#else
static void *worker_thread(void *arg)
{
    (void)arg;
    worker();
    return NULL;
}
#endif

int gh_start(const char *data_dir, const char *own_title_id)
{
    snprintf(g_dir, sizeof(g_dir), "%s", data_dir);
    snprintf(g_own_title_id, sizeof(g_own_title_id), "%s", own_title_id ? own_title_id : "");
    memset(&g_st, 0, sizeof(g_st));
    mkdir(g_dir, 0777);
    load_config();
    if (g_st.repo[0]) set_msg(GH_IDLE, "Press SELECT to check for updates");
    else set_msg(GH_NOT_SET_UP, "Not set up yet");

    g_running = 1;
#ifdef __vita__
    SceUID thid = sceKernelCreateThread("vitadrop_github", worker_thread,
                                        0x10000100, 0x100000, 0, 0, NULL);
    if (thid < 0) return -1;
    sceKernelStartThread(thid, 0, NULL);
#else
    pthread_t t;
    if (pthread_create(&t, NULL, worker_thread, NULL) != 0) return -1;
    pthread_detach(t);
#endif
    return 0;
}

void gh_stop(void)
{
    g_running = 0;
}

static int busy(void)
{
    return g_cmd != 0 || g_st.state == GH_CHECKING || g_st.state == GH_DOWNLOADING ||
           g_st.state == GH_INSTALLING;
}

void gh_check(void)
{
    if (!busy() && g_st.repo[0]) g_cmd = 1;
}

void gh_update(void)
{
    if (!busy() && g_st.repo[0]) g_cmd = 2;
}

void gh_get_status(GhStatus *out)
{
    *out = g_st;
}
