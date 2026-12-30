# DriveView 0.7 — TT030 test build

Based on hardware-tested DriveView 0.6.5 (commit 23f9e7d03bb0077cb36de77f6f863c54d0237287). Development branch: driveview-0.7. The separate driveview-0.6 branch preserves the tested C source; main and the installed default are untouched.

## Build & run

FTP DriveView_0_7.c into /home/james. Compile as james:

    cd /home/james
    /usr/local/bin/gcc -I/home/rootshadow/usr/include -o driveview07 DriveView_0_7.c -L/usr/lib -lX11 -lsocket -lsockhost -lnsl

Close all older DriveView windows. From root PuTTY, with X authorization established:

    DISPLAY=localhost:0.0; export DISPLAY
    /home/james/driveview07 &

## Directory path context menu

- Paste Here and New Folder remain on the path and blank-background menus.
- Sort By > opens a compact in-window submenu: Name, Date modified, Type, Size, Ascending, Descending, Folders first, and Back. Sorting by names is ASCII case-insensitive with deterministic case-sensitive ties. Changing order clears the old selected row, preserving the clipboard.
- View > opens a submenu: Size, Type, Date modified, Owner, Group, Permissions, Show hidden files, and Back. Name always appears; optional columns add a heading row. Window width is adjusted when toggling columns; the window manager may reposition it if needed.
- Each new window begins in name-only view with name ascending, folders first, and hidden files shown (same hidden-file visibility as 0.6.5). Settings remain independent and persist through directory navigation and refresh for the life of that window. They are not saved across restart.
- File-specific menus remain separate: file Copy; folder Open and Open in New Window. Ctrl+V still pastes into the displayed directory.
- Icons are Xlib line drawings, distinguished by archive/program/folder/regular-file classification. Atari extensions are matched case-insensitively. FAT permissions/owners may be synthesized; on known PCFS/FAT mounts execute bits are not used to classify ordinary files as programs. Unix executable permissions indicate program candidates, not a guarantee of executable content.
- The size column is in bytes; directory sizes are not calculated recursively. Modification dates, not creation dates, are shown.
- Read-only mounts show a modal read-only warning with OK. The existing USB write gate and kernel write checks are retained. The dialog does not grant write permission or remount anything.

## Test sequence

1. Launch 0.7, open a disposable folder under /home/james, and check archive and program icons.
2. Right-click path, select Sort By, then a field and direction. Try Folders first; open a second window and verify independence. Refresh and verify preferences are retained.
3. In View, enable selected columns and confirm alignment and width. Toggle hidden files; then disable columns to return to the compact listing.
4. Copy a disposable file between directories, test overwrite Cancel and Replace, and create a temporary folder.
5. Try Paste Here and New Folder on a read-only USB. The warning should appear and OK dismiss it without writing.
6. Test read/write USB, safe unmount, and relaunch while 0.7 runs; ps -ef should show one process.

## Validation

Host C89 syntax check used declaration-only Xlib headers. A headless C harness used mocked drawing and focus calls and real temporary files: sorting, file-type classification including FAT, permissions, owner lookup, submenu navigation, hidden-file filtering, independent preferences, geometry, copy/overwrite/cancel, folder creation, and simulated read-only mount/OK dismissal. Address/undefined-behavior sanitizer checks passed with leak detection disabled because the environment does not support it. No actual X server, ASV compiler, or FAT USB hardware was tested for 0.7. Do not replace the installed default until the TT030 tests pass.
