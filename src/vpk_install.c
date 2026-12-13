/*
 * Installs a .vpk on the Vita. See vpk_install.h for the overview.
 *
 * The install method (the head.bin template, how it is signed, and the calls
 * to the Vita's promoter) follows VitaShell by TheFloW. The head.bin template
 * itself is downloaded from VitaShell when the app is built (see CMakeLists.txt).
 *
 * Everything except the final "promote" step is plain C, so it can be tested
 * on a normal computer (see tests/).
 */
#include "vpk_install.h"
#include "sha1.h"
#include "head_bin.h"     /* generated at build time: HEAD_BIN_TEMPLATE */

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <zlib.h>

#ifdef __vita__
#include <psp2/promoterutil.h>
#include <psp2/sysmodule.h>
#endif

#define BUF_SIZE (64 * 1024)

/* ---------- little helpers ---------- */

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

static int is_dir(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Makes every folder along the way to path (but not path itself). */
static void make_parent_dirs(const char *path)
{
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp; *p; p++) {
        if (*p == '/' && p != tmp && p[-1] != ':') {
            *p = '\0';
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
}

void vpk_remove_tree(const char *path)
{
    if (!is_dir(path)) {
        remove(path);
        return;
    }
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            char child[512];
            snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
            vpk_remove_tree(child);
        }
        closedir(d);
    }
    rmdir(path);
}

/* A name inside the zip must stay inside the folder we unzip into. */
static int safe_zip_name(const char *name)
{
    if (name[0] == '\0' || name[0] == '/') return 0;
    if (strchr(name, '\\') || strchr(name, ':')) return 0;
    const char *p = name;
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t len = slash ? (size_t)(slash - p) : strlen(p);
        if (len == 2 && p[0] == '.' && p[1] == '.') return 0;
        if (!slash) break;
        p = slash + 1;
    }
    return 1;
}

/* ---------- unzipping ---------- */

/* Copies (or inflates) one file out of the zip. Returns VPK_OK or an error. */
static int extract_one(FILE *zip, long data_offset, int method, uint32_t comp_size,
                       uint32_t size, uint32_t crc, const char *out_path,
                       uint8_t *in_buf, uint8_t *out_buf,
                       uint64_t *done, uint64_t total, VpkProgress progress)
{
    if (fseek(zip, data_offset, SEEK_SET) != 0) return VPK_ERR_NOT_ZIP;
    FILE *out = fopen(out_path, "wb");
    if (!out) return VPK_ERR_WRITE;

    int result = VPK_OK;
    uLong check = crc32(0L, Z_NULL, 0);
    uint32_t written = 0;

    if (method == 0) {                         /* stored */
        uint32_t left = size;
        while (left > 0) {
            size_t want = left < BUF_SIZE ? left : BUF_SIZE;
            if (fread(out_buf, 1, want, zip) != want) { result = VPK_ERR_DATA; break; }
            if (fwrite(out_buf, 1, want, out) != want) { result = VPK_ERR_WRITE; break; }
            check = crc32(check, out_buf, (uInt)want);
            left -= (uint32_t)want;
            written += (uint32_t)want;
            *done += want;
            if (progress) progress(*done, total);
        }
    } else {                                   /* deflate */
        z_stream zs;
        memset(&zs, 0, sizeof(zs));
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) { fclose(out); return VPK_ERR_MEMORY; }
        uint32_t left = comp_size;
        int status = Z_OK;
        while (status != Z_STREAM_END && result == VPK_OK) {
            if (zs.avail_in == 0) {
                if (left == 0) { result = VPK_ERR_DATA; break; }
                size_t want = left < BUF_SIZE ? left : BUF_SIZE;
                if (fread(in_buf, 1, want, zip) != want) { result = VPK_ERR_DATA; break; }
                left -= (uint32_t)want;
                zs.next_in = in_buf;
                zs.avail_in = (uInt)want;
            }
            zs.next_out = out_buf;
            zs.avail_out = BUF_SIZE;
            status = inflate(&zs, Z_NO_FLUSH);
            if (status != Z_OK && status != Z_STREAM_END) { result = VPK_ERR_DATA; break; }
            size_t got = BUF_SIZE - zs.avail_out;
            if (got > 0) {
                if (fwrite(out_buf, 1, got, out) != got) { result = VPK_ERR_WRITE; break; }
                check = crc32(check, out_buf, (uInt)got);
                written += (uint32_t)got;
                *done += got;
                if (progress) progress(*done, total);
            }
        }
        inflateEnd(&zs);
    }

    if (fclose(out) != 0 && result == VPK_OK) result = VPK_ERR_WRITE;
    if (result == VPK_OK && (written != size || check != crc)) result = VPK_ERR_DATA;
    return result;
}

int vpk_extract(const char *vpk_path, const char *dest_dir, VpkProgress progress)
{
    FILE *zip = fopen(vpk_path, "rb");
    if (!zip) return VPK_ERR_OPEN;

    int result = VPK_OK;
    uint8_t *cd = NULL, *in_buf = NULL, *out_buf = NULL;

    /* Find the "end of central directory" record near the end of the file. */
    if (fseek(zip, 0, SEEK_END) != 0) { fclose(zip); return VPK_ERR_NOT_ZIP; }
    long file_size = ftell(zip);
    long tail = file_size < 22 + 65535 ? file_size : 22 + 65535;
    uint8_t *end_buf = (uint8_t *)malloc((size_t)tail);
    if (!end_buf) { fclose(zip); return VPK_ERR_MEMORY; }
    if (tail < 22 || fseek(zip, file_size - tail, SEEK_SET) != 0 ||
        fread(end_buf, 1, (size_t)tail, zip) != (size_t)tail) {
        free(end_buf);
        fclose(zip);
        return VPK_ERR_NOT_ZIP;
    }
    long eocd = -1;
    for (long i = tail - 22; i >= 0; i--)
        if (le32(end_buf + i) == 0x06054b50) { eocd = i; break; }
    if (eocd < 0) { free(end_buf); fclose(zip); return VPK_ERR_NOT_ZIP; }

    uint16_t count = le16(end_buf + eocd + 10);
    uint32_t cd_size = le32(end_buf + eocd + 12);
    uint32_t cd_offset = le32(end_buf + eocd + 16);
    free(end_buf);

    if (cd_offset == 0xFFFFFFFF || (long)cd_offset + (long)cd_size > file_size) {
        fclose(zip);
        return VPK_ERR_NOT_ZIP;    /* zip64 (over 4 GB) isn't supported */
    }

    cd = (uint8_t *)malloc(cd_size ? cd_size : 1);
    in_buf = (uint8_t *)malloc(BUF_SIZE);
    out_buf = (uint8_t *)malloc(BUF_SIZE);
    if (!cd || !in_buf || !out_buf) { result = VPK_ERR_MEMORY; goto done; }
    if (fseek(zip, (long)cd_offset, SEEK_SET) != 0 || fread(cd, 1, cd_size, zip) != cd_size) {
        result = VPK_ERR_NOT_ZIP;
        goto done;
    }

    /* First pass: check every entry and add up the total size. */
    uint64_t total = 0;
    size_t pos = 0;
    for (int i = 0; i < count; i++) {
        if (pos + 46 > cd_size || le32(cd + pos) != 0x02014b50) { result = VPK_ERR_NOT_ZIP; goto done; }
        uint16_t flags = le16(cd + pos + 8), method = le16(cd + pos + 10);
        uint32_t size = le32(cd + pos + 24);
        size_t entry = 46 + (size_t)le16(cd + pos + 28) + le16(cd + pos + 30) + le16(cd + pos + 32);
        if (pos + entry > cd_size) { result = VPK_ERR_NOT_ZIP; goto done; }
        if ((flags & 1) || (method != 0 && method != 8) || size == 0xFFFFFFFF) {
            result = VPK_ERR_NOT_ZIP;           /* encrypted, unusual or zip64 */
            goto done;
        }
        char name[256];
        uint16_t name_len = le16(cd + pos + 28);
        if (name_len >= sizeof(name)) { result = VPK_ERR_BAD_PATH; goto done; }
        memcpy(name, cd + pos + 46, name_len);
        name[name_len] = '\0';
        if (memchr(name, '\0', name_len) || !safe_zip_name(name)) { result = VPK_ERR_BAD_PATH; goto done; }
        total += size;
        pos += entry;
    }

    /* Start from an empty folder. */
    vpk_remove_tree(dest_dir);
    if (mkdir(dest_dir, 0777) != 0 && !is_dir(dest_dir)) { result = VPK_ERR_WRITE; goto done; }

    /* Second pass: write the files. */
    uint64_t done_bytes = 0;
    pos = 0;
    for (int i = 0; i < count && result == VPK_OK; i++) {
        uint16_t method = le16(cd + pos + 10);
        uint32_t crc = le32(cd + pos + 16);
        uint32_t comp_size = le32(cd + pos + 20), size = le32(cd + pos + 24);
        uint16_t name_len = le16(cd + pos + 28);
        uint32_t local = le32(cd + pos + 42);
        char name[256], out_path[512];
        memcpy(name, cd + pos + 46, name_len);
        name[name_len] = '\0';
        pos += 46 + (size_t)name_len + le16(cd + pos + 30) + le16(cd + pos + 32);

        snprintf(out_path, sizeof(out_path), "%s/%s", dest_dir, name);
        if (name[name_len - 1] == '/') {        /* a folder */
            make_parent_dirs(out_path);
            continue;
        }
        make_parent_dirs(out_path);

        uint8_t lh[30];
        if (fseek(zip, (long)local, SEEK_SET) != 0 || fread(lh, 1, 30, zip) != 30 ||
            le32(lh) != 0x04034b50) {
            result = VPK_ERR_NOT_ZIP;
            break;
        }
        long data_offset = (long)local + 30 + le16(lh + 26) + le16(lh + 28);
        result = extract_one(zip, data_offset, method, comp_size, size, crc, out_path,
                             in_buf, out_buf, &done_bytes, total, progress);
    }

done:
    free(cd);
    free(in_buf);
    free(out_buf);
    fclose(zip);
    return result;
}

/* ---------- reading param.sfo ---------- */

static void sfo_string(const uint8_t *buf, size_t len, const char *key, char *out, size_t out_size)
{
    out[0] = '\0';
    if (len < 20 || memcmp(buf, "\0PSF", 4) != 0) return;
    uint32_t key_ofs = le32(buf + 8), val_ofs = le32(buf + 12), count = le32(buf + 16);
    for (uint32_t i = 0; i < count; i++) {
        size_t e = 20 + (size_t)i * 16;
        if (e + 16 > len) return;
        size_t name = (size_t)key_ofs + le16(buf + e);
        size_t value = (size_t)val_ofs + le32(buf + e + 12);
        uint32_t value_len = le32(buf + e + 4);
        if (name >= len || value >= len) continue;
        if (strncmp((const char *)buf + name, key, len - name) != 0) continue;
        size_t n = value_len;
        if (n > len - value) n = len - value;
        if (n >= out_size) n = out_size - 1;
        memcpy(out, buf + value, n);
        out[n] = '\0';
        return;
    }
}

int vpk_read_sfo(const char *sfo_path, VpkInfo *info)
{
    FILE *f = fopen(sfo_path, "rb");
    if (!f) return VPK_ERR_NO_SFO;
    uint8_t buf[16 * 1024];
    size_t len = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    if (len < 20 || memcmp(buf, "\0PSF", 4) != 0) return VPK_ERR_NO_SFO;

    sfo_string(buf, len, "TITLE_ID", info->title_id, sizeof(info->title_id));
    sfo_string(buf, len, "CONTENT_ID", info->content_id, sizeof(info->content_id));
    sfo_string(buf, len, "TITLE", info->title, sizeof(info->title));

    if (strlen(info->title_id) != 9) return VPK_ERR_TITLE_ID;
    for (int i = 0; i < 9; i++) {
        char c = info->title_id[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return VPK_ERR_TITLE_ID;
    }
    if (!info->title[0]) snprintf(info->title, sizeof(info->title), "%s", info->title_id);
    return VPK_OK;
}

/* ---------- head.bin ---------- */

/* The keyed hash the Vita checks in a package header (same as VitaShell's). */
static void fpkg_hmac(const uint8_t *data, uint32_t len, uint8_t hmac[16])
{
    Sha1 ctx;
    uint8_t sha[20], buf[64];

    sha1_init(&ctx);
    sha1_update(&ctx, data, len);
    sha1_final(&ctx, sha);

    memset(buf, 0, sizeof(buf));
    memcpy(&buf[0], &sha[4], 8);
    memcpy(&buf[8], &sha[4], 8);
    memcpy(&buf[16], &sha[12], 4);
    buf[20] = sha[16];
    buf[21] = sha[1];
    buf[22] = sha[2];
    buf[23] = sha[3];
    memcpy(&buf[24], &buf[16], 8);

    sha1_init(&ctx);
    sha1_update(&ctx, buf, sizeof(buf));
    sha1_final(&ctx, sha);
    memcpy(hmac, sha, 16);
}

int vpk_make_head_bin(const char *app_dir, const VpkInfo *info)
{
    const size_t size = sizeof(HEAD_BIN_TEMPLATE);
    uint8_t *head = (uint8_t *)malloc(size);
    if (!head) return VPK_ERR_MEMORY;
    memcpy(head, HEAD_BIN_TEMPLATE, size);

    char content_id[48];
    if (info->content_id[0])
        snprintf(content_id, sizeof(content_id), "%s", info->content_id);
    else
        snprintf(content_id, sizeof(content_id), "EP9000-%s_00-0000000000000000", info->title_id);
    memset(&head[0x30], 0, 48);
    memcpy(&head[0x30], content_id, strlen(content_id));

    uint8_t hmac[16];
    uint32_t len, off, out;

    len = be32(&head[0xD0]);                       /* header */
    if (len + 16 > size) { free(head); return VPK_ERR_DATA; }
    fpkg_hmac(head, len, hmac);
    memcpy(&head[len], hmac, 16);

    off = be32(&head[0x08]);                       /* package info */
    len = be32(&head[0x10]);
    out = be32(&head[0xD4]);
    if (len < 64 || off + len > size || out + 16 > size) { free(head); return VPK_ERR_DATA; }
    fpkg_hmac(&head[off], len - 64, hmac);
    memcpy(&head[out], hmac, 16);

    len = be32(&head[0xE8]);                       /* everything */
    if (len + 16 > size) { free(head); return VPK_ERR_DATA; }
    fpkg_hmac(head, len, hmac);
    memcpy(&head[len], hmac, 16);

    char path[512];
    snprintf(path, sizeof(path), "%s/sce_sys/package", app_dir);
    mkdir(path, 0777);
    snprintf(path, sizeof(path), "%s/sce_sys/package/head.bin", app_dir);
    FILE *f = fopen(path, "wb");
    int ok = f && fwrite(head, 1, size, f) == size;
    if (f && fclose(f) != 0) ok = 0;
    free(head);
    return ok ? VPK_OK : VPK_ERR_WRITE;
}

/* ---------- asking the Vita to install the folder ---------- */

#ifdef __vita__
static int load_paf(void)
{
    static uint32_t argp[] = { 0x180000, 0xFFFFFFFF, 0xFFFFFFFF, 1, 0xFFFFFFFF, 0xFFFFFFFF };
    int result = -1;
    SceSysmoduleOpt opt;
    opt.flags = sizeof(opt);
    opt.result = &result;
    opt.unused[0] = -1;
    opt.unused[1] = -1;
    return sceSysmoduleLoadModuleInternalWithArg(SCE_SYSMODULE_INTERNAL_PAF, sizeof(argp), argp, &opt);
}

static void unload_paf(void)
{
    SceSysmoduleOpt opt;
    memset(&opt, 0, sizeof(opt));
    sceSysmoduleUnloadModuleInternalWithArg(SCE_SYSMODULE_INTERNAL_PAF, 0, NULL, &opt);
}

static int promote(const char *app_dir)
{
    int res = load_paf();
    if (res < 0) return res;
    res = sceSysmoduleLoadModuleInternal(SCE_SYSMODULE_INTERNAL_PROMOTER_UTIL);
    if (res >= 0) {
        res = scePromoterUtilityInit();
        if (res >= 0) {
            res = scePromoterUtilityPromotePkgWithRif(app_dir, 1);
            scePromoterUtilityExit();
        }
        sceSysmoduleUnloadModuleInternal(SCE_SYSMODULE_INTERNAL_PROMOTER_UTIL);
    }
    unload_paf();
    return res;
}
#else
/* On a computer there's nothing to install into; the tests check the folder. */
static int promote(const char *app_dir)
{
    (void)app_dir;
    return 0;
}
#endif

/* ---------- the whole thing ---------- */

static int install_steps(const char *vpk_path, const char *work_dir, const char *own_title_id,
                         VpkProgress progress, VpkInfo *info);

/*
 * Only one install at a time: the web server and the GitHub updater both
 * install, and they share the same work folder.
 */
static volatile int g_install_busy = 0;

int vpk_install(const char *vpk_path, const char *work_dir, const char *own_title_id,
                VpkProgress progress, VpkInfo *info)
{
    if (__sync_lock_test_and_set(&g_install_busy, 1)) {
        memset(info, 0, sizeof(*info));
        return VPK_ERR_BUSY;
    }
    int res = install_steps(vpk_path, work_dir, own_title_id, progress, info);
    __sync_lock_release(&g_install_busy);
    return res;
}

static int install_steps(const char *vpk_path, const char *work_dir, const char *own_title_id,
                         VpkProgress progress, VpkInfo *info)
{
    memset(info, 0, sizeof(*info));

    int res = vpk_extract(vpk_path, work_dir, progress);
    if (res != VPK_OK) goto fail;

    char sfo[512];
    snprintf(sfo, sizeof(sfo), "%s/sce_sys/param.sfo", work_dir);
    res = vpk_read_sfo(sfo, info);
    if (res != VPK_OK) goto fail;

    if (own_title_id && strcmp(info->title_id, own_title_id) == 0) { res = VPK_ERR_SELF; goto fail; }

    res = vpk_make_head_bin(work_dir, info);
    if (res != VPK_OK) goto fail;

    int promoted = promote(work_dir);
    if (promoted < 0) {
        info->promoter_result = promoted;
        res = VPK_ERR_PROMOTE;
        goto fail;
    }

#ifdef __vita__
    vpk_remove_tree(work_dir);      /* normally already moved into ux0:app */
#endif
    return VPK_OK;

fail:
    vpk_remove_tree(work_dir);
    return res;
}

const char *vpk_error_text(int code)
{
    switch (code) {
    case VPK_OK:           return "Installed";
    case VPK_ERR_OPEN:     return "couldn't open the .vpk";
    case VPK_ERR_NOT_ZIP:  return "the .vpk is damaged or not a .vpk";
    case VPK_ERR_BAD_PATH: return "the .vpk has unsafe file names";
    case VPK_ERR_WRITE:    return "couldn't write files (memory card full?)";
    case VPK_ERR_DATA:     return "a file inside the .vpk is damaged";
    case VPK_ERR_NO_SFO:   return "it has no sce_sys/param.sfo";
    case VPK_ERR_TITLE_ID: return "its title ID isn't valid";
    case VPK_ERR_SELF:     return "VitaDrop can't replace itself; use VitaShell";
    case VPK_ERR_PROMOTE:  return "the Vita's installer refused it";
    case VPK_ERR_MEMORY:   return "out of memory";
    case VPK_ERR_BUSY:     return "another install is running, try again";
    default:               return "unknown error";
    }
}
