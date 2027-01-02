/*
 * DriveView 0.8.1 - small X11 directory browser for Atari ASV.
 * ANSI C (C89), Xlib only. No additional graphical toolkit required.
 * Usage: driveview [directory]
 * Default: list mounted filesystems and detected unmounted USB disks.
 * USB discovery uses only the documented ASV ubtool stor query (root).
 * Refresh in Drives view fits the window to the current drive list.
 * USB mount/unmount uses the native ASV pcfs tools and canonical /usbN.
 * Right-click an entry for its actions; desktop icons are reserved.
 * Static beveled toolbar and context menu; no additional toolkit.
 * Independent windows, shared multi-file clipboard, and folder creation.
 * Standard modifier selection; live X modifier fallback for ASV.
 * Select All and Clear Selection menus.
 * Set DRIVEVIEW_DEBUG=1 to trace selection-related X events on stderr.
 * One instance per X display; relaunch opens another Drives window.
 * Directory-path menus: per-window sorting, columns and hidden files.
 * Pending View/Sort settings apply together; confirmed batch deletion.
 * File icons use extension and filesystem metadata; no file is executed.
 * USB presence and mount identity are checked before access.
 * Observed disconnects or identity changes quarantine the mount until unmounted.
 * No system filesystem may be unmounted. Never unplug a mounted disk.
 */

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <grp.h>
#include <time.h>
#include <utime.h>

#ifndef S_ISLNK
#define S_ISLNK(m) (((m) & 0170000) == 0120000)
#endif

#define TOOL_H 32
#define LIST_Y 58
#define ROW_H 22
#define FOOT_H 28
#define BAR_W 19
#define PATH_LEN 1024

#define COL_SIZE 1U
#define COL_TYPE 2U
#define COL_DATE 4U
#define COL_OWNER 8U
#define COL_GROUP 16U
#define COL_PERM 32U
#define N_COLUMNS 6
enum { SORT_NAME, SORT_DATE, SORT_TYPE, SORT_SIZE };
enum { KIND_FOLDER, KIND_ARCHIVE, KIND_PROGRAM, KIND_FILE, KIND_LINK, KIND_SPECIAL };

typedef struct {
    char *name;
    int directory;
    char *detail;
    int usb_id;       /* -1 = ordinary entry */
    int usb_action;   /* 0 = none, 1 = ready/unmounted, 2 = mounted pcfs */
    int usb_blocked;  /* A mounted row can remain selectable for Unmount. */
    /* Snapshot only, never used to authorize copying or mounting. */
    int stat_valid, kind, marked;
    mode_t mode;
    uid_t uid;
    gid_t gid;
    long size;
    time_t modified, changed;
    dev_t device;
    ino_t inode;
} Entry;

typedef struct {
    int present;
    int ready;
    int capacity_known;
    unsigned long mb;
    int dev;
    char signature[512];
} UsbDisk;

typedef struct {
    char *path;
    struct stat identity;
} FileItem;

typedef struct View {
    struct View *next;
    struct stat dir_identity;
    int dir_valid, prompt, prompt_painted;
    Time prompt_time;
    char directory[PATH_LEN], input[PATH_LEN], pending[PATH_LEN];
    struct stat target_identity;
    unsigned long clip_generation;
    int paste_index, paste_done, anchor;
    FileItem *delete_items;
    int delete_count;
    Window v_win;
    int v_width;
    int v_height;
    int v_drive_mode;
    int v_mount_count;
    int v_mount_table_ok;
    int v_rw_pending;
    int v_first;
    int v_chosen;
    int v_last_click;
    Time v_last_time;
    Entry * v_entries;
    int v_count;
    char v_path[PATH_LEN];
    char v_notice[160];
    UsbDisk v_listed_usb[4];
    char v_usb_stamp[4][64];
    int v_menu_count;
    int v_menu_painted;
    int v_menu_target;
    int v_menu_x;
    int v_menu_y;
    int v_menu_w;
    int v_menu_h;
    int v_menu_items[10];
    int menu_row_h, menu_page, menu_grabbed;
    int pending_sort, pending_desc, pending_folders, pending_hidden;
    unsigned int pending_columns;
    int sort_key, descending, folders_first, show_hidden;
    unsigned int columns;
    char v_confirm_label[32];
    int v_dirty;
} View;
static View *views, *active;
static Display *dpy;
static GC gc;
static XFontStruct *font;
static Atom wm_delete;
static Atom instance_atom, open_atom, uid_atom, cardinal_atom;
static Window control_win = None;
static unsigned long black, white, grey, selected, disabled_ink, bevel_dark;
static unsigned long toolbar_ink, path_ink;
static int clip_cut, work_busy, work_cancel, timestamp_warnings;
static time_t work_last;
static int work_full;
static FileItem *clipboard;
static int clip_count;
static char clip_parent[PATH_LEN];
static struct stat clip_parent_identity;
static unsigned long clip_generation;
static Time input_time;
static int debug_events;
static int shift_left,shift_right,ctrl_left,ctrl_right;
typedef struct {
    int tracked, quarantined;
    char signature[512], stamp[64];
} UsbMount;
static UsbMount usb_mounts[4];
static unsigned int usb_invalid;
static int usb_path_ok(const char *p, int writing);
static int usb_path_unit(const char *p);
static int usb_mount_state(int unit, int *rw);
static int usb_mount_info(int unit, int *rw, char *mount_stamp);
static void dismiss_menu(void);
static void clear_delete(void);
static void refresh_drive_views(void);
#define V_win (active->v_win)
#define V_width (active->v_width)
#define V_height (active->v_height)
#define V_drive_mode (active->v_drive_mode)
#define V_mount_count (active->v_mount_count)
#define V_mount_table_ok (active->v_mount_table_ok)
#define V_rw_pending (active->v_rw_pending)
#define V_first (active->v_first)
#define V_chosen (active->v_chosen)
#define V_last_click (active->v_last_click)
#define V_last_time (active->v_last_time)
#define V_entries (active->v_entries)
#define V_count (active->v_count)
#define V_path (active->v_path)
#define V_notice (active->v_notice)
#define V_listed_usb (active->v_listed_usb)
#define V_menu_count (active->v_menu_count)
#define V_menu_painted (active->v_menu_painted)
#define V_menu_target (active->v_menu_target)
#define V_menu_x (active->v_menu_x)
#define V_menu_y (active->v_menu_y)
#define V_menu_w (active->v_menu_w)
#define V_menu_h (active->v_menu_h)
#define V_menu_items (active->v_menu_items)
#define V_confirm_label (active->v_confirm_label)
#define V_dirty (active->v_dirty)

static unsigned long color(const char *name, unsigned long fallback)
{
    XColor exact, screen;
    if (XAllocNamedColor(dpy, DefaultColormap(dpy, DefaultScreen(dpy)),
                         name, &screen, &exact))
        return screen.pixel;
    return fallback;
}

/* Numeric allocation avoids dependence on the server's RGB name database.
 * On an exhausted 8-bit shared palette, borrow only a successfully
 * allocated read-only cell. Never write or install a colormap. */
static int accent_ok(const XColor *c)
{
    int r,g,b;
    r=c->red/257; g=c->green/257; b=c->blue/257;
    return g>=r+8 && b>=r+8 && g>=110 && b>=110 && abs(g-b)<=55;
}
static unsigned long accent_color(const char *what,int r,int g,int b,
                                  unsigned long fallback)
{
    XColor want,c,palette[256];
    Colormap cm;
    Visual *visual;
    unsigned long distance,best,trial;
    int screen,n,i,j,dr,dg,db,chosen;
    const char *method;
    screen=DefaultScreen(dpy);
    cm=DefaultColormap(dpy,screen);
    visual=DefaultVisual(dpy,screen);
    want.red=(unsigned short)(r*257);
    want.green=(unsigned short)(g*257);
    want.blue=(unsigned short)(b*257);
    want.flags=DoRed|DoGreen|DoBlue;
    want.pixel=0;
    c=want; method="numeric";
    if (XAllocColor(dpy,cm,&c)) {
        if (accent_ok(&c)) goto report;
        XFreeColors(dpy,cm,&c.pixel,1,0);
    }
    n=visual ? visual->map_entries : 0;
    if (visual && (visual->class==PseudoColor || visual->class==StaticColor) &&
        n>0 && n<=256) {
        for (i=0;i<n;++i) { palette[i].pixel=(unsigned long)i; palette[i].flags=0; }
        if (XQueryColors(dpy,cm,palette,n)) {
            /* Rank suitable visible colours locally. Bound failed
             * allocation requests on a heavily occupied palette. */
            for (j=0;j<24;++j) {
                best=~0UL; chosen=-1;
                for (i=0;i<n;++i) if (!(palette[i].flags&128) && accent_ok(&palette[i])) {
                    dr=palette[i].red/257-r; dg=palette[i].green/257-g;
                    db=palette[i].blue/257-b;
                    distance=(unsigned long)((long)dr*dr+(long)dg*dg+(long)db*db);
                    if (distance<best) { best=distance; chosen=i; }
                }
                if (chosen<0) break;
                c=palette[chosen]; palette[chosen].flags|=128;
                c.flags=DoRed|DoGreen|DoBlue;
                if (XAllocColor(dpy,cm,&c)) {
                    if (accent_ok(&c)) { method="shared palette"; goto report; }
                    trial=c.pixel; XFreeColors(dpy,cm,&trial,1,0);
                }
            }
        }
    }
    c.pixel=fallback; method="grey fallback";
    if (!XQueryColor(dpy,cm,&c)) c.red=c.green=c.blue=0;
report:
    fprintf(stderr,"DriveView palette %s: %s, pixel %lu, RGB #%02x%02x%02x\n",
            what,method,c.pixel,(unsigned int)(c.red/257),
            (unsigned int)(c.green/257),(unsigned int)(c.blue/257));
    return c.pixel;
}

static void ink(unsigned long pixel)
{
    XSetForeground(dpy, gc, pixel);
}

static void fill(int x, int y, int w, int h, unsigned long pixel)
{
    if (w <= 0 || h <= 0) return;
    ink(pixel);
    XFillRectangle(dpy, V_win, gc, x, y, (unsigned int)w, (unsigned int)h);
}

static void line(int x1, int y1, int x2, int y2)
{
    XDrawLine(dpy, V_win, gc, x1, y1, x2, y2);
}

static void frame(int x, int y, int w, int h)
{
    if (w > 1 && h > 1)
        XDrawRectangle(dpy, V_win, gc, x, y,
                       (unsigned int)(w - 1), (unsigned int)(h - 1));
}

/* Draw a clipped, printable ASCII label (filenames remain unchanged). */
static void label(int x, int y, int available, const char *s)
{
    char buf[PATH_LEN];
    int n, limit, cw;
    unsigned char c;
    cw = font->max_bounds.width;
    if (cw < 1) cw = 6;
    limit = available / cw;
    if (limit < 1) return;
    if (limit >= (int)sizeof(buf)) limit = sizeof(buf) - 1;
    n = 0;
    while (*s && n < limit) {
        c = (unsigned char)*s++;
        buf[n++] = (c >= 32 && c < 127) ? (char)c : '?';
    }
    if (*s && n >= 3) {
        buf[n-3] = '.';
        buf[n-2] = '.';
        buf[n-1] = '.';
    }
    XDrawString(dpy, V_win, gc, x, y, buf, n);
}

/* Raised bevel: two light top/left edges and two darker bottom/right
 * edges. A static appearance, not a toggle or an animated button. */
static void raised_border(int x, int y, int w, int h)
{
    if (w < 4 || h < 4) return;
    ink(white);
    line(x, y, x+w-2, y);
    line(x, y, x, y+h-2);
    line(x+1, y+1, x+w-3, y+1);
    line(x+1, y+1, x+1, y+h-3);
    ink(bevel_dark);
    line(x, y+h-1, x+w-1, y+h-1);
    line(x+w-1, y, x+w-1, y+h-1);
    line(x+1, y+h-2, x+w-2, y+h-2);
    line(x+w-2, y+1, x+w-2, y+h-2);
}

static void button(int x, int w, const char *name)
{
    fill(x, 5, w, 22, grey);
    raised_border(x, 5, w, 22);
    ink(black);
    label(x + 8, 20, w - 16, name);
}

static int list_top(void)
{
    return LIST_Y + (!V_drive_mode && active->columns ? ROW_H : 0);
}
static int rows(void)
{
    int n;
    n = (V_height - list_top() - FOOT_H) / ROW_H;
    return n > 0 ? n : 1;
}

static int max_first(void)
{
    int n;
    n = V_count - rows();
    return n > 0 ? n : 0;
}

static void scroll_to(int n)
{
    if (n < 0) n = 0;
    if (n > max_first()) n = max_first();
    V_first = n;
    V_last_click = -1;
}

static void free_entries(Entry *list, int n)
{
    int i;
    for (i = 0; i < n; ++i) {
        free(list[i].name);
        free(list[i].detail);
    }
    free(list);
}

/* ASCII case-insensitive comparisons (independent of the current locale).
 * Equal folded strings are ordered by their original bytes. */
static int ascii_lower(int c)
{
    return c >= 'A' && c <= 'Z' ? c + ('a'-'A') : c;
}
static int folded_compare(const char *a, const char *b)
{
    int x,y;
    while (*a && *b) {
        x=ascii_lower((unsigned char)*a++);
        y=ascii_lower((unsigned char)*b++);
        if (x != y) return x < y ? -1 : 1;
    }
    return *a ? 1 : *b ? -1 : 0;
}
static int name_compare(const char *a,const char *b)
{
    int n;
    n=folded_compare(a,b);
    if (n) return n;
    n=strcmp(a,b);
    return n < 0 ? -1 : n > 0 ? 1 : 0;
}
static const char *extension(const char *name)
{
    const char *p;
    p=strrchr(name,'.');
    return p && p != name && p[1] ? p+1 : "";
}
static int is_extension(const char *ext,const char **list)
{
    while (*list) {
        if (!folded_compare(ext,*list)) return 1;
        ++list;
    }
    return 0;
}
static int file_kind(const Entry *e,int fat)
{
    static const char *archives[] = {
        "zip","lzh","lha","tar","gz","tgz","z","bz2","xz","7z","rar","arc","arj","zoo","a",NULL
    };
    static const char *programs[] = {
        "prg","tos","ttp","app","acc","gtp","exe","com",NULL
    };
    const char *ext;
    if (e->directory) return KIND_FOLDER;
    if (e->stat_valid && S_ISLNK(e->mode)) return KIND_LINK;
    if (e->stat_valid && !S_ISREG(e->mode)) return KIND_SPECIAL;
    ext=extension(e->name);
    if (is_extension(ext,archives)) return KIND_ARCHIVE;
    if (is_extension(ext,programs)) return KIND_PROGRAM;
    if (!fat && e->stat_valid && (e->mode & 0111)) return KIND_PROGRAM;
    return KIND_FILE;
}
static const char *kind_label(int kind)
{
    switch(kind) {
    case KIND_FOLDER: return "Folder";
    case KIND_ARCHIVE: return "Archive";
    case KIND_PROGRAM: return "Program";
    case KIND_LINK: return "Link";
    case KIND_SPECIAL: return "Special";
    default: return "File";
    }
}
static int compare_entries(const void *a, const void *b)
{
    const Entry *ea, *eb;
    int n,known_a,known_b;
    ea=(const Entry *)a; eb=(const Entry *)b;
    if (active->folders_first && ea->directory != eb->directory)
        return eb->directory - ea->directory;
    n=0;
    if (active->sort_key == SORT_DATE || active->sort_key == SORT_SIZE) {
        /* Unknown metadata always sorts after known metadata. */
        known_a=ea->stat_valid && (active->sort_key!=SORT_SIZE || !ea->directory);
        known_b=eb->stat_valid && (active->sort_key!=SORT_SIZE || !eb->directory);
        if (known_a != known_b) return known_b - known_a;
        if (known_a) {
            if (active->sort_key == SORT_DATE)
                n=ea->modified < eb->modified ? -1 : ea->modified > eb->modified ? 1 : 0;
            else
                n=ea->size < eb->size ? -1 : ea->size > eb->size ? 1 : 0;
        }
    } else if (active->sort_key == SORT_TYPE) {
        n=folded_compare(kind_label(ea->kind),kind_label(eb->kind));
        if (!n) n=folded_compare(extension(ea->name),extension(eb->name));
    }
    if (!n) n=name_compare(ea->name,eb->name);
    return active->descending ? -n : n;
}

/* Paths belong to views. The process never retains a mounted cwd. */
static int join_path(char *out, const char *base, const char *name)
{
    if (strlen(base) + strlen(name) + 2 > PATH_LEN) return 0;
    strcpy(out, base);
    if (strcmp(base, "/")) strcat(out, "/");
    strcat(out, name);
    return 1;
}
static void free_items(FileItem *items,int count)
{
    int i;
    for (i=0;i<count;++i) free(items[i].path);
    free(items);
}
static void clear_clipboard(void)
{
    free_items(clipboard,clip_count);
    clipboard=NULL; clip_count=0; clip_cut=0; ++clip_generation;
}
static int save_item(FileItem *item,const char *path,const struct stat *st)
{
    item->path=(char *)malloc(strlen(path)+1);
    if (!item->path) return 0;
    strcpy(item->path,path);
    item->identity=*st;
    return 1;
}
static int selected_count(void)
{
    int i,n;
    n=0;
    for (i=0;i<V_count;++i) if (V_entries[i].marked) ++n;
    return n;
}
static int selection_eligible(int copying)
{
    int i,n;
    (void)copying;
    if (V_drive_mode) return 0;
    n=0;
    for (i=0;i<V_count;++i) if (V_entries[i].marked) {
        ++n;
        if (!V_entries[i].stat_valid ||
            (!S_ISREG(V_entries[i].mode) &&
             !S_ISDIR(V_entries[i].mode))) return 0;
    }
    return n>0;
}
static int entry_matches(const Entry *e,const struct stat *st)
{
    return e->stat_valid && e->device==st->st_dev &&
        e->inode==st->st_ino && e->mode==st->st_mode &&
        e->modified==st->st_mtime && e->changed==st->st_ctime &&
        e->size==(long)st->st_size;
}
static int same_node(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}
static int same_file(const struct stat *a, const struct stat *b)
{
    return same_node(a,b) && S_ISREG(b->st_mode) &&
           a->st_size == b->st_size && a->st_mtime == b->st_mtime &&
           a->st_ctime == b->st_ctime;
}
static int directory_identity_ok(void)
{
    struct stat now;
    return active->dir_valid &&
        stat(active->directory, &now) == 0 && S_ISDIR(now.st_mode) &&
        same_node(&active->dir_identity, &now);
}
static int directory_ok(void)
{
    return active->dir_valid && usb_path_ok(active->directory,0) &&
        directory_identity_ok();
}
static int canonical_dir(const char *name, char *out, struct stat *st)
{
    int ok, err;
    if (chdir(name) != 0) return 0;
    ok = getcwd(out, PATH_LEN) != NULL && stat(".", st) == 0;
    err = errno;
    if (chdir("/") != 0) return 0;
    errno = err;
    return ok;
}
static int mount_flags(const char *path,int *fat);
static void read_directory(void)
{
    DIR *dir;
    struct dirent *de;
    struct stat st, follow;
    Entry *list, *grown;
    int n, cap, err, fat;
    size_t len;
    char full[PATH_LEN];

    list = NULL;
    n = 0;
    cap = 0;
    err = 0;
    V_notice[0] = '\0';
    V_drive_mode = 0;
    V_rw_pending = -1;
    strcpy(V_path, active->directory);
    if (!directory_ok()) {
        free_entries(V_entries, V_count); V_entries = NULL; V_count = 0;
        V_first = 0; V_chosen = V_last_click = active->anchor = -1;
        strcpy(V_notice, "Directory or USB state changed; return to Drives.");
        return;
    }
    (void)mount_flags(active->directory,&fat);
    dir = opendir(active->directory);
    if (dir == NULL) {
        err = errno;
    } else {
        for (;;) {
            errno = 0;
            de = readdir(dir);
            if (de == NULL) {
                err = errno;
                break;
            }
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
                continue;
            if (!active->show_hidden && de->d_name[0] == '.') continue;
            if (n == cap) {
                if (cap >= 100000) { err = ENOMEM; break; }
                cap = cap ? cap * 2 : 64;
                grown = (Entry *)realloc(list, (size_t)cap * sizeof(Entry));
                if (grown == NULL) { err = ENOMEM; break; }
                list = grown;
            }
            len = strlen(de->d_name);
            memset(&list[n], 0, sizeof(Entry));
            list[n].name = (char *)malloc(len + 1);
            if (list[n].name == NULL) { err = ENOMEM; break; }
            strcpy(list[n].name, de->d_name);
            list[n].detail = NULL;
            list[n].usb_id = -1;
            list[n].usb_action = 0;
            if (join_path(full, active->directory, de->d_name) &&
                (usb_path_unit(active->directory)>=0 || usb_path_ok(full,0)) &&
                lstat(full,&st) == 0) {
                list[n].stat_valid = 1;
                list[n].mode = st.st_mode;
                list[n].uid = st.st_uid;
                list[n].gid = st.st_gid;
                list[n].size = (long)st.st_size;
                list[n].modified = st.st_mtime;
                list[n].changed = st.st_ctime;
                list[n].device = st.st_dev;
                list[n].inode = st.st_ino;
                list[n].directory = S_ISDIR(st.st_mode);
                /* Preserve navigation through links to directories. */
                if (S_ISLNK(st.st_mode) && stat(full,&follow)==0)
                    list[n].directory = S_ISDIR(follow.st_mode);
            }
            list[n].kind=file_kind(&list[n],fat);
            ++n;
        }
        closedir(dir);
    }
    if (n > 1) qsort(list, (size_t)n, sizeof(Entry), compare_entries);
    free_entries(V_entries, V_count);
    V_entries = list;
    V_count = n;
    V_first = 0;
    V_chosen = active->anchor = -1;
    V_last_click = -1;
    if (err) {
        sprintf(V_notice, "Directory read: %.110s", strerror(err));
    }
    XStoreName(dpy, V_win, "DriveView 0.8.1");
    XSetIconName(dpy, V_win, "DriveView");
}


/* SVR4 mnttab: device mountpoint fstype options timestamp.
 * Ignore pseudo-filesystems; never invoke mount or touch a device. */
static int has_option(const char *options, const char *name)
{
    const char *p, *end;
    size_t len;
    p = options;
    len = strlen(name);
    while (*p) {
        end = strchr(p, ',');
        if (end == NULL) end = p + strlen(p);
        if ((size_t)(end - p) == len && !strncmp(p, name, len))
            return 1;
        p = *end ? end + 1 : end;
    }
    return 0;
}

/* 1 = displayable mount, 0 = skip pseudo/blank, -1 = malformed.
 * ASV sample uses whitespace-separated fields and simple mount paths. */
static int parse_mount(const char *record, char *device, char *point,
                       char *type, char *options)
{
    const char *p;
    p = record;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p == '#' || *p == '\n' || *p == '\0') return 0;
    if (sscanf(p, "%1023s %1023s %63s %255s",
               device, point, type, options) != 4) return -1;
    if (!strcmp(type, "proc") || !strcmp(type, "fd") ||
        !strcmp(point, "/proc") || !strcmp(point, "/dev/fd")) return 0;
    if (point[0] != '/') return -1;
    return 1;
}

/* Device names are pre-created for four USB units.  Only ubtool's
 * storage reports are evidence that an unmounted unit is present. */
static int usb_unit(const char *device)
{
    const char *p;
    p = "/dev/dsk/usb";
    if (strncmp(device, p, strlen(p)) != 0) return -1;
    device += strlen(p);
    if (device[0] < '0' || device[0] > '3' || device[1] != '\0')
        return -1;
    return device[0] - '0';
}



static int parse_usb(const char *record, UsbDisk *disk)
{
    int unit, dev, consumed;
    unsigned long blocks, blocksize, mb;
    const char *p, *q;
    if (sscanf(record, "stor %d: dev %d", &unit, &dev) != 2 ||
        unit < 0 || unit > 3 || dev < 0) return -1;
    p = strstr(record, " blocks of ");
    if (!p || p == record) return -1;
    q = p;
    while (q > record && q[-1] >= '0' && q[-1] <= '9') --q;
    consumed=0;
    if (q == p || sscanf(q, "%lu blocks of %lu (%lu MB)%n",
                        &blocks, &blocksize, &mb,&consumed) != 3 ||
        !consumed) return -1;
    q+=consumed;
    if (!strncmp(q,", removable",11)) q+=11;
    if (!strncmp(q,", not ready",11)) q+=11;
    if (*q!='\n' && *q!='\0') return -1;
    if (disk[unit].present) return -1;
    disk[unit].present = 1;
    disk[unit].dev = dev;
    /* Save the complete storage report to detect a changed selection. */
    if (strlen(record) >= sizeof(disk[unit].signature)) return -1;
    strcpy(disk[unit].signature, record);
    disk[unit].ready = blocks != 0 && blocksize != 0 &&
                       strstr(record, "not ready") == NULL;
    p = strstr(record, "blocks of 512 (");
    if (p != NULL && sscanf(p, "blocks of 512 (%lu MB", &disk[unit].mb) == 1)
        disk[unit].capacity_known = 1;
    return unit;
}

/* Returns 0 on success, 1 if not root, -1 for unavailable query. */
static int query_usb(UsbDisk *disk)
{
    FILE *fp;
    char record[512];
    int status, failed, c;
    memset(disk, 0, 4 * sizeof(UsbDisk));
    if (geteuid() != 0) return 1;
    fp = popen("/opt/sp1/bin/ubtool stor 2>/dev/null", "r");
    if (fp == NULL) return -1;
    failed = 0;
    while (fgets(record, sizeof(record), fp) != NULL) {
        if (strchr(record, '\n') == NULL && !feof(fp)) {
            while ((c = fgetc(fp)) != '\n' && c != EOF) ;
            failed = 1;
            continue;
        }
        /* Empty output means no disks; other unexpected text is not
         * treated as proof of an empty bus. */
        if (record[0] != '\n' && parse_usb(record, disk) < 0) failed = 1;
    }
    if (ferror(fp)) failed = 1;
    status = pclose(fp);
    if (status != 0 || failed) return -1;
    return 0;
}

/* A storage report is not a unique serial number. Retain observed mount
 * timestamp and complete report; a missing/changed report while mounted
 * latches quarantine. A later matching USB number alone cannot clear it. */
static int usb_path_unit(const char *p)
{
    if (strncmp(p, "/usb", 4) || p[4] < '0' || p[4] > '3' ||
        (p[5] != '/' && p[5] != '\0')) return -1;
    return p[4] - '0';
}
static void invalidate_usb(int unit)
{
    usb_invalid |= 1U << unit;
}
/* Observe one unit using a fresh bus report and mount table. No X operations
 * or clipboard freeing here: a caller may still hold a FileItem pointer. */
static int observe_usb(int unit, const UsbDisk *disk, int status, int *rw)
{
    UsbMount *m;
    char stamp[64];
    int state;
    m = &usb_mounts[unit];
    state = usb_mount_info(unit, rw, stamp);
    if (state == 0) {
        if (m->tracked || m->quarantined) invalidate_usb(unit);
        memset(m, 0, sizeof(*m));
        return 0;
    }
    if (state != 1 || status != 0 || !disk[unit].present ||
        !disk[unit].ready ||
        (m->tracked && (strcmp(m->signature,disk[unit].signature) ||
                        strcmp(m->stamp,stamp)))) {
        if (!m->quarantined) invalidate_usb(unit);
        m->quarantined = 1;
        return -1;
    }
    if (m->quarantined) return -1;
    m->tracked = 1;
    strcpy(m->signature,disk[unit].signature);
    strcpy(m->stamp,stamp);
    return 1;
}

static void read_mounts(void)
{
    FILE *fp;
    Entry *list, *grown;
    char record[4096], device[1024], point[1024], type[64], options[256];
    char detail[200];
    const char *mode;
    int n, err, parsed, skipped, c, unit, usb_status, i, rw, state, blocked;
    unsigned int mounted_usb;
    UsbDisk disk[4];
    char usb_name[32], capacity[48];

    n = 0;
    err = 0;
    skipped = 0;
    mounted_usb = 0;
    usb_status = -1;
    blocked = 0;
    list = NULL;
    V_drive_mode = 1;
    active->dir_valid = 0;
    V_rw_pending = -1;
    V_mount_table_ok = 0;
    memset(V_listed_usb, 0, sizeof(V_listed_usb));
    memset(active->v_usb_stamp,0,sizeof(active->v_usb_stamp));
    strcpy(V_path, "Drives - double-click to open; right-click for actions");
    V_notice[0] = '\0';
    fp = fopen("/etc/mnttab", "r");
    if (fp == NULL) {
        err = errno;
    } else {
        while (fgets(record, sizeof(record), fp) != NULL) {
            if (strchr(record, '\n') == NULL && !feof(fp)) {
                while ((c = fgetc(fp)) != '\n' && c != EOF) ;
                ++skipped;
                continue;
            }
            parsed = parse_mount(record, device, point, type, options);
            if (parsed < 0) { ++skipped; continue; }
            if (parsed == 0) continue;
            unit = usb_unit(device);
            if (unit >= 0) mounted_usb |= 1U << unit;
            if (n >= 1024) { err = ENOMEM; break; }
            grown = (Entry *)realloc(list, (size_t)(n+1)*sizeof(Entry));
            if (grown == NULL) { err = ENOMEM; break; }
            list = grown;
            memset(&list[n],0,sizeof(Entry));
            mode = has_option(options, "ro") ? "Read-only" :
                   has_option(options, "rw") ? "Read/write" : "Mode unknown";
            sprintf(detail, "%.63s | %s | %.100s", type, mode, device);
            list[n].name = (char *)malloc(strlen(point)+1);
            list[n].detail = (char *)malloc(strlen(detail)+1);
            if (list[n].name == NULL || list[n].detail == NULL) {
                free(list[n].name);
                free(list[n].detail);
                err = ENOMEM;
                break;
            }
            list[n].marked=0; list[n].stat_valid=0; list[n].kind=KIND_FOLDER;
            strcpy(list[n].name, point);
            strcpy(list[n].detail, detail);
            list[n].directory = 1;
            list[n].usb_id = unit;
            list[n].usb_blocked = 0;
            list[n].usb_action = 0;
            if (unit >= 0) {
                sprintf(usb_name, "/usb%d", unit);
                if (!strcmp(point, usb_name) && !strcmp(type, "pcfs"))
                    list[n].usb_action = 2;
            }
            ++n;
        }
        if (ferror(fp) && !err) err = EIO;
        fclose(fp);
    }
    V_mount_count = n;
    /* Do not classify USB devices as unmounted if the mount table
     * could not be read completely. */
    memset(disk,0,sizeof(disk));
    if (!err && !skipped) usb_status = query_usb(disk);
    /* Cross-check every listed mount, including those with no bus report. */
    for (i=0;i<n;++i) {
        unit=list[i].usb_id;
        if (unit<0) unit=usb_path_unit(list[i].name);
        if (unit<0) continue;
        state=observe_usb(unit,disk,usb_status,&rw);
        if (list[i].usb_action==2 &&
            usb_mount_info(unit,&rw,active->v_usb_stamp[unit])!=1)
            list[i].usb_action=0;
        if (state==1 && list[i].usb_action==2) continue;
        list[i].usb_blocked=1;
        ++blocked;
        if (usb_status==0 && !disk[unit].present)
            strcpy(detail,"DISCONNECTED - stale mount; access blocked");
        else if (usb_status==0 && !disk[unit].ready)
            strcpy(detail,"NOT READY - still mounted; access blocked");
        else
            strcpy(detail,"USB unverified/changed - access blocked");
        /* The original detail allocation may be shorter than the warning. */
        {
            char *warning;
            warning=(char *)malloc(strlen(detail)+1);
            if (!warning) { err=ENOMEM; break; }
            strcpy(warning,detail);
            free(list[i].detail);
            list[i].detail=warning;
        }
    }
    /* Also observe previously known units now absent from the mount list. */
    for (unit=0;unit<4;++unit)
        if (!(mounted_usb&(1U<<unit)) &&
            (usb_mounts[unit].tracked || usb_mounts[unit].quarantined))
            (void)observe_usb(unit,disk,usb_status,&rw);
    if (!err && !skipped) {
        if (usb_status == 0) {
            memcpy(V_listed_usb, disk, sizeof(V_listed_usb));
            for (unit = 0; unit < 4; ++unit) {
                if (!disk[unit].present || (mounted_usb & (1U << unit)))
                    continue;
                grown = (Entry *)realloc(list, (size_t)(n+1)*sizeof(Entry));
                if (grown == NULL) { err = ENOMEM; break; }
                list = grown;
                memset(&list[n],0,sizeof(Entry));
                sprintf(usb_name, "USB %d", unit);
                if (disk[unit].capacity_known)
                    sprintf(capacity, "%lu MB", disk[unit].mb);
                else strcpy(capacity, "Capacity unknown");
                sprintf(detail, "USB | %s | %s | /dev/dsk/usb%d",
                        disk[unit].ready ? "Not mounted" : "Not ready",
                        capacity, unit);
                list[n].name = (char *)malloc(strlen(usb_name)+1);
                list[n].detail = (char *)malloc(strlen(detail)+1);
                if (list[n].name == NULL || list[n].detail == NULL) {
                    free(list[n].name);
                    free(list[n].detail);
                    err = ENOMEM;
                    break;
                }
                list[n].marked=0; list[n].stat_valid=0; list[n].kind=KIND_FILE;
                strcpy(list[n].name, usb_name);
                strcpy(list[n].detail, detail);
                list[n].directory = 0;
                list[n].usb_id = unit;
                list[n].usb_blocked = 0;
                list[n].usb_action = disk[unit].ready &&
                    usb_mount_state(unit,&rw)==0 ? 1 : 0;
                ++n;
            }
        }
    }
    V_mount_table_ok = !err && !skipped;
    free_entries(V_entries, V_count);
    V_entries = list;
    V_count = n;
    V_first = 0;
    V_chosen = active->anchor = -1;
    V_last_click = -1;
    if (err) sprintf(V_notice, "Mount table: %.110s", strerror(err));
    else if (skipped) sprintf(V_notice, "%d malformed mount entries skipped", skipped);
    else if (blocked) strcpy(V_notice, "WARNING: mounted USB unavailable; access blocked.");
    else if (usb_status == 1) strcpy(V_notice, "USB discovery requires root");
    else if (usb_status < 0) strcpy(V_notice, "USB status unavailable");
    XStoreName(dpy, V_win, "DriveView 0.8.1 - Drives");
    XSetIconName(dpy, V_win, "DriveView");
}

static void initial_geometry(int screen, int *x, int *y);
static void fit_columns(void);

static void fit_drive_window(void)
{
    int x, y, old_width, old_height, new_width, new_height;
    old_width = V_width;
    old_height = V_height;
    initial_geometry(DefaultScreen(dpy), &x, &y);
    new_width = V_width;
    new_height = V_height;
    /* Keep the current position. The WM handles screen-edge placement.
     * ConfigureNotify supplies the actual size accepted by the WM. */
    V_width = old_width;
    V_height = old_height;
    if (new_width != old_width || new_height != old_height)
        XResizeWindow(dpy, V_win, (unsigned int)new_width,
                      (unsigned int)new_height);
}

static void show_drives(void)
{
    read_mounts();
    fit_drive_window();
}

/* Each window owns its rows and strings: selection and lifetime remain
 * independent. The snapshot is display-only; actions still revalidate
 * the live mount table and bus before accessing media. */
static int copy_drive_snapshot(const View *src)
{
    Entry *list;
    int i;
    list=NULL;
    if (src->v_count) {
        list=(Entry *)calloc((size_t)src->v_count,sizeof(Entry));
        if (!list) goto failed;
        for (i=0;i<src->v_count;++i) {
            list[i]=src->v_entries[i];
            list[i].name=NULL;
            list[i].detail=NULL;
            if (src->v_entries[i].name) {
                list[i].name=(char *)malloc(strlen(src->v_entries[i].name)+1);
                if (!list[i].name) goto failed;
                strcpy(list[i].name,src->v_entries[i].name);
            }
            if (src->v_entries[i].detail) {
                list[i].detail=(char *)malloc(strlen(src->v_entries[i].detail)+1);
                if (!list[i].detail) goto failed;
                strcpy(list[i].detail,src->v_entries[i].detail);
            }
            list[i].marked=0;
        }
    }
    free_entries(V_entries,V_count);
    V_entries=list;
    V_count=src->v_count;
    V_mount_count=src->v_mount_count;
    V_mount_table_ok=src->v_mount_table_ok;
    memcpy(V_listed_usb,src->v_listed_usb,sizeof(V_listed_usb));
    memcpy(active->v_usb_stamp,src->v_usb_stamp,sizeof(active->v_usb_stamp));
    strcpy(V_path,src->v_path);
    strcpy(V_notice,src->v_notice);
    V_drive_mode=1;
    active->dir_valid=0;
    V_rw_pending=-1;
    V_first=0;
    V_chosen=active->anchor=-1;
    V_last_click=-1;
    XStoreName(dpy,V_win,"DriveView 0.8.1 - Drives");
    XSetIconName(dpy,V_win,"DriveView");
    fit_drive_window();
    return 1;
failed:
    /* A partial allocation must never leave a stale actionable drive row. */
    if (list) free_entries(list,src->v_count);
    free_entries(V_entries,V_count);
    V_entries=NULL; V_count=V_mount_count=0;
    V_mount_table_ok=0;
    V_drive_mode=1; active->dir_valid=0;
    V_rw_pending=-1;
    V_first=0; V_chosen=active->anchor=-1; V_last_click=-1;
    memset(V_listed_usb,0,sizeof(V_listed_usb));
    memset(active->v_usb_stamp,0,sizeof(active->v_usb_stamp));
    strcpy(V_path,src->v_path);
    strcpy(V_notice,"Not enough memory to refresh Drives; try again.");
    XStoreName(dpy,V_win,"DriveView 0.8.1 - Drives");
    XSetIconName(dpy,V_win,"DriveView");
    fit_drive_window();
    return 0;
}

static void refresh_view(void)
{
    if (V_drive_mode) refresh_drive_views();
    else read_directory();
}

/* DriveView supports only the native /usbN mount convention. Reject
 * direct access to USB units mounted elsewhere rather than assuming that
 * the path belongs to an ordinary local disk. */
static int usb_noncanonical(const char *path)
{
    FILE *fp;
    char record[4096],device[1024],point[1024],type[64],opts[256];
    int unit, found, c;
    size_t len;
    fp=fopen("/etc/mnttab","r");
    if (!fp) return 0; /* canonical paths have a separate fail-closed check */
    found=0;
    while (fgets(record,sizeof(record),fp)) {
        if (!strchr(record,'\n') && !feof(fp)) {
            while ((c=fgetc(fp))!='\n' && c!=EOF) ;
            continue;
        }
        if (parse_mount(record,device,point,type,opts)!=1) continue;
        unit=usb_unit(device);
        if (unit<0 || (usb_path_unit(point)==unit && strlen(point)==5)) continue;
        len=strlen(point);
        if (!strncmp(path,point,len) && (!path[len] || path[len]=='/' || len==1)) {
            found=1; break;
        }
    }
    fclose(fp);
    return found;
}
static int resolve_directory(const char *name, char *out, struct stat *st)
{
    char full[PATH_LEN];
    if (name[0] == '/') {
        if (strlen(name) >= PATH_LEN) return 0;
        strcpy(full, name);
    } else {
        if (!directory_ok() || !join_path(full, active->directory, name)) return 0;
    }
    if (!usb_path_ok(full, 0) || usb_noncanonical(full)) return 0;
    if (!canonical_dir(full, out, st)) return 0;
    return !usb_noncanonical(out) && usb_path_ok(out, 0);
}
static void open_directory(const char *name)
{
    char full[PATH_LEN];
    struct stat st;
    int was_drives;
    was_drives=V_drive_mode;
    if (!resolve_directory(name, full, &st)) {
        strcpy(V_notice, "Cannot open directory; check drive and Refresh.");
        return;
    }
    strcpy(active->directory, full);
    active->dir_identity = st;
    active->dir_valid = 1;
    read_directory();
    if (was_drives && active->columns) fit_columns();
}
static void up_directory(void)
{
    if (V_drive_mode) open_directory("/");
    else if (!strcmp(V_path, "/")) show_drives();
    else open_directory("..");
}
static int new_view(const char *dir, int drives, const View *parent);
static void open_new(void)
{
    char full[PATH_LEN];
    struct stat st;
    if (V_chosen < 0 || V_chosen >= V_count || !V_entries[V_chosen].directory ||
        V_entries[V_chosen].usb_blocked) return;
    if (!resolve_directory(V_entries[V_chosen].name, full, &st) ||
        !new_view(full, 0, active))
        strcpy(V_notice, "Cannot open new window.");
}
static void open_chosen(void)
{
    if (V_chosen < 0 || V_chosen >= V_count) return;
    if (V_entries[V_chosen].usb_blocked) {
        strcpy(V_notice, "USB access blocked; Refresh or safely Unmount.");
        return;
    }
    if (V_entries[V_chosen].directory) {
        open_directory(V_entries[V_chosen].name);
    } else if (V_drive_mode) {
        strcpy(V_notice, "Right-click this USB disk to mount it.");
    } else {
        strcpy(V_notice, "File selected (opening files is not yet supported).");
    }
}

/* Only these two operations invoke privileged mount tools. No filenames, user input,
 * arbitrary mount points or shell options are passed to the shell. */
static int can_usb_action(int kind)
{
    return V_drive_mode && V_mount_table_ok && geteuid() == 0 &&
           V_chosen >= 0 && V_chosen < V_count &&
           V_entries[V_chosen].usb_id >= 0 &&
           V_entries[V_chosen].usb_id <= 3 &&
           V_entries[V_chosen].usb_action == kind;
}

/* Re-read ALL mounted filesystems before acting. Return 0 for an unused
 * device and point, 1 for exactly one canonical pcfs mount, or -1 if
 * the table cannot be trusted or the device/point has another use.
 * A nested mount is also a conflict. */
static int usb_mount_info(int unit, int *rw, char *mount_stamp)
{
    FILE *fp;
    char record[4096], device[1024], point[1024], type[64], opts[256];
    char expected_dev[32], expected_point[16], stamp[64], extra[2];
    char *p;
    int dev_matches, point_matches, exact, bad, n, c;
    size_t plen;
    if (unit < 0 || unit > 3) return -1;
    sprintf(expected_dev, "/dev/dsk/usb%d", unit);
    sprintf(expected_point, "/usb%d", unit);
    plen = strlen(expected_point);
    fp = fopen("/etc/mnttab", "r");
    if (fp == NULL) return -1;
    dev_matches = point_matches = exact = bad = 0;
    *rw = -1;
    mount_stamp[0]='\0';
    while (fgets(record, sizeof(record), fp) != NULL) {
        if (strchr(record, '\n') == NULL && !feof(fp)) {
            while ((c = fgetc(fp)) != '\n' && c != EOF) ;
            bad = 1;
            continue;
        }
        p = record;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0' || *p == '\n' || *p == '#') continue;
        n = sscanf(p, "%1023s %1023s %63s %255s %63s %1s",
                   device, point, type, opts, stamp, extra);
        if (n != 5 || point[0] != '/') {
            bad = 1;
            continue;
        }
        if (!strncmp(point, expected_point, plen) && point[plen] == '/')
            bad = 1;
        if (!strcmp(device, expected_dev)) ++dev_matches;
        if (!strcmp(point, expected_point)) ++point_matches;
        if (!strcmp(device, expected_dev) &&
            !strcmp(point, expected_point) && !strcmp(type, "pcfs")) {
            ++exact;
            strcpy(mount_stamp,stamp);
            if (has_option(opts, "ro") && !has_option(opts, "rw")) *rw = 0;
            if (has_option(opts, "rw") && !has_option(opts, "ro")) *rw = 1;
        }
    }
    if (ferror(fp)) bad = 1;
    if (fclose(fp) != 0) bad = 1;
    if (bad) return -1;
    if (!dev_matches && !point_matches) return 0;
    if (dev_matches == 1 && point_matches == 1 && exact == 1) return 1;
    return -1;
}

static int usb_mount_state(int unit, int *rw)
{
    char stamp[64];
    return usb_mount_info(unit,rw,stamp);
}

/* No symlink, non-directory, foreign/writable directory or hidden data.
 * Create only the native /usbN directory and leave it after unmount. */
static int prepare_mountpoint(const char *point)
{
    struct stat st;
    DIR *dir;
    struct dirent *de;
    int err, empty;
    if (lstat(point, &st) != 0) {
        if (errno != ENOENT || mkdir(point, 0755) != 0) {
            sprintf(V_notice, "Mount point: %.100s", strerror(errno));
            return 0;
        }
        if (lstat(point, &st) != 0) {
            sprintf(V_notice, "Mount point: %.100s", strerror(errno));
            return 0;
        }
    }
    if (!S_ISDIR(st.st_mode) || st.st_uid != 0 || (st.st_mode & 0022)) {
        strcpy(V_notice, "Unsafe mount point: need a root-owned directory.");
        return 0;
    }
    dir = opendir(point);
    if (dir == NULL) {
        sprintf(V_notice, "Mount point: %.100s", strerror(errno));
        return 0;
    }
    empty = 1;
    errno = 0;
    while ((de = readdir(dir)) != NULL) {
        if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..")) {
            empty = 0;
            break;
        }
        errno = 0;
    }
    err = errno;
    if (closedir(dir) != 0 && !err) err = errno;
    if (err || !empty) {
        strcpy(V_notice, "Mount point is not empty or cannot be read.");
        return 0;
    }
    return 1;
}

/* SVR4 may install the front ends under /sbin or /usr/sbin.
 * Use only known absolute system locations, not the user's PATH. */
static const char *mount_program(int unmount)
{
    static const char *mounts[] = {
        "/sbin/mount", "/usr/sbin/mount", "/etc/mount", "/usr/bin/mount",
        NULL
    };
    static const char *unmounts[] = {
        "/sbin/umount", "/usr/sbin/umount", "/etc/umount", "/usr/bin/umount",
        NULL
    };
    const char **p;
    p = unmount ? unmounts : mounts;
    while (*p) {
        if (access(*p, X_OK) == 0) return *p;
        ++p;
    }
    return NULL;
}

/* Collect a bounded diagnostic and drain the pipe before pclose. */
static int run_mount_command(const char *cmd, char *message)
{
    FILE *fp;
    int c, len, status, failed;
    len = failed = 0;
    message[0] = '\0';
    fp = popen(cmd, "r");
    if (fp == NULL) {
        sprintf(message, "%.110s", strerror(errno));
        return 0;
    }
    while ((c = fgetc(fp)) != EOF) {
        if (len < 110) {
            if (c == '\n' || c == '\r' || c == '\t') c = ' ';
            if (c >= 32 && c < 127) message[len++] = (char)c;
        }
    }
    message[len] = '\0';
    if (ferror(fp)) failed = 1;
    status = pclose(fp);
    return !failed && status == 0;
}

static void redraw(void);
static void draw_footer(void);
#define PROMPT_FOLDER 1
#define PROMPT_REPLACE 2
#define PROMPT_NOTICE 3
#define PROMPT_DELETE 4
#define PROMPT_USB_WARNING 5
#define PROMPT_RENAME 6

/* Leave all affected views without touching the old volume, cancel pending
 * file actions, and invalidate clipboard references before native umount.
 * Also used at event boundaries after a disconnected/changed observation. */
static void leave_usb_views(unsigned int mask, const char *notice)
{
    View *v,*saved,*src;
    int unit;
    saved=active;
    src=NULL;
    unit=usb_path_unit(clip_parent);
    if (clip_count && unit>=0 && (mask&(1U<<unit))) clear_clipboard();
    for (v=views;v;v=v->next) {
        active=v;
        unit=usb_path_unit(v->directory);
        if (!v->v_drive_mode && unit>=0 && (mask&(1U<<unit))) {
            dismiss_menu();
            clear_delete();
            v->prompt=v->prompt_painted=0;
            v->paste_index=v->paste_done=0;
            if (!src) {
                show_drives();
                src=v;
                strcpy(V_notice,notice);
            } else if (copy_drive_snapshot(src)) {
                strcpy(V_notice,notice);
            }
            V_dirty=1;
        } else if (v->prompt==PROMPT_REPLACE &&
                   v->clip_generation!=clip_generation) {
            v->prompt=v->prompt_painted=0;
            v->paste_index=v->paste_done=0;
            strcpy(V_notice,"USB clipboard invalidated; Copy again.");
            V_dirty=1;
        }
    }
    active=saved;
}
static void usb_warning(const char *detail)
{
    strcpy(V_notice,detail);
    active->prompt=PROMPT_USB_WARNING;
    active->prompt_time=input_time;
    active->prompt_painted=0;
    XSetInputFocus(dpy,V_win,RevertToParent,input_time);
}
static void refresh_drive_views(void)
{
    View *v,*saved,*src;
    char warning[160],source_warning[160];
    saved=active;
    src=NULL;
    for (v=views;v;v=v->next) if (v->v_drive_mode) {
        src=v;
        break;
    }
    if (!src) return;
    /* One native discovery and mount-list snapshot per refresh, even
     * when several Drives windows are open. No retained bus cache. */
    active=src;
    strcpy(source_warning,V_notice);
    dismiss_menu();
    show_drives();
    src->v_dirty=1;
    for (v=views;v;v=v->next) if (v!=src && v->v_drive_mode) {
        active=v;
        strcpy(warning,V_notice);
        dismiss_menu();
        (void)copy_drive_snapshot(src);
        if (v->prompt==PROMPT_USB_WARNING) strcpy(V_notice,warning);
        V_dirty=1;
    }
    if (src->prompt==PROMPT_USB_WARNING)
        strcpy(src->v_notice,source_warning);
    active=saved;
}

static void usb_change(int unmount, int rw)
{
    UsbDisk current[4], after[4];
    struct stat st;
    char point[16], device[32], command[160], message[112], stamp[64], selected_stamp[64];
    const char *program;
    int unit, state, actual_rw, ok, status, before_status;
    if (!can_usb_action(unmount ? 2 : 1)) {
        strcpy(V_notice, "Select an eligible USB disk first (root only).");
        V_rw_pending = -1;
        return;
    }
    unit = V_entries[V_chosen].usb_id;
    strcpy(selected_stamp,active->v_usb_stamp[unit]);
    V_rw_pending = -1;
    sprintf(point, "/usb%d", unit);
    sprintf(device, "/dev/dsk/usb%d", unit);
    program = mount_program(unmount);
    if (program == NULL) {
        if (unmount) usb_warning("Cannot find native umount; do not remove USB.");
        else strcpy(V_notice, "Cannot find the native ASV mount utility.");
        return;
    }
    state = usb_mount_info(unit, &actual_rw,stamp);
    if (state != (unmount ? 1 : 0) ||
        (unmount && strcmp(stamp,selected_stamp))) {
        if (unmount) usb_warning("Unmount refused: state changed/conflicts. Do not remove.");
        else strcpy(V_notice, "Mount state changed or conflicts; Refresh first.");
        return;
    }
    before_status=-1;
    if (!unmount) {
        if (lstat(device, &st) != 0 || !S_ISBLK(st.st_mode)) {
            strcpy(V_notice, "USB block device is unavailable.");
            return;
        }
        if (!prepare_mountpoint(point)) return;
        if (query_usb(current) != 0 || !current[unit].present ||
            !current[unit].ready ||
            strcmp(current[unit].signature, V_listed_usb[unit].signature)) {
            strcpy(V_notice, "USB device changed or is not ready; Refresh first.");
            return;
        }
    } else {
        /* Use native umount even for a stale mount. No force, raw writes
         * or mount-table edits. All affected windows leave first. */
        leave_usb_views(1U<<unit,"USB unmount requested; browsing closed.");
        before_status=query_usb(current);
        /* Don't keep a mount busy through our own working directory. */
        if (chdir("/") != 0) {
            usb_warning("Cannot leave current directory; unmount cancelled. Do not remove.");
            return;
        }
    }
    /* Check once more after preparation, before requesting a mount change. */
    if (usb_mount_info(unit, &actual_rw,stamp) != (unmount ? 1 : 0) ||
        (unmount && strcmp(stamp,selected_stamp))) {
        if (unmount) usb_warning("Unmount refused: state changed. Do not remove.");
        else strcpy(V_notice, "Mount state changed; Refresh before retrying.");
        return;
    }
    if (unmount)
        sprintf(command, "%s %s 2>&1", program, point);
    else
        sprintf(command, "%s -F pcfs %s %s %s 2>&1", program,
                rw ? "-o rw" : "-r", device, point);
    sprintf(V_notice, "%s %s - please wait...", unmount ? "Unmounting" :
            "Mounting", device);
    redraw();
    ok = run_mount_command(command, message);
    state = usb_mount_state(unit, &actual_rw);
    if (!ok || state != (unmount ? 0 : 1)) {
        refresh_drive_views();
        if (unmount) {
            char warning[160];
            sprintf(warning,"Unmount failed/unverified; do not remove. %.100s",message);
            usb_warning(warning);
        } else if (*message)
            sprintf(V_notice, "Mount: %.110s", message);
        else
            strcpy(V_notice, ok ? "Could not verify mount state; Refresh." :
                   "Operation failed; check drive and mount state.");
        return;
    }
    if (unmount) {
        memset(&usb_mounts[unit],0,sizeof(usb_mounts[unit]));
        refresh_drive_views();
        status=query_usb(after);
        if (usb_mount_state(unit,&actual_rw)!=0)
            usb_warning("Mount state changed after umount; do not remove USB.");
        else if (before_status==0 && status==0 && current[unit].present &&
                 current[unit].ready && after[unit].present && after[unit].ready &&
                 !strcmp(current[unit].signature,after[unit].signature))
            sprintf(V_notice, "%s unmounted; safe to remove that USB disk.", point);
        else
            sprintf(V_notice,"%s unmounted; USB identity unavailable. Check device.",point);
    } else {
        status=query_usb(after);
        if (status!=0 || !after[unit].present || !after[unit].ready ||
            strcmp(after[unit].signature,current[unit].signature)) {
            usb_mounts[unit].quarantined=1;
            invalidate_usb(unit);
            refresh_drive_views();
            usb_warning("Mounted USB changed or unavailable; do not remove. Unmount first.");
            return;
        }
        refresh_drive_views();
        if (actual_rw != rw) {
            strcpy(V_notice, "Mounted, but access mode differs; check mount state.");
            return;
        }
        /* Open only a verified canonical mount. */
        open_directory(point);
        if (!V_drive_mode && !V_notice[0])
            sprintf(V_notice, "%s mounted %s.", point,
                    actual_rw == 1 ? "read/write" :
                    actual_rw == 0 ? "read-only" : "(mode unknown)");
        if (V_drive_mode) {
            show_drives();
            strcpy(V_notice, "Mounted, but directory could not be opened.");
        }
    }
}

/* File operations use native system calls; no shell commands for paths. */
static int usb_path_ok(const char *p, int writing)
{
    int unit, rw, status;
    UsbDisk disk[4];
    unit=usb_path_unit(p);
    if (unit<0) return 1;
    status=query_usb(disk);
    return observe_usb(unit,disk,status,&rw)==1 &&
           !(usb_invalid&(1U<<unit)) && (!writing || rw==1);
}
/* A periodic transfer checkpoint needs one bus report for both ends.
 * Each distinct USB unit still gets its live mount-table check. */
static int usb_transfer_ok(const char *source,const char *dest)
{
    int a,b,status,rw;
    UsbDisk disk[4];
    a=usb_path_unit(source);
    b=usb_path_unit(dest);
    if (a<0 && b<0) return 1;
    status=query_usb(disk);
    if (a>=0 && a!=b &&
        (observe_usb(a,disk,status,&rw)!=1 || (usb_invalid&(1U<<a))))
        return 0;
    if (b>=0 &&
        (observe_usb(b,disk,status,&rw)!=1 || (usb_invalid&(1U<<b)) || rw!=1))
        return 0;
    return 1;
}
/* Identity-only helpers are called after a live USB gate. */
static int source_identity_ok(const FileItem *item)
{
    struct stat p, f;
    return stat(clip_parent,&p) == 0 && same_node(&clip_parent_identity,&p) &&
        lstat(item->path,&f) == 0 && same_node(&item->identity,&f) &&
        item->identity.st_mode==f.st_mode && item->identity.st_size==f.st_size &&
        item->identity.st_mtime==f.st_mtime && item->identity.st_ctime==f.st_ctime;
}
static int source_ok(const FileItem *item)
{
    return usb_path_ok(item->path,0) && source_identity_ok(item);
}
static void readonly_warning(void)
{
    strcpy(V_notice,"This drive is read-only. You cannot write here.");
    active->prompt=PROMPT_NOTICE;
    active->prompt_time=input_time;
    active->prompt_painted=0;
    XSetInputFocus(dpy,V_win,RevertToParent,input_time);
}
/* Find the deepest matching known mount. Unknown or ambiguous records
 * never override the existing USB write gate or the kernel's checks. */
static int mount_flags(const char *path,int *fat)
{
    FILE *fp;
    char record[4096], device[1024], point[1024], type[64], opts[256];
    size_t n,best;
    int result,ro,c,isfat;
    *fat=0;
    fp=fopen("/etc/mnttab","r");
    if (!fp) return 0;
    best=0; result=0;
    while (fgets(record,sizeof(record),fp)) {
        if (!strchr(record,'\n') && !feof(fp)) {
            while ((c=fgetc(fp))!='\n' && c!=EOF) ;
            continue;
        }
        if (parse_mount(record,device,point,type,opts)!=1) continue;
        n=strlen(point);
        if (strncmp(path,point,n) || (n>1 && path[n] && path[n]!='/')) continue;
        ro=has_option(opts,"ro") && !has_option(opts,"rw");
        isfat=!strcmp(type,"pcfs") || !strcmp(type,"msdos") || !strcmp(type,"vfat");
        if (n>best) { best=n; result=ro; *fat=isfat; }
        else if (n==best) { if (result!=ro) result=0; if (*fat!=isfat) *fat=0; }
    }
    if (ferror(fp)) { result=0; *fat=0; }
    fclose(fp);
    return result;
}
static int destination_ok(void)
{
    int fat;
    if (V_drive_mode || !active->dir_valid) {
        strcpy(V_notice,"Directory changed; return to Drives."); return 0;
    }
    if (!usb_path_ok(active->directory,1)) {
        if (mount_flags(active->directory,&fat)) readonly_warning();
        else strcpy(V_notice,"USB disconnected, changed or not mounted read/write.");
        return 0;
    }
    if (!directory_identity_ok()) {
        strcpy(V_notice,"Directory changed; return to Drives."); return 0;
    }
    if (mount_flags(active->directory,&fat)) {
        readonly_warning(); return 0;
    }
    return 1;
}
/* Both endpoints share one fresh native bus query, but each mount and
 * each recorded directory/file identity is still verified separately. */
static int transfer_ready(const FileItem *item)
{
    int fat;
    if (V_drive_mode || !active->dir_valid) {
        strcpy(V_notice,"Directory changed; return to Drives."); return 0;
    }
    if (!usb_transfer_ok(item->path,active->directory)) {
        if (mount_flags(active->directory,&fat)) readonly_warning();
        else strcpy(V_notice,"USB source or destination changed or not writable.");
        return 0;
    }
    if (!directory_identity_ok()) {
        strcpy(V_notice,"Directory changed; return to Drives."); return 0;
    }
    if (mount_flags(active->directory,&fat)) {
        readonly_warning(); return 0;
    }
    if (!source_identity_ok(item)) {
        strcpy(V_notice,"Source changed or disappeared; Copy again."); return 0;
    }
    return 1;
}
static void copy_selected(void)
{
    char full[PATH_LEN];
    struct stat st;
    FileItem *items;
    int i,n,count;
    if (!selection_eligible(1) || !directory_ok()) {
        strcpy(V_notice,"Select ordinary files or folders (no links or special files).");
        return;
    }
    count=selected_count();
    items=(FileItem *)calloc((size_t)count,sizeof(FileItem));
    if (!items) { strcpy(V_notice,"Not enough memory for clipboard."); return; }
    n=0;
    for (i=0;i<V_count;++i) if (V_entries[i].marked) {
        if (!join_path(full,active->directory,V_entries[i].name) ||
            !usb_path_ok(full,0) || lstat(full,&st)!=0 ||
            (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) || !entry_matches(&V_entries[i],&st)) {
            free_items(items,n);
            strcpy(V_notice,"Selection changed; Refresh and Copy again.");
            return;
        }
        if (!save_item(&items[n],full,&st)) {
            free_items(items,n);
            strcpy(V_notice,"Not enough memory for clipboard."); return;
        }
        ++n;
    }
    clear_clipboard();
    clipboard=items; clip_count=n;
    strcpy(clip_parent,active->directory);
    clip_parent_identity=active->dir_identity;
    sprintf(V_notice,"%d item%s copied to clipboard.",n,n==1 ? "" : "s");
}
static void cut_selected(void)
{
    unsigned long generation=clip_generation;
    copy_selected();
    if (generation!=clip_generation) {
        clip_cut=1; sprintf(V_notice,"%d item(s) cut; Paste to move.",clip_count);
    }
}
static void operation_error(const char *op, int err)
{
    if (err == EROFS) { readonly_warning(); return; }
    sprintf(V_notice,"%s: %.110s",op,strerror(err));
}
/* While synchronous I/O runs, consume input without dispatching reentrant
 * actions. Escape or the visible Cancel button requests a safe stop.
 * A blocked kernel I/O call cannot be interrupted by this UI. */
static void work_begin(void)
{
    work_busy=1; work_cancel=0; work_last=(time_t)-1; work_full=1;
}
static int work_poll(void)
{
    XEvent e;
    KeySym key;
    char keys[8];
    if (!work_busy) return 1;
    while (XCheckMaskEvent(dpy,KeyPressMask|ButtonPressMask,&e)) {
        if (e.type==KeyPress && e.xkey.window==V_win) {
            XLookupString(&e.xkey,keys,sizeof(keys),&key,NULL);
            if (key==XK_Escape) work_cancel=1;
        } else if (e.type==ButtonPress && e.xbutton.window==V_win &&
                   e.xbutton.button==Button1 && e.xbutton.x>=V_width-84 &&
                   e.xbutton.y>=V_height-FOOT_H) work_cancel=1;
    }
    if (work_cancel) { strcpy(V_notice,"Cancelled; completed changes remain."); return 0; }
    return 1;
}
static void work_paint(const char *message,time_t now)
{
    XEvent e;
    /* Repaint the list only when it really needs it (e.g. uncover). */
    while (XCheckTypedWindowEvent(dpy,V_win,Expose,&e)) work_full=1;
    if (message) {
        strncpy(V_notice,message,sizeof(V_notice)-1);
        V_notice[sizeof(V_notice)-1]='\0';
    }
    if (work_full) { redraw(); work_full=0; }
    else { draw_footer(); XFlush(dpy); }
    work_last=now;
}
static int work_tick(const char *message)
{
    time_t now;
    if (!work_poll()) return 0;
    if (!work_busy) return 1;
    now=time(NULL);
    if (work_last!=now || work_last==(time_t)-1) work_paint(message,now);
    return 1;
}
static void copy_progress_text(char *out,const char *path,int number,int total,
                               unsigned long bytes,unsigned long size,int moving)
{
    const char *base,*verb;
    char name[11],prefix[64],counts[64];
    int cw,limit,i;
    unsigned char c;
    base=strrchr(path,'/'); base=base ? base+1 : path;
    if (strlen(base)>10) { memcpy(name,base,7); strcpy(name+7,"..."); }
    else strcpy(name,base);
    for (i=0;name[i];++i) {
        c=(unsigned char)name[i];
        if (c<32 || c>=127) name[i]='?';
    }
    verb=moving ? "Moving" : "Copying";
    cw=font->max_bounds.width; if (cw<1) cw=6;
    limit=(V_width-100)/cw;
    sprintf(prefix,"%s %d/%d: %s",verb,number,total,name);
    sprintf(counts,"%lu/%lu bytes",bytes,size);
    if ((int)(strlen(prefix)+1+strlen(counts))<=limit)
        sprintf(out,"%s %s",prefix,counts);
    else {
        /* At narrow window sizes two lines preserve both exact counts. */
        sprintf(out,"%s\n%s",prefix,counts);
        if ((int)strlen(counts)>limit)
            sprintf(out,"%s\n%lu/%lu B",prefix,bytes,size);
    }
}
static int work_copy_progress(const char *path,int number,int total,
                              unsigned long bytes,unsigned long size,int moving,int force)
{
    char message[160];
    time_t now;
    if (!work_poll()) return 0;
    if (!work_busy) return 1;
    now=time(NULL);
    if (force || work_last!=now || work_last==(time_t)-1) {
        copy_progress_text(message,path,number,total,bytes,size,moving);
        work_paint(message,now);
    }
    return 1;
}
static void work_end(void) { work_busy=0; V_dirty=1; }
static void preserve_time(const char *path,const struct stat *st)
{
    struct utimbuf t;
    t.actime=st->st_atime; t.modtime=st->st_mtime;
    if (utime(path,&t)!=0) ++timestamp_warnings;
}
/* Unlink only a file we actually created, never an existing destination. */
static void remove_ours(const char *p, const struct stat *original)
{
    struct stat st;
    if (lstat(p,&st) == 0 && same_node(original,&st)) (void)unlink(p);
}
static int paste_file(const FileItem *item,const char *target, const struct stat *replace)
{
    int in, out, err, n, written, k, tries, made, known, usb_transfer;
    time_t checked, now;
    struct stat st, created;
    char temp[PATH_LEN], name[20], buf[8192];
    unsigned long bytes=0;
    static unsigned long serial;
    in = out = -1; err = made = known = 0;
    if (!transfer_ready(item)) return 0;
    if (replace && same_node(replace,&item->identity)) {
        strcpy(V_notice,"Cannot copy a file onto itself."); return 0;
    }
    in = open(item->path,O_RDONLY);
    if (in < 0) { operation_error("Open source",errno); return 0; }
    if (fstat(in,&st) != 0 || !same_file(&item->identity,&st)) {
        close(in); strcpy(V_notice,"Source changed; Copy again."); return 0;
    }
    /* New files use O_EXCL. Overwrites stage a complete file on the
     * destination filesystem, then rename; never truncate the old file. */
    if (replace) {
        for (tries = 0; tries < 100; ++tries) {
            sprintf(name,"DV%06lX.TMP",(unsigned long)((getpid()+ ++serial)&0xffffffUL));
            if (!join_path(temp,active->directory,name)) { err = ENAMETOOLONG; break; }
            out = open(temp,O_WRONLY|O_CREAT|O_EXCL,0666);
            if (out >= 0 || errno != EEXIST) break;
        }
    } else {
        strcpy(temp,target);
        out = open(temp,O_WRONLY|O_CREAT|O_EXCL,0666);
    }
    if (out < 0) { if (!err) err = errno; close(in); operation_error("Create",err); return 0; }
    made = 1;
    if (fstat(out,&created) != 0) err = errno;
    else known = 1;
    if (!err && !work_copy_progress(item->path,active->paste_index+1,clip_count,
                                   0,(unsigned long)item->identity.st_size,0,1)) err=EINTR;
    usb_transfer=usb_path_unit(item->path)>=0 || usb_path_unit(active->directory)>=0;
    checked=time(NULL);
    while (!err) {
        if (!work_copy_progress(item->path,active->paste_index+1,clip_count,
                                bytes,(unsigned long)item->identity.st_size,0,0)) { err=EINTR; break; }
        /* Recheck periodically during long transfers, not per 8 KB block. */
        if (usb_transfer) {
            now=time(NULL);
            if (now== (time_t)-1 || now<checked || now-checked>=2) {
                if (!usb_transfer_ok(item->path,active->directory)) {
                    err=EIO; break;
                }
                checked=now;
            }
        }
        n = (int)read(in,buf,sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { err = errno; break; }
        if (!n) {
            if (!work_copy_progress(item->path,active->paste_index+1,clip_count,
                    bytes,(unsigned long)item->identity.st_size,0,1)) err=EINTR;
            break;
        }
        written = 0;
        while (written < n) {
            k = (int)write(out,buf+written,(size_t)(n-written));
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) { err = k < 0 ? errno : EIO; break; }
            written += k; bytes+=(unsigned long)k;
        }
    }
    if (!err && (fstat(in,&st) != 0 || !same_file(&item->identity,&st))) err = EIO;
    if (close(in) != 0 && !err) err = errno;
    if (close(out) != 0 && !err) err = errno;
    if (!err && (!usb_transfer_ok(item->path,active->directory) ||
        !directory_identity_ok() || !source_identity_ok(item))) err = EIO;
    if (!err) {
        if (!known || lstat(temp,&st)!=0 || !same_node(&st,&created)) err=EIO;
        else preserve_time(temp,&item->identity);
    }
    if (!err && replace) {
        if (lstat(target,&st) != 0 || !same_file(replace,&st)) err = EEXIST;
        else if (rename(temp,target) != 0) err = errno;
        else made = 0;
    }
    if (err) {
        if (made && known && usb_path_ok(temp,1) && directory_identity_ok()) remove_ours(temp,&created);
        if (work_cancel) strcpy(V_notice,"Cancelled; incomplete file removed if safe.");
        else operation_error("Copy failed",err);
        return 0;
    }
    return 1;
}
static int tree_paste(const FileItem *item,const char *target,int moving);
static void refresh_file_views(void);
static void paste_summary(int success)
{
    char reason[160];
    int n,i,folders=0;
    n=active->paste_done;
    for (i=0;i<clip_count;++i) if (S_ISDIR(clipboard[i].identity.st_mode)) folders=1;
    if (success && !clip_cut && !timestamp_warnings && !folders) sprintf(reason,"%d file%s copied successfully.",n,n==1?"":"s");
    else if (success) sprintf(reason,"%d item(s) %s; %d timestamp warning(s).",n,clip_cut?"moved":"copied",timestamp_warnings);
    else sprintf(reason,"%d complete; stopped: %.110s",n,V_notice);
    refresh_file_views();
    if (clip_cut) clear_clipboard();
    strcpy(V_notice,reason);
    active->paste_index=active->paste_done=0;
}
static void paste_continue(void)
{
    const char *base;
    struct stat st;
    FileItem *item;
    if (active->clip_generation!=clip_generation) {
        strcpy(V_notice,"Clipboard changed; choose Paste again.");
        paste_summary(0); return;
    }
    while (active->paste_index<clip_count) {
        item=&clipboard[active->paste_index];
        if (!destination_ok()) { paste_summary(0); return; }
        /* For a new destination, paste_file verifies the source
         * immediately before opening it. No second source query is
         * needed here before inspecting only destination metadata. */
        base=strrchr(item->path,'/');
        if (!base || !join_path(active->pending,active->directory,base+1)) {
            strcpy(V_notice,"Destination path too long.");
            paste_summary(0); return;
        }
        if (lstat(active->pending,&st)==0) {
            /* Verify before prompting for an overwrite, and again after
             * the user confirms, immediately before file access. */
            if (!source_ok(item)) {
                strcpy(V_notice,"Source changed; Copy again.");
                paste_summary(0); return;
            }
            if (clip_cut || !S_ISREG(item->identity.st_mode) || !S_ISREG(st.st_mode) || same_node(&st,&item->identity)) {
                strcpy(V_notice,"Destination exists; folders and moves never overwrite.");
                paste_summary(0); return;
            }
            active->target_identity=st;
            active->prompt=PROMPT_REPLACE;
            active->prompt_time=input_time; active->prompt_painted=0;
            XSetInputFocus(dpy,V_win,RevertToParent,input_time);
            return;
        }
        if (errno!=ENOENT) {
            operation_error("Destination",errno); paste_summary(0); return;
        }
        work_begin();
        {
            int ok;
            ok=(clip_cut || S_ISDIR(item->identity.st_mode)) ?
                tree_paste(item,active->pending,clip_cut) : paste_file(item,active->pending,NULL);
            work_end();
            if (!ok) { paste_summary(0); return; }
        }
        ++active->paste_index; ++active->paste_done;
    }
    paste_summary(1);
}
static void paste_request(void)
{
    int i;
    if (!destination_ok()) return;
    if (!clip_count) { strcpy(V_notice,"Copy files first."); return; }
    /* Verify the entire clipboard before writing anything. */
    for (i=0;i<clip_count;++i) if (!source_ok(&clipboard[i])) {
        strcpy(V_notice,"Source changed or disappeared; Copy again."); return;
    }
    active->paste_index=active->paste_done=0;
    timestamp_warnings=0;
    active->clip_generation=clip_generation;
    paste_continue();
}
static void folder_request(void)
{
    if (!destination_ok()) return;
    active->input[0] = '\0';
    active->prompt = PROMPT_FOLDER;
    active->prompt_time = input_time;
    active->prompt_painted = 0;
    /* The custom prompt is drawn into the browser window itself. */
    XSetInputFocus(dpy, V_win, RevertToParent, input_time);
}
static void dismiss_menu(void);
static void prompt_geometry(int *x,int *y,int *w);

/* A destructive action needs a fresh, unambiguous, writable mount record.
 * Include pseudo-filesystems here: nothing mounted may be deleted.
 * Reject incomplete tables, ambiguous modes, and mountpoint ancestors. */
static int tree_mount_ok(const char *path,int writing)
{
    FILE *fp;
    char record[4096],device[1024],point[1024],type[64],opts[256];
    char stamp[64],extra[2],*p;
    size_t n,best,len;
    int bad,protected_path,mode,m,c;
    fp=fopen("/etc/mnttab","r");
    if (!fp) {
        strcpy(V_notice,"Cannot verify mount table; operation refused.");
        return 0;
    }
    best=0; bad=protected_path=0; mode=-1;
    len=strlen(path);
    while (fgets(record,sizeof(record),fp)) {
        if (!strchr(record,'\n') && !feof(fp)) {
            while ((c=fgetc(fp))!='\n' && c!=EOF) ;
            bad=1; continue;
        }
        p=record;
        while (*p==' ' || *p=='\t') ++p;
        if (!*p || *p=='#' || *p=='\n') continue;
        if (sscanf(p,"%1023s %1023s %63s %255s %63s %1s",
                   device,point,type,opts,stamp,extra)!=5 ||
            point[0]!='/' || strchr(point,'\\')) { bad=1; continue; }
        n=strlen(point);
        if ((n>1 && point[n-1]=='/') || strstr(point,"//") ||
            strstr(point,"/../") || strstr(point,"/./") ||
            (n>=3 && !strcmp(point+n-3,"/..")) ||
            (n>=2 && !strcmp(point+n-2,"/."))) { bad=1; continue; }
        if (!strncmp(point,path,len) && (!point[len] || point[len]=='/'))
            protected_path=1;
        if (strncmp(path,point,n) || (n>1 && path[n] && path[n]!='/'))
            continue;
        m=has_option(opts,"ro") ? (has_option(opts,"rw") ? -1 : 0) :
            has_option(opts,"rw") ? 1 : -1;
        if (n>best) { best=n; mode=m; }
        else if (n==best) bad=1;
    }
    if (ferror(fp)) bad=1;
    if (fclose(fp)!=0) bad=1;
    if (bad || !best || mode<0) {
        strcpy(V_notice,"Cannot verify mount table; operation refused."); return 0;
    }
    if (protected_path) {
        strcpy(V_notice,"Operation refused: mount point or its parent."); return 0;
    }
    if (writing && !mode) { readonly_warning(); return 0; }
    return 1;
}

/* A bounded manifest is built before touching a tree. The reverse list
 * is postorder for deletion; only explicitly recorded nodes are removed.
 * No symlinks, special files, mountpoint roots or nested filesystems. */
typedef struct TreeNode {
    struct TreeNode *next,*prev,*parent;
    char *path;
    struct stat original,created;
    int made;
    struct stat root_parent;
} TreeNode;
typedef struct {
    TreeNode *first,*last;
    int count;
    dev_t device;
    time_t checked;
    int writing;
} Tree;
#define TREE_LIMIT 8192
#define TREE_DEPTH 64
static int delete_same(const struct stat *a,const struct stat *b);
static int delete_checks(const char *full,struct stat *st);

static int inside_path(const char *root,const char *path)
{
    size_t n=strlen(root);
    return !strncmp(root,path,n) && (n==1 || !path[n] || path[n]=='/');
}
static int tree_error(const char *why)
{
    strncpy(V_notice,why,sizeof(V_notice)-1);
    V_notice[sizeof(V_notice)-1]='\0';
    return 0;
}
static void tree_free(Tree *tree)
{
    TreeNode *n,*next;
    for (n=tree->first;n;n=next) { next=n->next; free(n->path); free(n); }
    memset(tree,0,sizeof(*tree));
}
static int tree_node_ok(const TreeNode *n,int exact)
{
    const TreeNode *p;
    struct stat st;
    char base[PATH_LEN],*slash;
    for (p=n->parent;p;p=p->parent)
        if (lstat(p->path,&st)!=0 || !S_ISDIR(st.st_mode) ||
            !same_node(&p->original,&st)) return 0;
    p=n; while (p->parent) p=p->parent;
    strcpy(base,p->path); slash=strrchr(base,'/');
    if (!slash) return 0;
    if (slash==base) slash[1]=0; else *slash=0;
    if (lstat(base,&st)!=0 || !S_ISDIR(st.st_mode) || !same_node(&p->root_parent,&st)) return 0;
    if (lstat(n->path,&st)!=0 || !same_node(&n->original,&st) ||
        st.st_mode!=n->original.st_mode) return 0;
    return !exact || delete_same(&n->original,&st);
}
static int tree_scan(Tree *tree,TreeNode *parent,const char *path,int depth)
{
    TreeNode *n;
    struct stat st,after;
    DIR *dir;
    struct dirent *de;
    char child[PATH_LEN],*slash;
    int err,ok;
    time_t now;
    if (!work_tick("Checking folder contents - Esc to cancel")) return 0;
    now=time(NULL);
    if (now==(time_t)-1 || now<tree->checked || now-tree->checked>=2) {
        if (!usb_path_ok(path,tree->writing)) return tree_error("USB unavailable during scan.");
        tree->checked=now;
    }
    if (depth>TREE_DEPTH || tree->count>=TREE_LIMIT)
        return tree_error("Folder too deep or too large (64 levels / 8192 entries).");
    if (parent && !tree_node_ok(parent,1))
        return tree_error("Folder changed while scanning.");
    if (lstat(path,&st)!=0) { operation_error("Inspect",errno); return 0; }
    if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode))
        return tree_error("Tree contains a link or special file; operation refused.");
    if (st.st_dev!=tree->device)
        return tree_error("Tree crosses a filesystem; operation refused.");
    n=(TreeNode *)calloc(1,sizeof(*n));
    if (!n) return tree_error("Not enough memory for tree.");
    n->path=(char *)malloc(strlen(path)+1);
    if (!n->path) { free(n); return tree_error("Not enough memory for tree."); }
    strcpy(n->path,path); n->original=st; n->parent=parent;
    if (!parent) {
        strcpy(child,path); slash=strrchr(child,'/');
        if (!slash) { free(n->path); free(n); return tree_error("Invalid source path."); }
        if (slash==child) slash[1]=0; else *slash=0;
        if (lstat(child,&n->root_parent)!=0 || !S_ISDIR(n->root_parent.st_mode)) {
            free(n->path); free(n); return tree_error("Source parent changed.");
        }
    }
    n->prev=tree->last;
    if (tree->last) tree->last->next=n; else tree->first=n;
    tree->last=n; ++tree->count;
    if (!S_ISDIR(st.st_mode)) return 1;
    dir=opendir(path);
    if (!dir) { operation_error("Read folder",errno); return 0; }
    ok=1; err=0;
    while (ok) {
        errno=0; de=readdir(dir);
        if (!de) { err=errno; break; }
        if (!strcmp(de->d_name,".") || !strcmp(de->d_name,"..")) continue;
        if (!join_path(child,path,de->d_name)) {
            ok=tree_error("Folder path too long."); break;
        }
        ok=tree_scan(tree,n,child,depth+1);
    }
    if (closedir(dir)!=0 && !err) err=errno;
    if (err) { operation_error("Read folder",err); return 0; }
    if (!ok) return 0;
    if (lstat(path,&after)!=0 || !delete_same(&st,&after))
        return tree_error("Folder changed during scan.");
    return 1;
}
static int tree_prepare(Tree *tree,const FileItem *item,int writing)
{
    memset(tree,0,sizeof(*tree)); tree->device=item->identity.st_dev;
    tree->checked=time(NULL); tree->writing=writing;
    if (!tree_mount_ok(item->path,writing) || usb_noncanonical(item->path) ||
        !usb_path_ok(item->path,writing)) return 0;
    if (!tree_scan(tree,NULL,item->path,0)) return 0;
    if (!delete_same(&item->identity,&tree->first->original))
        return tree_error("Selection changed during scan.");
    return 1;
}
static int tree_verified(Tree *tree)
{
    TreeNode *n;
    for (n=tree->first;n;n=n->next)
        if (!work_tick("Verifying folder contents - Esc to cancel") ||
            !tree_node_ok(n,1)) return tree_error(work_cancel ?
                "Cancelled; completed changes remain." : "Source tree changed.");
    return 1;
}
static int tree_dest_path(const Tree *tree,const TreeNode *n,const char *root,char *out)
{
    const char *suffix=n->path+strlen(tree->first->path);
    if (strlen(root)+strlen(suffix)>=PATH_LEN) return 0;
    strcpy(out,root); strcat(out,suffix); return 1;
}
static int tree_dest_parents(const Tree *tree,const TreeNode *n,const char *root)
{
    const TreeNode *p;
    struct stat st;
    char path[PATH_LEN];
    if (!directory_ok()) return 0;
    for (p=n->parent;p;p=p->parent)
        if (!p->made || !tree_dest_path(tree,p,root,path) ||
            lstat(path,&st)!=0 || !S_ISDIR(st.st_mode) ||
            !same_node(&p->created,&st)) return 0;
    return 1;
}
static int tree_copy_regular(Tree *tree,TreeNode *n,const char *target,const char *root,int moving,int number,int total)
{
    int in,out,err,k,got,written,known;
    struct stat st;
    char buf[8192];
    unsigned long bytes=0;
    time_t checked,now;
    in=open(n->path,O_RDONLY);
    if (in<0) { operation_error("Open source",errno); return 0; }
    if (fstat(in,&st)!=0 || !delete_same(&n->original,&st)) {
        close(in); return tree_error("Source changed before copy.");
    }
    out=open(target,O_WRONLY|O_CREAT|O_EXCL,0666);
    if (out<0) { err=errno; close(in); operation_error("Create",err); return 0; }
    known=fstat(out,&n->created)==0;
    err=known ? 0 : errno; checked=time(NULL);
    if (!err && !work_copy_progress(n->path,number,total,0,
                                  (unsigned long)n->original.st_size,moving,1)) err=EINTR;
    while (!err) {
        if (!work_copy_progress(n->path,number,total,bytes,
                                (unsigned long)n->original.st_size,moving,0)) { err=EINTR; break; }
        now=time(NULL);
        if (now==(time_t)-1 || now<checked || now-checked>=2) {
            if (!usb_transfer_ok(n->path,target)) { err=EIO; break; }
            checked=now;
        }
        got=(int)read(in,buf,sizeof(buf));
        if (got<0 && errno==EINTR) continue;
        if (got<0) { err=errno; break; }
        if (!got) {
            if (!work_copy_progress(n->path,number,total,bytes,
                    (unsigned long)n->original.st_size,moving,1)) err=EINTR;
            break;
        }
        written=0;
        while (written<got) {
            k=(int)write(out,buf+written,(size_t)(got-written));
            if (k<0 && errno==EINTR) continue;
            if (k<=0) { err=k<0?errno:EIO; break; }
            written+=k; bytes+=(unsigned long)k;
        }
    }
    if (!err && (fstat(in,&st)!=0 || !delete_same(&n->original,&st))) err=EIO;
    if (!err && moving && fsync(out)!=0) err=errno;
    if (close(in)!=0 && !err) err=errno;
    if (close(out)!=0 && !err) err=errno;
    if (!err && (!usb_transfer_ok(n->path,target) || !tree_node_ok(n,1) || !tree_dest_parents(tree,n,root) ||
        lstat(target,&st)!=0 || !same_node(&n->created,&st) || st.st_size!=n->original.st_size)) err=EIO;
    if (err) {
        /* Remove only our incomplete file, if its original parent and
         * USB identity can still be verified. Never delete completed files. */
        if (known && tree_dest_parents(tree,n,root) && usb_path_ok(target,1))
            remove_ours(target,&n->created);
        if (work_cancel) return tree_error("Cancelled; completed copies remain.");
        operation_error("Tree copy failed",err); return 0;
    }
    preserve_time(target,&n->original);
    if (lstat(target,&st)!=0 || !same_node(&n->created,&st))
        return tree_error("Destination changed after copy.");
    n->created=st; n->made=1; return 1;
}
static int tree_copy(Tree *tree,const char *target,int moving)
{
    TreeNode *n;
    char path[PATH_LEN],message[160];
    struct stat st;
    int i,fat,files,number;
    i=number=files=0;
    for (n=tree->first;n;n=n->next) if (S_ISREG(n->original.st_mode)) ++files;
    (void)mount_flags(target,&fat);
    for (n=tree->first;n;n=n->next) {
        sprintf(message,"Copying %d of %d entries",++i,tree->count);
        if (!work_tick(message)) return 0;
        if (!tree_dest_path(tree,n,target,path) ||
            !tree_dest_parents(tree,n,target) || !tree_node_ok(n,1) ||
            !usb_transfer_ok(n->path,path) || !tree_mount_ok(n->path,0) || !tree_mount_ok(path,1))
            return tree_error("Source or destination changed; copy stopped.");
        if (S_ISDIR(n->original.st_mode)) {
            if (mkdir(path,0777)!=0) { operation_error("Create folder",errno); return 0; }
            if (lstat(path,&n->created)!=0 || !S_ISDIR(n->created.st_mode))
                return tree_error("Cannot verify created folder.");
            n->made=1;
        } else {
            ++number;
            if (!tree_copy_regular(tree,n,path,target,moving,
                    S_ISREG(tree->first->original.st_mode) ? active->paste_index+1 : number,
                    S_ISREG(tree->first->original.st_mode) ? clip_count : files)) return 0;
            if (!fat && chmod(path,n->original.st_mode&0777)!=0)
                return tree_error("Copied file but could not preserve permissions.");
            if (lstat(path,&st)!=0 || !same_node(&n->created,&st))
                return tree_error("Destination file changed.");
            n->created=st;
        }
    }
    for (n=tree->last;n;n=n->prev) if (S_ISDIR(n->original.st_mode)) {
        if (!work_tick("Preserving folder timestamps") ||
            !tree_dest_path(tree,n,target,path) ||
            !tree_dest_parents(tree,n,target) || !usb_path_ok(path,1) ||
            lstat(path,&st)!=0 || !same_node(&n->created,&st))
            return tree_error("Destination folder changed or cancelled.");
        if (!fat && chmod(path,n->original.st_mode&0777)!=0)
            return tree_error("Copied folder but could not preserve permissions.");
        preserve_time(path,&n->original);
        if (lstat(path,&st)!=0 || !same_node(&n->created,&st))
            return tree_error("Destination folder changed.");
        n->created=st;
    }
    return tree_verified(tree);
}
static int tree_dest_verified(Tree *tree,const char *target)
{
    TreeNode *n;
    struct stat st;
    char path[PATH_LEN];
    for (n=tree->first;n;n=n->next) {
        if (!work_tick("Verifying destination before move") ||
            !n->made || !tree_dest_path(tree,n,target,path) ||
            !tree_dest_parents(tree,n,target) || !usb_path_ok(path,0) ||
            lstat(path,&st)!=0 || !delete_same(&n->created,&st))
            return tree_error("Destination verification failed; originals retained.");
    }
    return 1;
}
static int tree_remove(Tree *tree,const char *source_parent,
                       const struct stat *parent_identity,const char *copied)
{
    TreeNode *n;
    struct stat st,dest;
    char message[160],path[PATH_LEN];
    int i,rc;
    if (!tree_verified(tree)) return 0;
    i=0;
    for (n=tree->last;n;n=n->prev) {
        sprintf(message,"Deleting %d of %d entries",++i,tree->count);
        if (!work_tick(message)) return 0;
        if (!usb_path_ok(n->path,1) || !tree_mount_ok(n->path,1) ||
            lstat(source_parent,&st)!=0 || !same_node(parent_identity,&st) ||
            !tree_node_ok(n,!S_ISDIR(n->original.st_mode)))
            return tree_error("Source changed; deletion stopped.");
        if (copied && (!tree_dest_path(tree,n,copied,path) ||
            !tree_dest_parents(tree,n,copied) || !usb_path_ok(path,0) ||
            lstat(path,&dest)!=0 || !delete_same(&n->created,&dest)))
            return tree_error("Destination changed; remaining originals retained.");
        rc=S_ISDIR(n->original.st_mode)?rmdir(n->path):unlink(n->path);
        if (rc!=0) { operation_error("Delete failed",errno); return 0; }
    }
    return 1;
}
static int source_not_browsed(const char *path,const struct stat *st)
{
    View *v;
    if (!S_ISDIR(st->st_mode)) return 1;
    for (v=views;v;v=v->next) if (!v->v_drive_mode && v->dir_valid &&
        (same_node(&v->dir_identity,st) || inside_path(path,v->directory)))
        return tree_error("Close windows browsing this folder before moving or renaming.");
    return 1;
}
static int tree_paste(const FileItem *item,const char *target,int moving)
{
    Tree tree;
    struct stat st;
    int ok,err,warnings;
    char ancestor[PATH_LEN],*slash;
    if (!source_ok(item) || !destination_ok()) return 0;
    if (inside_path(item->path,target) || same_node(&item->identity,&active->dir_identity))
        return tree_error("Cannot copy or move a folder inside itself.");
    strcpy(ancestor,active->directory);
    while (S_ISDIR(item->identity.st_mode)) {
        if (lstat(ancestor,&st)!=0 || !S_ISDIR(st.st_mode))
            return tree_error("Cannot verify destination ancestry.");
        if (same_node(&st,&item->identity)) return tree_error("Cannot copy a folder inside itself.");
        if (!strcmp(ancestor,"/")) break;
        slash=strrchr(ancestor,'/');
        if (!slash) return 0;
        if (slash==ancestor) slash[1]=0; else *slash=0;
    }
    if (lstat(target,&st)==0 || errno!=ENOENT)
        return tree_error("Destination already exists or cannot be verified.");
    if (strlen(target)==5 && usb_path_unit(target)>=0) return tree_error("Reserved USB mount point.");
    if (!tree_mount_ok(target,1)) return 0;
    if (moving && (!source_not_browsed(item->path,&item->identity) ||
        !usb_path_ok(item->path,1))) return 0;
    ok=tree_prepare(&tree,item,moving);
    if (ok) ok=same_node(&tree.first->root_parent,&clip_parent_identity) && tree_verified(&tree);
    if (ok && moving && item->identity.st_dev==active->dir_identity.st_dev) {
        if (!source_ok(item) || !destination_ok() || !tree_mount_ok(item->path,1) ||
            !tree_mount_ok(target,1) || !work_tick("Moving item") ||
            lstat(target,&st)==0 || errno!=ENOENT) ok=0;
        else if (rename(item->path,target)==0) { tree_free(&tree); return 1; }
        else {
            err=errno;
            if (err!=EXDEV) { operation_error("Move",err); ok=0; }
        }
    }
    warnings=timestamp_warnings;
    if (ok) ok=tree_copy(&tree,target,moving);
    if (ok && moving) {
        if (warnings!=timestamp_warnings)
            ok=tree_error("Timestamp not preserved; copies kept, originals retained.");
        else if (!tree_dest_verified(&tree,target) || !source_ok(item) ||
                 !tree_mount_ok(item->path,1)) ok=0;
        else ok=tree_remove(&tree,clip_parent,&clip_parent_identity,target);
    }
    tree_free(&tree); return ok;
}
static void refresh_file_views(void)
{
    View *saved=active,*v;
    for (v=views;v;v=v->next) if (!v->v_drive_mode && v->dir_valid &&
        (v==saved || (!v->prompt && (!strcmp(v->directory,saved->directory) ||
            (clip_cut && !strcmp(v->directory,clip_parent)))))) {
        active=v;
        if (V_menu_count) dismiss_menu();
        read_directory(); V_dirty=1;
    }
    active=saved;
}
static void invalidate_clip_path(const char *path,const struct stat *st)
{
    int i;
    for (i=0;i<clip_count;++i) if (inside_path(path,clipboard[i].path) ||
        same_node(st,&clipboard[i].identity) || inside_path(clipboard[i].path,path)) {
        clear_clipboard(); return;
    }
}
static void rename_request(void)
{
    int i;
    struct stat st;
    if (selected_count()!=1 || !selection_eligible(1)) return;
    for (i=0;i<V_count && !V_entries[i].marked;++i) ;
    if (i==V_count || !join_path(active->pending,active->directory,V_entries[i].name) ||
        !delete_checks(active->pending,&st) || !entry_matches(&V_entries[i],&st)) return;
    active->target_identity=st;
    strcpy(active->input,V_entries[i].name);
    active->prompt=PROMPT_RENAME; active->prompt_time=input_time;
    active->prompt_painted=0;
    XSetInputFocus(dpy,V_win,RevertToParent,input_time);
}
static void rename_confirmed(void)
{
    char target[PATH_LEN],*name=active->input;
    struct stat st;
    if (!*name || !strcmp(name,".") || !strcmp(name,"..") || strchr(name,'/') ||
        !join_path(target,active->directory,name)) {
        tree_error("Enter one valid name."); return;
    }
    if (strlen(target)==5 && usb_path_unit(target)>=0) { tree_error("Reserved USB mount point."); return; }
    if (!strcmp(active->pending,target)) { tree_error("Name unchanged."); return; }
    if (!delete_checks(active->pending,&st) || !delete_same(&st,&active->target_identity) ||
        !tree_mount_ok(target,1)) return;
    if (lstat(target,&st)==0 || errno!=ENOENT) { tree_error("Name exists or is unavailable."); return; }
    if (rename(active->pending,target)!=0) { operation_error("Rename",errno); return; }
    invalidate_clip_path(active->pending,&active->target_identity);
    refresh_file_views(); strcpy(V_notice,"Renamed successfully.");
}

static int delete_same(const struct stat *a,const struct stat *b)
{
    return same_node(a,b) && a->st_mode==b->st_mode &&
        a->st_size==b->st_size && a->st_mtime==b->st_mtime &&
        a->st_ctime==b->st_ctime;
}

static int delete_checks(const char *full,struct stat *st)
{
    const char *base;
    char expected[PATH_LEN];
    View *v;
    size_t n;
    if (!destination_ok()) return 0;
    base=strrchr(full,'/');
    if (!base || !base[1] || !strcmp(base+1,".") || !strcmp(base+1,"..") ||
        !join_path(expected,active->directory,base+1) || strcmp(expected,full)) {
        strcpy(V_notice,"Invalid Delete target."); return 0;
    }
    /* Retain native USB mountpoint directories even after unmounting. */
    if (strlen(full)==5 && !strncmp(full,"/usb",4) &&
        full[4]>='0' && full[4]<='3') {
        strcpy(V_notice,"Cannot delete a USB mount point."); return 0;
    }
    if (!tree_mount_ok(full,1)) return 0;
    if (!usb_path_ok(full,1)) {
        strcpy(V_notice,"USB must be mounted read/write."); return 0;
    }
    if (lstat(full,st)!=0) { operation_error("Delete",errno); return 0; }
    if (!S_ISREG(st->st_mode) && !S_ISDIR(st->st_mode)) {
        strcpy(V_notice,"Delete supports ordinary files and folders only."); return 0;
    }
    if (st->st_dev!=active->dir_identity.st_dev) {
        strcpy(V_notice,"Cannot delete across filesystem boundaries."); return 0;
    }
    if (S_ISDIR(st->st_mode)) {
        n=strlen(full);
        for (v=views;v;v=v->next) {
            if (!v->v_drive_mode && v->dir_valid &&
                (same_node(&v->dir_identity,st) ||
                (!strncmp(v->directory,full,n) &&
                (!v->directory[n] || v->directory[n]=='/')))) {
                strcpy(V_notice,"Close windows browsing this folder before deleting it.");
                return 0;
            }
        }
    }
    return 1;
}

/* Escaped exact filename for a two-line confirmation, without invisible
 * control bytes or an ambiguous ellipsis. Widen the window if needed. */
static int delete_name_lines(char *first,char *second)
{
    const unsigned char *p;
    char escaped[PATH_LEN*4],*q;
    const char *base;
    static const char hex[]="0123456789ABCDEF";
    int w,cw,limit,n;
    base=strrchr(active->pending,'/');
    p=(const unsigned char *)(base ? base+1 : active->pending);
    q=escaped;
    while (*p) {
        if (*p>=32 && *p<127 && *p!='\\') *q++=(char)*p;
        else { *q++='\\'; *q++='x'; *q++=hex[*p>>4]; *q++=hex[*p&15]; }
        ++p;
    }
    *q='\0';
    w=V_width-20;
    cw=font->max_bounds.width; if (cw<1) cw=6;
    limit=(w-20)/cw;
    if (limit<1) return 0;
    if (limit>=PATH_LEN) limit=PATH_LEN-1;
    n=(int)strlen(escaped);
    if (n>2*limit) return 0;
    if (n<limit) limit=n;
    memcpy(first,escaped,(size_t)limit); first[limit]='\0';
    strcpy(second,escaped+limit);
    return 1;
}
static void clear_delete(void)
{
    free_items(active->delete_items,active->delete_count);
    active->delete_items=NULL; active->delete_count=0;
}
static void delete_request(void)
{
    Entry *e;
    struct stat st;
    char full[PATH_LEN],first[PATH_LEN],second[PATH_LEN];
    int i,count;
    if (!selection_eligible(0)) {
        strcpy(V_notice,"Select ordinary files or folders to delete."); return;
    }
    clear_delete();
    count=selected_count();
    active->delete_items=(FileItem *)calloc((size_t)count,sizeof(FileItem));
    if (!active->delete_items) { strcpy(V_notice,"Not enough memory to delete selection."); return; }
    for (i=0;i<V_count;++i) if (V_entries[i].marked) {
        e=&V_entries[i];
        if (!join_path(full,active->directory,e->name)) {
            strcpy(V_notice,"Invalid Delete target."); clear_delete(); return;
        }
        if (!delete_checks(full,&st)) { clear_delete(); return; }
        if (!entry_matches(e,&st)) {
            strcpy(V_notice,"Entry changed; Refresh before deleting.");
            clear_delete(); return;
        }
        if (!save_item(&active->delete_items[active->delete_count],full,&st)) {
            strcpy(V_notice,"Not enough memory to delete selection.");
            clear_delete(); return;
        }
        ++active->delete_count;
    }
    if (count==1) {
        strcpy(active->pending,active->delete_items[0].path);
        active->target_identity=active->delete_items[0].identity;
        if (!delete_name_lines(first,second)) {
            strcpy(V_notice,"Widen window to confirm the complete filename.");
            clear_delete(); return;
        }
    }
    active->prompt=PROMPT_DELETE;
    active->prompt_time=input_time;
    active->prompt_painted=0;
    XSetInputFocus(dpy,V_win,RevertToParent,input_time);
}
static int delete_item_ok(const FileItem *item,struct stat *st)
{
    if (!delete_checks(item->path,st)) return 0;
    if (!delete_same(&item->identity,st)) {
        strcpy(V_notice,"Entry changed; Delete cancelled. Refresh first."); return 0;
    }
    return 1;
}
static void delete_confirmed(void)
{
    struct stat st;
    Tree *trees;
    FileItem *item;
    char first[PATH_LEN],second[PATH_LEN],result[160];
    int i,n,prepared,count,total;
    n=prepared=total=0; count=active->delete_count;
    if (!count) return;
    if (count==1 && !delete_name_lines(first,second)) {
        strcpy(V_notice,"Widen window to confirm the complete filename."); clear_delete(); return;
    }
    trees=(Tree *)calloc((size_t)count,sizeof(*trees));
    if (!trees) { clear_delete(); tree_error("Not enough memory to delete selection."); return; }
    work_begin();
    for (i=0;i<count;++i) {
        item=&active->delete_items[i];
        if (!delete_item_ok(item,&st) || !tree_prepare(&trees[i],item,1) ||
            !same_node(&trees[i].first->root_parent,&active->dir_identity)) break;
        total+=trees[i].count;
        if (total>TREE_LIMIT) { tree_error("Too many selected tree entries (8192 limit)."); break; }
        ++prepared;
    }
    if (prepared==count) for (i=0;i<count;++i) {
        item=&active->delete_items[i];
        if (!delete_item_ok(item,&st)) break;
        invalidate_clip_path(item->path,&st);
        if (!tree_remove(&trees[i],active->directory,&active->dir_identity,NULL)) break;
        ++n;
    }
    work_end();
    for (i=0;i<count;++i) tree_free(&trees[i]);
    free(trees);
    if (n==count) sprintf(result,"%d item%s deleted.",n,n==1?"":"s");
    else sprintf(result,"%d deleted; stopped: %.110s",n,V_notice);
    clear_delete();
    refresh_file_views();
    strcpy(V_notice,result);
}

static void finish_prompt(int accept)
{
    int kind;
    char full[PATH_LEN], *p;
    kind = active->prompt;
    active->prompt = active->prompt_painted = 0;
    if (kind == PROMPT_NOTICE || kind == PROMPT_USB_WARNING) return;
    if (!accept) {
        if (kind==PROMPT_DELETE) clear_delete();
        strcpy(V_notice,"Cancelled.");
        if (kind==PROMPT_REPLACE) paste_summary(0);
        return;
    }
    if (kind == PROMPT_DELETE) { delete_confirmed(); return; }
    if (kind == PROMPT_RENAME) { rename_confirmed(); return; }
    if (kind == PROMPT_REPLACE) {
        if (active->clip_generation != clip_generation ||
            active->paste_index>=clip_count) {
            strcpy(V_notice,"Clipboard changed; choose Paste again."); paste_summary(0); return;
        }
        work_begin();
        {
            int ok=paste_file(&clipboard[active->paste_index],active->pending,&active->target_identity);
            work_end();
            if (!ok) { paste_summary(0); return; }
        }
        ++active->paste_index; ++active->paste_done;
        paste_continue();
    } else if (kind == PROMPT_FOLDER) {
        if (!destination_ok()) return;
        p = active->input;
        if (!*p || !strcmp(p,".") || !strcmp(p,"..") || strchr(p,'/') ||
            !join_path(full,active->directory,p)) {
            strcpy(V_notice,"Enter one valid folder name."); return;
        }
        if (mkdir(full,0777) != 0) { operation_error("New Folder",errno); return; }
        read_directory();
        strcpy(V_notice,"Folder created.");
    }
}
static void prompt_geometry(int *x,int *y,int *w)
{
    *w = V_width - 20;
    if (active->prompt!=PROMPT_DELETE && *w > 480) *w = 480;
    *x = (V_width-*w)/2; *y = (V_height-112)/2;
}
static void draw_prompt(void)
{
    int x,y,w,cw,limit,cursor,delete_fit;
    char first[PATH_LEN],second[PATH_LEN];
    const char *base;
    if (!active->prompt) return;
    prompt_geometry(&x,&y,&w);
    fill(x,y,w,112,grey); raised_border(x,y,w,112);
    ink(black);
    if (active->prompt == PROMPT_USB_WARNING) {
        label(x+10,y+20,w-20,"USB WARNING - Do not remove");
        label(x+10,y+43,w-20,"Unmount or mount verification failed.");
        base=strstr(V_notice,"do not remove. ");
        label(x+10,y+61,w-20,base && base[15] ? base+15 : V_notice);
        raised_border(x+(w-100)/2,y+72,100,28);
        ink(black);
        label(x+(w-100)/2+40,y+91,60,"OK");
        active->prompt_painted=1;
        return;
    }
    if (active->prompt == PROMPT_NOTICE) {
        label(x+10,y+20,w-20,"Read-only drive");
        label(x+10,y+43,w-20,"This drive is read-only.");
        label(x+10,y+61,w-20,"You cannot write here.");
        raised_border(x+(w-100)/2,y+72,100,28);
        ink(black);
        label(x+(w-100)/2+40,y+91,60,"OK");
        active->prompt_painted=1;
        return;
    }
    delete_fit=1;
    if (active->prompt == PROMPT_DELETE) {
        if (active->delete_count>1) {
            sprintf(first,"Delete %d selected items?",active->delete_count);
            label(x+10,y+20,w-20,first);
            label(x+10,y+38,w-20,"Includes off-screen selections.");
            label(x+10,y+52,w-20,"Includes all folder contents.");
        } else {
            label(x+10,y+20,w-20,S_ISDIR(active->target_identity.st_mode) ?
                "Delete folder AND all its contents?" : "Permanently delete this file?");
            delete_fit=delete_name_lines(first,second);
            if (delete_fit) {
                label(x+10,y+38,w-20,first);
                label(x+10,y+52,w-20,second);
            } else label(x+10,y+45,w-20,"Widen window to see the complete name.");
        }
        label(x+10,y+67,w-20,"This cannot be undone.");
    } else if (active->prompt == PROMPT_FOLDER || active->prompt == PROMPT_RENAME) {
        label(x+10,y+20,w-20,active->prompt==PROMPT_RENAME ? "Rename: enter new name" : "New Folder: enter folder name");
        fill(x+10,y+29,w-20,26,white); ink(black);
        frame(x+10,y+29,w-20,26);
        base = active->input;
        cw = font->max_bounds.width; if (cw < 1) cw = 6;
        /* Leave a character cell for a visible, non-blinking caret. */
        limit = (w-30)/cw - 1;
        if (limit < 1) limit = 1;
        if (strlen(base) > (size_t)limit)
            base += strlen(base) - (size_t)limit;
        label(x+15,y+47,w-30,base);
        cursor = x+15 + XTextWidth(font, base, (int)strlen(base));
        if (cursor > x+w-14) cursor = x+w-14;
        ink(black);
        line(cursor,y+33,cursor,y+51);
    } else {
        if (clip_count>1 && active->clip_generation==clip_generation) {
            sprintf(first,"File %d of %d exists. Replace it?",active->paste_index+1,clip_count);
            label(x+10,y+20,w-20,first);
        } else label(x+10,y+20,w-20,"File exists. Replace it?");
        base = strrchr(active->pending,'/');
        label(x+10,y+45,w-20,base ? base+1 : active->pending);
    }
    raised_border(x+10,y+72,100,28);
    raised_border(x+w-110,y+72,100,28);
    ink(black);
    if (!delete_fit) ink(disabled_ink);
    label(x+20,y+91,80,active->prompt == PROMPT_FOLDER ? "Create" :
        active->prompt == PROMPT_DELETE ? "Delete" : active->prompt==PROMPT_RENAME ? "Rename" : "Replace");
    ink(black);
    if (active->prompt==PROMPT_DELETE)
        frame(x+w-108,y+74,96,24); /* Cancel is the safe default. */
    label(x+w-100,y+91,80,"Cancel");
    active->prompt_painted = 1;
}
static void prompt_click(int px,int py,unsigned int b)
{
    int x,y,w;
    if (b != Button1 || !active->prompt_painted) return;
    prompt_geometry(&x,&y,&w);
    if (active->prompt == PROMPT_NOTICE || active->prompt == PROMPT_USB_WARNING) {
        if (px>=x+(w-100)/2 && px<x+(w+100)/2 &&
            py>=y+72 && py<y+100) finish_prompt(0);
        return;
    }
    if ((active->prompt == PROMPT_FOLDER || active->prompt == PROMPT_RENAME) &&
        px >= x+10 && px < x+w-10 && py >= y+29 && py < y+55) {
        /* Reacquire keyboard focus when the text box is clicked. */
        XSetInputFocus(dpy, V_win, RevertToParent, input_time);
        return;
    }
    if (py < y+72 || py >= y+100) return;
    if (px >= x+10 && px < x+110) {
        if (input_time - active->prompt_time > 500) finish_prompt(1);
    }
    else if (px >= x+w-110 && px < x+w-10) finish_prompt(0);
}
static void prompt_key(XKeyEvent *event)
{
    KeySym key;
    char chars[16];
    int n,i;
    size_t len;
    n = XLookupString(event,chars,sizeof(chars),&key,NULL);
    if (key == XK_Escape) { finish_prompt(0); return; }
    if (!active->prompt_painted) return;
    if (active->prompt == PROMPT_NOTICE || active->prompt == PROMPT_USB_WARNING) {
        if (key == XK_Return) finish_prompt(0);
        return;
    }
    if (active->prompt == PROMPT_DELETE) {
        /* No keyboard accelerator for this permanent operation. */
        if (key==XK_Return || key==XK_n || key==XK_N) finish_prompt(0);
        return;
    }
    if (active->prompt == PROMPT_REPLACE) {
        if (key == XK_y || key == XK_Y) finish_prompt(1);
        else if (key == XK_n || key == XK_N || key == XK_Return) finish_prompt(0);
        return;
    }
    if (key == XK_Return) { finish_prompt(1); return; }
    len = strlen(active->input);
    if (key == XK_BackSpace || key == XK_Delete) {
        if (len) active->input[len-1] = '\0';
        return;
    }
    for (i=0; i<n && len < sizeof(active->input)-1; ++i)
        if ((unsigned char)chars[i] >= 32 && (unsigned char)chars[i] < 127)
            active->input[len++] = chars[i];
    active->input[len] = '\0';
}

/* An in-window context menu, drawn with the same lightweight Xlib
 * primitives as the toolbar. No extra window or animation. Preference
 * pages briefly grab clicks so an outside click can apply the settings. */
#define MENU_ROW_H 22
#define MENU_PAD 3
enum {
    MENU_OPEN = 1, MENU_RO, MENU_RW, MENU_UNMOUNT,
    MENU_DESKTOP, MENU_MOUNT_DESKTOP, MENU_CONFIRM_RW, MENU_CANCEL,
    MENU_NEW_WINDOW, MENU_COPY, MENU_PASTE, MENU_FOLDER,
    MENU_SORT, MENU_VIEW,
    MENU_SORT_NAME, MENU_SORT_DATE, MENU_SORT_TYPE, MENU_SORT_SIZE,
    MENU_ASC, MENU_DESC, MENU_FOLDERS,
    MENU_COL_SIZE, MENU_COL_TYPE, MENU_COL_DATE, MENU_COL_OWNER,
    MENU_COL_GROUP, MENU_COL_PERM, MENU_HIDDEN,
    MENU_APPLY, MENU_PREF_CANCEL, MENU_COL_NAME, MENU_DELETE,
    MENU_SELECT_ALL, MENU_CLEAR_SELECTION, MENU_CUT, MENU_RENAME
};

static void select_all(void);
static void clear_selection(void);

static const char *menu_label(int action)
{
    switch (action) {
    case MENU_OPEN: return "Open";
    case MENU_NEW_WINDOW: return "Open in New Window";
    case MENU_COPY: return "Copy";
    case MENU_CUT: return "Cut";
    case MENU_RENAME: return "Rename...";
    case MENU_PASTE: return "Paste Here";
    case MENU_FOLDER: return "New Folder";
    case MENU_SORT: return "Sort By >";
    case MENU_VIEW: return "View >";
    case MENU_APPLY: return "OK";
    case MENU_PREF_CANCEL: return "Cancel";
    case MENU_COL_NAME: return "[x] Name (always)";
    case MENU_DELETE: return "Delete...";
    case MENU_SELECT_ALL: return "Select All";
    case MENU_CLEAR_SELECTION: return "Clear Selection";
    case MENU_SORT_NAME: return active->pending_sort==SORT_NAME ? "[x] Name" : "[ ] Name";
    case MENU_SORT_DATE: return active->pending_sort==SORT_DATE ? "[x] Date modified" : "[ ] Date modified";
    case MENU_SORT_TYPE: return active->pending_sort==SORT_TYPE ? "[x] Type" : "[ ] Type";
    case MENU_SORT_SIZE: return active->pending_sort==SORT_SIZE ? "[x] Size" : "[ ] Size";
    case MENU_ASC: return !active->pending_desc ? "[x] Ascending" : "[ ] Ascending";
    case MENU_DESC: return active->pending_desc ? "[x] Descending" : "[ ] Descending";
    case MENU_FOLDERS: return active->pending_folders ? "[x] Folders first" : "[ ] Folders first";
    case MENU_COL_SIZE: return active->pending_columns&COL_SIZE ? "[x] Size" : "[ ] Size";
    case MENU_COL_TYPE: return active->pending_columns&COL_TYPE ? "[x] Type" : "[ ] Type";
    case MENU_COL_DATE: return active->pending_columns&COL_DATE ? "[x] Date modified" : "[ ] Date modified";
    case MENU_COL_OWNER: return active->pending_columns&COL_OWNER ? "[x] Owner" : "[ ] Owner";
    case MENU_COL_GROUP: return active->pending_columns&COL_GROUP ? "[x] Group" : "[ ] Group";
    case MENU_COL_PERM: return active->pending_columns&COL_PERM ? "[x] Permissions" : "[ ] Permissions";
    case MENU_HIDDEN: return active->pending_hidden ? "[x] Show hidden files" : "[ ] Show hidden files";
    case MENU_RO: return "Mount read-only";
    case MENU_RW: return "Mount read/write";
    case MENU_UNMOUNT: return "Unmount";
    case MENU_DESKTOP: return "Show on desktop";
    case MENU_MOUNT_DESKTOP: return "Mount and show on desktop";
    case MENU_CONFIRM_RW: return V_confirm_label;
    case MENU_CANCEL: return "Cancel";
    }
    return "";
}

static int menu_enabled(int action)
{
    if (action == MENU_PASTE) return !V_drive_mode && clip_count>0;
    if (action == MENU_FOLDER) return !V_drive_mode;
    if (action == MENU_SELECT_ALL) return !V_drive_mode && V_count>0;
    if (action == MENU_CLEAR_SELECTION) return !V_drive_mode && selected_count()>0;
    if (action == MENU_COL_NAME) return 0;
    if (action >= MENU_SORT && action <= MENU_PREF_CANCEL) return !V_drive_mode;
    if (V_chosen < 0 || V_chosen >= V_count || V_chosen != V_menu_target)
        return 0;
    switch (action) {
    case MENU_OPEN:
    case MENU_NEW_WINDOW: return selected_count()==1 && V_entries[V_chosen].directory &&
                                 !V_entries[V_chosen].usb_blocked;
    case MENU_COPY: case MENU_CUT: return selection_eligible(1);
    case MENU_RENAME: return selected_count()==1 && selection_eligible(1);
    case MENU_DELETE: return selection_eligible(0);
    case MENU_RO:
    case MENU_RW: return can_usb_action(1);
    case MENU_UNMOUNT: return can_usb_action(2);
    case MENU_CONFIRM_RW:
        return can_usb_action(1) && V_rw_pending >= 0 &&
               V_entries[V_chosen].usb_id == V_rw_pending;
    case MENU_CANCEL: return 1;
    /* Reserved future desktop integration; not implemented. */
    default: return 0;
    }
}

static void dismiss_menu(void)
{
    if (active->menu_grabbed) {
        XUngrabPointer(dpy,CurrentTime);
        active->menu_grabbed=0;
    }
    V_menu_count = 0;
    active->menu_page=0;
    V_menu_painted = 0;
    V_menu_target = -1;
    V_last_click = -1;
    if (V_rw_pending >= 0) V_notice[0] = '\0';
    V_rw_pending = -1;
}

/* Menus stay inside the window. Preference pages replace the top-level
 * menu with staged choices and OK/Cancel rows. */
static void layout_menu(int x,int y)
{
    int i,w,cw;
    cw=font->max_bounds.width; if (cw<1) cw=6;
    V_menu_w=130;
    for (i=0;i<V_menu_count;++i) {
        w=(int)strlen(menu_label(V_menu_items[i]))*cw+24;
        if (w>V_menu_w) V_menu_w=w;
    }
    active->menu_row_h=MENU_ROW_H;
    if (V_menu_count && V_menu_count*MENU_ROW_H+2*MENU_PAD>V_height)
        active->menu_row_h=(V_height-2*MENU_PAD)/V_menu_count;
    V_menu_h=2*MENU_PAD+V_menu_count*active->menu_row_h;
    if (V_width<V_menu_w) V_menu_w=V_width;
    if (active->menu_row_h<16 || V_menu_w<30) { dismiss_menu(); return; }
    V_menu_x=x; V_menu_y=y;
    if (V_menu_x+V_menu_w>V_width) V_menu_x=V_width-V_menu_w;
    if (V_menu_y+V_menu_h>V_height) V_menu_y=V_height-V_menu_h;
    if (V_menu_x<0) V_menu_x=0;
    if (V_menu_y<0) V_menu_y=0;
    V_menu_painted=0;
}
static void background_menu(int x,int y,int path_menu)
{
    V_menu_items[V_menu_count++]=MENU_PASTE;
    V_menu_items[V_menu_count++]=MENU_FOLDER;
    V_menu_items[V_menu_count++]=MENU_SELECT_ALL;
    if (path_menu) {
        V_menu_items[V_menu_count++]=MENU_SORT;
        V_menu_items[V_menu_count++]=MENU_VIEW;
    }
    layout_menu(x,y);
}
static void show_menu(int x, int y, int path_menu)
{
    dismiss_menu();
    V_menu_target=V_chosen;
    if (V_drive_mode) {
        if (V_chosen<0 || V_chosen>=V_count) return;
        if (V_entries[V_chosen].usb_id>=0 && !V_entries[V_chosen].directory) {
            V_menu_items[V_menu_count++]=MENU_RO;
            V_menu_items[V_menu_count++]=MENU_RW;
            V_menu_items[V_menu_count++]=MENU_MOUNT_DESKTOP;
        } else {
            V_menu_items[V_menu_count++]=MENU_OPEN;
            V_menu_items[V_menu_count++]=MENU_NEW_WINDOW;
            if (V_entries[V_chosen].usb_action==2)
                V_menu_items[V_menu_count++]=MENU_UNMOUNT;
            V_menu_items[V_menu_count++]=MENU_DESKTOP;
        }
    } else if (V_chosen>=0 && V_chosen<V_count) {
        if (selected_count()==1 && V_entries[V_chosen].directory) {
            V_menu_items[V_menu_count++]=MENU_OPEN;
            V_menu_items[V_menu_count++]=MENU_NEW_WINDOW;
        }
        V_menu_items[V_menu_count++]=MENU_COPY;
        V_menu_items[V_menu_count++]=MENU_CUT;
        V_menu_items[V_menu_count++]=MENU_RENAME;
        V_menu_items[V_menu_count++]=MENU_DELETE;
        V_menu_items[V_menu_count++]=MENU_SELECT_ALL;
        V_menu_items[V_menu_count++]=MENU_CLEAR_SELECTION;
    } else {
        background_menu(x,y,path_menu);
        return;
    }
    layout_menu(x,y);
}
static void show_submenu(int action)
{
    int x,y,i,first,last;
    x=V_menu_x; y=V_menu_y;
    V_menu_count=0;
    active->menu_page=action;
    active->pending_sort=active->sort_key;
    active->pending_desc=active->descending;
    active->pending_folders=active->folders_first;
    active->pending_columns=active->columns;
    active->pending_hidden=active->show_hidden;
    if (action==MENU_VIEW) V_menu_items[V_menu_count++]=MENU_COL_NAME;
    first=action==MENU_SORT ? MENU_SORT_NAME : MENU_COL_SIZE;
    last=action==MENU_SORT ? MENU_FOLDERS : MENU_HIDDEN;
    for (i=first;i<=last;++i) V_menu_items[V_menu_count++]=i;
    V_menu_items[V_menu_count++]=MENU_APPLY;
    V_menu_items[V_menu_count++]=MENU_PREF_CANCEL;
    layout_menu(x,y);
    /* Capture a click on the desktop or another application's window as
     * an outside click. No server grab; release on every exit path. */
    if (V_menu_count) XSetInputFocus(dpy,V_win,RevertToParent,input_time);
    if (V_menu_count &&
        XGrabPointer(dpy,V_win,False,ButtonPressMask,GrabModeAsync,
            GrabModeAsync,None,None,input_time)==GrabSuccess)
        active->menu_grabbed=1;
}
static void apply_preferences(void)
{
    int sort_changed,hidden_changed,columns_changed;
    sort_changed=active->sort_key!=active->pending_sort ||
        active->descending!=active->pending_desc ||
        active->folders_first!=active->pending_folders;
    hidden_changed=active->show_hidden!=active->pending_hidden;
    columns_changed=active->columns!=active->pending_columns;
    active->sort_key=active->pending_sort;
    active->descending=active->pending_desc;
    active->folders_first=active->pending_folders;
    active->show_hidden=active->pending_hidden;
    active->columns=active->pending_columns;
    dismiss_menu();
    if (hidden_changed) read_directory();
    else if (sort_changed) {
        if (V_count>1) qsort(V_entries,(size_t)V_count,sizeof(Entry),compare_entries);
        { int i; for (i=0;i<V_count;++i) V_entries[i].marked=0; }
        V_chosen=V_last_click=active->anchor=-1; V_first=0;
    }
    if (columns_changed) fit_columns();
    scroll_to(V_first);
}
static void change_preference(int action)
{
    if (action>=MENU_SORT_NAME && action<=MENU_SORT_SIZE)
        active->pending_sort=action-MENU_SORT_NAME;
    else if (action==MENU_ASC || action==MENU_DESC)
        active->pending_desc=action==MENU_DESC;
    else if (action==MENU_FOLDERS)
        active->pending_folders=!active->pending_folders;
    else if (action==MENU_HIDDEN)
        active->pending_hidden=!active->pending_hidden;
    else if (action>=MENU_COL_SIZE && action<=MENU_COL_PERM)
        active->pending_columns^=1U<<(action-MENU_COL_SIZE);
}

static void draw_menu(void)
{
    int i, y;
    if (V_menu_count == 0) return;
    fill(V_menu_x, V_menu_y, V_menu_w, V_menu_h, grey);
    raised_border(V_menu_x, V_menu_y, V_menu_w, V_menu_h);
    for (i = 0; i < V_menu_count; ++i) {
        y = V_menu_y + MENU_PAD + i * active->menu_row_h;
        ink(menu_enabled(V_menu_items[i]) ? black : disabled_ink);
        label(V_menu_x + 10, y + (active->menu_row_h<19 ? active->menu_row_h-3 : 15), V_menu_w - 20,
              menu_label(V_menu_items[i]));
    }
    V_menu_painted = 1;
}

static void menu_click(int x, int y, unsigned int mouse_button)
{
    int row, action, eligible;
    if (!V_menu_count) return;
    if (x < V_menu_x + MENU_PAD || x >= V_menu_x + V_menu_w - MENU_PAD ||
        y < V_menu_y + MENU_PAD || y >= V_menu_y + V_menu_h - MENU_PAD) {
        if (V_menu_painted && (mouse_button==Button1 || mouse_button==Button3) && active->menu_page)
            apply_preferences();
        else if (!active->menu_page || mouse_button==Button1)
            dismiss_menu();
        return;
    }
    if (mouse_button!=Button1) {
        if (!active->menu_page) dismiss_menu();
        return;
    }
    /* Never execute an item selected before its menu has been displayed. */
    if (!V_menu_painted) return;
    row = (y - V_menu_y - MENU_PAD) / active->menu_row_h;
    if (row < 0 || row >= V_menu_count) {
        dismiss_menu();
        return;
    }
    action = V_menu_items[row];
    if (!menu_enabled(action)) return;
    if (action == MENU_SORT || action == MENU_VIEW) {
        show_submenu(action); return;
    }
    if (action==MENU_APPLY) { apply_preferences(); return; }
    if (action==MENU_PREF_CANCEL) { dismiss_menu(); return; }
    if (action>=MENU_SORT_NAME && action<=MENU_HIDDEN) {
        change_preference(action);
        draw_menu(); XFlush(dpy); /* Only the menu changes until Apply. */
        return;
    }
    if (action == MENU_RW) {
        V_rw_pending = V_entries[V_chosen].usb_id;
        sprintf(V_confirm_label, "Confirm RW for USB %d", V_rw_pending);
        /* Confirmation is deliberately in a DIFFERENT row from Mount RW.
         * A double-click on Mount RW will cancel, never confirm. */
        V_menu_items[0] = MENU_CONFIRM_RW;
        V_menu_items[1] = MENU_CANCEL;
        V_menu_count = 2;
        V_menu_h = 2 * MENU_PAD + V_menu_count * MENU_ROW_H;
        V_menu_painted = 0;
        sprintf(V_notice, "Mount USB %d read/write? Confirm or Cancel.", V_rw_pending);
        return;
    }
    eligible = menu_enabled(action);
    dismiss_menu();
    if (!eligible) return;
    switch (action) {
    case MENU_OPEN: open_chosen(); break;
    case MENU_NEW_WINDOW: open_new(); break;
    case MENU_COPY: copy_selected(); break;
    case MENU_CUT: cut_selected(); break;
    case MENU_RENAME: rename_request(); break;
    case MENU_DELETE: delete_request(); break;
    case MENU_SELECT_ALL: select_all(); break;
    case MENU_CLEAR_SELECTION: clear_selection(); break;
    case MENU_PASTE: paste_request(); break;
    case MENU_FOLDER: folder_request(); break;
    case MENU_RO: usb_change(0, 0); break;
    case MENU_CONFIRM_RW: usb_change(0, 1); break;
    case MENU_UNMOUNT: usb_change(1, 0); break;
    case MENU_CANCEL:
        strcpy(V_notice, "Read/write mount cancelled.");
        break;
    default: break;
    }
}

static void small_icon(int x, int y, int kind)
{
    ink(black);
    if (kind == KIND_FOLDER) {
        frame(x, y + 4, 17, 12);
        line(x, y + 4, x, y + 1);
        line(x, y + 1, x + 7, y + 1);
        line(x + 7, y + 1, x + 10, y + 4);
    } else if (kind == KIND_ARCHIVE) {
        frame(x+3,y,12,17);
        line(x+9,y+1,x+9,y+12);
        line(x+6,y+3,x+9,y+3);
        line(x+9,y+6,x+12,y+6);
        line(x+6,y+9,x+9,y+9);
        frame(x+7,y+12,5,4);
    } else if (kind == KIND_PROGRAM) {
        frame(x,y+2,17,14);
        line(x,y+5,x+16,y+5);
        line(x+6,y+7,x+6,y+13);
        line(x+6,y+7,x+12,y+10);
        line(x+12,y+10,x+6,y+13);
    } else {
        frame(x + 3, y, 12, 17);
        line(x + 6, y + 5, x + 11, y + 5);
        line(x + 6, y + 8, x + 11, y + 8);
        line(x + 6, y + 11, x + 11, y + 11);
    }
}

static int cell_width(void)
{
    int cw;
    cw = font->max_bounds.width;
    return cw > 0 ? cw : 6;
}

/* Column widths in fixed-font character cells. Name is always visible.
 * A manually narrowed window proportionately clips text, not rows. */
static const unsigned int column_bits[N_COLUMNS] = {
    COL_SIZE,COL_TYPE,COL_DATE,COL_OWNER,COL_GROUP,COL_PERM
};
static const char *column_titles[N_COLUMNS] = {
    "Size (B)","Type","Date modified","Owner","Group","Permissions"
};
static const int column_cells[N_COLUMNS] = {13,16,19,12,12,13};

static int detail_width(void)
{
    int i,n,chars,width;
    chars=20;
    for (i=0;i<V_count;++i) {
        n=(int)strlen(V_entries[i].name)+1;
        if (n>chars) chars=n;
    }
    if (chars>42) chars=42;
    for (i=0;i<N_COLUMNS;++i)
        if (active->columns & column_bits[i]) chars+=column_cells[i];
    width=chars*cell_width()+BAR_W+44;
    if (width<420) width=420;
    if (!active->columns && width>480) width=480;
    return width;
}
static void fit_columns(void)
{
    int w,max;
    if (V_drive_mode) return;
    w=detail_width();
    max=DisplayWidth(dpy,DefaultScreen(dpy))-60;
    if (max<320) max=320;
    if (w>max) w=max;
    if (w!=V_width) XResizeWindow(dpy,V_win,(unsigned int)w,(unsigned int)V_height);
}
static void detail_columns(int barx,int *name_w,int *widths)
{
    int i,total,room,remaining,cw;
    cw=cell_width();
    room=barx-37; if (room<0) room=0;
    total=0;
    for (i=0;i<N_COLUMNS;++i)
        if (active->columns&column_bits[i]) total+=column_cells[i]*cw;
    *name_w=room-total;
    if (*name_w<16*cw) *name_w=16*cw;
    if (*name_w>room) *name_w=room;
    remaining=room-*name_w;
    for (i=0;i<N_COLUMNS;++i) {
        widths[i]=0;
        if ((active->columns&column_bits[i]) && total)
            widths[i]=(int)((long)remaining*column_cells[i]*cw/total);
    }
}
static void permission_string(mode_t m,char *out)
{
    int i;
    static const mode_t bits[]={0400,0200,0100,0040,0020,0010,0004,0002,0001};
    static const char rwx[]="rwxrwxrwx";
    out[0]='-';
    if (S_ISDIR(m)) out[0]='d';
    else if (S_ISLNK(m)) out[0]='l';
    else if (S_ISCHR(m)) out[0]='c';
    else if (S_ISBLK(m)) out[0]='b';
    else if (S_ISFIFO(m)) out[0]='p';
#ifdef S_ISSOCK
    else if (S_ISSOCK(m)) out[0]='s';
#endif
    for (i=0;i<9;++i) out[i+1]=(m&bits[i]) ? rwx[i] : '-';
    if (m&S_ISUID) out[3]=(m&0100)?'s':'S';
    if (m&S_ISGID) out[6]=(m&0010)?'s':'S';
#ifdef S_ISVTX
    if (m&S_ISVTX) out[9]=(m&0001)?'t':'T';
#endif
    out[10]='\0';
}
/* Bounded user/group cache avoids repeated /etc/passwd and /etc/group
 * scanning during every redraw. Numeric IDs remain visible if not found. */
typedef struct {
    unsigned long id;
    int used;
    char name[32];
} IdName;
static void id_name(unsigned long id,int group,char *out)
{
    static IdName users[32],groups[32];
    static int upos,gpos;
    IdName *cache,*slot;
    int i;
    struct passwd *pw;
    struct group *gr;
    cache=group?groups:users;
    for (i=0;i<32;++i) {
        if (cache[i].used && cache[i].id==id) { strcpy(out,cache[i].name); return; }
    }
    if (group) { slot=&cache[gpos]; gpos=(gpos+1)%32; }
    else { slot=&cache[upos]; upos=(upos+1)%32; }
    slot->used=1; slot->id=id;
    sprintf(slot->name,"%lu",id);
    if (group) {
        gr=getgrgid((gid_t)id);
        if (gr && gr->gr_name) sprintf(slot->name,"%.31s",gr->gr_name);
    } else {
        pw=getpwuid((uid_t)id);
        if (pw && pw->pw_name) sprintf(slot->name,"%.31s",pw->pw_name);
    }
    strcpy(out,slot->name);
}
static void column_value(const Entry *e,int column,char *out)
{
    struct tm *t;
    const char *ext;
    strcpy(out,"--");
    if (column==1) {
        ext=extension(e->name);
        if (*ext && (e->kind==KIND_FILE || e->kind==KIND_ARCHIVE || e->kind==KIND_PROGRAM)) {
            sprintf(out,"%.6s %s",ext,kind_label(e->kind));
        } else strcpy(out,kind_label(e->kind));
        return;
    }
    if (!e->stat_valid) return;
    switch(column) {
    case 0: if (!e->directory) sprintf(out,"%ld",e->size); break;
    case 2:
        t=localtime(&e->modified);
        if (t) {
            sprintf(out,"%04d-%02d-%02d %02d:%02d",t->tm_year+1900,
                    t->tm_mon+1,t->tm_mday,t->tm_hour,t->tm_min);
        }
        break;
    case 3: id_name((unsigned long)e->uid,0,out); break;
    case 4: id_name((unsigned long)e->gid,1,out); break;
    case 5: permission_string(e->mode,out); break;
    }
}
static void draw_details_header(int barx)
{
    int i,x,n,w[N_COLUMNS];
    detail_columns(barx,&n,w);
    fill(0,LIST_Y,barx,ROW_H,grey);
    ink(black);
    label(33,LIST_Y+15,n-4,"Name");
    x=33+n;
    for (i=0;i<N_COLUMNS;++i) {
        if (w[i]>0) {
            line(x-3,LIST_Y+2,x-3,LIST_Y+ROW_H-2);
            label(x,LIST_Y+15,w[i]-4,column_titles[i]); x+=w[i];
        }
    }
    line(0,LIST_Y+ROW_H-1,barx,LIST_Y+ROW_H-1);
}
static void draw_details_row(const Entry *e,int baseline,int barx)
{
    int i,x,n,w[N_COLUMNS];
    char value[64];
    detail_columns(barx,&n,w);
    ink(black);
    label(33,baseline,n-4,e->name);
    x=33+n;
    for (i=0;i<N_COLUMNS;++i) {
        if (w[i]>0) {
            column_value(e,i,value);
            label(x,baseline,w[i]-4,value);
            x+=w[i];
        }
    }
}

static int drive_column(void)
{
    int i, widest, n;
    widest = 110;
    for (i = 0; i < V_count; ++i) {
        n = (int)strlen(V_entries[i].name) * cell_width() + 47;
        if (n > widest) widest = n;
    }
    return widest;
}

static void initial_geometry(int screen, int *x, int *y)
{
    int screen_w, screen_h, i, n, longest, max_w, max_h, wanted;
    screen_w = DisplayWidth(dpy, screen);
    screen_h = DisplayHeight(dpy, screen);
    max_w = screen_w - 60;
    max_h = screen_h - 95; /* leave space for title and bottom panel */
    if (max_w < 320) max_w = 320;
    if (max_h < 174) max_h = 174;
    if (V_drive_mode) {
        longest = 0;
        for (i = 0; i < V_count; ++i) {
            n = (int)strlen(V_entries[i].detail) * cell_width();
            if (n > longest) longest = n;
        }
        V_width = drive_column() + longest + BAR_W + 12;
        wanted = (int)strlen(V_path) * cell_width() + 20;
        if (V_width < wanted) V_width = wanted;
        if (V_width < 420) V_width = 420;
        n = V_count;
        if (n < 3) n = 3;
        V_height = LIST_Y + n * ROW_H + FOOT_H;
    } else {
        /* Start directory windows compact. Fit short names and lists,
         * but cap long listings so two windows can sit side by side.
         * This runs only at creation, not on directory navigation. */
        longest = 0;
        for (i = 0; i < V_count; ++i) {
            n = (int)strlen(V_entries[i].name) * cell_width();
            if (n > longest) longest = n;
        }
        V_width = longest + BAR_W + 48;
        wanted = (int)strlen(V_path) * cell_width() + 24;
        if (V_width < wanted) V_width = wanted;
        if (V_width < 420) V_width = 420;
        if (V_width > 480) V_width = 480;
        if (active->columns) V_width=detail_width();
        n = V_count;
        if (n < 5) n = 5;
        if (n > 8) n = 8;
        V_height = list_top() + n * ROW_H + FOOT_H;
    }
    if (V_width > max_w) V_width = max_w;
    if (V_height > max_h) V_height = max_h;
    *x = screen_w - V_width - 30;
    if (*x < 0) *x = 0;
    *y = 30;
}

static void redraw(void)
{
    int i, y, n, barx, barh, thumb, pos, track, split, top;

    n = rows();
    top=list_top();
    barx = V_width - BAR_W;
    barh = n * ROW_H;
    /* Paint disjoint backgrounds instead of clearing the entire window. */
    fill(0, 0, V_width, TOOL_H, toolbar_ink);
    fill(0, TOOL_H, V_width, top-TOOL_H, path_ink);
    fill(barx, top, BAR_W, barh, grey);
    fill(0, top + barh, V_width, V_height - top - barh, grey);
    button(6, 50, "Up");
    button(63, 80, "Refresh");
    button(150, 70, "Drives");
    ink(black);
    line(0, TOOL_H, V_width, TOOL_H);
    label(8, 48, V_width - 16, V_path);

    if (!V_drive_mode && active->columns) draw_details_header(barx);
    fill(0, top, barx, barh, white);
    split = V_drive_mode ? drive_column() : 0;
    if (split > barx / 2) split = barx / 2;
    for (i = 0; i < n && V_first + i < V_count; ++i) {
        y = top + i * ROW_H;
        if (V_entries[V_first+i].marked) {
            fill(1, y, barx - 2, ROW_H, selected);
            /* Selection remains visible even if X cannot allocate the
             * named highlight colour or uses a monochrome visual. */
            if (!V_drive_mode) {
                ink(black);
                frame(1,y,barx-2,ROW_H);
            }
        }
        if (V_drive_mode) {
            ink(V_entries[V_first+i].usb_blocked ? disabled_ink : black);
            frame(9, y + 5, 17, 12);
            line(12, y + 13, 22, y + 13);
            if (!V_entries[V_first+i].directory)
                line(18, y + 7, 18, y + 15);
            label(33, y + 15, split - 39, V_entries[V_first + i].name);
            label(split, y + 15, barx - split - 6, V_entries[V_first + i].detail);
        } else {
            small_icon(9, y + 3, V_entries[V_first + i].kind);
            if (active->columns) draw_details_row(&V_entries[V_first+i],y+15,barx);
            else label(33, y + 15, barx - 40, V_entries[V_first + i].name);
        }
    }
    if (V_count == 0) {
        ink(black);
        label(10, top + 16, barx - 20, "(no entries)");
    }
    ink(black);
    frame(0, top, barx, barh);
    frame(barx, top, BAR_W, barh);
    /* Scroll bar with arrow buttons and proportional thumb. */
    line(barx, top + 18, V_width, top + 18);
    line(barx, top + barh - 18, V_width, top + barh - 18);
    label(barx + 5, top + 13, BAR_W - 5, "^");
    label(barx + 5, top + barh - 5, BAR_W - 5, "v");
    track = barh - 36;
    if (track > 0) {
        thumb = V_count > n ? (int)(((long)track * n) / V_count) : track;
        if (thumb < 10) thumb = 10;
        if (thumb > track) thumb = track;
        pos = max_first() ? (int)(((long)(track - thumb) * V_first)
                                  / max_first()) : 0;
        fill(barx + 2, top + 18 + pos, BAR_W - 4, thumb, white);
        ink(black);
        frame(barx + 2, top + 18 + pos, BAR_W - 4, thumb);
    }
    draw_footer();
    draw_menu();
    draw_prompt();
    XFlush(dpy);
}
static void draw_footer(void)
{
    int i,n,marked,available;
    char footer[200],*second;
    n=rows();
    fill(0,V_height-FOOT_H,V_width,FOOT_H,grey);
    if (V_notice[0]) {
        sprintf(footer, "%s", V_notice);
    } else if (V_count == 0) {
        strcpy(footer, V_drive_mode ? "0 drives" : "0 items");
    } else {
        i = V_first + n;
        if (i > V_count) i = V_count;
        if (V_drive_mode)
            sprintf(footer, "%d mounted, %d unmounted USB  |  %d-%d",
                    V_mount_count, V_count-V_mount_count, V_first+1, i);
        else {
            marked=selected_count();
            if (marked) sprintf(footer,"%d selected  |  %d items",marked,V_count);
            else sprintf(footer,"%d items  |  Showing %d-%d",V_count,V_first+1,i);
        }
    }
    ink(black);
    available=V_width-(work_busy ? 100 : 16);
    second=work_busy ? strchr(footer,'\n') : NULL;
    if (second) {
        *second++='\0';
        label(8,V_height-16,available,footer);
        label(8,V_height-3,available,second);
    } else label(8,V_height-9,available,footer);
    if (work_busy) {
        raised_border(V_width-84,V_height-FOOT_H+2,80,FOOT_H-4);
        ink(black); label(V_width-73,V_height-9,68,"Cancel");
    }
}

/* Clear only the selection, never the shared file clipboard. */
static void clear_marks(void)
{
    int i;
    for (i=0;i<V_count;++i) V_entries[i].marked=0;
}
static void clear_selection(void)
{
    clear_marks();
    V_chosen=active->anchor=-1;
    V_last_click=-1;
    V_rw_pending=-1;
    V_notice[0]='\0';
}
static void select_row(int i,int reveal)
{
    if (V_count==0) return;
    if (i<0) i=0;
    if (i>=V_count) i=V_count-1;
    clear_marks();
    V_entries[i].marked=1;
    V_chosen=active->anchor=i;
    V_rw_pending=-1; V_notice[0]='\0';
    if (reveal && i<V_first) scroll_to(i);
    if (reveal && i>=V_first+rows()) scroll_to(i-rows()+1);
}
static void extend_selection(int i,unsigned int state,int reveal)
{
    int j,a,b;
    if (i<0 || i>=V_count) return;
    if (V_drive_mode || !(state&(ControlMask|ShiftMask))) {
        select_row(i,reveal); return;
    }
    V_last_click=-1; V_notice[0]='\0'; V_rw_pending=-1;
    if (state&ShiftMask) {
        if (active->anchor<0) active->anchor=V_chosen<0?i:V_chosen;
        a=active->anchor<i?active->anchor:i;
        b=active->anchor>i?active->anchor:i;
        if (!(state&ControlMask)) clear_marks();
        for (j=a;j<=b;++j) V_entries[j].marked=1;
        V_chosen=i;
    } else {
        V_entries[i].marked=!V_entries[i].marked;
        active->anchor=i;
        V_chosen=V_entries[i].marked?i:-1;
        if (V_chosen<0) for (j=0;j<V_count;++j)
            if (V_entries[j].marked) { V_chosen=j; break; }
    }
    if (reveal && i<V_first) scroll_to(i);
    if (reveal && i>=V_first+rows()) scroll_to(i-rows()+1);
}
/* Some ASV clients have received ButtonPress with a zero modifier
 * state despite the server reporting Ctrl/Shift to xev. Prefer the
 * event's original modifiers; otherwise consult the current server
 * state. Only use a live snapshot while the pointer is still on the
 * same directory row, with no retained modifier state between clicks. */
static int key_down(const char keys[32],int code)
{
    return code>0 && code<256 &&
        (((unsigned char)keys[code/8] & (1U<<(code%8)))!=0);
}
static unsigned int live_selection_state(unsigned int state,int row_y)
{
    Window root,child;
    int rx,ry,wx,wy,ok,same_row;
    unsigned int mask,mods,physical;
    char keys[32];
    if (state&(ShiftMask|ControlMask)) return state;
    mask=0; mods=0; physical=0;
    ok=XQueryPointer(dpy,V_win,&root,&child,&rx,&ry,&wx,&wy,&mask);
    same_row=ok && wx>=0 && wx<V_width-BAR_W &&
        wy>=list_top() && wy<list_top()+rows()*ROW_H &&
        (wy-list_top())/ROW_H==(row_y-list_top())/ROW_H;
    if (same_row) {
        mods=mask&(ShiftMask|ControlMask);
        /* A physical keymap snapshot is a second fallback; it uses
         * keycodes mapped by this X server, not hard-coded PC codes. */
        if (!mods || debug_events) {
            memset(keys,0,sizeof(keys));
            XQueryKeymap(dpy,keys);
            if (key_down(keys,shift_left) || key_down(keys,shift_right))
                physical|=ShiftMask;
            if (key_down(keys,ctrl_left) || key_down(keys,ctrl_right))
                physical|=ControlMask;
            if (!mods) mods=physical;
        }
    }
    if (debug_events) {
        fprintf(stderr,"DV live modifiers: pointer=0x%x physical=0x%x same_row=%d effective=0x%x\n",
                mask,physical,same_row,state|mods);
        fflush(stderr);
    }
    return state|mods;
}
/* Modifier-clicks extend or toggle the existing selection. */
static int multi_click(int i,unsigned int state)
{
    if (V_drive_mode || i<0 || i>=V_count) return 0;
    if (!(state&(ControlMask|ShiftMask))) return 0;
    extend_selection(i,state,0);
    return 1;
}
static void select_all(void)
{
    int i;
    if (V_drive_mode || !V_count) return;
    for (i=0;i<V_count;++i) V_entries[i].marked=1;
    active->anchor=0; V_chosen=0; V_last_click=-1; V_notice[0]='\0';
}

/* Offset from the initiating window's live root-relative position.
 * Flip direction at an edge, instead of piling children at the limit.
 * XTranslateCoordinates handles reparenting by OpenLook and other WMs. */
static int cascade_axis(int origin,int limit,int step)
{
    int target;
    if (limit<0) limit=0;
    if (origin<0) origin=0;
    if (origin>limit) origin=limit;
    target=origin+step;
    if (target>=0 && target<=limit) return target;
    target=origin-step;
    if (target>=0 && target<=limit) return target;
    return origin>limit/2 ? 0 : limit;
}
static int cascade_geometry(int screen,const View *parent,int *x,int *y)
{
    int px,py;
    Window child;
    if (!parent || parent->v_win==None) return 0;
    if (!XTranslateCoordinates(dpy,parent->v_win,RootWindow(dpy,screen),
                               0,0,&px,&py,&child)) return 0;
    /* Retain the original 40-pixel left/down stagger, with room for
     * window decorations and the desktop's lower panel. */
    *x=cascade_axis(px,DisplayWidth(dpy,screen)-V_width-30,-40);
    *y=cascade_axis(py,DisplayHeight(dpy,screen)-V_height-65,40);
    return 1;
}

static int new_view(const char *dir, int drives, const View *parent)
{
    View *saved, *v;
    XSizeHints hints;
    XWMHints wm_hints;
    XWindowAttributes attrs;
    long event_mask;
    int screen, x, y;
    char *args[2];
    args[0] = "driveview"; args[1] = NULL;
    saved = active;
    v = (View *)calloc(1, sizeof(View));
    if (v == NULL) return 0;
    active = v;
    V_width = 620; V_height = 405;
    active->sort_key=SORT_NAME;
    active->folders_first=1;
    active->show_hidden=1;
    V_chosen = V_last_click = V_rw_pending = V_menu_target = active->anchor = -1;
    if (!drives) {
        if (!usb_path_ok(dir,0) || usb_noncanonical(dir) ||
            !canonical_dir(dir, v->directory, &v->dir_identity) ||
            usb_noncanonical(v->directory) || !usb_path_ok(v->directory,0)) {
            free(v); active = saved; return 0;
        }
        v->dir_valid = 1;
    }
    screen = DefaultScreen(dpy);
    V_win = XCreateSimpleWindow(dpy, RootWindow(dpy, screen),
                              60, 60, V_width, V_height, 1, black, white);
    if (drives) read_mounts(); else read_directory();
    initial_geometry(screen, &x, &y);
    if (!cascade_geometry(screen,parent,&x,&y) && saved) {
        x -= 40; y += 40; if (x < 0) x = 0;
    }
    XMoveResizeWindow(dpy, V_win, x, y, (unsigned int)V_width,
                      (unsigned int)V_height);
    memset(&hints, 0, sizeof(hints));
    hints.flags = PMinSize | USPosition | PSize;
    hints.x = x; hints.y = y;
    hints.width = V_width; hints.height = V_height;
    hints.min_width = 320; hints.min_height = 174;
    XSetStandardProperties(dpy, V_win,
        drives ? "DriveView 0.8.1 - Drives" : "DriveView 0.8.1",
        "DriveView", None, args, 1, &hints);
    /* Advertise the ICCCM passive input model (including to olvwm). */
    memset(&wm_hints, 0, sizeof(wm_hints));
    wm_hints.flags = InputHint;
    wm_hints.input = True;
    XSetWMHints(dpy, V_win, &wm_hints);
    XSetWMProtocols(dpy, V_win, &wm_delete, 1);
    event_mask=ExposureMask | StructureNotifyMask | ButtonPressMask | KeyPressMask |
        (debug_events ? (FocusChangeMask|KeyReleaseMask) : 0);
    XSelectInput(dpy,V_win,event_mask);
    if (debug_events && XGetWindowAttributes(dpy,V_win,&attrs)) {
        fprintf(stderr,"DV event masks: requested=0x%lx selected=0x%lx KeyPressMask=0x%lx\n",
                (unsigned long)event_mask,(unsigned long)attrs.your_event_mask,
                (unsigned long)KeyPressMask);
        fflush(stderr);
    }
    v->next = views; views = v; V_dirty = 1;
    XMapWindow(dpy, V_win);
    active = saved;
    return 1;
}
static void close_view(View *v)
{
    View **p;
    for (p = &views; *p && *p != v; p = &(*p)->next) ;
    if (*p) *p = v->next;
    if (v->menu_grabbed) XUngrabPointer(dpy,CurrentTime);
    free_entries(v->v_entries, v->v_count);
    free_items(v->delete_items,v->delete_count);
    if (v->v_win != None) XDestroyWindow(dpy, v->v_win);
    free(v); active = NULL;
}
/* The X selection is a server-owned singleton lock. Its owner is an
 * unmapped control window, not any particular browser window. Ownership
 * vanishes when the client disconnects, even after an abnormal exit.
 * A very short server grab makes lookup/claim/send atomic across launches.
 * Requests can only open a Drives window; no file or mount commands. */
static int claim_instance(int directory_arg)
{
    Window owner;
    XEvent request;
    Atom actual_type;
    int actual_format, rc, same_uid;
    unsigned long nitems, remaining, uid;
    unsigned char *value;
    instance_atom = XInternAtom(dpy, "_ATARI_ASV_DRIVEVIEW_INSTANCE", False);
    open_atom = XInternAtom(dpy, "_ATARI_ASV_DRIVEVIEW_OPEN", False);
    uid_atom = XInternAtom(dpy, "_ATARI_ASV_DRIVEVIEW_UID", False);
    cardinal_atom = XInternAtom(dpy, "CARDINAL", False);
    if (instance_atom == None || open_atom == None ||
        uid_atom == None || cardinal_atom == None) return -1;
    uid = (unsigned long)geteuid();
    XGrabServer(dpy);
    owner = XGetSelectionOwner(dpy, instance_atom);
    if (owner != None) {
        /* Do not silently route a root launch to a non-root process or
         * vice versa. This property is a compatibility check, not an
         * authentication mechanism for otherwise trusted X clients. */
        value = NULL;
        rc = XGetWindowProperty(dpy, owner, uid_atom, 0L, 1L, False,
                 cardinal_atom, &actual_type, &actual_format,
                 &nitems, &remaining, &value);
        same_uid = rc == Success && actual_type == cardinal_atom &&
                   actual_format == 32 && nitems == 1 &&
                   remaining == 0 && value != NULL &&
                   *((unsigned long *)value) == uid;
        if (value) XFree(value);
        if (!same_uid) {
            XUngrabServer(dpy);
            XFlush(dpy);
            fprintf(stderr, "DriveView: already running under a different user or incompatible version. Close its windows first.\n");
            return -1;
        }
        memset(&request, 0, sizeof(request));
        request.xclient.type = ClientMessage;
        request.xclient.display = dpy;
        request.xclient.window = owner;
        request.xclient.message_type = open_atom;
        request.xclient.format = 32;
        request.xclient.data.l[0] = 1;
        rc = XSendEvent(dpy, owner, False, NoEventMask, &request);
        XUngrabServer(dpy);
        XSync(dpy, False);
        if (!rc) {
            fprintf(stderr, "DriveView: could not contact the running instance.\n");
            return -1;
        }
        if (directory_arg)
            fprintf(stderr, "DriveView: requested new Drives window in the running instance; directory argument ignored.\n");
        else
            fprintf(stderr, "DriveView: requested new window in the running instance.\n");
        return 0;
    }
    control_win = XCreateSimpleWindow(dpy, RootWindow(dpy, DefaultScreen(dpy)),
                         0, 0, 1, 1, 0, 0, 0);
    XChangeProperty(dpy, control_win, uid_atom, cardinal_atom,
                    32, PropModeReplace, (unsigned char *)&uid, 1);
    XSetSelectionOwner(dpy, instance_atom, control_win, CurrentTime);
    owner = XGetSelectionOwner(dpy, instance_atom);
    XUngrabServer(dpy);
    XFlush(dpy);
    if (owner != control_win || control_win == None) {
        fprintf(stderr, "DriveView: unable to claim single-instance lock.\n");
        return -1;
    }
    return 1;
}
static int open_request(const XEvent *event)
{
    return event->type == ClientMessage &&
           event->xclient.window == control_win &&
           event->xclient.message_type == open_atom &&
           event->xclient.format == 32 &&
           event->xclient.data.l[0] == 1;
}
/* When the last window closes, atomically check for repeat launches
 * already queued before releasing ownership. Never hold the server
 * grab while reading directories or calling native mount tools. */
static int pending_launches(void)
{
    XEvent event;
    int n;
    n = 0;
    XGrabServer(dpy);
    XSync(dpy, False);
    if (XGetSelectionOwner(dpy, instance_atom) == control_win) {
        while (XCheckTypedWindowEvent(dpy, control_win, ClientMessage, &event)) {
            if (open_request(&event) && n < 32) ++n;
        }
        if (!n) XSetSelectionOwner(dpy, instance_atom, None, CurrentTime);
    }
    XUngrabServer(dpy);
    XFlush(dpy);
    return n;
}

/* Check all referenced USB units at input boundaries. Native calls remain
 * synchronous; no background polling or modifying a currently used list. */
static void check_referenced_usb(void)
{
    View *v;
    unsigned int mask;
    int unit,status,rw;
    UsbDisk disk[4];
    mask=0;
    if (clip_count && (unit=usb_path_unit(clip_parent))>=0) mask|=1U<<unit;
    for (v=views;v;v=v->next)
        if (!v->v_drive_mode && (unit=usb_path_unit(v->directory))>=0)
            mask|=1U<<unit;
    if (!mask) return;
    status=query_usb(disk);
    for (unit=0;unit<4;++unit) if (mask&(1U<<unit)) {
        if (observe_usb(unit,disk,status,&rw)!=1) invalidate_usb(unit);
    }
}
static void apply_usb_invalidations(void)
{
    unsigned int mask;
    mask=usb_invalid;
    if (!mask) return;
    usb_invalid=0;
    refresh_drive_views();
    leave_usb_views(mask,"WARNING: USB changed or disconnected; access blocked.");
    /* read_mounts can observe other units during evacuation; leave their
     * queued invalidations for the next boundary. */
}

int main(int argc, char **argv)
{
    XEvent event;
    View *v;
    Window focus;
    KeySym key;
    int revert;
    unsigned int click_state;
    const char *debug;
    int screen, x, y, i, done, barh, rel, mode, n;
    char start[PATH_LEN];
    struct stat st;
    debug=getenv("DRIVEVIEW_DEBUG");
    debug_events=debug && !strcmp(debug,"1");
    if (argc > 2) { fprintf(stderr, "Usage: %s [directory]\n", argv[0]); return 1; }
    if ((argc==2 && (!usb_path_ok(argv[1],0) || usb_noncanonical(argv[1]))) ||
        !canonical_dir(argc == 2 ? argv[1] : ".", start, &st) ||
        (argc==2 && (usb_noncanonical(start) || !usb_path_ok(start,0)))) {
        perror("DriveView directory"); return 1;
    }
    dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr,"DriveView: cannot open X display. Check DISPLAY.\n"); return 1; }
    mode = claim_instance(argc == 2);
    if (mode <= 0) { XCloseDisplay(dpy); return mode < 0 ? 1 : 0; }
    if (debug_events) {
        fprintf(stderr,"DV 0.8.1 trace: ShiftMask=0x%x ControlMask=0x%x\n",
                (unsigned int)ShiftMask,(unsigned int)ControlMask);
        fflush(stderr);
    }
    shift_left=XKeysymToKeycode(dpy,XK_Shift_L);
    shift_right=XKeysymToKeycode(dpy,XK_Shift_R);
    ctrl_left=XKeysymToKeycode(dpy,XK_Control_L);
    ctrl_right=XKeysymToKeycode(dpy,XK_Control_R);
    if (debug_events) {
        fprintf(stderr,"DV keycodes: Shift L=%d R=%d Ctrl L=%d R=%d\n",
                shift_left,shift_right,ctrl_left,ctrl_right);
        fflush(stderr);
    }
    screen = DefaultScreen(dpy);
    black = BlackPixel(dpy, screen); white = WhitePixel(dpy, screen);
    grey = color("gray85", white); selected = color("LightSteelBlue", grey);
    toolbar_ink=accent_color("toolbar",112,168,172,grey);
    path_ink=accent_color("path",197,223,224,grey);
    disabled_ink = color("gray50", black); bevel_dark = color("gray40", black);
    gc = XCreateGC(dpy, RootWindow(dpy, screen), 0, NULL);
    font = XLoadQueryFont(dpy, "fixed");
    if (!font) { fprintf(stderr,"DriveView: fixed font unavailable.\n"); XFreeGC(dpy,gc); XCloseDisplay(dpy); return 1; }
    XSetFont(dpy, gc, font->fid);
    wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    if (!new_view(start, argc == 1, NULL)) {
        XFreeFont(dpy,font); XFreeGC(dpy,gc); XCloseDisplay(dpy); return 1;
    }
    while (views != NULL) {
        XNextEvent(dpy, &event);
        if (event.type == SelectionClear &&
            event.xselectionclear.window == control_win &&
            event.xselectionclear.selection == instance_atom) {
            fprintf(stderr, "DriveView: lost single-instance lock; closing windows.\n");
            break;
        }
        if (open_request(&event)) {
            if (!new_view("/", 1, NULL))
                fprintf(stderr, "DriveView: could not open requested window.\n");
            XFlush(dpy);
        }
        /* If a pointer grab was unavailable, an outside click in another
         * DriveView window still applies the staged choices. */
        if (event.type==ButtonPress && (event.xbutton.button==Button1 ||
            event.xbutton.button==Button3)) {
            for (v=views;v;v=v->next) {
                if (v->menu_page && v->v_menu_painted &&
                    v->v_win!=event.xany.window) {
                    active=v; apply_preferences(); V_dirty=1;
                    goto paint_views;
                }
            }
        }
        for (active = views; active != NULL; active = active->next)
            if (V_win == event.xany.window) break;
        if (active == NULL) goto paint_views;
        done = 0;
        if (event.type==ButtonPress || event.type==KeyPress) {
            int was_drives, was_prompt, invalidated;
            was_drives=V_drive_mode; was_prompt=active->prompt;
            check_referenced_usb();
            invalidated=usb_invalid!=0;
            apply_usb_invalidations();
            /* Do not reinterpret an input intended for a discarded view
             * or confirmation dialog as a click on its replacement. */
            if (was_drives!=V_drive_mode || was_prompt!=active->prompt ||
                (was_drives && invalidated))
                goto paint_views;
        }
        switch (event.type) {
        case Expose:
            V_dirty = 1;
            break;
        case ConfigureNotify:
            if (V_width != event.xconfigure.width ||
                V_height != event.xconfigure.height) {
                if (V_menu_count) dismiss_menu();
                active->prompt_painted = 0;
                V_width = event.xconfigure.width;
                V_height = event.xconfigure.height;
                scroll_to(V_first);
                V_dirty = 1;
            }
            break;
        case UnmapNotify:
            if (V_menu_count) dismiss_menu();
            active->prompt_painted=0;
            break;
        case ClientMessage:
            if (event.xclient.format == 32 && (Atom)event.xclient.data.l[0] == wm_delete)
                done = 1;
            break;
        case DestroyNotify:
            done = 1;
            V_win = None;
            break;
        /* Implicit pointer grabs and WM focus changes can generate
         * crossing/focus events between the two menu clicks. Do not
         * dismiss on those events; menu_click consumes outside clicks. */
        case FocusIn:
        case FocusOut:
            if (debug_events) {
                fprintf(stderr,"DV %s window=0x%lx\n",
                    event.type==FocusIn?"FocusIn":"FocusOut",(unsigned long)V_win);
                fflush(stderr);
            }
            break;
        case ButtonPress:
            input_time = event.xbutton.time;
            x = event.xbutton.x;
            y = event.xbutton.y;
            if (debug_events) {
                fprintf(stderr,"DV ButtonPress window=0x%lx button=%u state=0x%x x=%d y=%d selected=%d\n",
                    (unsigned long)V_win,event.xbutton.button,event.xbutton.state,
                    x,y,selected_count());
                fflush(stderr);
            }
            if (active->prompt) {
                prompt_click(x,y,event.xbutton.button); V_dirty = 1; break;
            }
            if (V_menu_count) {
                /* Consume dismissal clicks; don't trigger obscured controls. */
                menu_click(x, y, event.xbutton.button);
                if (!active->menu_page || !V_menu_painted) V_dirty = 1;
                break;
            }
            click_state=event.xbutton.state;
            if (!V_drive_mode && event.xbutton.button==Button1 &&
                x>=0 && x<V_width-BAR_W && y>=list_top() &&
                y<list_top()+rows()*ROW_H &&
                V_first+(y-list_top())/ROW_H<V_count)
                click_state=live_selection_state(click_state,y);
            /* ASV's WM may not pass keyboard focus to a passive client
             * automatically. Acquire it on an explicit directory click. */
            if (!V_drive_mode &&
                (event.xbutton.button==Button1 || event.xbutton.button==Button3))
                XSetInputFocus(dpy,V_win,RevertToParent,input_time);
            if (debug_events && !V_drive_mode &&
                (event.xbutton.button==Button1 || event.xbutton.button==Button3)) {
                XGetInputFocus(dpy,&focus,&revert);
                fprintf(stderr,"DV Focus after click: 0x%lx %s\n",
                    (unsigned long)focus,focus==V_win?"OK":"not DriveView");
                fflush(stderr);
            }
            if (event.xbutton.button == Button3) {
                if (x >= 0 && x < V_width - BAR_W &&
                    y >= list_top() && y < list_top() + rows()*ROW_H) {
                    i = V_first + (y - list_top())/ROW_H;
                    if (i >= 0 && i < V_count) {
                        if (V_entries[i].marked) V_chosen=i;
                        else select_row(i,0);
                    }
                    else clear_selection();
                    show_menu(x,y,0);
                    V_dirty = 1;
                } else if (!V_drive_mode && y >= TOOL_H && y < V_height) {
                    /* The path line and footer are always available as
                     * directory background, even with a full file list. */
                    clear_selection(); show_menu(x,y,y<LIST_Y); V_dirty = 1;
                }
                break;
            }
            if (event.xbutton.button == 4) scroll_to(V_first - 3);
            else if (event.xbutton.button == 5) scroll_to(V_first + 3);
            else if (event.xbutton.button == Button1) {
                if (y >= 5 && y < 27) {
                    V_last_click = -1;
                    if (x >= 6 && x < 56) up_directory();
                    else if (x >= 63 && x < 143) refresh_view();
                    else if (x >= 150 && x < 220) show_drives();
                } else if (y >= TOOL_H && y < list_top()) {
                    clear_selection();
                } else if (y >= list_top() && y < list_top() + rows()*ROW_H) {
                    if (x >= V_width - BAR_W) {
                        barh = rows()*ROW_H;
                        rel = y - list_top();
                        if (rel < 18) scroll_to(V_first - 1);
                        else if (rel >= barh - 18) scroll_to(V_first + 1);
                        else if (barh > 36)
                            scroll_to((int)(((long)(rel - 18)*max_first())
                                              / (barh - 36)));
                    } else {
                        i = V_first + (y - list_top())/ROW_H;
                        if (i >= 0 && i < V_count) {
                            if (multi_click(i,click_state)) {
                                if (debug_events) {
                                    fprintf(stderr,"DV modifier selection row=%d selected=%d\n",
                                            i,selected_count());
                                    fflush(stderr);
                                }
                                V_dirty=1; break;
                            }
                            if (V_drive_mode && (event.xbutton.state&ControlMask) && i==V_chosen) {
                                clear_selection(); V_dirty=1; break;
                            }
                            select_row(i, 0);
                            if (debug_events) {
                                fprintf(stderr,"DV single selection row=%d selected=%d\n",
                                        i,selected_count());
                                fflush(stderr);
                            }
                            if (V_last_click == i &&
                                event.xbutton.time - V_last_time <= 500) {
                                V_last_click = -1;
                                open_chosen();
                            } else {
                                V_last_click = i;
                                V_last_time = event.xbutton.time;
                            }
                        } else clear_selection();
                    }
                } else if (y >= list_top() + rows()*ROW_H && y < V_height) {
                    clear_selection();
                }
            }
            V_dirty = 1;
            break;
        case KeyRelease:
            if (debug_events && !active->prompt) {
                key=XLookupKeysym(&event.xkey,0);
                fprintf(stderr,"DV KeyRelease window=0x%lx state=0x%x keysym=0x%lx\n",
                    (unsigned long)V_win,event.xkey.state,(unsigned long)key);
                fflush(stderr);
            }
            break;
        case KeyPress:
            input_time = event.xkey.time;
            key = XLookupKeysym(&event.xkey, 0);
            if (debug_events && !active->prompt) {
                fprintf(stderr,"DV KeyPress window=0x%lx state=0x%x keysym=0x%lx\n",
                    (unsigned long)V_win,event.xkey.state,(unsigned long)key);
                fflush(stderr);
            }
            if (active->prompt) {
                prompt_key(&event.xkey); V_dirty = 1; break;
            }
            if (V_menu_count) {
                if (active->menu_page && V_menu_painted && key==XK_Return)
                    apply_preferences();
                else if (!active->menu_page || key==XK_Escape)
                    dismiss_menu();
                V_dirty = 1;
                break;
            }
            if (event.xkey.state & ControlMask) {
                if (key == XK_c) copy_selected();
                else if (key == XK_x) cut_selected();
                else if (key == XK_v) paste_request();
                else if (key == XK_n) folder_request();
                else if (key == XK_a) {
                    select_all();
                    if (debug_events) {
                        fprintf(stderr,"DV Ctrl+A selected=%d\n",selected_count());
                        fflush(stderr);
                    }
                }
                V_dirty = 1; break;
            }
            V_last_click = -1;
            if (key == XK_Up || key == XK_Down) {
                i=V_chosen<0?0:V_chosen+(key==XK_Up?-1:1);
                if (i<0) i=0;
                if (i>=V_count) i=V_count-1;
                extend_selection(i,event.xkey.state,1);
            }
            else if (key == XK_Prior) scroll_to(V_first - rows());
            else if (key == XK_Next) scroll_to(V_first + rows());
            else if (key == XK_Return && selected_count()==1) open_chosen();
            else if (key == XK_Delete) delete_request();
            else if (key == XK_BackSpace) up_directory();
            else if (key == XK_F5) refresh_view();
            else if (key == XK_Escape) clear_selection();
            V_dirty = 1;
            break;
        }
        if (done) close_view(active);
paint_views:
        apply_usb_invalidations();
        if (views == NULL) {
            n = pending_launches();
            while (n-- > 0) {
                if (!new_view("/", 1, NULL))
                    fprintf(stderr, "DriveView: could not open requested window.\n");
            }
        }
        if (XPending(dpy) == 0) {
            for (active = views; active != NULL; active = active->next) {
                if (V_dirty) { redraw(); V_dirty = 0; }
            }
        }
    }
    while (views != NULL) close_view(views);
    clear_clipboard();
    if (control_win != None) XDestroyWindow(dpy, control_win);
    XFreeFont(dpy, font);
    XFreeGC(dpy, gc);
    XCloseDisplay(dpy);
    return 0;
}
