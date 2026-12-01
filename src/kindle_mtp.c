/*
 * kindle-mtp — transferencias MTP rápidas, reanudables e idempotentes.
 *
 * El problema: muchas herramientas abren y cierran una sesión MTP por archivo.
 * En los Kindle eso provoca un reinicio del enlace USB en cada cierre, con
 * desconexiones en cascada que llegan a tumbar el controlador xHCI del PC.
 *
 * La solución aquí:
 *   1. Una sola sesión MTP para toda la operación.
 *   2. Caché de listados por carpeta (evita 2-3 round-trips por archivo).
 *   3. Reintento automático: si el dispositivo desaparece, se espera a que
 *      reaparezca y se retoma donde quedó (los archivos ya enviados se saltan
 *      por nombre + tamaño).
 *   4. Nada se borra salvo con `rm`/`rmfile` o al reemplazar un archivo.
 *
 * Licencia: MIT. Requiere libmtp >= 1.1.0.
 */

#define _FILE_OFFSET_BITS 64
#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>

#include <libmtp.h>

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#define strcasecmp _stricmp
#else
#include <unistd.h>
#include <strings.h>
#endif

#define PROG    "kindle-mtp"
#define VERSION "1.0.0"

/* Códigos de salida */
#define EX_OK        0
#define EX_PARTIAL   1
#define EX_USAGE     2
#define EX_NODEVICE  3
#define EX_TRANSPORT 4

/* ------------------------------------------------------------------ */
/* utilidades                                                          */
/* ------------------------------------------------------------------ */

static void msleep(unsigned ms)
{
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts;
    ts.tv_sec  = ms / 1000u;
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

static void *xmalloc(size_t n)
{
    void *p = malloc(n);
    if (!p) {
        fprintf(stderr, PROG ": out of memory\n");
        exit(EX_PARTIAL);
    }
    return p;
}

static char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = xmalloc(n);
    memcpy(p, s, n);
    return p;
}

static void human(char *buf, size_t n, uint64_t bytes)
{
    static const char *u[] = { "B", "KB", "MB", "GB", "TB" };
    double v = (double)bytes;
    int i = 0;
    while (v >= 1024.0 && i < 4) { v /= 1024.0; i++; }
    snprintf(buf, n, i ? "%.1f %s" : "%.0f %s", v, u[i]);
}

/* Búsqueda de subcadena insensible a mayúsculas (portable). */
static int str_contains_ci(const char *haystack, const char *needle)
{
    if (!needle || !*needle) return 1;
    size_t nlen = strlen(needle);
    for (; *haystack; haystack++) {
        size_t i = 0;
        while (i < nlen && haystack[i] &&
               tolower((unsigned char)haystack[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return 1;
    }
    return 0;
}

static int parse_nonneg_int(const char *s, int *out)
{
    if (!s || !*s) return 0;
    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (errno != 0 || !end || *end != '\0' || v < 0 || v > 1000000L) return 0;
    *out = (int)v;
    return 1;
}

/* Comodines: * ? — insensible a mayúsculas en Windows. */
static int glob_match(const char *pat, const char *str)
{
    while (*pat) {
        if (*pat == '*') {
            while (*pat == '*') pat++;
            if (!*pat) return 1;
            for (;; str++) {
                if (glob_match(pat, str)) return 1;
                if (!*str) return 0;
            }
        } else if (*pat == '?') {
            if (!*str) return 0;
            pat++; str++;
        } else {
            char a = *pat, b = *str;
#ifdef _WIN32
            a = (char)tolower((unsigned char)a);
            b = (char)tolower((unsigned char)b);
#endif
            if (a != b) return 0;
            pat++; str++;
        }
    }
    return *str == '\0';
}

/* ------------------------------------------------------------------ */
/* estructuras                                                         */
/* ------------------------------------------------------------------ */

typedef struct FileEnt {
    char    *name;
    uint32_t id;
    uint64_t size;
    int      is_dir;
} FileEnt;

typedef struct Dir {
    uint32_t       id;
    FileEnt       *ents;
    size_t         n, cap;
    struct Dir    *next;
} Dir;

typedef struct PathEnt {
    char          *path;
    uint32_t       id;
    struct PathEnt *next;
} PathEnt;

typedef struct {
    LIBMTP_mtpdevice_t *dev;
    uint32_t            storage;
    PathEnt            *paths;
    int                 paths_loaded;
    Dir                *dirs;

    /* opciones */
    const char        **excludes;
    int                 n_excludes;
    int                 force;
    int                 dry_run;
    int                 quiet;
    const char         *storage_hint;

    /* estadísticas */
    unsigned long       files, skipped, folders, failed;
    uint64_t            bytes;
} Ctx;

/* ------------------------------------------------------------------ */
/* rutas                                                               */
/* ------------------------------------------------------------------ */

static char *path_join(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    int need = (la > 0 && a[la - 1] != '/'
#ifdef _WIN32
                && a[la - 1] != '\\'
#endif
    );
    char *r = xmalloc(la + lb + 2);
    memcpy(r, a, la);
    if (need) r[la++] = '/';
    memcpy(r + la, b, lb + 1);
    return r;
}

static char *path_parent_local(const char *p)
{
    const char *s = strrchr(p, '/');
#ifdef _WIN32
    const char *bs = strrchr(p, '\\');
    if (bs && (!s || bs > s)) s = bs;
#endif
    if (!s) return NULL;
    if (s == p) return xstrdup("/");
    size_t n = (size_t)(s - p);
    char *r = xmalloc(n + 1);
    memcpy(r, p, n);
    r[n] = '\0';
    return r;
}

static int mk_dir_one(const char *p)
{
#ifdef _WIN32
    return _mkdir(p);
#else
    return mkdir(p, 0755);
#endif
}

static int ensure_local_dir(const char *path)
{
    char *buf = xstrdup(path);
    size_t len = strlen(buf);
    while (len > 1 && (buf[len - 1] == '/'
#ifdef _WIN32
           || buf[len - 1] == '\\'
#endif
    )) {
        buf[--len] = '\0';
    }
    if (len == 0) { free(buf); return 1; }

    struct stat st;
    if (stat(buf, &st) == 0) {
        int isdir = S_ISDIR(st.st_mode);
        if (!isdir) fprintf(stderr, "  ! local path is not a directory: %s\n", buf);
        free(buf);
        return isdir;
    }

    for (size_t i = 1; i < len; i++) {
        if (buf[i] == '/'
#ifdef _WIN32
            || buf[i] == '\\'
#endif
        ) {
            char saved = buf[i];
            buf[i] = '\0';
            if (buf[0] != '\0'
#ifdef _WIN32
                && !(i == 2 && buf[1] == ':')
#endif
            ) {
                if (mk_dir_one(buf) != 0 && errno != EEXIST) {
                    fprintf(stderr, "  ! cannot create local dir %s: %s\n", buf, strerror(errno));
                    free(buf);
                    return 0;
                }
            }
            buf[i] = saved;
        }
    }
    if (mk_dir_one(buf) != 0 && errno != EEXIST) {
        fprintf(stderr, "  ! cannot create local dir %s: %s\n", buf, strerror(errno));
        free(buf);
        return 0;
    }
    free(buf);
    return 1;
}

static char *path_parent(const char *p)
{
    char *r = xstrdup(p);
    char *s = strrchr(r, '/');
    if (!s) { free(r); return xstrdup("/"); }
    if (s == r) { r[1] = '\0'; return r; }
    *s = '\0';
    return r;
}

static const char *path_base(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

/* Copia normalizada: siempre empieza por '/' y sin barras duplicadas. */
static char *path_norm(const char *p)
{
    char *r = xmalloc(strlen(p) + 2);
    size_t n = 0;
    r[n++] = '/';
    for (const char *q = p; *q; q++) {
        if (*q == '/') {
            if (n > 1 && r[n - 1] != '/') r[n++] = '/';
        } else {
            r[n++] = *q;
        }
    }
    while (n > 1 && r[n - 1] == '/') n--;
    r[n] = '\0';
    return r;
}

/* ------------------------------------------------------------------ */
/* caché de carpetas                                                   */
/* ------------------------------------------------------------------ */

static Dir *dir_get(Ctx *ctx, uint32_t id)
{
    for (Dir *d = ctx->dirs; d; d = d->next)
        if (d->id == id) return d;

    Dir *d = xmalloc(sizeof *d);
    memset(d, 0, sizeof *d);
    d->id = id;

    LIBMTP_file_t *items = LIBMTP_Get_Files_And_Folders(ctx->dev, ctx->storage, id);
    for (LIBMTP_file_t *it = items; it; it = it->next) {
        if (d->n == d->cap) {
            d->cap = d->cap ? d->cap * 2 : 64;
            d->ents = realloc(d->ents, d->cap * sizeof *d->ents);
            if (!d->ents) { fprintf(stderr, PROG ": out of memory\n"); exit(EX_PARTIAL); }
        }
        FileEnt *e = &d->ents[d->n++];
        e->name   = xstrdup(it->filename ? it->filename : "(sin nombre)");
        e->id     = it->item_id;
        e->size   = (uint64_t)it->filesize;
        e->is_dir = (it->filetype == LIBMTP_FILETYPE_FOLDER);
    }
    if (items) LIBMTP_destroy_file_t(items);

    d->next = ctx->dirs;
    ctx->dirs = d;
    return d;
}

static void dir_drop(Ctx *ctx, uint32_t id)
{
    for (Dir **pp = &ctx->dirs; *pp; ) {
        Dir *d = *pp;
        if (d->id == id) {
            *pp = d->next;
            for (size_t i = 0; i < d->n; i++) free(d->ents[i].name);
            free(d->ents);
            free(d);
            return;
        }
        pp = &d->next;
    }
}

static FileEnt *dir_find(Dir *d, const char *name)
{
    for (size_t i = 0; i < d->n; i++)
        if (!strcmp(d->ents[i].name, name)) return &d->ents[i];
    return NULL;
}

static void dir_add(Dir *d, const char *name, uint32_t id, uint64_t size, int is_dir)
{
    if (d->n == d->cap) {
        d->cap = d->cap ? d->cap * 2 : 64;
        d->ents = realloc(d->ents, d->cap * sizeof *d->ents);
        if (!d->ents) { fprintf(stderr, PROG ": out of memory\n"); exit(EX_PARTIAL); }
    }
    FileEnt *e = &d->ents[d->n++];
    e->name   = xstrdup(name);
    e->id     = id;
    e->size   = size;
    e->is_dir = is_dir;
}

static void dir_del(Dir *d, const char *name)
{
    for (size_t i = 0; i < d->n; i++) {
        if (!strcmp(d->ents[i].name, name)) {
            free(d->ents[i].name);
            d->ents[i] = d->ents[d->n - 1];
            d->n--;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* caché de rutas -> folder id                                         */
/* ------------------------------------------------------------------ */

static void build_paths(Ctx *ctx, LIBMTP_folder_t *f, const char *prefix)
{
    for (; f; f = f->sibling) {
        size_t n = strlen(prefix) + strlen(f->name) + 2;
        char *p = xmalloc(n);
        snprintf(p, n, "%s/%s", prefix, f->name);

        PathEnt *pe = xmalloc(sizeof *pe);
        pe->path = p;
        pe->id   = f->folder_id;
        pe->next = ctx->paths;
        ctx->paths = pe;

        if (f->child) build_paths(ctx, f->child, p);
    }
}

static int load_paths(Ctx *ctx)
{
    if (ctx->paths_loaded) return 1;
    LIBMTP_folder_t *list = LIBMTP_Get_Folder_List_For_Storage(ctx->dev, ctx->storage);
    if (!list) {
        if (LIBMTP_Get_Errorstack(ctx->dev)) {
            LIBMTP_Dump_Errorstack(ctx->dev);
            LIBMTP_Clear_Errorstack(ctx->dev);
            return 0;
        }
        /* Almacenamiento válido pero sin carpetas aún. */
        ctx->paths_loaded = 1;
        return 1;
    }
    build_paths(ctx, list, "");
    LIBMTP_destroy_folder_t(list);
    ctx->paths_loaded = 1;
    return 1;
}

static uint32_t find_path(Ctx *ctx, const char *path)
{
    if (!path || !path[0] || !strcmp(path, "/")) return 0;
    if (!load_paths(ctx)) return 0;
    for (PathEnt *p = ctx->paths; p; p = p->next)
        if (!strcmp(p->path, path)) return p->id;
    return 0;
}

static void add_path(Ctx *ctx, const char *path, uint32_t id)
{
    PathEnt *pe = xmalloc(sizeof *pe);
    pe->path = xstrdup(path);
    pe->id   = id;
    pe->next = ctx->paths;
    ctx->paths = pe;
}

static void reset_cache(Ctx *ctx)
{
    while (ctx->dirs) {
        Dir *d = ctx->dirs;
        ctx->dirs = d->next;
        for (size_t i = 0; i < d->n; i++) free(d->ents[i].name);
        free(d->ents);
        free(d);
    }
    while (ctx->paths) {
        PathEnt *p = ctx->paths;
        ctx->paths = p->next;
        free(p->path);
        free(p);
    }
    ctx->paths_loaded = 0;
}

/* ------------------------------------------------------------------ */
/* dispositivo                                                         */
/* ------------------------------------------------------------------ */

static LIBMTP_mtpdevice_t *open_device(int wait_secs, int verbose)
{
    const int step_ms = 2000;
    int waited = 0;
    for (;;) {
        LIBMTP_mtpdevice_t *dev = LIBMTP_Get_First_Device();
        if (dev) { dev->cached = 0; return dev; }

        if (waited >= wait_secs * 1000) return NULL;
        if (verbose && waited == 0)
            fprintf(stderr, "  waiting for an MTP device (up to %d s)...\n", wait_secs);
        msleep(step_ms);
        waited += step_ms;
        if (verbose && waited % 10000 == 0)
            fprintf(stderr, "  ... %d s\n", waited / 1000);
    }
}

static int pick_storage(Ctx *ctx)
{
    if (LIBMTP_Get_Storage(ctx->dev, LIBMTP_STORAGE_SORTBY_NOTSORTED) != 0) {
        fprintf(stderr, PROG ": could not read storage\n");
        return 0;
    }
    LIBMTP_devicestorage_t *best = NULL;
    for (LIBMTP_devicestorage_t *s = ctx->dev->storage; s; s = s->next) {
        if (ctx->storage_hint) {
            if (s->StorageDescription && str_contains_ci(s->StorageDescription, ctx->storage_hint)) {
                best = s;
                break;
            }
        } else if (!best || s->MaxCapacity > best->MaxCapacity) {
            best = s;
        }
    }
    if (!best) {
        if (ctx->storage_hint)
            fprintf(stderr, PROG ": no storage matching '%s'\n", ctx->storage_hint);
        else
            fprintf(stderr, PROG ": no usable storage\n");
        return 0;
    }
    ctx->storage = best->id;
    return 1;
}

static int device_alive(Ctx *ctx)
{
    return LIBMTP_Get_Storage(ctx->dev, LIBMTP_STORAGE_SORTBY_NOTSORTED) == 0;
}

/* ------------------------------------------------------------------ */
/* carpetas remotas                                                    */
/* ------------------------------------------------------------------ */

/* Devuelve el folder_id de `path` (0 = raíz). *ok indica si se resolvió. */
static uint32_t ensure_dir(Ctx *ctx, const char *path, int *ok)
{
    *ok = 1;
    if (!path || !path[0] || !strcmp(path, "/")) return 0;
    if (!load_paths(ctx)) { *ok = 0; return 0; }

    char  comp[512];
    char *buf = xmalloc(strlen(path) + 2);
    size_t len = 0;
    uint32_t parent = 0;
    const char *p = path;

    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != '/') p++;
        size_t clen = (size_t)(p - start);
        if (clen >= sizeof comp) {
            fprintf(stderr, PROG ": path component too long\n");
            free(buf); *ok = 0; return 0;
        }
        memcpy(comp, start, clen);
        comp[clen] = '\0';
        buf[len++] = '/';
        memcpy(buf + len, comp, clen + 1);
        len += clen;

        uint32_t cur = find_path(ctx, buf);
        if (!cur) {
            if (ctx->dry_run) { free(buf); *ok = 0; return 0; }
            cur = LIBMTP_Create_Folder(ctx->dev, comp, parent, ctx->storage);
            if (!cur) {
                fprintf(stderr, "  ! could not create folder %s\n", buf);
                LIBMTP_Dump_Errorstack(ctx->dev);
                LIBMTP_Clear_Errorstack(ctx->dev);
                free(buf); *ok = 0; return 0;
            }
            add_path(ctx, buf, cur);
            /* re-listar el padre para no duplicar entradas en la caché */
            dir_drop(ctx, parent);
            dir_get(ctx, parent);
            ctx->folders++;
            if (!ctx->quiet) fprintf(stderr, "  + folder %s\n", buf);
        }
        parent = cur;
    }
    free(buf);
    return parent;
}

/* ------------------------------------------------------------------ */
/* exclusiones                                                         */
/* ------------------------------------------------------------------ */

static int excluded(Ctx *ctx, const char *path, const char *base)
{
    char *norm = NULL;
    if (strchr(path, '\\')) {
        norm = xstrdup(path);
        for (char *p = norm; *p; p++)
            if (*p == '\\') *p = '/';
    }
    const char *p = norm ? norm : path;
    int hit = 0;
    for (int i = 0; i < ctx->n_excludes; i++) {
        const char *pat = ctx->excludes[i];
        if (glob_match(pat, base) || glob_match(pat, p)) {
            hit = 1;
            break;
        }
    }
    free(norm);
    return hit;
}

static LIBMTP_filetype_t filetype_of(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot) return LIBMTP_FILETYPE_UNKNOWN;
    dot++;
    if (!strcasecmp(dot, "png"))                        return LIBMTP_FILETYPE_PNG;
    if (!strcasecmp(dot, "jpg") || !strcasecmp(dot, "jpeg")) return LIBMTP_FILETYPE_JPEG;
    if (!strcasecmp(dot, "gif"))                        return LIBMTP_FILETYPE_GIF;
    if (!strcasecmp(dot, "txt") || !strcasecmp(dot, "md"))   return LIBMTP_FILETYPE_TEXT;
    if (!strcasecmp(dot, "mp3"))                        return LIBMTP_FILETYPE_MP3;
    if (!strcasecmp(dot, "mp4"))                        return LIBMTP_FILETYPE_MP4;
    if (!strcasecmp(dot, "pdf"))                        return LIBMTP_FILETYPE_UNKNOWN;
    return LIBMTP_FILETYPE_UNKNOWN;
}

/* ------------------------------------------------------------------ */
/* operaciones                                                         */
/* ------------------------------------------------------------------ */

static int delete_entry(Ctx *ctx, uint32_t parent, const char *name, FileEnt *e)
{
    uint32_t id = e ? e->id : 0;
    if (!id) {
        /* sin id en caché: re-listar una vez */
        dir_drop(ctx, parent);
        Dir *d = dir_get(ctx, parent);
        FileEnt *f = dir_find(d, name);
        if (!f) return 1;
        id = f->id;
    }
    if (LIBMTP_Delete_Object(ctx->dev, id) != 0) {
        fprintf(stderr, "  ! could not delete %s\n", name);
        LIBMTP_Clear_Errorstack(ctx->dev);
        return 0;
    }
    dir_del(dir_get(ctx, parent), name);
    return 1;
}

static void send_one(Ctx *ctx, const char *local, const char *remote)
{
    struct stat st;
    if (stat(local, &st) != 0) {
        fprintf(stderr, "  ! cannot read %s: %s\n", local, strerror(errno));
        ctx->failed++;
        return;
    }
    if (!S_ISREG(st.st_mode)) return;

    char *dirp = path_parent(remote);
    const char *base = path_base(remote);

    int ok = 1;
    uint32_t parent = 0;
    if (ctx->dry_run) {
        parent = find_path(ctx, dirp);
        if (!parent && strcmp(dirp, "/")) {
            printf("  + [dry-run] would create %s and send %s\n", dirp, base);
            ctx->files++;
            ctx->bytes += (uint64_t)st.st_size;
            free(dirp);
            return;
        }
    } else {
        parent = ensure_dir(ctx, dirp, &ok);
        if (!ok) { ctx->failed++; free(dirp); return; }
    }

    Dir *d = dir_get(ctx, parent);
    FileEnt *e = dir_find(d, base);

    if (e && e->is_dir) {
        fprintf(stderr, "  ! remote path is a folder: %s\n", remote);
        ctx->failed++;
        free(dirp);
        return;
    }

    if (e && e->size == (uint64_t)st.st_size && !ctx->force) {
        ctx->skipped++;
        if (!ctx->quiet && (ctx->skipped <= 3 || ctx->skipped % 50 == 0))
            fprintf(stderr, "  = already there: %s\n", base);
        free(dirp);
        return;
    }

    if (ctx->dry_run) {
        printf("  > would send %s (%llu B)\n", remote, (unsigned long long)st.st_size);
        ctx->files++;
        ctx->bytes += (uint64_t)st.st_size;
        free(dirp);
        return;
    }

    if (e && !delete_entry(ctx, parent, base, e)) { ctx->failed++; free(dirp); return; }

    LIBMTP_file_t *f = LIBMTP_new_file_t();
    f->filesize   = st.st_size;
    f->filetype   = filetype_of(base);
    f->parent_id  = parent;
    f->storage_id = ctx->storage;
    f->filename   = xstrdup(base);

    int rc = LIBMTP_Send_File_From_File(ctx->dev, local, f, NULL, NULL);
    if (rc != 0) {
        fprintf(stderr, "  ! failed sending %s\n", local);
        LIBMTP_Dump_Errorstack(ctx->dev);
        LIBMTP_Clear_Errorstack(ctx->dev);
        ctx->failed++;
    } else {
        uint32_t newid = f->item_id;
        ctx->files++;
        ctx->bytes += (uint64_t)st.st_size;
        dir_add(d, base, newid, (uint64_t)st.st_size, 0);
        if (!ctx->quiet && (ctx->files <= 3 || ctx->files % 25 == 0)) {
            char h[32];
            human(h, sizeof h, ctx->bytes);
            fprintf(stderr, "  [%lu files, %s]\n", ctx->files, h);
        }
    }
    LIBMTP_destroy_file_t(f);
    free(dirp);
}

static void send_tree(Ctx *ctx, const char *local, const char *remote)
{
    struct stat st;
    if (stat(local, &st) != 0) {
        fprintf(stderr, "  ! cannot read %s: %s\n", local, strerror(errno));
        ctx->failed++;
        return;
    }
    if (S_ISREG(st.st_mode)) { send_one(ctx, local, remote); return; }
    if (!S_ISDIR(st.st_mode)) return;

    if (!ctx->dry_run) {
        int ok = 1;
        (void)ensure_dir(ctx, remote, &ok);
        if (!ok) { ctx->failed++; return; }
    }

    DIR *d = opendir(local);
    if (!d) {
        fprintf(stderr, "  ! cannot open %s: %s\n", local, strerror(errno));
        ctx->failed++;
        return;
    }
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char *l = path_join(local, de->d_name);
        char *r = path_join(remote, de->d_name);
        if (!excluded(ctx, l, de->d_name)) send_tree(ctx, l, r);
        free(l);
        free(r);
    }
    closedir(d);
}

static int rm_recursive(Ctx *ctx, uint32_t folder_id, int is_root)
{
    LIBMTP_file_t *items = LIBMTP_Get_Files_And_Folders(ctx->dev, ctx->storage, folder_id);
    LIBMTP_file_t *it = items;
    while (it) {
        LIBMTP_file_t *next = it->next;
        if (it->filetype == LIBMTP_FILETYPE_FOLDER) {
            rm_recursive(ctx, it->item_id, 0);
        } else if (ctx->dry_run) {
            printf("  - [dry-run] would delete %s\n", it->filename);
        } else if (LIBMTP_Delete_Object(ctx->dev, it->item_id) != 0) {
            fprintf(stderr, "  ! could not delete %s\n", it->filename);
            ctx->failed++;
        } else {
            ctx->files++;
        }
        it = next;
    }
    if (items) LIBMTP_destroy_file_t(items);
    if (!is_root) {
        if (ctx->dry_run) {
            printf("  - [dry-run] would delete folder (id %u)\n", folder_id);
        } else if (LIBMTP_Delete_Object(ctx->dev, folder_id) != 0) {
            fprintf(stderr, "  ! could not delete folder %u\n", folder_id);
            ctx->failed++;
        } else {
            ctx->folders++;
        }
    }
    dir_drop(ctx, folder_id);
    return 0;
}

static void list_dir(Ctx *ctx, uint32_t id, int depth, int recursive)
{
    Dir *d = dir_get(ctx, id);
    for (size_t i = 0; i < d->n; i++) {
        FileEnt *e = &d->ents[i];
        if (e->is_dir) {
            printf("%*s%s/\n", depth * 2, "", e->name);
            if (recursive) {
                /* recargar: dir_get del hijo */
                list_dir(ctx, e->id, depth + 1, recursive);
            }
        } else {
            char h[32];
            human(h, sizeof h, e->size);
            printf("%*s%s  (%s)\n", depth * 2, "", e->name, h);
        }
    }
}

static void totals(Ctx *ctx, uint32_t id, unsigned long *nf, unsigned long long *nb)
{
    Dir *d = dir_get(ctx, id);
    for (size_t i = 0; i < d->n; i++) {
        if (d->ents[i].is_dir) totals(ctx, d->ents[i].id, nf, nb);
        else { (*nf)++; *nb += d->ents[i].size; }
    }
}

static void get_one_ent(Ctx *ctx, const FileEnt *e, const char *remote, const char *local)
{
    if (ctx->dry_run) {
        printf("  < [dry-run] would get %s -> %s (%llu B)\n",
               remote, local, (unsigned long long)e->size);
        ctx->files++;
        ctx->bytes += e->size;
        return;
    }
    struct stat st;
    if (!ctx->force && stat(local, &st) == 0 && S_ISREG(st.st_mode) &&
        (uint64_t)st.st_size == e->size) {
        ctx->skipped++;
        if (!ctx->quiet && (ctx->skipped <= 3 || ctx->skipped % 50 == 0))
            fprintf(stderr, "  = already local: %s\n", local);
        return;
    }
    char *lparent = path_parent_local(local);
    if (lparent) {
        int ok = ensure_local_dir(lparent);
        free(lparent);
        if (!ok) { ctx->failed++; return; }
    }
    if (LIBMTP_Get_File_To_File(ctx->dev, e->id, local, NULL, NULL) != 0) {
        fprintf(stderr, "  ! failed downloading %s\n", remote);
        LIBMTP_Dump_Errorstack(ctx->dev);
        LIBMTP_Clear_Errorstack(ctx->dev);
        ctx->failed++;
    } else {
        ctx->files++;
        ctx->bytes += e->size;
        if (!ctx->quiet) fprintf(stderr, "  < %s -> %s\n", remote, local);
    }
}

static void get_tree(Ctx *ctx, uint32_t folder_id, const char *remote, const char *local)
{
    if (ctx->dry_run) {
        printf("  + [dry-run] would create local dir %s\n", local);
    } else {
        if (!ensure_local_dir(local)) { ctx->failed++; return; }
        ctx->folders++;
    }
    Dir *d = dir_get(ctx, folder_id);
    for (size_t i = 0; i < d->n; i++) {
        FileEnt *e = &d->ents[i];
        char *r = path_join(remote, e->name);
        char *l = path_join(local, e->name);
        if (!excluded(ctx, r, e->name)) {
            if (e->is_dir) get_tree(ctx, e->id, r, l);
            else get_one_ent(ctx, e, r, l);
        }
        free(r);
        free(l);
    }
}

static void get_path(Ctx *ctx, const char *remote, const char *local)
{
    char *norm = path_norm(remote);
    uint32_t folder_id = find_path(ctx, norm);
    if (folder_id || !strcmp(norm, "/")) {
        get_tree(ctx, folder_id, norm, local);
        free(norm);
        return;
    }

    char *dirp = path_parent(norm);
    const char *base = path_base(norm);
    uint32_t parent = find_path(ctx, dirp);
    if (!parent && strcmp(dirp, "/")) {
        fprintf(stderr, "  ! no such path: %s\n", dirp);
        ctx->failed++;
        free(norm); free(dirp);
        return;
    }
    Dir *d = dir_get(ctx, parent);
    FileEnt *e = dir_find(d, base);
    if (!e) {
        fprintf(stderr, "  ! no such path: %s\n", norm);
        ctx->failed++;
    } else if (e->is_dir) {
        get_tree(ctx, e->id, norm, local);
    } else {
        get_one_ent(ctx, e, norm, local);
    }
    free(norm);
    free(dirp);
}

static void info(Ctx *ctx)
{
    char *m = LIBMTP_Get_Modelname(ctx->dev);
    char *f = LIBMTP_Get_Friendlyname(ctx->dev);
    char *s = LIBMTP_Get_Serialnumber(ctx->dev);
    char *v = LIBMTP_Get_Deviceversion(ctx->dev);
    printf("Model:         %s\n", m ? m : "?");
    printf("Name:          %s\n", f ? f : "?");
    printf("Serial:        %s\n", s ? s : "?");
    printf("Firmware/MTP:  %s\n", v ? v : "?");
    printf("Storage:\n");
    for (LIBMTP_devicestorage_t *st = ctx->dev->storage; st; st = st->next) {
        char tot[32], fre[32];
        human(tot, sizeof tot, (uint64_t)st->MaxCapacity);
        human(fre, sizeof fre, (uint64_t)st->FreeSpaceInBytes);
        printf("  [%u] %-24s %s libres de %s%s\n", st->id,
               st->StorageDescription ? st->StorageDescription : "?",
               fre, tot, st->id == ctx->storage ? "  <- in use" : "");
    }
    free(m); free(f); free(s); free(v);
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static void usage(FILE *o)
{
    fprintf(o,
"kindle-mtp " VERSION " — transferencias MTP rápidas y reanudables\n"
"\n"
"Uso:\n"
"  kindle-mtp info\n"
"  kindle-mtp ls     <remoto>\n"
"  kindle-mtp tree   <remoto>\n"
"  kindle-mtp send   <local> <remoto> [<local2> <remoto2> ...]\n"
"  kindle-mtp get    <remoto> <local>  [<remoto2> <local2> ...]\n"
"  kindle-mtp rm     <remoto>\n"
"  kindle-mtp rmfile <remoto> [<remoto2> ...]\n"
"\n"
"Opciones:\n"
"  --storage <txt>   filtra el almacenamiento por descripción (def. el mayor)\n"
"  --force           reenvía o descarga aunque el tamaño coincida\n"
"  --dry-run         enseña lo que haría, sin tocar el dispositivo\n"
"  --exclude <glob>  excluye rutas/nombres (repetible, p.ej. --exclude '*.po')\n"
"  --retries <n>     reintentos completos tras una desconexión (def. 2)\n"
"  --wait <seg>      segundos máximos esperando a que el equipo aparezca (def. 90)\n"
"  --quiet           menos ruido\n"
"  --json            resumen final en JSON\n"
"  --version         versión\n"
"  -h, --help        esta ayuda\n"
"\n"
"Códigos de salida: 0 ok, 1 parcial, 2 uso, 3 sin dispositivo, 4 error de transporte\n");
}

static void json_summary(Ctx *ctx, int attempts)
{
    printf("{\"files\":%lu,\"skipped\":%lu,\"folders\":%lu,\"bytes\":%llu,"
           "\"failed\":%lu,\"attempts\":%d}\n",
           ctx->files, ctx->skipped, ctx->folders,
           (unsigned long long)ctx->bytes, ctx->failed, attempts);
}


/* (las funciones de comando van en main, con sus argumentos) */

int main(int argc, char **argv)
{
    Ctx ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.excludes = xmalloc(sizeof(char *) * (size_t)argc);

    int retries = 2, wait_secs = 90, json = 0, end_opts = 0;
    const char *cmd = NULL;
    const char **pos = xmalloc(sizeof(char *) * (size_t)argc);
    int npos = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!end_opts && !strcmp(a, "--")) { end_opts = 1; continue; }
        if (!end_opts && a[0] == '-' && a[1] != '\0') {
            if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
                usage(stdout); free(ctx.excludes); free(pos); return EX_OK;
            }
            if (!strcmp(a, "--version")) {
                printf(PROG " " VERSION "\n"); free(ctx.excludes); free(pos); return EX_OK;
            }
            if (!strcmp(a, "--force"))   { ctx.force = 1; continue; }
            if (!strcmp(a, "--dry-run")) { ctx.dry_run = 1; continue; }
            if (!strcmp(a, "--quiet"))   { ctx.quiet = 1; continue; }
            if (!strcmp(a, "--json"))    { json = 1; continue; }
            if (!strcmp(a, "--storage") || !strcmp(a, "--exclude") ||
                !strcmp(a, "--retries") || !strcmp(a, "--wait")) {
                if (i + 1 >= argc) {
                    fprintf(stderr, PROG ": option %s requires an argument\n", a);
                    free(ctx.excludes); free(pos);
                    return EX_USAGE;
                }
                const char *val = argv[++i];
                if (!strcmp(a, "--storage"))      ctx.storage_hint = val;
                else if (!strcmp(a, "--exclude")) ctx.excludes[ctx.n_excludes++] = val;
                else if (!strcmp(a, "--retries")) {
                    if (!parse_nonneg_int(val, &retries)) {
                        fprintf(stderr, PROG ": invalid --retries '%s'\n", val);
                        free(ctx.excludes); free(pos);
                        return EX_USAGE;
                    }
                } else {
                    if (!parse_nonneg_int(val, &wait_secs)) {
                        fprintf(stderr, PROG ": invalid --wait '%s'\n", val);
                        free(ctx.excludes); free(pos);
                        return EX_USAGE;
                    }
                }
                continue;
            }
            fprintf(stderr, PROG ": unknown option %s\n", a);
            free(ctx.excludes); free(pos);
            return EX_USAGE;
        }
        if (!cmd) cmd = a; else pos[npos++] = a;
    }

    if (!cmd) { usage(stderr); free(ctx.excludes); free(pos); return EX_USAGE; }

    int is_info = !strcmp(cmd, "info");
    int is_ls   = !strcmp(cmd, "ls");
    int is_tree = !strcmp(cmd, "tree");
    int is_send = !strcmp(cmd, "send");
    int is_get  = !strcmp(cmd, "get");
    int is_rm   = !strcmp(cmd, "rm");
    int is_rmf  = !strcmp(cmd, "rmfile");
    int is_pairs = is_send || is_get;

    if (!(is_info || is_ls || is_tree || is_send || is_get || is_rm || is_rmf)) {
        fprintf(stderr, PROG ": unknown command '%s'\n", cmd);
        usage(stderr);
        free(ctx.excludes); free(pos);
        return EX_USAGE;
    }
    if (is_info && npos) {
        fprintf(stderr, PROG ": 'info' takes no arguments\n");
        free(ctx.excludes); free(pos);
        return EX_USAGE;
    }
    if ((is_ls || is_tree || is_rm) && npos != 1) {
        usage(stderr); free(ctx.excludes); free(pos); return EX_USAGE;
    }
    if (is_rmf && npos < 1) {
        usage(stderr); free(ctx.excludes); free(pos); return EX_USAGE;
    }
    if (is_pairs && (npos == 0 || npos % 2 != 0)) {
        usage(stderr); free(ctx.excludes); free(pos); return EX_USAGE;
    }
    if (is_rm) {
        char *p = path_norm(pos[0]);
        int is_root = !strcmp(p, "/");
        free(p);
        if (is_root) {
            fprintf(stderr, PROG ": refusing to delete storage root '/'\n");
            free(ctx.excludes); free(pos);
            return EX_USAGE;
        }
    }

    int attempts = 0, exit_code = EX_OK;

    for (;;) {
        attempts++;
        exit_code = EX_OK;
        ctx.failed = 0;

        ctx.dev = open_device(wait_secs, !ctx.quiet);
        if (!ctx.dev) {
            fprintf(stderr, PROG ": no MTP device found"
                    " (connected and unlocked?)\n");
            reset_cache(&ctx);
            free(ctx.excludes);
            free(pos);
            return EX_NODEVICE;
        }
        reset_cache(&ctx);

        if (!pick_storage(&ctx)) {
            LIBMTP_Release_Device(ctx.dev);
            ctx.dev = NULL;
            reset_cache(&ctx);
            free(ctx.excludes);
            free(pos);
            return EX_TRANSPORT;
        }

        if (is_info) {
            info(&ctx);
        } else if (is_ls) {
            char *p = path_norm(pos[0]);
            uint32_t id = find_path(&ctx, p);
            if (!id && strcmp(p, "/")) {
                fprintf(stderr, PROG ": no such path: %s\n", p);
                exit_code = EX_PARTIAL;
            } else {
                list_dir(&ctx, id, 0, 0);
            }
            free(p);
        } else if (is_tree) {
            char *p = path_norm(pos[0]);
            uint32_t id = find_path(&ctx, p);
            if (!id && strcmp(p, "/")) {
                fprintf(stderr, PROG ": no such path: %s\n", p);
                exit_code = EX_PARTIAL;
            } else {
                unsigned long nf = 0;
                unsigned long long nb = 0;
                printf("%s/\n", p);
                list_dir(&ctx, id, 1, 1);
                totals(&ctx, id, &nf, &nb);
                {
                    char h[32];
                    human(h, sizeof h, nb);
                    printf("\n%lu files, %s\n", nf, h);
                }
            }
            free(p);
        } else if (is_send) {
            for (int i = 0; i < npos; i += 2) {
                char *r = path_norm(pos[i + 1]);
                send_tree(&ctx, pos[i], r);
                free(r);
            }
        } else if (is_get) {
            for (int i = 0; i < npos; i += 2) get_path(&ctx, pos[i], pos[i + 1]);
        } else if (is_rm) {
            char *p = path_norm(pos[0]);
            uint32_t id = find_path(&ctx, p);
            if (!id && strcmp(p, "/")) {
                fprintf(stderr, PROG ": no such path: %s\n", p);
                exit_code = EX_PARTIAL;
            } else {
                rm_recursive(&ctx, id, id == 0);
            }
            free(p);
        } else if (is_rmf) {
            for (int i = 0; i < npos; i++) {
                char *p = path_norm(pos[i]);
                char *dirp = path_parent(p);
                const char *base = path_base(p);
                uint32_t pid = find_path(&ctx, dirp);
                if (!pid && strcmp(dirp, "/")) {
                    fprintf(stderr, "  ! no such path: %s\n", dirp);
                    ctx.failed++;
                } else {
                    Dir *d = dir_get(&ctx, pid);
                    FileEnt *e = dir_find(d, base);
                    if (!e) { fprintf(stderr, "  ! no such path: %s\n", pos[i]); ctx.failed++; }
                    else if (e->is_dir) { fprintf(stderr, "  ! %s is a folder (use rm)\n", pos[i]); ctx.failed++; }
                    else if (!delete_entry(&ctx, pid, base, e)) ctx.failed++;
                    else if (!ctx.quiet) fprintf(stderr, "  - deleted %s\n", pos[i]);
                }
                free(p);
                free(dirp);
            }
        }

        if (ctx.failed) exit_code = EX_PARTIAL;

        int alive = (exit_code == EX_OK) ? 1 : device_alive(&ctx);

        LIBMTP_Release_Device(ctx.dev);
        ctx.dev = NULL;

        if (exit_code == EX_OK) break;
        if (alive || ctx.dry_run || attempts > retries) break;

        fprintf(stderr, "  ... device disconnected; retry %d of %d\n",
                attempts, retries);
        msleep(3000);
    }

    if (json) json_summary(&ctx, attempts);
    else if (!ctx.quiet) {
        char h[32];
        human(h, sizeof h, ctx.bytes);
        fprintf(stderr, "Done: %lu sent/read, %lu already present, %lu folders, "
                        "%lu failed, %s\n",
                ctx.files, ctx.skipped, ctx.folders, ctx.failed, h);
    }

    reset_cache(&ctx);
    free(ctx.excludes);
    free(pos);
    return exit_code;
}
