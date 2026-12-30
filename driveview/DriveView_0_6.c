/*
 * DriveView 0.5.1 - small, read-only X11 directory browser for Atari ASV.
 * ANSI C (C89), Xlib only. No additional graphical toolkit required.
 * Usage: driveview [directory]
 * Default: list mounted filesystems and detected unmounted USB disks.
 * USB discovery uses only the documented ASV ubtool stor query (root).
 * Refresh in Drives view fits the window to the current drive list.
 * USB mount/unmount uses the native ASV pcfs tools and canonical /usbN.
 * Right-click an entry for its actions; desktop icons are reserved.
 * Static beveled toolbar and context menu; no additional toolkit.
 * The file browser itself is read-only; no system filesystem may be
 * unmounted by this application. Never unplug a mounted disk.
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

#define TOOL_H 32
#define LIST_Y 58
#define ROW_H 22
#define FOOT_H 28
#define BAR_W 19
#define PATH_LEN 1024

typedef struct {
    char *name;
    int directory;
    char *detail;
    int usb_id;       /* -1 = ordinary entry */
    int usb_action;   /* 0 = none, 1 = ready/unmounted, 2 = mounted pcfs */
} Entry;

static Display *dpy;
static Window win;
static GC gc;
static XFontStruct *font;
static Atom wm_delete;
static unsigned long black, white, grey, selected;
static int width = 620, height = 405;
static int drive_mode = 0;
static int mount_count = 0;
static int mount_table_ok = 0;
static int rw_pending = -1;
static unsigned long disabled_ink, bevel_dark;
static int first = 0, chosen = -1, last_click = -1;
static Time last_time = 0;
static Entry *entries = NULL;
static int count = 0;
static char path[PATH_LEN];
static char notice[160];

static unsigned long color(const char *name, unsigned long fallback)
{
    XColor exact, screen;
    if (XAllocNamedColor(dpy, DefaultColormap(dpy, DefaultScreen(dpy)),
                         name, &screen, &exact))
        return screen.pixel;
    return fallback;
}

static void ink(unsigned long pixel)
{
    XSetForeground(dpy, gc, pixel);
}

static void fill(int x, int y, int w, int h, unsigned long pixel)
{
    if (w <= 0 || h <= 0) return;
    ink(pixel);
    XFillRectangle(dpy, win, gc, x, y, (unsigned int)w, (unsigned int)h);
}

static void line(int x1, int y1, int x2, int y2)
{
    XDrawLine(dpy, win, gc, x1, y1, x2, y2);
}

static void frame(int x, int y, int w, int h)
{
    if (w > 1 && h > 1)
        XDrawRectangle(dpy, win, gc, x, y,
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
    XDrawString(dpy, win, gc, x, y, buf, n);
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
    raised_border(x, 5, w, 22);
    ink(black);
    label(x + 8, 20, w - 16, name);
}

static int rows(void)
{
    int n;
    n = (height - LIST_Y - FOOT_H) / ROW_H;
    return n > 0 ? n : 1;
}

static int max_first(void)
{
    int n;
    n = count - rows();
    return n > 0 ? n : 0;
}

static void scroll_to(int n)
{
    if (n < 0) n = 0;
    if (n > max_first()) n = max_first();
    first = n;
    last_click = -1;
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

static int compare_entries(const void *a, const void *b)
{
    const Entry *ea, *eb;
    ea = (const Entry *)a;
    eb = (const Entry *)b;
    if (ea->directory != eb->directory)
        return eb->directory - ea->directory;
    return strcmp(ea->name, eb->name);
}

/* Use the current directory to avoid long path concatenation. */
static void read_directory(void)
{
    DIR *dir;
    struct dirent *de;
    struct stat st;
    Entry *list, *grown;
    int n, cap, err;
    size_t len;

    list = NULL;
    n = 0;
    cap = 0;
    err = 0;
    notice[0] = '\0';
    drive_mode = 0;
    rw_pending = -1;
    if (getcwd(path, sizeof(path)) == NULL)
        strcpy(path, "(current directory)");
    dir = opendir(".");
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
            if (n == cap) {
                if (cap >= 100000) { err = ENOMEM; break; }
                cap = cap ? cap * 2 : 64;
                grown = (Entry *)realloc(list, (size_t)cap * sizeof(Entry));
                if (grown == NULL) { err = ENOMEM; break; }
                list = grown;
            }
            len = strlen(de->d_name);
            list[n].name = (char *)malloc(len + 1);
            if (list[n].name == NULL) { err = ENOMEM; break; }
            strcpy(list[n].name, de->d_name);
            list[n].detail = NULL;
            list[n].usb_id = -1;
            list[n].usb_action = 0;
            list[n].directory =
                (stat(de->d_name, &st) == 0 && S_ISDIR(st.st_mode));
            ++n;
        }
        closedir(dir);
    }
    if (n > 1) qsort(list, (size_t)n, sizeof(Entry), compare_entries);
    free_entries(entries, count);
    entries = list;
    count = n;
    first = 0;
    chosen = -1;
    last_click = -1;
    if (err) {
        sprintf(notice, "Directory read: %.110s", strerror(err));
    }
    XStoreName(dpy, win, "DriveView 0.5.1");
    XSetIconName(dpy, win, "DriveView");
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

typedef struct {
    int present;
    int ready;
    int capacity_known;
    unsigned long mb;
    int dev;
    char signature[512];
} UsbDisk;

static UsbDisk listed_usb[4];

static int parse_usb(const char *record, UsbDisk *disk)
{
    int unit, dev;
    const char *p;
    if (sscanf(record, "stor %d: dev %d", &unit, &dev) != 2 ||
        unit < 0 || unit > 3 || dev < 0) return -1;
    if (disk[unit].present) return -1;
    disk[unit].present = 1;
    disk[unit].dev = dev;
    /* Save the complete storage report to detect a changed selection. */
    if (strlen(record) >= sizeof(disk[unit].signature)) return -1;
    strcpy(disk[unit].signature, record);
    disk[unit].ready = strstr(record, "not ready") == NULL;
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

static void read_mounts(void)
{
    FILE *fp;
    Entry *list, *grown;
    char record[4096], device[1024], point[1024], type[64], options[256];
    char detail[200];
    const char *mode;
    int n, err, parsed, skipped, c, unit, usb_status;
    unsigned int mounted_usb;
    UsbDisk disk[4];
    char usb_name[32], capacity[48];

    n = 0;
    err = 0;
    skipped = 0;
    mounted_usb = 0;
    usb_status = 0;
    list = NULL;
    drive_mode = 1;
    rw_pending = -1;
    mount_table_ok = 0;
    memset(listed_usb, 0, sizeof(listed_usb));
    strcpy(path, "Drives - double-click to open; right-click for actions");
    notice[0] = '\0';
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
            strcpy(list[n].name, point);
            strcpy(list[n].detail, detail);
            list[n].directory = 1;
            list[n].usb_id = unit;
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
    mount_count = n;
    /* Do not classify USB devices as unmounted if the mount table
     * could not be read completely. */
    if (!err && !skipped) {
        usb_status = query_usb(disk);
        if (usb_status == 0) {
            memcpy(listed_usb, disk, sizeof(listed_usb));
            for (unit = 0; unit < 4; ++unit) {
                if (!disk[unit].present || (mounted_usb & (1U << unit)))
                    continue;
                grown = (Entry *)realloc(list, (size_t)(n+1)*sizeof(Entry));
                if (grown == NULL) { err = ENOMEM; break; }
                list = grown;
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
                strcpy(list[n].name, usb_name);
                strcpy(list[n].detail, detail);
                list[n].directory = 0;
                list[n].usb_id = unit;
                list[n].usb_action = disk[unit].ready ? 1 : 0;
                ++n;
            }
        }
    }
    mount_table_ok = !err && !skipped;
    free_entries(entries, count);
    entries = list;
    count = n;
    first = 0;
    chosen = -1;
    last_click = -1;
    if (err) sprintf(notice, "Mount table: %.110s", strerror(err));
    else if (skipped) sprintf(notice, "%d malformed mount entries skipped", skipped);
    else if (usb_status == 1) strcpy(notice, "USB discovery requires root");
    else if (usb_status < 0) strcpy(notice, "USB status unavailable");
    XStoreName(dpy, win, "DriveView 0.5.1 - Drives");
    XSetIconName(dpy, win, "DriveView");
}

static void initial_geometry(int screen, int *x, int *y);

static void fit_drive_window(void)
{
    int x, y, old_width, old_height, new_width, new_height;
    old_width = width;
    old_height = height;
    initial_geometry(DefaultScreen(dpy), &x, &y);
    new_width = width;
    new_height = height;
    /* Keep the current position. The WM handles screen-edge placement.
     * ConfigureNotify supplies the actual size accepted by the WM. */
    width = old_width;
    height = old_height;
    if (new_width != old_width || new_height != old_height)
        XResizeWindow(dpy, win, (unsigned int)new_width,
                      (unsigned int)new_height);
}

static void show_drives(void)
{
    read_mounts();
    fit_drive_window();
}

static void refresh_view(void)
{
    if (drive_mode) show_drives();
    else read_directory();
}

static void open_directory(const char *name)
{
    if (chdir(name) != 0) {
        sprintf(notice, "Cannot open: %.110s", strerror(errno));
        return;
    }
    read_directory();
}

static void up_directory(void)
{
    if (drive_mode) read_directory();
    else if (!strcmp(path, "/")) show_drives();
    else open_directory("..");
}

static void open_chosen(void)
{
    if (chosen < 0 || chosen >= count) return;
    if (entries[chosen].directory) {
        open_directory(entries[chosen].name);
    } else if (drive_mode) {
        strcpy(notice, "Right-click this USB disk to mount it.");
    } else {
        strcpy(notice, "File selected (opening files is not yet supported).");
    }
}

/* Only these two operations are privileged. No filenames, user input,
 * arbitrary mount points or shell options are passed to the shell. */
static int can_usb_action(int kind)
{
    return drive_mode && mount_table_ok && geteuid() == 0 &&
           chosen >= 0 && chosen < count &&
           entries[chosen].usb_id >= 0 &&
           entries[chosen].usb_id <= 3 &&
           entries[chosen].usb_action == kind;
}

/* Re-read ALL mounted filesystems before acting. Return 0 for an unused
 * device and point, 1 for exactly one canonical pcfs mount, or -1 if
 * the table cannot be trusted or the device/point has another use.
 * A nested mount is also a conflict. */
static int usb_mount_state(int unit, int *rw)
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
            sprintf(notice, "Mount point: %.100s", strerror(errno));
            return 0;
        }
        if (lstat(point, &st) != 0) {
            sprintf(notice, "Mount point: %.100s", strerror(errno));
            return 0;
        }
    }
    if (!S_ISDIR(st.st_mode) || st.st_uid != 0 || (st.st_mode & 0022)) {
        strcpy(notice, "Unsafe mount point: need a root-owned directory.");
        return 0;
    }
    dir = opendir(point);
    if (dir == NULL) {
        sprintf(notice, "Mount point: %.100s", strerror(errno));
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
        strcpy(notice, "Mount point is not empty or cannot be read.");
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

static void usb_change(int unmount, int rw)
{
    UsbDisk current[4];
    struct stat st;
    char point[16], device[32], command[160], message[112];
    const char *program;
    int unit, state, actual_rw, ok;
    if (!can_usb_action(unmount ? 2 : 1)) {
        strcpy(notice, "Select an eligible USB disk first (root only).");
        rw_pending = -1;
        return;
    }
    unit = entries[chosen].usb_id;
    rw_pending = -1;
    sprintf(point, "/usb%d", unit);
    sprintf(device, "/dev/dsk/usb%d", unit);
    program = mount_program(unmount);
    if (program == NULL) {
        strcpy(notice, "Cannot find the native ASV mount/umount utility.");
        return;
    }
    state = usb_mount_state(unit, &actual_rw);
    if (state != (unmount ? 1 : 0)) {
        strcpy(notice, "Mount state changed or conflicts; Refresh first.");
        return;
    }
    if (!unmount) {
        if (lstat(device, &st) != 0 || !S_ISBLK(st.st_mode)) {
            strcpy(notice, "USB block device is unavailable.");
            return;
        }
        if (!prepare_mountpoint(point)) return;
        if (query_usb(current) != 0 || !current[unit].present ||
            !current[unit].ready ||
            strcmp(current[unit].signature, listed_usb[unit].signature)) {
            strcpy(notice, "USB device changed or is not ready; Refresh first.");
            return;
        }
    } else {
        /* Don't keep a mount busy through our own working directory. */
        if (chdir("/") != 0) {
            strcpy(notice, "Cannot leave current directory; unmount cancelled.");
            return;
        }
    }
    /* Check once more after preparation, before requesting a mount change. */
    if (usb_mount_state(unit, &actual_rw) != (unmount ? 1 : 0)) {
        strcpy(notice, "Mount state changed; Refresh before retrying.");
        return;
    }
    if (unmount)
        sprintf(command, "%s %s 2>&1", program, point);
    else
        sprintf(command, "%s -F pcfs %s %s %s 2>&1", program,
                rw ? "-o rw" : "-r", device, point);
    sprintf(notice, "%s %s - please wait...", unmount ? "Unmounting" :
            "Mounting", device);
    redraw();
    ok = run_mount_command(command, message);
    state = usb_mount_state(unit, &actual_rw);
    if (!ok || state != (unmount ? 0 : 1)) {
        show_drives();
        if (*message)
            sprintf(notice, "%s: %.110s", unmount ? "Unmount" : "Mount", message);
        else
            strcpy(notice, ok ? "Could not verify mount state; Refresh." :
                   "Operation failed; check drive and mount state.");
        return;
    }
    if (unmount) {
        show_drives();
        sprintf(notice, "%s unmounted.", point);
    } else if (actual_rw != rw) {
        show_drives();
        strcpy(notice, "Mounted, but access mode differs; check mount state.");
    } else {
        /* Open only a verified canonical mount. The browser does not write. */
        open_directory(point);
        if (!drive_mode && !notice[0])
            sprintf(notice, "%s mounted %s.", point,
                    actual_rw == 1 ? "read/write" :
                    actual_rw == 0 ? "read-only" : "(mode unknown)");
        if (drive_mode) {
            show_drives();
            strcpy(notice, "Mounted, but directory could not be opened.");
        }
    }
}

/* An in-window context menu, drawn with the same lightweight Xlib
 * primitives as the toolbar. No extra window, pointer grab or animation. */
#define MENU_ROW_H 22
#define MENU_PAD 3
enum {
    MENU_OPEN = 1, MENU_RO, MENU_RW, MENU_UNMOUNT,
    MENU_DESKTOP, MENU_MOUNT_DESKTOP, MENU_CONFIRM_RW, MENU_CANCEL
};
static int menu_count = 0, menu_painted = 0, menu_target = -1;
static int menu_x, menu_y, menu_w, menu_h;
static int menu_items[3];
static char confirm_label[32];

static const char *menu_label(int action)
{
    switch (action) {
    case MENU_OPEN: return "Open";
    case MENU_RO: return "Mount read-only";
    case MENU_RW: return "Mount read/write";
    case MENU_UNMOUNT: return "Unmount";
    case MENU_DESKTOP: return "Show on desktop";
    case MENU_MOUNT_DESKTOP: return "Mount and show on desktop";
    case MENU_CONFIRM_RW: return confirm_label;
    case MENU_CANCEL: return "Cancel";
    }
    return "";
}

static int menu_enabled(int action)
{
    if (chosen < 0 || chosen >= count || chosen != menu_target)
        return 0;
    switch (action) {
    case MENU_OPEN: return entries[chosen].directory;
    case MENU_RO:
    case MENU_RW: return can_usb_action(1);
    case MENU_UNMOUNT: return can_usb_action(2);
    case MENU_CONFIRM_RW:
        return can_usb_action(1) && rw_pending >= 0 &&
               entries[chosen].usb_id == rw_pending;
    case MENU_CANCEL: return 1;
    /* Reserved future desktop integration; not implemented. */
    default: return 0;
    }
}

static void dismiss_menu(void)
{
    menu_count = 0;
    menu_painted = 0;
    menu_target = -1;
    last_click = -1;
    if (rw_pending >= 0) notice[0] = '\0';
    rw_pending = -1;
}

static void show_menu(int x, int y)
{
    int i, w, cw;
    dismiss_menu();
    if (chosen < 0 || chosen >= count) return;
    menu_target = chosen;
    if (drive_mode && entries[chosen].usb_id >= 0 &&
        !entries[chosen].directory) {
        menu_items[menu_count++] = MENU_RO;
        menu_items[menu_count++] = MENU_RW;
        menu_items[menu_count++] = MENU_MOUNT_DESKTOP;
    } else {
        menu_items[menu_count++] = MENU_OPEN;
        if (drive_mode) {
            if (entries[chosen].usb_action == 2)
                menu_items[menu_count++] = MENU_UNMOUNT;
            menu_items[menu_count++] = MENU_DESKTOP;
        }
    }
    cw = font->max_bounds.width;
    if (cw < 1) cw = 6;
    menu_w = 130;
    for (i = 0; i < menu_count; ++i) {
        w = (int)strlen(menu_label(menu_items[i])) * cw + 24;
        if (w > menu_w) menu_w = w;
    }
    menu_h = 2 * MENU_PAD + menu_count * MENU_ROW_H;
    if (width < menu_w) menu_w = width;
    if (height < menu_h || menu_w < 30) {
        dismiss_menu();
        return;
    }
    /* Keep every menu item inside the client window, even on the last row. */
    menu_x = x;
    menu_y = y;
    if (menu_x + menu_w > width) menu_x = width - menu_w;
    if (menu_y + menu_h > height) menu_y = height - menu_h;
    if (menu_x < 0) menu_x = 0;
    if (menu_y < 0) menu_y = 0;
}

static void draw_menu(void)
{
    int i, y;
    if (menu_count == 0) return;
    fill(menu_x, menu_y, menu_w, menu_h, grey);
    raised_border(menu_x, menu_y, menu_w, menu_h);
    for (i = 0; i < menu_count; ++i) {
        y = menu_y + MENU_PAD + i * MENU_ROW_H;
        ink(menu_enabled(menu_items[i]) ? black : disabled_ink);
        label(menu_x + 10, y + 15, menu_w - 20,
              menu_label(menu_items[i]));
    }
    menu_painted = 1;
}

static void menu_click(int x, int y, unsigned int mouse_button)
{
    int row, action, eligible;
    if (!menu_count) return;
    if (mouse_button != Button1 ||
        x < menu_x + MENU_PAD || x >= menu_x + menu_w - MENU_PAD ||
        y < menu_y + MENU_PAD || y >= menu_y + menu_h - MENU_PAD) {
        dismiss_menu();
        return;
    }
    /* Never execute an item selected before its menu has been displayed. */
    if (!menu_painted) return;
    row = (y - menu_y - MENU_PAD) / MENU_ROW_H;
    if (row < 0 || row >= menu_count) {
        dismiss_menu();
        return;
    }
    action = menu_items[row];
    if (!menu_enabled(action)) return;
    if (action == MENU_RW) {
        rw_pending = entries[chosen].usb_id;
        sprintf(confirm_label, "Confirm RW for USB %d", rw_pending);
        /* Confirmation is deliberately in a DIFFERENT row from Mount RW.
         * A double-click on Mount RW will cancel, never confirm. */
        menu_items[0] = MENU_CONFIRM_RW;
        menu_items[1] = MENU_CANCEL;
        menu_count = 2;
        menu_h = 2 * MENU_PAD + menu_count * MENU_ROW_H;
        menu_painted = 0;
        sprintf(notice, "Mount USB %d read/write? Confirm or Cancel.", rw_pending);
        return;
    }
    eligible = menu_enabled(action);
    dismiss_menu();
    if (!eligible) return;
    switch (action) {
    case MENU_OPEN: open_chosen(); break;
    case MENU_RO: usb_change(0, 0); break;
    case MENU_CONFIRM_RW: usb_change(0, 1); break;
    case MENU_UNMOUNT: usb_change(1, 0); break;
    case MENU_CANCEL:
        strcpy(notice, "Read/write mount cancelled.");
        break;
    default: break;
    }
}

static void small_icon(int x, int y, int directory)
{
    ink(black);
    if (directory) {
        frame(x, y + 4, 17, 12);
        line(x, y + 4, x, y + 1);
        line(x, y + 1, x + 7, y + 1);
        line(x + 7, y + 1, x + 10, y + 4);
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

static int drive_column(void)
{
    int i, widest, n;
    widest = 110;
    for (i = 0; i < count; ++i) {
        n = (int)strlen(entries[i].name) * cell_width() + 47;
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
    if (max_h < 150) max_h = 150;
    if (drive_mode) {
        longest = 0;
        for (i = 0; i < count; ++i) {
            n = (int)strlen(entries[i].detail) * cell_width();
            if (n > longest) longest = n;
        }
        width = drive_column() + longest + BAR_W + 12;
        wanted = (int)strlen(path) * cell_width() + 20;
        if (width < wanted) width = wanted;
        if (width < 420) width = 420;
        n = count;
        if (n < 3) n = 3;
        height = LIST_Y + n * ROW_H + FOOT_H;
    }
    if (width > max_w) width = max_w;
    if (height > max_h) height = max_h;
    *x = screen_w - width - 30;
    if (*x < 0) *x = 0;
    *y = 30;
}

static void redraw(void)
{
    int i, y, n, barx, barh, thumb, pos, track, split;
    char footer[200];

    n = rows();
    barx = width - BAR_W;
    barh = n * ROW_H;
    /* Paint disjoint backgrounds instead of clearing the entire window. */
    fill(0, 0, width, LIST_Y, grey);
    fill(barx, LIST_Y, BAR_W, barh, grey);
    fill(0, LIST_Y + barh, width, height - LIST_Y - barh, grey);
    button(6, 50, "Up");
    button(63, 80, "Refresh");
    button(150, 70, "Drives");
    ink(black);
    line(0, TOOL_H, width, TOOL_H);
    label(8, 48, width - 16, path);

    fill(0, LIST_Y, barx, barh, white);
    split = drive_mode ? drive_column() : 0;
    if (split > barx / 2) split = barx / 2;
    for (i = 0; i < n && first + i < count; ++i) {
        y = LIST_Y + i * ROW_H;
        if (first + i == chosen)
            fill(1, y, barx - 2, ROW_H, selected);
        if (drive_mode) {
            ink(black);
            frame(9, y + 5, 17, 12);
            line(12, y + 13, 22, y + 13);
            if (!entries[first+i].directory)
                line(18, y + 7, 18, y + 15);
            label(33, y + 15, split - 39, entries[first + i].name);
            label(split, y + 15, barx - split - 6, entries[first + i].detail);
        } else {
            small_icon(9, y + 3, entries[first + i].directory);
            label(33, y + 15, barx - 40, entries[first + i].name);
        }
    }
    if (count == 0) {
        ink(black);
        label(10, LIST_Y + 16, barx - 20, "(no entries)");
    }
    ink(black);
    frame(0, LIST_Y, barx, barh);
    frame(barx, LIST_Y, BAR_W, barh);
    /* Scroll bar with arrow buttons and proportional thumb. */
    line(barx, LIST_Y + 18, width, LIST_Y + 18);
    line(barx, LIST_Y + barh - 18, width, LIST_Y + barh - 18);
    label(barx + 5, LIST_Y + 13, BAR_W - 5, "^");
    label(barx + 5, LIST_Y + barh - 5, BAR_W - 5, "v");
    track = barh - 36;
    if (track > 0) {
        thumb = count > n ? (int)(((long)track * n) / count) : track;
        if (thumb < 10) thumb = 10;
        if (thumb > track) thumb = track;
        pos = max_first() ? (int)(((long)(track - thumb) * first)
                                  / max_first()) : 0;
        fill(barx + 2, LIST_Y + 18 + pos, BAR_W - 4, thumb, white);
        ink(black);
        frame(barx + 2, LIST_Y + 18 + pos, BAR_W - 4, thumb);
    }
    if (notice[0]) {
        sprintf(footer, "%s", notice);
    } else if (count == 0) {
        strcpy(footer, drive_mode ? "0 drives" : "0 items");
    } else {
        i = first + n;
        if (i > count) i = count;
        if (drive_mode)
            sprintf(footer, "%d mounted, %d unmounted USB  |  %d-%d",
                    mount_count, count-mount_count, first+1, i);
        else
            sprintf(footer, "%d items  |  Showing %d-%d", count, first+1, i);
    }
    ink(black);
    label(8, height - 9, width - 16, footer);
    draw_menu();
    XFlush(dpy);
}

static void select_row(int i, int reveal)
{
    if (count == 0) return;
    if (i < 0) i = 0;
    if (i >= count) i = count - 1;
    chosen = i;
    rw_pending = -1;
    notice[0] = '\0';
    if (reveal && chosen < first) scroll_to(chosen);
    if (reveal && chosen >= first + rows())
        scroll_to(chosen - rows() + 1);
}

int main(int argc, char **argv)
{
    XEvent event;
    XSizeHints hints;
    KeySym key;
    int screen, x, y, i, done, barh, rel, dirty;
    const char *start;

    if (argc > 2) {
        fprintf(stderr, "Usage: %s [directory]\n", argv[0]);
        return 1;
    }
    start = argc == 2 ? argv[1] : ".";
    if (chdir(start) != 0) {
        perror(start);
        return 1;
    }
    dpy = XOpenDisplay(NULL);
    if (dpy == NULL) {
        fprintf(stderr, "DriveView: cannot open X display. Check DISPLAY.\n");
        return 1;
    }
    screen = DefaultScreen(dpy);
    black = BlackPixel(dpy, screen);
    white = WhitePixel(dpy, screen);
    grey = color("gray85", white);
    selected = color("LightSteelBlue", grey);
    disabled_ink = color("gray50", black);
    bevel_dark = color("gray40", black);
    win = XCreateSimpleWindow(dpy, RootWindow(dpy, screen),
                              60, 60, width, height, 1, black, white);
    gc = XCreateGC(dpy, win, 0, NULL);
    font = XLoadQueryFont(dpy, "fixed");
    if (font == NULL) {
        fprintf(stderr, "DriveView: X11 fixed font is unavailable.\n");
        XFreeGC(dpy, gc);
        XDestroyWindow(dpy, win);
        XCloseDisplay(dpy);
        return 1;
    }
    XSetFont(dpy, gc, font->fid);
    if (argc == 2) read_directory();
    else read_mounts();
    initial_geometry(screen, &x, &y);
    XMoveResizeWindow(dpy, win, x, y, (unsigned int)width,
                      (unsigned int)height);
    memset(&hints, 0, sizeof(hints));
    hints.flags = PMinSize | USPosition | PSize;
    hints.x = x;
    hints.y = y;
    hints.width = width;
    hints.height = height;
    hints.min_width = 320;
    hints.min_height = 150;
    XSetStandardProperties(dpy, win,
                           drive_mode ? "DriveView 0.5.1 - Drives" : "DriveView 0.5.1",
                           "DriveView", None, argv, argc, &hints);
    wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_delete, 1);
    XSelectInput(dpy, win, ExposureMask | StructureNotifyMask |
                          ButtonPressMask | KeyPressMask |
                          LeaveWindowMask | FocusChangeMask);
    XMapWindow(dpy, win);

    done = 0;
    dirty = 0;
    while (!done) {
        XNextEvent(dpy, &event);
        switch (event.type) {
        case Expose:
            dirty = 1;
            break;
        case ConfigureNotify:
            if (width != event.xconfigure.width ||
                height != event.xconfigure.height) {
                if (menu_count) dismiss_menu();
                width = event.xconfigure.width;
                height = event.xconfigure.height;
                scroll_to(first);
                dirty = 1;
            }
            break;
        case ClientMessage:
            if ((Atom)event.xclient.data.l[0] == wm_delete)
                done = 1;
            break;
        case DestroyNotify:
            done = 1;
            win = None;
            break;
        case LeaveNotify:
        case FocusOut:
            if (menu_count) {
                dismiss_menu();
                dirty = 1;
            }
            break;
        case ButtonPress:
            x = event.xbutton.x;
            y = event.xbutton.y;
            if (menu_count) {
                /* Consume dismissal clicks; don't trigger obscured controls. */
                menu_click(x, y, event.xbutton.button);
                dirty = 1;
                break;
            }
            if (event.xbutton.button == Button3) {
                if (x >= 0 && x < width - BAR_W &&
                    y >= LIST_Y && y < LIST_Y + rows()*ROW_H) {
                    i = first + (y - LIST_Y)/ROW_H;
                    if (i >= 0 && i < count) {
                        select_row(i, 0);
                        show_menu(x, y);
                        dirty = 1;
                    }
                }
                break;
            }
            if (event.xbutton.button == 4) scroll_to(first - 3);
            else if (event.xbutton.button == 5) scroll_to(first + 3);
            else if (event.xbutton.button == Button1) {
                if (y >= 5 && y < 27) {
                    last_click = -1;
                    if (x >= 6 && x < 56) up_directory();
                    else if (x >= 63 && x < 143) refresh_view();
                    else if (x >= 150 && x < 220) show_drives();
                } else if (y >= LIST_Y && y < LIST_Y + rows()*ROW_H) {
                    if (x >= width - BAR_W) {
                        barh = rows()*ROW_H;
                        rel = y - LIST_Y;
                        if (rel < 18) scroll_to(first - 1);
                        else if (rel >= barh - 18) scroll_to(first + 1);
                        else if (barh > 36)
                            scroll_to((int)(((long)(rel - 18)*max_first())
                                              / (barh - 36)));
                    } else {
                        i = first + (y - LIST_Y)/ROW_H;
                        if (i < count) {
                            select_row(i, 0);
                            if (last_click == i &&
                                event.xbutton.time - last_time <= 500) {
                                last_click = -1;
                                open_chosen();
                            } else {
                                last_click = i;
                                last_time = event.xbutton.time;
                            }
                        }
                    }
                }
            }
            dirty = 1;
            break;
        case KeyPress:
            key = XLookupKeysym(&event.xkey, 0);
            if (menu_count) {
                dismiss_menu();
                dirty = 1;
                break;
            }
            last_click = -1;
            if (key == XK_Up) select_row(chosen < 0 ? 0 : chosen-1, 1);
            else if (key == XK_Down) select_row(chosen+1, 1);
            else if (key == XK_Prior) scroll_to(first - rows());
            else if (key == XK_Next) scroll_to(first + rows());
            else if (key == XK_Return) open_chosen();
            else if (key == XK_BackSpace) up_directory();
            else if (key == XK_F5) refresh_view();
            else if (key == XK_Escape) done = 1;
            dirty = 1;
            break;
        }
        /* Paint once after pending events, not once per resize event. */
        if (!done && dirty && XPending(dpy) == 0) {
            redraw();
            dirty = 0;
        }
    }
    free_entries(entries, count);
    XFreeFont(dpy, font);
    XFreeGC(dpy, gc);
    if (win != None) XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}
