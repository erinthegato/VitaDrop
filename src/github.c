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
 * Each certificate is read on its own and handed to OpenSSL, so one it can't
 * read is skipped instead of breaking the whole list.
 * OpenSSL has nowhere to get random numbers from on the Vita, so VitaDrop
 * gives it its own source (the Vita's hardware random number generator).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <curl/curl.h>
#include <openssl/ssl.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/err.h>
#include <openssl/rand.h>

#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/net/netctl.h>
#include <psp2/kernel/rng.h>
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
static STACK_OF(X509) *g_certs;  /* the trusted certificates, read once from CA_FILE */
static int g_certs_bad;          /* how many in the file OpenSSL couldn't read (skipped) */
static char g_errbuf[CURL_ERROR_SIZE];
static FILE *g_log;       /* github_log.txt: curl's own notes about the last try */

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

static CURLcode add_certs(CURL *c, void *ctx, void *user)
{
    (void)c; (void)user;
    X509_STORE *store = SSL_CTX_get_cert_store((SSL_CTX *)ctx);
    for (int i = 0; i < sk_X509_num(g_certs); i++)
        X509_STORE_add_cert(store, sk_X509_value(g_certs, i));
    ERR_clear_error();
    return CURLE_OK;
}

/* Secure connections need random numbers. OpenSSL can't find any on the Vita
 * by itself ("Insufficient randomness"), and feeding it a seed was not enough
 * on a real Vita. So VitaDrop hands OpenSSL its own source of random numbers:
 * the Vita's hardware random number generator, or, if that refuses, numbers
 * stirred from the tiny timing jitter of the CPU through SHA-256. */
static int g_rng_src = 0;          /* 0 not set up, 1 hardware, 2 timer jitter */
static int g_rng_err = 0;          /* what the hardware call answered, if it failed */
static int g_rng_status = -1;      /* RAND_status() after setting up */

#ifdef __vita__
#include <openssl/sha.h>

static unsigned char g_pool[32];   /* timer-jitter state (only used if the hardware refuses) */
static unsigned long long g_pool_n;

static int hw_bytes(unsigned char *out, int num)
{
    while (num > 0) {
        unsigned char tmp[64];
        int n = num < 64 ? num : 64;           /* the Vita gives 64 bytes at most per call */
        int r = sceKernelGetRandomNumber(tmp, 64);
        if (r < 0) { g_rng_err = r; return 0; }
        memcpy(out, tmp, n);
        out += n; num -= n;
    }
    return 1;
}

static void jitter_stir(void)
{
    /* time many tiny busy loops; the last bits of each timing vary unpredictably */
    SHA256_CTX c;
    SHA256_Init(&c);
    SHA256_Update(&c, g_pool, sizeof(g_pool));
    for (int i = 0; i < 4096; i++) {
        SceUInt64 t0 = sceKernelGetProcessTimeWide();
        volatile int spin = 0;
        for (int k = 0; k < (i & 31) + 8; k++) spin += k;
        SceUInt64 t1 = sceKernelGetProcessTimeWide();
        SHA256_Update(&c, &t0, sizeof(t0));
        SHA256_Update(&c, &t1, sizeof(t1));
    }
    SHA256_Final(g_pool, &c);
}

static int jitter_bytes(unsigned char *out, int num)
{
    while (num > 0) {
        unsigned char block[32];
        SceUInt64 t = sceKernelGetProcessTimeWide();
        SHA256_CTX c;
        SHA256_Init(&c);
        SHA256_Update(&c, g_pool, sizeof(g_pool));
        SHA256_Update(&c, &g_pool_n, sizeof(g_pool_n));
        SHA256_Update(&c, &t, sizeof(t));
        SHA256_Final(block, &c);
        g_pool_n++;
        int n = num < 32 ? num : 32;
        memcpy(out, block, n);
        out += n; num -= n;
    }
    /* move the state on so earlier output can't be worked back from it */
    SHA256(g_pool, sizeof(g_pool), g_pool);
    return 1;
}

static int vita_rand_bytes(unsigned char *buf, int num)
{
    if (num <= 0) return 1;
    if (g_rng_src == 1 && hw_bytes(buf, num)) return 1;
    if (g_rng_src == 1) { g_rng_src = 2; jitter_stir(); }   /* hardware stopped working */
    return jitter_bytes(buf, num);
}
static int vita_rand_seed(const void *buf, int num) { (void)buf; (void)num; return 1; }
static int vita_rand_add(const void *buf, int num, double e) { (void)buf; (void)num; (void)e; return 1; }
static void vita_rand_cleanup(void) {}
static int vita_rand_status(void) { return 1; }

static RAND_METHOD vita_rand = {
    vita_rand_seed, vita_rand_bytes, vita_rand_cleanup,
    vita_rand_add, vita_rand_bytes, vita_rand_status
};
#endif

static void setup_random(void)
{
#ifdef __vita__
    if (g_rng_src == 0) {
        unsigned char test[64];
        if (hw_bytes(test, sizeof(test))) g_rng_src = 1;
        else { g_rng_src = 2; jitter_stir(); }
        memset(test, 0, sizeof(test));
    }
    RAND_set_rand_method(&vita_rand);
#endif
    g_rng_status = RAND_status();
}

static CURL *new_request(const char *url)
{
    setup_random();
    CURL *c = curl_easy_init();
    if (!c) return NULL;
    g_errbuf[0] = '\0';
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, g_errbuf);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);     /* give up if stalled */
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);     /* for 30 seconds */
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);   /* the Vita has no IPv6 */
    curl_easy_setopt(c, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2); /* GitHub needs TLS 1.2+ */
    if (g_certs && sk_X509_num(g_certs) > 0) {
        /* add the certificates ourselves, one by one, so one that the Vita's OpenSSL
           can't read is skipped instead of failing the whole list */
        curl_easy_setopt(c, CURLOPT_CAINFO, NULL);
        curl_easy_setopt(c, CURLOPT_CAPATH, NULL);
        curl_easy_setopt(c, CURLOPT_SSL_CTX_FUNCTION, add_certs);
    }
#ifdef CA_FILE
    else curl_easy_setopt(c, CURLOPT_CAINFO, CA_FILE);
#endif
    if (g_log) {
        curl_easy_setopt(c, CURLOPT_VERBOSE, 1L);
        curl_easy_setopt(c, CURLOPT_STDERR, g_log);
    }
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

/*
 * Turns a failed request into a plain message, and puts the exact reason
 * (curl's error number and text, or the web status) in detail, so a photo
 * of the screen tells us what really went wrong.
 */
static void explain(CURLcode res, long code, int checking)
{
    const char *msg;
    if (code == 404)
        msg = "Repo not found. Is it public, and spelled right in github.txt?";
    else if (code == 403 || code == 429)
        msg = "GitHub says to wait a bit (too many checks). Try again later.";
    else if (code >= 400)
        msg = "GitHub answered with an error. Try again later.";
    else switch (res) {
    case CURLE_COULDNT_RESOLVE_HOST:
        msg = "Couldn't find GitHub's address (DNS). Is the Wi-Fi connected to the internet?";
        break;
    case CURLE_COULDNT_CONNECT:
        msg = "GitHub's server didn't answer. Is the Wi-Fi connected to the internet?";
        break;
    case CURLE_OPERATION_TIMEDOUT:
        msg = "GitHub took too long to answer. Try again.";
        break;
    case CURLE_PEER_FAILED_VERIFICATION:
        msg = "GitHub's certificate was refused. Check the Vita's date and time.";
        break;
    case CURLE_SSL_CACERT_BADFILE:
        msg = "VitaDrop couldn't load its list of trusted certificates.";
        break;
    case CURLE_SSL_CONNECT_ERROR:
        msg = "The secure connection to GitHub failed.";
        break;
    case CURLE_OUT_OF_MEMORY:
        msg = "The Vita ran out of memory. Restart VitaDrop and try again.";
        break;
    case CURLE_WRITE_ERROR:
        msg = checking ? "GitHub's answer was too big to read."
                       : "Couldn't save the file. Is the memory card full?";
        break;
    case CURLE_UNSUPPORTED_PROTOCOL:
    case CURLE_FAILED_INIT:
    case CURLE_NOT_BUILT_IN:
        msg = "VitaDrop couldn't start a secure connection.";
        break;
    default:
        msg = checking ? "Couldn't talk to GitHub." : "The download stopped. Try again.";
        break;
    }
    set_error(msg);

    if (code >= 400)
        snprintf(g_status.detail, sizeof(g_status.detail), "Web status %ld", code);
    else if (res == CURLE_PEER_FAILED_VERIFICATION || res == CURLE_SSL_CACERT_BADFILE ||
             res == CURLE_SSL_CONNECT_ERROR) {
        /* say how many certificates loaded and where random numbers came from,
         * so a photo tells us which part is the problem */
        char rng[32];
        if (g_rng_src == 1) snprintf(rng, sizeof(rng), "rng hw %d", g_rng_status);
        else if (g_rng_src == 2) snprintf(rng, sizeof(rng), "rng timer %d %08X", g_rng_status, (unsigned)g_rng_err);
        else snprintf(rng, sizeof(rng), "rng none %d", g_rng_status);
        snprintf(g_status.detail, sizeof(g_status.detail), "curl error %d: %.36s [%d certs, %d skipped, %s]",
                 (int)res, g_errbuf[0] ? g_errbuf : curl_easy_strerror(res),
                 g_certs ? sk_X509_num(g_certs) : 0, g_certs_bad, rng);
    }
    else
        snprintf(g_status.detail, sizeof(g_status.detail), "curl error %d: %.70s", (int)res,
                 g_errbuf[0] ? g_errbuf : curl_easy_strerror(res));
}

/* ---------- the download itself ---------- */

static void run_download(void);

/* Runs one try, with curl's notes written to github_log.txt in the save folder. */
static void run_logged(void)
{
#ifdef __vita__
    int state = 0;
    if (sceNetCtlInetGetState(&state) < 0 || state != SCE_NETCTL_STATE_CONNECTED) {
        set_error("The Vita isn't connected to Wi-Fi.");
        snprintf(g_status.detail, sizeof(g_status.detail), "Wi-Fi state %d", state);
        return;
    }
#endif
    char path[300];
    snprintf(path, sizeof(path), "%s/github_log.txt", g_dir);
    g_log = fopen(path, "w");
    run_download();
    if (g_log) {
        fprintf(g_log, "\nResult: %s\n%s\n", g_status.message, g_status.detail);
        fclose(g_log);
        g_log = NULL;
    }
}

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
        if (res == CURLE_OK) {
            set_error("GitHub sent an empty answer. Try again.");
            snprintf(g_status.detail, sizeof(g_status.detail), "Web status %ld", code);
        } else {
            explain(res, code, 1);
        }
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
    code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    int write_ok = (fclose(f) == 0);

    if (res != CURLE_OK || !write_ok) {
        remove(part_path);
        if (g_cancel) set_error("Stopped.");
        else if (!write_ok) set_error("Couldn't save the file. Is the memory card full?");
        else explain(res, code, 0);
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
    run_logged();
    g_busy = 0;
    sceKernelExitDeleteThread(0);
    return 0;
}
#else
static void *github_thread(void *arg)
{
    (void)arg;
    run_logged();
    g_busy = 0;
    return NULL;
}
#endif

#ifdef CA_FILE
/*
 * Reads the trusted certificates packed into the app. Each one is read on its own,
 * so a certificate this OpenSSL doesn't understand is skipped, not fatal.
 */
static void load_ca(void)
{
    FILE *f = fopen(CA_FILE, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = NULL;
    if (n > 0 && n < 2 * 1024 * 1024) {
        buf = malloc((size_t)n + 1);
        if (buf && fread(buf, 1, (size_t)n, f) == (size_t)n) buf[n] = '\0';
        else { free(buf); buf = NULL; }
    }
    fclose(f);
    if (!buf) return;

    g_certs = sk_X509_new_null();
    g_certs_bad = 0;
    const char *BEGIN = "-----BEGIN CERTIFICATE-----", *END = "-----END CERTIFICATE-----";
    char *p = buf;
    while (g_certs && (p = strstr(p, BEGIN)) != NULL) {
        char *e = strstr(p, END);
        if (!e) break;
        e += strlen(END);
        BIO *bio = BIO_new_mem_buf(p, (int)(e - p));
        X509 *x = bio ? PEM_read_bio_X509(bio, NULL, NULL, NULL) : NULL;
        if (x) sk_X509_push(g_certs, x);
        else g_certs_bad++;
        if (bio) BIO_free(bio);
        p = e;
    }
    ERR_clear_error();
    free(buf);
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
#ifdef CA_FILE
    if (!g_certs) load_ca();
#endif

    g_index = index;
    memset(&g_status, 0, sizeof(g_status));
    snprintf(g_status.repo, sizeof(g_status.repo), "%s", g_repos[g_index]);
    g_status.state = GH_CHECKING;
    snprintf(g_status.message, sizeof(g_status.message), "Checking GitHub...");
    g_cancel = 0;
    g_busy = 1;

#ifdef __vita__
    /* OpenSSL needs a roomy stack (1 MB) */
    SceUID thid = sceKernelCreateThread("vitadrop_github", github_thread,
                                        0x10000100, 0x100000, 0, 0, NULL);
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
