# BanchoXterm

A multi-protocol terminal emulator and remote session manager for Linux and Windows.

[![CI](https://github.com/Gargadon/banchoxterm/actions/workflows/ci.yml/badge.svg)](https://github.com/Gargadon/banchoxterm/actions/workflows/ci.yml)

## Features

- **Multi-tab terminal** — run multiple sessions side by side
- **SSH client** — connect with key-based auth, password auth, SSH agent, and X11 forwarding
- **SFTP sidebar** — browse, upload, download, delete, and edit remote files directly
  with a flat local file list, folder navigation, creation and renaming, and recursive
  downloads directly to the open local folder without a destination prompt
- **FTP/FTPS** — browse, transfer files and folders, drag & drop, pause/cancel,
  automatic reconnect, and configurable TLS validation
- **Telnet client** — connect to telnet hosts
- **Serial console** — native serial connections with configurable baud rate,
  data/parity/stop bits and flow control, with XMODEM/YMODEM and optional ZMODEM
  sending through `sz` from lrzsz
- **Local terminal** — open local shell sessions
- **Multi-input** — send commands to selected terminals, with a separate sensitive mode for temporary entries
- **Remote monitoring** — CPU, RAM, disk, and uptime stats in the status bar
- **Session manager** — save, organize, and quickly reconnect to your sessions
- **SSH tunnels** — local, remote, and dynamic (SOCKS5) port forwarding
- **Session logging** — record terminal output to a file
- **Dark & Light themes** — the default interface adapts to the system or can be forced to light/dark mode
- **Internationalization** — English, Spanish, and Portuguese

## Importing MobaXterm sessions

Import a `.mxtsessions` export or a `MobaXterm.ini` file from the session sidebar.
The importer reads compact bookmarks for SSH, Telnet and RDP, including usernames,
ports and folder paths (`SubRep`), as well as the previously supported expanded
SSH format. UTF-8 and UTF-16 exports are accepted. A preview lists the endpoints
before anything is saved and reports skipped or incomplete entries. Advanced
options and stored credentials are not imported; review authentication and
connection settings afterward. Existing duplicate-name handling still applies.

## Terminal highlighting and paste review

Enable **Configuration > Highlighting > Highlight terminal text** to mark output
with translucent colors. Add literal or regex patterns, choose colors, and toggle
case sensitivity or individual rules. Example rules cover errors, warnings and
success messages. Changes apply to open terminals when you press **OK**. Copied
text, terminal output and logs retain their original contents. There are at most
32 rules with 256 characters each; matching follows wrapped lines, while DEC
double-size lines keep their native appearance.

**Configuration > Appearance > Review multiline paste before sending** is enabled
by default. Multiline text or text with control characters opens an editable
preview; **Cancel** sends nothing and **Paste** sends the edited text without an
extra Enter. You can also use **Paste with review...** in the terminal context
menu for any clipboard text. Keyboard and middle-button paste use the same review
and preserve bracketed paste and synchronized input.

## RDP clipboard and resizing

On Linux, RDP runs inside the tab through FreeRDP 3 on X11 and Wayland. New connections share
Unicode text through the regular clipboard and request a remote resolution that
follows the tab size. Resize requests are coalesced while dragging the window;
servers without display-control support keep the scaled desktop behavior.
Clipboard updates apply to the focused RDP tab, so background sessions do not
replace the local clipboard. Images and files are not shared through this channel.

Both options are available on Linux and Windows under
**Configuration > Appearance > RDP** and apply to new connections. Windows uses
the native Microsoft RDP control for clipboard redirection and remote resolution
updates, with scaling on older controls. The external `mstsc.exe` fallback uses
its own connection preferences. On Linux, audio and drive redirection remain
unavailable.

## Organizing sessions

All **New Session** buttons open the same dialog with saving initially unchecked.
Use **Save this session** to keep a profile when connecting, or leave it unchecked
for a temporary connection. QuickConnect remains available above the separate filter.

Right-click a group (or empty space in the session tree) to create groups, rename
them, edit their notes and tags, or delete a group with all its saved sessions.
Use `/` in group names for subgroups, such as `Production/Databases`. Drag groups
or sessions to reorder or nest them. Group order and collapsed state survive
refreshes and restarts.

Enter tags as one `key:value` pair per line. Repeat a key for several values,
for example `App:MiApp` and `App:OtherApp`. Group tags define available choices;
they are not automatically assigned to sessions. The session editor offers a
picker for values defined in its group or parent groups. Select the values that
apply to each session.

The filter matches names, endpoints, groups, notes, tag keys and `key:value`
pairs, ignoring case. Combine terms with spaces, for example
`Production App:MiApp`. Clearing the filter restores the previous collapsed
state. Notes and tags on sessions travel with JSON and encrypted session exports;
group notes, available tags, ordering and collapsed state are local preferences.

## SSH resource monitoring

Configure monitoring in **Configuration > Appearance > SSH resource monitoring**.
It is enabled by default and updates every 3 seconds. Choose an interval from
1 to 3600 seconds, or disable it entirely. Changes apply to open SSH sessions.

Monitoring reuses one persistent SSH command channel, requesting each sample
through its standard input. Changing the interval does not open another channel.
Disabling monitoring closes the remote input loop and hides the metrics bar.
This reduces repeated SSH session log entries; server process auditing may still
record the commands used to collect metrics.

## Terminal keyboard shortcuts

When a local shell exits, its tab keeps the output and displays the stopped-session
prompt. Press **Enter** to close the tab, **R** to restart the session, or **S** to
save the captured output to a file.

Application defaults leave plain `Ctrl+letter` combinations available to terminal
programs, including nano and readline:

| Action | Default shortcut |
| --- | --- |
| Close session | `Ctrl+Shift+W` |
| Quit application | `Ctrl+Shift+Q` |
| Find in the current terminal | `Ctrl+Shift+F` |
| Find in all sessions | `Ctrl+Alt+Shift+F` |
| Copy / paste | `Ctrl+Shift+C` / `Ctrl+Shift+V` |
| Zoom in / out | `Ctrl+Shift++` / `Ctrl+Shift+-` |
| Command palette | `Ctrl+Shift+P` |
| Split left/right | `Ctrl+Shift+O` |
| Arrange tabs in a grid | `Ctrl+Alt+Shift+G` |
| Move tab to other pane | `Ctrl+Alt+Shift+M` |
| Detach tab | `Ctrl+Alt+Shift+D` |
| Lock application | `Ctrl+Alt+Shift+L` |

Customize these in **Configuration > Shortcuts**. Clear a field to disable its
shortcut, or use **Restore default shortcuts**. Press **OK** to save and apply to
open windows and terminals; **Cancel** leaves the assignments unchanged. Duplicate
assignments are rejected. Shortcuts are stored by action, independently of the UI
language. Plain `Ctrl+W`, `Ctrl+F`, `Ctrl+Q` and `Escape` are not application-wide
shortcuts. Escape still closes the search bar when its field has focus.

For additional conflicts, enable **Tools > Send shortcuts to terminal** (also in
the terminal’s right-click menu). While that viewport has focus, application
shortcuts are forwarded to the terminal. The mode belongs to each tab and starts
disabled in new sessions. A compact bar provides **Restore shortcuts**, so you can
turn it off with the mouse; the menu option also toggles it off. Other tabs,
search fields, dialogs and menus retain their normal behavior. Copy/paste remain
available through mouse menus. OS-reserved key combinations are outside this mode.

## Panels and saved workspaces

Use **Panels > Split left/right** or **Split top/bottom** to split the active
pane. Splits can be nested in either direction, including more than four panes.
Each press splits the active pane again. Repeated splits in the same direction
can form three or more columns or rows; switching direction nests a split in
the active pane. An existing background tab moves into the new pane when one
is available. Otherwise, the new pane starts empty and keeps the existing
session in place. Open a session there or use **Panels > Tabs > Move** to move a tab.
Drag the separators to resize panes, or use **Equalize sizes** to reset the
proportions. Layout and tab-management actions are in **Panels**; **View**
contains the sidebar and theme controls.
**Close pane** moves its sessions to another pane without disconnecting them.
Drag a tab out of its tab bar and drop it onto an empty or occupied pane to
move the live session there. Moving tabs inside their tab bar still reorders
them. **Panels > Layout > Single pane** collects all tabs into the original
layout, including detached sessions, without reconnecting them.
**Panels > Layout > Grid** arranges every open tab in its own pane, with as many rows and
columns as needed. Click it again after opening more tabs to rearrange them.
The Split shortcut adds another left/right division each time.
The pane layout, separator sizes, and open sessions are restored on startup.

Use the **Toggle sidebar** button at the top left to hide or restore the sidebar
to its previous width. This button remains visible when the sidebar or Ribbon
is collapsed. The same action is available in **View**.

**Panels > Synchronize input** lets you select at least two active writable
terminal sessions. Typing, control keys, and pasted text in a selected session
are sent to the other selected sessions, including selected background tabs.
RDP, VNC, read-only, and disconnected sessions are excluded. A persistent status
button shows when synchronization is enabled and stops it with one click.
Selected tabs display a synchronization badge. Use **Choose synchronized
sessions** from the arrow next to **Synchronize input** or the status button's dropdown to change the selection
while synchronization is active; cancelling keeps the previous selection.
Synchronization starts disabled each time the app opens.

Use **Panels > New group** to name a group and choose which currently open tabs
belong to it. The selected live sessions move into the group without
reconnecting. Session-manager folders remain independent. A group tab row appears
above the session tabs, so you can switch between groups while their connections
stay open. Each group keeps its own pane layout and sizes. An empty initial
ungrouped workspace disappears when all its tabs have been grouped.

**Open group** lists saved groups; selecting an already open group focuses it,
while opening a closed group reconnects its saved sessions in its own workspace.
Right-click a group tab to save its current contents and layout, rename it, or
close it. Closing an active group confirms disconnection and keeps its saved
definition available. **Manage groups** previews the sessions in each saved
group and provides open, rename, delete, and save-current-selection actions.

Open groups and the selected group are restored on startup. Synchronization
stops when switching groups, and **Single pane** collects tabs within the current
group, including its detached sessions. Layout commands are under **Layout**;
left/right and top/bottom split controls remain directly accessible in Panels.

## Sensitive multi-input

Open **Tools > Sensitive Multi-Input** to add named entries such as a password or
proxy command. Values are hidden in the editor and exist only in memory until
BanchoXterm closes. Select an entry, click **Send**, and choose the active writable
terminal sessions that should receive it. The value is sent unchanged, followed
by Enter. Closing the dialog keeps the entries available during the current run;
**Delete** removes an entry.

Sensitive sends bypass both the multi-input dropdown history and the application’s
global/session command histories. Exact echoed values are replaced by `[redacted]`
in application-owned session logs and saved output, including values split across
network packets. The live terminal can still display what the server echoes.
Server-side logs and shell history are controlled by the server; transformed or
reformatted echoes may not match the filter. This feature does not erase entries
previously sent through normal input. Normal multi-input retains its usual history.

## Macros

Create macros in **Macros > Manage Macros**. Line breaks in the editor only
format the macro; use `{{ENTER}}` explicitly to execute each command.
`{{PAUSE: 500}}` waits 500 milliseconds before continuing.

```text
echo "First command"{{ENTER}}
{{PAUSE: 500}}
echo "Second command"{{ENTER}}
```

The **Quick reference** button in the macro manager lists all supported tokens:

| Token | Effect |
| --- | --- |
| `{{ENTER}}` | Execute the command. |
| `{{TAB}}`, `{{ESC}}`, `{{BACKSPACE}}` | Send the corresponding key. |
| `{{CTRL+C}}`, `{{CTRL+D}}`, `{{CTRL+Z}}` | Send the corresponding control character. |
| `{{BREAK}}`, `{{TELNET-ESC}}` | Send Ctrl+^ (0x1E) or Ctrl+] (0x1D). BREAK sends a character, not a protocol Break signal. |
| `{{PAUSE: 500}}` | Wait in milliseconds (0–999999). Spaces around the number are allowed. |
| `{{EXPECT:regex}}` | Wait up to 30 seconds for a regex in new terminal output. |
| `{{RESPOND:text}}` | Send text immediately, without adding Enter. |
| `{{HOST}}`, `{{USER}}`, `{{PORT}}`, `{{SESSION}}` | Insert session details. |
| `{{REMOTE_DIR}}`, `{{SERIAL_PORT}}` | Insert the configured remote directory or serial port. |
| `{{ENV:USER}}` | Insert a local environment variable; unset variables produce empty text. |

Tokens are case-sensitive. `EXPECT` and `RESPOND` cannot contain `}` or nested
tokens. After `EXPECT`, use plain text followed by `{{ENTER}}` to send a response
and execute it. Shell commands depend on the terminal's shell, rather than a
macro command whitelist.

## Terminal appearance

In **Configuration > Appearance**, set **Terminal background opacity** (0-100%)
and optionally enable background blur on Windows 11 (22H2 or later) or a
supported Linux compositor (such as KWin). Text and
the cursor remain opaque. Restart once to enable transparency; subsequent
opacity and blur changes apply to open terminal windows immediately. Terminal
panes preserve these settings when switching layouts and redrawing their contents;
the welcome screen remains opaque. The native window title bar is preserved.
Linux transparency requires a compositing desktop.
Linux blur requires compositor support at runtime. The AppImages bundle
[KWindowSystem 6.32.0](https://download.kde.org/stable/frameworks/6.32/kwindowsystem-6.32.0.tar.xz)
and its platform plugins. For other Linux builds, install the optional
KF6WindowSystem development package at build time. Settings are global and
persist between launches. A value of 100% keeps the default opaque appearance.

Internal startup/RAM/CPU measurement instructions are in [benchmarks/README.md](benchmarks/README.md).
Serial integration tests and CI verification requirements are in [tests/SERIAL.md](tests/SERIAL.md).

## Install

Pre-built binaries are published on the [Releases](https://github.com/Gargadon/banchoxterm/releases) page:

- **Windows**: NSIS installer (`BanchoXterm-Setup.exe`) or a portable ZIP.

Linux packages are not currently published by the project; build from source
using the instructions below.

## Build from source

The repository uses Git submodules for its vendored QTermWidget port, so a
fresh clone needs an extra step before configuring:

```bash
git clone git@github.com:Gargadon/banchoxterm.git
cd banchoxterm
git submodule update --init --recursive
```

On Windows, VcXsrv is packaged as a separate companion process; it is not
linked into `banchoxterm.exe`. To include local VcXsrv builds in the Windows
package, configure with the package directories before building:

```powershell
cmake -B build -A x64 `
  -DCMAKE_PREFIX_PATH=C:\Qt\6.12.0\msvc2022_64 `
  -DBANCHO_VCXSRV_DIR=C:\path\to\vcxsrv-package `
  -DBANCHO_VCXSRV_ARM64_DIR=C:\path\to\vcxsrv-package-arm64
cmake --build build --config Release --target banchoxterm
```

The configure step copies them to `build/xservers/vcxsrv-x64` and
`build/xservers/vcxsrv-arm64`. The Windows packaging workflow then places the
matching directory under `xservers/` in both the NSIS installer and portable
ZIP. If a package is not supplied, the application is still packaged and can
use an installed X server such as Xming or X410.

### Requirements

Building BanchoXterm from source requires **Qt 6.12.0 or newer** on both Linux
and Windows. CI builds use Qt 6.12.0, pinned by `BANCHO_QT_VERSION` in
`.github/workflows/ci.yml`.

- CMake 3.16+
- C++17 compiler (GCC, Clang, or MSVC)
- Qt development modules: Core, Widgets, Gui, Network, SerialPort, Test and
  LinguistTools. Windows builds also require AxContainer.
- [libssh2](https://www.libssh2.org) — fetched automatically by CMake (FetchContent)
- Linux RDP: [FreeRDP](https://www.freerdp.com/) 3 and WinPR 3 are required
  for compilation and at runtime. Install `freerdp3-dev`, `libwinpr3-dev`,
  and `pkg-config` on Debian/Ubuntu; `freerdp-devel`, `winpr-devel`, and
  `pkgconf-pkg-config` on Fedora; or `freerdp` and `pkgconf` on Arch Linux.
  CMake requires the `freerdp3`, `freerdp-client3`, and `winpr3` pkg-config modules; `xfreerdp`
  is not required.
- Linux password storage: `secret-tool` (`libsecret-tools` on Debian/Ubuntu,
  `libsecret` on Fedora). This is a runtime dependency.
- Optional Linux keyring providers (choose one if your desktop does not already
  provide a Secret Service): GNOME Keyring (`gnome-keyring`) or KDE KWallet
  with Secret Service support enabled. BanchoXterm also falls back to
  `kwallet-query` when the Secret Service command is unavailable.
- Optional ZMODEM sender: `lrzsz` (`sz`) for serial file transfers.

> CMake builds and statically links the `third_party/qtermwidget` fork on
> every platform. The Linux SSH terminal uses the fork's
> `startExternal()` and `feedData()` APIs, and the build has no option to
> substitute the distribution's QTermWidget package.

All changes to QTermWidget itself must be committed and published in
[Gargadon/qtermwidget](https://github.com/Gargadon/qtermwidget). Update this
repository's submodule reference to the published commit; do not apply private
source patches or generate modified QTermWidget sources during the application
build. Application-specific integration and tests remain in BanchoXterm.

### Linux

Use the Qt development packages below if your distribution provides Qt 6.12.0
or newer. If it ships an older Qt version, install a compatible Qt SDK
separately and pass its installation prefix to CMake with
`-DCMAKE_PREFIX_PATH=/path/to/qt-sdk`.

Saving and retrieving passwords requires a running Secret Service provider in
the user's desktop session. Use the desktop's existing provider, or install
GNOME Keyring or a KWallet version with Secret Service support (KWallet package
names vary by distribution and KDE version). These are alternative providers;
installing both is not required. For GNOME Keyring, use
`sudo apt install gnome-keyring` on Debian/Ubuntu or
`sudo dnf install gnome-keyring` on Fedora, and ensure it is running in your
desktop session.

```bash
# Install dependencies (Ubuntu/Debian)
sudo apt install build-essential cmake ninja-build \
  qt6-base-dev qt6-serialport-dev qt6-tools-dev qt6-tools-dev-tools \
  libssl-dev zlib1g-dev libsecret-tools lrzsz pkg-config freerdp3-dev libwinpr3-dev

# Install dependencies (Fedora)
sudo dnf install cmake ninja-build \
  qt6-qtbase-devel qt6-qtserialport-devel qt6-qttools-devel \
  openssl-devel zlib-devel libsecret lrzsz pkgconf-pkg-config freerdp-devel winpr-devel

# Build
cmake -B build -G Ninja
cmake --build build

# Run
./build/banchoxterm
```

#### AppImage

GitHub Actions builds `BanchoXterm-linux-amd64.AppImage` and
`BanchoXterm-linux-aarch64.AppImage` on native Ubuntu 24.04 runners. To build
both packages on demand, select **Actions → CI → Run workflow** and download
the two AppImage artifacts from the completed run. Builds triggered by a
`v*` tag also attach both packages to the GitHub release.

After downloading and extracting the artifact ZIP, make the AppImage executable
with `chmod +x BanchoXterm-linux-*.AppImage` and run it.

### Windows (MSVC)

Windows builds bundle the official Microsoft ConPTY runtime and OpenConsole
host (downloaded and verified by CMake) so terminal color queries work even
when the Windows system console host lacks support. Keep `conpty.dll`,
`OpenConsole.exe`, and `conpty-LICENSE.txt` beside `banchoxterm.exe` when
distributing a Windows build.

Build with the MSVC toolchain (Visual Studio 2017+ or Build Tools) and a
Qt 6.12.0 or newer SDK configured for MSVC (e.g. `msvc2022_64` from the online
installer). From a **Developer Command Prompt**:

```bat
set PATH=C:\Qt\6.x.x\msvc2022_64\bin;%PATH%
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Debug
```

Or with Ninja + jom:

```bat
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
set PATH=C:\Qt\6.x.x\msvc2022_64\bin;C:\Qt\Tools\CMake_64\bin;%PATH%
cmake -B build -G Ninja
cmake --build build
```

The build produces a single `banchoxterm` executable (QTermWidget is linked
directly in-process on every platform; on Windows the vendored fork runs
without KPty, so local shells are bridged through ConPTY).

## Limitations

- **FTP/FTPS** currently uses passive mode and does not provide chmod. FTPS
  supports TLS 1.2+ or TLS 1.3-only, a custom CA bundle, and an explicitly
  opt-in policy for invalid certificates.
- **SFTP drag & drop** only works *within* the app: local files dropped on the
  sidebar are uploaded, and remote files can be dragged to the open local
  folder or onto a local subfolder. Dragging remote files to another application (e.g.
  Explorer) is not supported.
- **X11 forwarding** on Windows can use an external X server. BanchoXterm
  auto-starts VcXsrv when `vcxsrv.exe` is installed or placed in
  `xservers/vcxsrv-x64/` (or `xservers/vcxsrv-arm64/`) next to the application.
  A custom executable can be selected with the `x11/vcxsrvPath` setting or the
  `BANCHOTERM_VCXSRV` environment variable. X410 and Xming remain compatible
  when already running on `127.0.0.1:6000`.
- **RDP** on Windows is embedded via the native Remote Desktop ActiveX control.
  Windows builds require Qt ActiveQt (`AxContainer`); if the Windows control
  cannot be created at runtime, the app falls back to a separate `mstsc.exe`
  window. Linux builds require the FreeRDP 3 and WinPR 3 development libraries
  (`freerdp3`, `freerdp-client3`, and `winpr3` pkg-config modules). RDP runs inside the tab using
  `libfreerdp`, with Qt rendering and input on both X11 and Wayland; no external
  `xfreerdp` executable is needed. A graphical dialog collects the username,
  optional domain, and password. Passwords can be saved in the same credential
  store as SSH, from the session settings or connection dialog; saved credentials
  connect without prompting. Use `DOMAIN\username` in the profile for domain
  accounts. Linux supports text clipboard sharing and dynamic remote resolution when the
  server supports the corresponding channels, with scaling as a fallback.
  Audio and drive redirection are not yet supported.
  Certificate validation follows the previous client's ignore policy.
- **VNC** supports a limited set of encodings (Raw, Hextile, CopyRect; Tight and
  ZRLE are disabled because the embedded libvncclient builds without zlib).
  VNC is not currently available in the Windows ARM64 build because the bundled
  libvncclient dependency does not yet support MSVC ARM64, and it does not
  support complex key modifiers (e.g. Ctrl+letter).
- **Remote monitoring** is implemented for Windows hosts but has not been tested
  against a real Windows SSH server.
- **Auto-update** checks GitHub Releases and downloads the matching edition
  (installer or portable ZIP). The portable edition relies on `tar.exe`
  (bundled with Windows 10+), and the installer is not code-signed, so Windows
  may show a SmartScreen warning.
- **Portable edition** stores settings, sessions, and known hosts next to the
  executable. These files are not shared with an installed copy of the app.
- **Session logging** does not capture Linux local (QTermWidget) sessions.

## License

Released under the [GNU General Public License v2 or later](LICENSE) (GPL-2.0-or-later).
See [third-party-licenses.txt](third-party-licenses.txt) for the licenses of bundled/third-party components.
