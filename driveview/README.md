# DriveView 0.6.3 — TT030 test build

Based on the Library copy of DriveView 0.5.1, previously tested for USB read-only and read/write mount/unmount on Atari ASV. This development branch does not change the SP1 patcher, desktop configuration, or installed default executable.

## Build on ASV as james

FTP DriveView_0_6.c to /home/james, then run:

    cd /home/james
    /usr/local/bin/gcc -I/home/rootshadow/usr/include -o driveview063 DriveView_0_6.c -L/usr/lib -lX11 -lsocket -lsockhost -lnsl

From the root PuTTY session (X authorization must already be working):

    DISPLAY=localhost:0.0; export DISPLAY
    /home/james/driveview063 &

Do not replace /usr/local/bin/driveview during tests. Only root can mount/unmount USB. No setuid installation is required or recommended.

## Usage

- Close all older DriveView versions before launching 0.6.3; older binaries do not participate in the new singleton protocol. Only one 0.6.3-compatible instance can run per X display. A repeat launch by the same effective Unix user requests another Drives window in the existing process and exits. A different effective user is refused. A directory command-line argument is supported on the initial launch only; a repeat launch opens Drives instead.
- Right-click the path line above the file list to get Paste Here and New Folder even when the list is full. Left-click the path, Ctrl-click a selected item, or press Escape to deselect.

- Right-click a mounted drive or folder: Open in New Window. Each window has its own path, selection, scroll position and size. Closing one leaves the others open.
- Right-click an ordinary file: Copy. In another window opened from the same DriveView instance, right-click inside the displayed destination directory: Paste Here. The clipboard contains a single source path, not the file contents, and is shared only within this process.
- Right-click within a directory: New Folder. Type a single folder name, then Create or Enter. Escape cancels.
- Existing regular destination: Replace or Cancel. Enter defaults to Cancel; Y confirms.
- Ctrl+C, Ctrl+V and Ctrl+N are shortcuts for Copy, Paste Here and New Folder.
- USB read-only/read-write and native unmount commands retain the existing 0.5.1 logic. Close windows browsing the USB before unmount, or return them to Drives.
- Refresh remains manual. Desktop integration remains reserved, as in 0.5.1.

## Test in this order

Use disposable files, not important USB data. Keep the existing disk image backup.

0. Launch the same test executable twice; check that two windows open but only one DriveView process remains. Close one window; the other stays open. Close the last, then relaunch.
1. Open /home in a new window from Drives; browse in each independently; close one.
2. Under /home/james, create a test folder. Copy a small disposable file to it, then verify contents.
3. Paste the same file again; Cancel and verify original destination remains. Repeat with Replace.
4. Mount a spare USB stick read-only; copy a small file FROM USB to the home test folder. Paste TO USB and New Folder should be refused.
5. Unmount; remount read/write. Copy a disposable file to USB and back; compare contents. Test New Folder, overwrite Cancel, then Replace.
6. Try unmount while a second DriveView window browses USB; it should refuse. Close that window, then unmount normally.
7. Check /etc/mnttab and system ownership/normal operation. Do not unplug a mounted volume.

## Validation and limitations

C89 syntax was checked on the development host with minimal Xlib declaration stubs; a headless harness exercised independent directory state, new copy, overwrite cancel/accept, self-copy rejection, folder creation, path traversal rejection, stale clipboard source and destination symlink rejection. Actual ASV GCC/Xlib linkage, window manager behavior, and FAT/PCFS write semantics remain to be tested on TT030. On overwrite, DriveView stages a temporary file in the destination directory and calls rename only after copy succeeds and the existing target still matches. If the filesystem rejects replacing an existing file, the copy reports failure rather than explicitly deleting the original. FAT is not journaled; no crash-proof guarantee is implied.

No drag/drop, recursive folders, multi-select, file deletion, cut/move, external clipboard, or automatic desktop icon creation in this build. Copy is synchronous (the UI may wait during large transfers). No metadata or special permission preservation. Never remove a mounted USB stick.

For 0.6.3, a C89 harness with mocked Xlib calls tested first ownership, repeat launch forwarding, different-user refusal, queued requests at last-window close, lock release and a subsequent fresh launch. Real ASV X11 singleton behavior remains to be tested.
