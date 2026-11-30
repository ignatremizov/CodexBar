# CodexBar for Linux

A Qt 6 desktop app with separate Usage & Spend and Settings windows, an optional
system tray icon, and a launcher entry. The Swift `codexbar` CLI owns provider
fetching and authentication. The desktop owns polling, settings, notifications,
and a private local socket for desktop adapters. No HTTP server is needed.

## Install release archives

Desktop archives are published for x86_64 and ARM64 alongside the separate
CodexBarCLI archives, each with a `.sha256` file. The desktop uses system Qt;
release binaries require glibc 2.39+ and Qt 6.4+. Ubuntu 24.04 and Debian 13 meet
these floors. Older systems need a source build. The musl CLI archives are for
CLI-only use on distributions such as Alpine; they do not make the glibc desktop
archive compatible with musl.

### Runtime packages

Install the packages for your distribution before downloading the archives.
These include the download tools and Python installer; development packages are
only needed for a source build.

Arch family, including Omarchy:

```sh
sudo pacman -S --needed curl python qt6-base qt6-declarative qt6-svg qt6-wayland
```

Fedora:

```sh
sudo dnf install curl python3 qt6-qtbase qt6-qtdeclarative qt6-qtsvg qt6-qtwayland
```

Qt Quick Controls and the Fusion style ship in `qt6-declarative` on Arch and
`qt6-qtdeclarative` on Fedora. Debian and Ubuntu split QML modules into separate
packages, including WorkerScript.

Ubuntu 24.04 (Noble):

```sh
sudo apt update
sudo apt install curl python3 qml6-module-qtquick qml6-module-qtquick-controls \
  qml6-module-qtquick-layouts qml6-module-qtquick-templates qml6-module-qtquick-window \
  qml6-module-qtqml-workerscript libqt6widgets6t64 libqt6svg6 qt6-wayland
```

Debian 13 (Trixie):

```sh
sudo apt update
sudo apt install curl python3 qml6-module-qtquick qml6-module-qtquick-controls \
  qml6-module-qtquick-layouts qml6-module-qtquick-templates qml6-module-qtquick-window \
  qml6-module-qtqml-workerscript libqt6widgets6 libqt6svg6 qt6-wayland
```

### Download, verify, and install

Run this block in `sh` or `bash` (from fish, enter `bash` first). It selects the
latest stable GitHub release, downloads both matching archives, and stops on any
download or checksum failure. The subshell leaves your current directory and
shell options unchanged. It uses a fresh temporary directory on each run; the
CLI and its resource bundle are kept together under `~/.local/lib/codexbar-cli`.

```sh
(
set -eu
arch=$(uname -m)
case "$arch" in x86_64|aarch64) ;; *) echo "Unsupported architecture: $arch" >&2; exit 1 ;; esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
api=https://api.github.com/repos/steipete/CodexBar/releases/latest
curl -fsSL "$api" -o release.json
version=$(python3 -c 'import json; print(json.load(open("release.json"))["tag_name"])')
base="https://github.com/steipete/CodexBar/releases/download/$version"
cli="CodexBarCLI-$version-linux-$arch.tar.gz"
desktop="CodexBarDesktop-$version-linux-$arch.tar.gz"
for archive in "$cli" "$desktop"; do
  curl -fSL "$base/$archive" -o "$archive"
  curl -fSL "$base/$archive.sha256" -o "$archive.sha256"
  sha256sum -c "$archive.sha256"
done
# Neither archive is extracted until both checksums have passed.
cli_dir="$HOME/.local/lib/codexbar-cli"
mkdir -p "$cli_dir" "$HOME/.local/bin"
tar -xzf "$cli" -C "$cli_dir"
ln -sfn "$cli_dir/codexbar" "$HOME/.local/bin/codexbar"
"$HOME/.local/bin/codexbar" --version
tar -xzf "$desktop"
cd "${desktop%.tar.gz}"
python3 Integrations/Linux/install.py --cli "$HOME/.local/bin/codexbar"
)
```

Add `--omarchy` to the installer command only on Omarchy, or `--no-autostart` to
disable starting at login. Then open the installed app:

```sh
~/.local/bin/codexbar-linux --settings
```

Put `~/.local/bin` on your PATH to use `codexbar` without its full path. The
symlink resolves to the CLI installation directory; keep `VERSION` and
`CodexBar_CodexBarCore.bundle` there when upgrading. Homebrew and the AUR
`codexbar-cli` package are alternative CLI installation methods; with an existing
CLI, pass its absolute path to the desktop installer instead.

If the unauthenticated GitHub API is rate-limited, download the four matching
files from [GitHub Releases](https://github.com/steipete/CodexBar/releases/latest),
or use `gh release download --repo steipete/CodexBar --pattern 'CodexBar*-linux-x86_64.tar.gz*'`
(substitute `aarch64` for ARM64). In a fresh directory, verify both `.sha256`
files successfully before extracting either archive, then use the installation
commands above with the downloaded filenames.

To upgrade an unmanaged installation, quit CodexBar, rerun the installation block, and reopen it.
Managed user-service installations restart through the installer automatically.
Preferences and disabled autostart are preserved. There is no desktop
auto-updater or distro repository package yet. Ordinary CI artifacts are
previews, not releases. See [validation and removal](#validation-and-removal)
for uninstall paths.

## Build and install

The Linux CLI includes an [app-local dispatch priority fallback](../../Sources/CDispatchPriority/README.md)
for dynamically linked Swift.
If Linux refuses a Swift dispatch worker's priority boost, that CLI process keeps
the worker's existing OS priority and stops retrying boosts. A fresh process checks
again. Other scheduling errors remain visible; no elevated permissions, global
runtime changes, or log filtering are required. macOS is unchanged.

Requires Linux, C++17, make, qmake6, and Qt 6.4 or newer: Base, Declarative/Quick,
Quick Controls, Network, D-Bus, and SVG icon support. Install Qt's Wayland plugin
for Wayland sessions. On Arch/Omarchy these are `base-devel qt6-base
qt6-declarative qt6-svg qt6-wayland`.

Install a CodexBar Linux CLI release, keeping its resource bundle beside the
executable, and authenticate with the provider's CLI. From the repository root:

```sh
mkdir -p .local/linux-build
cd .local/linux-build
qmake6 ../../Integrations/Linux/codexbar-linux.pro
make -j4
cd ../..
python3 Integrations/Linux/install.py --cli /absolute/path/to/codexbar
~/.local/bin/codexbar-linux --settings
```

Add `--omarchy` to install the compact Omarchy adapter. Add `--no-autostart` to
disable starting at login. Installation is per user, preserves settings, and
backs up existing preferences before changes. Reinstallation preserves disabled
autostart. A release archive can also be installed without a checkout:

```sh
# Inside an extracted CodexBarDesktop archive:
python3 Integrations/Linux/install.py --cli /absolute/path/to/codexbar --omarchy
```

To create an archive from a local build, run
`python3 Integrations/Linux/package.py --version 0.1.0`. The archive contains only
the app, installer, icon, adapter, license, and instructions. It needs compatible
system Qt/glibc libraries and a separately installed CodexBar CLI; it is not an
AppImage or a distro-native package. Build on the oldest distro you intend to support.

### Managed user service (GNOME/systemd)

For a source checkout, the build/install/update command is:

```sh
make install-linux
```

This builds the Swift `CodexBarCLI` and Qt desktop (four build jobs by default;
override with `JOBS=2`), installs the desktop at `~/.local/bin/codexbar-linux`,
and installs/enables `~/.config/systemd/user/codexbar.service`. The CLI remains at
this checkout's `.build/debug/CodexBarCLI` with its adjacent resource directories
and installed Swift runtime; do not remove that checkout/toolchain while using
this source installation. The desktop runs independently of the terminal. Later
`make install-linux` runs update and restart the managed app after successful
builds; merely editing files or linking a development binary does not restart it.

With an already-built desktop and separately installed CLI, use:

```sh
python3 Integrations/Linux/install.py --user-service --cli /absolute/path/to/codexbar
```

The installer waits for ongoing checks/pings to finish (up to two minutes) before
handing over the existing instance. It refuses to force-stop a busy app or replace
a custom/masked unit. Reinstallation detects the managed unit automatically,
backs up its configuration and preferences, and preserves disabled login startup.
The old direct XDG autostart entry is hidden to avoid duplicate launches.

The unit starts with the graphical session, inherits its current display and
session bus, and exits on logout. No root service or lingering is enabled. It uses
`Restart=on-failure` with a five-second delay and rate limiting: a crash recovers,
but deliberately choosing **Quit** stays quit until the next login or launch.
Closing the popup or dashboard does not quit. Open CodexBar from the application
launcher to start its service again and open the requested window. The existing
**Start at login** toggle controls service enablement, not a second XDG process.

On GNOME/X11, the unit is ordered after `org.gnome.SettingsDaemon.XSettings.service`
so Qt sees the desktop's DPI at startup instead of caching the pre-login 100% scale.
This is an ordering dependency only; it does not start GNOME services on other
desktops. There is no forced `QT_SCALE_FACTOR`, so existing mixed-monitor scales
remain controlled by the desktop. If an older running instance has the wrong
scale, update with `make install-linux` to install the ordering fix and restart it.

```sh
systemctl --user status codexbar.service
journalctl --user -u codexbar.service -n 50
systemctl --user restart codexbar.service
systemctl --user stop codexbar.service
```

Shutdown requests normal Qt cleanup and leaves the existing quota/schedule state
intact; systemd also contains leftover owned subprocesses. Restarts do not clear
uncertain-ping pauses, enable schedules, or redeem reset credits. The service can
perform already-authorized quota checks and scheduled pings while the graphical
session remains open, including when the desktop is locked. It cannot wake a
powered-off computer or provide a GUI/keyring session before login.

To remove service management, first run `systemctl --user disable --now codexbar.service`,
remove the managed unit from `~/.config/systemd/user/`, and run
`systemctl --user daemon-reload`. Reinstall without `--user-service` to restore the
direct launcher; **Start at login** can then re-enable ordinary XDG autostart.

Qt supports Wayland and X11. The tray uses Qt's desktop integration (StatusNotifier
or X11 tray host). GNOME may require a tray extension; the launcher and windows
work without a tray. Omarchy installation hides the duplicate tray by default.
KDE, GNOME, and other compositor sessions still need hands-on compatibility testing.

On GNOME/X11 hosts exposing the optional `XClevoPreferActivate` SNI contract,
the tray opens an app-owned, colored quota panel. It uses a non-modal tool
window, not a `Qt::Popup`: the panel does not grab the keyboard or mouse, so
desktop screenshot shortcuts and region-selection tools remain available.
Focus loss alone does not close the panel. Escape, the close button, another
indicator activation, or an outside click dismisses it. XInput 2.0 button-only
observation runs only while the panel is visible and pauses automatically when
another client grabs the pointer, preserving the panel during screenshot
selection. No keyboard or motion events are observed.

Host discovery is asynchronous and follows GNOME extension-state and tray-host
owner changes. A login service may start before GNOME finishes loading its
extensions: the standard menu is a temporary fallback, not a permanent startup
choice. Bounded retries cover transient startup failures; a supported host that
appears later automatically restores the colored popup. Disabling that host
returns to the standard menu, with only one tray registration at a time. These
transitions do not refresh providers or restart the app. `CODEXBAR_TRAY_MODE=menu`
still explicitly selects the standard menu; Wayland retains its existing fallback.

This X11 integration uses the system `x11` and `xi` pkg-config packages
(`libx11-dev` and `libxi-dev` on Ubuntu for source builds). Builds without them
retain the standard tray by default; no additional package is needed on a
machine where these development libraries are already installed.

## Windows and behavior

Settings is divided into General, Providers, and Advanced. It controls
provider/source selection, account index, all-account display,
identity visibility, refresh interval, status, local spending, notifications, and
tray visibility. Account selectors choose displayed usage; they do not change the
provider CLI's login. Choose `custom` to pick providers from the installed CLI's catalog and move them
up or down. Only that configured list is queried; its jobs run independently,
while results retain the chosen display order. A failed provider keeps its
last-good reading and original age while healthy providers update. Account selectors
apply to a single-provider query; custom lists use each provider's default account.

Sign in and Sign out open the Codex or Claude CLI in the default terminal using
`xdg-terminal-exec` (an optional dependency). Sign out asks for confirmation.
The app does not read terminal output or store credentials. Finish the flow, then
refresh usage. These controls manage the active CLI session; browser imports,
token-account editing and Mac managed profiles are not implemented here.

Usage displays used or remaining quota, reset times, pace, credits, status, generic provider
details, and charts. Unknown values stay unknown. Identity is hidden by default. Display preferences control reset countdowns,
absolute times, pace visibility, and low-quota colors. The tray uses a stable named
icon; opening it shows the compact quota panel on supported hosts or the standard
menu elsewhere. Unknown values are labeled rather than drawn as full or empty quota.
The tooltip identifies the displayed providers and stale data.
Omarchy's popup shares the quota/reset preferences.

Start-at-login changes apply immediately from Settings. Other preferences use Save.
Omarchy installation enables theme following by default: colors are read from
`$XDG_STATE_HOME/omarchy/current/theme/colors.toml` (normally `~/.local/state`) and
checked every ten seconds. Missing or incomplete themes fall back to Qt's system
palette. The preference can be disabled on any desktop.
Local Spending shows history for configured Codex, Claude, and Antigravity providers
across accounts on this machine, with calendar-day and 30-day estimates, token mix,
model breakdowns, provenance, and coverage. Estimates
are not invoices. Opening spending scans independently of quota polling, with a
five-minute cache; Refresh forces a new scan.

Quota polling defaults to five minutes. Optional refresh-on-open updates usage
when its window opens. Refresh and Ctrl+R update the selected tab independently;
Ctrl+, opens Settings, and Ctrl+Q quits. Repeated checks of the same account/provider
are coalesced, with up to eight independent quota jobs. Each probe stops after
60 seconds and caps output at 8 MiB. Failed refreshes retain previous
results with a stale indicator. Changing selection rejects old in-flight results.
Optional notifications use the desktop's D-Bus notification service for remaining
quota threshold crossings, observed resets, and service-status transitions.
Startup, provider errors, and ambiguous multi-account results stay silent.

For Codex, the Linux tray also discovers regular `auth*.json` files directly under
`$CODEX_HOME` (or `~/.codex` when `CODEX_HOME` is unset). The selected account is
passed to the Swift CLI with `CODEX_AUTH_FILE`, matching Codex CLI credential-file
selection. Normal polling refreshes only that selected auth file. The tray's
account rows can check one account on demand, or **Check all Codex accounts**
explicitly. Successful readings are persisted when the current account identity
can be resolved and are otherwise kept only for the running session. Opening the
panel does not fetch unchecked accounts. Symlinks and nested relative auth paths
are not used.

In **Settings → Providers → Codex account order**, move accounts up or down and
save to choose their order in the popup, dashboard, and account controls.
Reordering keeps the selected account and cached readings. It does not check
accounts or change their warm-up schedules. New accounts appear after the saved
order, in filename order.

Codex account names use subtle subscription colours: blue for Pro and Plus/Go,
slate for Free, and teal for workspace plans. Hover a name to see the
reported plan. Colours use the last known reading; unknown plans keep the
normal text colour. Quota bars and warning colours remain independent.

Closing a window leaves the backend running. Quit from the usage window or tray,
or use `codexbar-linux --quit`. Launching again opens the existing process.
Preferences live in `$XDG_CONFIG_HOME/codexbar/linux.json` (normally `~/.config`),
written atomically with user-only permissions. Invalid files are never overwritten:
fix or remove the file and restart. Authentication remains in the CLI's stores.

## Account snapshots, alerts, and metrics

The Linux desktop keeps last-good quota readings in
`$XDG_CACHE_HOME/codexbar/linux-snapshots.json` (normally `~/.cache`). The versioned
cache is written atomically with owner-only permissions, retains at most 256
records for 30 days, and contains no credentials, email addresses, auth-file
paths, or raw provider responses. Codex entries are bound to a hash of both the
current user subject and workspace, not just the filename. API-key providers can
bind to their configured credential fingerprint. A login whose current identity
cannot be resolved is session-only; it is never restored under an assumed account.

Restarting paints cached accounts immediately with **Cached** and their original
age. Only the selected Codex account and configured non-Codex providers receive
the normal startup/periodic refresh. Other named accounts remain on demand.
Each card has its own successful-check time, checking state, and failure hint;
a failed fetch preserves the last-good value without updating its age. Replaced
credentials invalidate old readings, including responses still in flight.
Provider jobs finish independently, with at most eight concurrent quota probes.
Repeated timer-driven failures have a one-minute retry backoff; manual checks
bypass that backoff.

**Settings → General** offers independent low-quota, worsening-pace, and reset
alerts under the master notification switch. Notifications are keyed by opaque
account identity and metric/reset window. Startup, restored readings, and errors
are silent. Refreshing one account preserves every other account's alert state.
A notification is deduplicated only after the desktop notification service
acknowledges delivery. Pace uses the CLI's existing projection when available,
with an elapsed-window fallback for named lanes; new/unused windows do not invent
a burn rate. Monetary budgets can produce threshold alerts, but an unbounded
balance has no fabricated percentage or reset timer.

**Visible metrics** in General controls per-provider visibility and ordering.
It never hides the account cards themselves. Balance, debt, spend, and capped
budgets remain typed numbers: DeepInfra exposes its reported billing amounts,
OpenRouter exposes credit/key-budget amounts, and Fireworks is shown as reported
30-day spend, not an invented remaining balance. The popup and dashboard render
these separately from percentage quotas.
Codex's optional spend and credit rows are automatically hidden when their
numeric amount is exactly zero, and reappear when non-zero unless explicitly
hidden in preferences. Cached readings use the same rule. Quota windows at 0%
remaining, other providers' zero balances, and the stored numeric data are unchanged.

The **Spending** tab requests local history separately for the configured Codex,
Claude, and Antigravity providers. It shows daily token/cost charts, model
breakdowns, and unpriced-model warnings. Antigravity uses the existing bounded
SQLite/protobuf reader, discovers `antigravity*/conversations` stores, and prices
known generations with the existing models.dev cache/pipeline. Pricing is
API-equivalent estimated value, not a subscription charge; unknown prices stay
unknown while measured tokens remain visible. Shared history is explicitly not
allocated to whichever auth file is selected. Ephemeral pings are absent from
rollout-based history, so this is not a complete billing ledger.

These behaviors adapt ideas from OpenUsage's account snapshots, independent
refresh state, metric presentation, and alerts into the existing Qt/Swift
implementation; the app does not import its telemetry, iCloud sync, or HTTP server.

## Provider-reported Codex account activity

The dashboard's **Account activity** tab reads the same token-activity endpoint as
Codex's `/usage` view. It is separate from **Spending**, which continues to show
local API-equivalent estimates across accounts. The activity tab provides one row
per named auth file, nullable lifetime/peak/streak statistics, and expandable
daily, weekly, and cumulative charts. Dates are UTC, missing days are not assumed
to be zero, and cumulative charts sum only the supplied history, not lifetime
usage. The account-wide API supplies no monetary totals or model breakdown.

Opening this tab (`codexbar-linux --activity` also works) refreshes only the
selected account when its reading is missing or over five minutes old. **Check**
reads one named account without selecting it; **Check all account activity** is
explicit and runs at most four disposable servers concurrently. There is no
activity polling timer and no change to normal selected-account quota polling.
Aliases with the same account/workspace share cached activity and concurrent
requests are deduplicated. Last-good history survives restart in the owner-only
`$XDG_CACHE_HOME/codexbar/codex-activity.json` cache; failures preserve its age.

Each read starts the configured **Codex executable** (the existing field under
Settings → Providers, also used for warm-up), never CodexBarCLI, with explicit
`app-server --stdio`. It receives a temporary HOME/CODEX_HOME/XDG runtime and an
absolute CODEX_AUTH_FILE pointing to the original selected regular auth file.
Credentials are not copied; Codex remains the credential owner. Shared Codex
config, SQLite state, environments, and daemon sockets are not used. Remote
control, telemetry, and optional startup integrations are disabled for the child.

The transaction is `initialize` → `initialized` → `server/read` (verify the
immutable selected-file profile and private home) → `account/usage/read`.
This named-auth integration requires the fork's `server/read` profile contract;
incompatible binaries fail closed instead of silently querying the default login.
There are no login/logout, thread, turn, inference, or credit-redemption calls.
The account identity is rechecked before accepting the result.

After any success/error, the checker closes stdin, drains output, and waits for
exit. A 45-second request deadline and bounded EOF/TERM/KILL shutdown apply only
to its owned process group. Results publish after exit and temporary-home cleanup.
No existing server is reused, signalled, stopped, or reconfigured. Current live
backend availability/coverage is determined by Codex, and may lag local activity.

## Optional Codex warm-up

**Settings → Providers → Codex warm-up** provides **Ping now** and an explicitly
opt-in **Auto-ping** switch for each named Codex account. The styled popup also
has a small play button beside each Codex refresh button. Sending a ping requires
confirmation; enabling automation grants consent for future pings for that
account. Merely opening the popup, refreshing quota, or installing this build
does not enable warm-up.

A warm-up is a real, quota-consuming `codex exec` request with only the prompt
`ping`. Base/developer instructions and injected permissions, apps, collaboration,
skills, and environment context are empty/disabled; no particular reply is required.
A completed turn triggers quota verification, not a text match on `pong`.
It uses `--ephemeral`, `--ignore-user-config`, an
empty temporary working directory, read-only execution, disabled optional tools,
and low reasoning. Authentication still uses the shared `CODEX_HOME` and the
selected named `CODEX_AUTH_FILE`; the active account selection is not changed.
API-key environment overrides are not inherited. The configured executable must
be **Codex**, not **CodexBarCLI**, support both flags, and honor `CODEX_AUTH_FILE`
(as the named-auth Codex fork does). Warm-up explicitly selects **gpt-5.6-luna**
with **low** reasoning. A blank or missing warm-up model, including an older saved
blank, resolves to that same slug rather than Codex's general-purpose default.
These are invocation-only overrides: this fork's `-p` profiles overlay the main
config, and `--ignore-user-config` ignores both that config and the named profile.
Using the overrides directly avoids inheriting the normal coding setup or changing
the shared `CODEX_HOME` just to load a profile.
The bundled `ping.models.json` contains only the `gpt-5.6-luna` entry, based on
the named-auth fork's model catalogue. Its metadata selects `tool_mode: direct`,
`multi_agent_version: disabled`, `apply_patch_tool_type: null`, and an empty
`experimental_supported_tools` list. Together with the invocation flags, this
removes Code Mode and all tool declarations, not just the instruction prose.
The ping catalogue sets `use_responses_lite: false`, so the request also omits
the empty `additional_tools` protocol item. Its input is just the user `ping` message.
Other transport, context-window, and model-availability metadata is retained;
the catalogue is not an assertion about live pricing or account entitlement.

The catalogue is embedded in the Qt binary, copied with owner-only permissions
into an attempt-private temporary directory, and passed through an absolute
`-c model_catalog_json=...` override. It is outside the empty working directory
and is removed when the attempt finishes. Source-tree and installed launches do
not depend on `.local/`, the Codex source checkout, or a manually installed profile.
The shared Codex configuration, default catalogue, and other sessions are untouched.
An explicitly configured model absent from the bundled catalogue stops before
launching a subprocess rather than silently falling back to a different model.
The read-only sandbox remains enforced. Ordinary request metadata is not removed.
Save executable/model edits before using the account actions, which apply
immediately. `--ephemeral` avoids session rollouts; it is not a promise of no
CLI logs, caches, or provider-side retention.

Automatic warm-up uses a previously observed **seven-day** reset timestamp. Check
an account at least once to learn that timestamp; unknown timers are never
guessed. While the application is running, it checks for due work every 30 seconds,
with a one-minute grace after reset. It does not continuously poll every account.
At the deadline it queries just that account, skips a new window already showing
usage, blocks an exhausted active limit, and otherwise sends a single CLI ping.
It then queries quota again to record the next reported reset. A ping cannot reset
an exhausted limit early, and the provider—not this app—decides whether the ping
starts a new window. When a new reset cannot be confirmed, auto-ping pauses rather
than repeatedly spending quota.

Preferences and reset/attempt metadata are atomically stored in
`$XDG_CONFIG_HOME/codexbar/warmup.json` with owner-only permissions; no credentials
or model response text are stored there. Automatic attempts are claimed before
spawning a process. Failed, interrupted, or ambiguous attempts are not automatically
retried. Duplicate aliases of an account share a cooldown, and replacing an auth
file with a different account pauses its automation. A malformed/unwritable state
file blocks all sends. The app submits one CLI invocation per attempt; the CLI's
own transport retry behavior is not an exactly-once server-side guarantee.

No background daemon is installed. Closing CodexBar suspends scheduling; on the
next launch, a past deadline is checked against fresh quota before any ping.
Warm-up is currently Codex-only, not Antigravity or API-credit providers.

## Adapter interface

```sh
codexbar-linux --background
codexbar-linux --usage
codexbar-linux --settings
codexbar-linux --spending
codexbar-linux --refresh
codexbar-linux --snapshot
codexbar-linux --configure '{"provider":"both","refreshSeconds":300}'
codexbar-linux --autostart status # also enable or disable
codexbar-linux --quit
```

Snapshot, refresh, configure, autostart, and quit require an existing process. UI commands
start one when needed. IPC clients load no GUI plugin. `--cli PATH` and `--no-tray`
apply when starting a new instance. The private, same-user local socket lives at
`$XDG_RUNTIME_DIR/codexbar-linux/desktop.sock`; requests and replies are newline
terminated JSON. Snapshot schema version 1 includes compact provider windows,
summary, update time, busy/stale/error state, and spending availability. It excludes account identity, CLI paths, and credential configuration.
It includes display values and reset text for adapters. Adapters should check `schemaVersion`, tolerate
unknown fields, and treat a missing backend as unavailable.

## Validation and removal

```sh
node --test Integrations/Omarchy/test.mjs Integrations/Omarchy/notifications.test.mjs
python3 Integrations/Omarchy/test_install.py
python3 Integrations/Linux/tests/test_desktop.py
python3 Integrations/Linux/tests/test_package.py
python3 Integrations/Linux/tests/test_user_service.py
node --test Integrations/Linux/tests/models.test.mjs
# Contained account activity: qmake6 tests/activity.pro in .local/activity-tests,
# then make and run tst_activity. Uses fake RPC children and synthetic auth only.
# Number-formatting parity must run in Qt's QJSEngine as well as Node.
# Build tests/models.pro with qmake6 in a build directory, then run ./tst_models.
# Snapshot/identity/concurrent-fetch tests: build tests/snapshots.pro with qmake6
# in .local/snapshot-tests, then run .local/snapshot-tests/tst_snapshots.
# Warm-up tests use synthetic auth files and fake CLIs; no quota is consumed.
# Run qmake6 Integrations/Linux/tests/warmup.pro in a build directory, then make
# and run ./tst_warmup.
# Antigravity native-auth tests: build tests/agy-credentials.pro and run
# tst_agy_credentials. It owns a private D-Bus service with synthetic secrets;
# it never reads, unlocks, or modifies the desktop keyring.
# Account-action test: qmake6 Integrations/Linux/tests/accounts.pro in a build directory,
# then make and run ./tst_accounts. Uses a fake terminal and fake provider CLIs.
python3 Integrations/Linux/tests/test_gui_isolation.py
# After building tests/tray.pro in .local/tray-tests:
python3 Integrations/Linux/tests/run_isolated_gui.py -- ./.local/tray-tests/tst_tray
# Screenshot/input regression: synthetic shortcuts and grabs on a PRIVATE display.
python3 Integrations/Linux/tests/run_isolated_gui.py -- \
  python3 Integrations/Linux/tests/test_tray_runtime.py
```

Runtime tests isolate HOME/XDG paths and use a fake CLI and offscreen Qt. Set
`CODEXBAR_TEST_PLATFORM=xcb` to exercise X11 on a session with DISPLAY access.
Always use `run_isolated_gui.py` for the tray and input suites: it creates private
HOME/XDG runtime paths before launching D-Bus, Xvfb, or Qt. A separate session bus
alone does not isolate activated accessibility services; inheriting the desktop's
runtime directory can replace and unlink its live AT-SPI socket. Accessibility
environment overrides are test-only; the application keeps normal accessibility.

To uninstall, quit CodexBar and remove `~/.local/bin/codexbar-linux`,
`$XDG_DATA_HOME/applications/com.steipete.CodexBar.desktop`,
`$XDG_DATA_HOME/icons/hicolor/scalable/apps/codexbar.svg`, and
`$XDG_CONFIG_HOME/autostart/com.steipete.CodexBar.desktop`.
The default data/config directories are `~/.local/share` and `~/.config`.
Preferences and their backups can be retained for a later reinstall.

## Antigravity weekly auto-pings

The **Gemini weekly**, **Gemini 4 Argon weekly**, and **Claude/GPT weekly** popup cards have independent **Auto**
and **Ping now** controls. The same controls and model selectors are in **Settings →
Providers → Antigravity warm-up**. Auto is off by default; enabling a pool
performs a read-only check and then monitors once per hour. It schedules one ping
after an observed weekly reset, with a 60-second grace plus the scheduler tick.

With agy 1.5.18 and later, accounts where Argon has joined the shared Gemini group
no longer report a separate Argon window. The shared Gemini schedule covers that shared quota. When
a successful native report drops the separate Argon bucket, its old independent
schedule becomes **inactive** (including after restart) rather than repeatedly
probing an obsolete deadline or sending a second ping against shared Gemini.
Saved opt-ins and history are retained; a separately reported bucket can restore
the schedule later. No account, model, or shared schedule is silently changed.

When a weekly limit is exhausted, agy 1.5.20 may explicitly mark its five-hour
bucket `disabled: true` and omit that bucket's reset time. The dashboard hides the
inactive five-hour bar, so three visible metrics can be correct. The scheduler
still records the valid exhausted weekly reading and reset, and explains that the
five-hour limit is inactive until the weekly reset. It does not confuse this with
a failed read, an unlimited allowance, or an account change. Manual and automatic
pings remain blocked; recovery requires a fresh read of both available windows.
A missing or malformed five-hour bucket, or a disabled bucket alongside available
weekly quota, is still treated as unknown and cannot authorize a ping.

An explicit epoch-zero reset with exactly 100% remaining means an **unstarted**
window in current agy reports. It displays “Quota available · timer starts on use”,
not a 1970 reset or an invented five-hour countdown. Read-only checks retain the
other valid windows. Such a window can pass the fresh-quota preflight for an
already-authorized due weekly/daily/follow-up ping, but malformed dates, partial
or exhausted epoch windows, unknown quota, and unconfirmed post-send resets still
block sending or pause uncertain attempts. An unused initial weekly window does
not invent an automatic first-use deadline.

For older accounts/reports, Argon uses its own `gemini-argon-wtu-weekly` bucket and the explicit
`gemini-4-argon-low` model by default. It is a weekly-only pool: no separate
five-hour quota, daily 06:30 schedule, or morning-reset follow-up is inferred.
A missing, disabled, invalid, or exhausted Argon bucket blocks sending; a full
shared Gemini bucket is not a fallback. Shared-pool resets cannot trigger Argon.
Accounts whose report does not expose the separate Argon bucket cannot use this
Argon warm-up, even if their plan includes Argon in another pool. Existing saved
state migrates with Argon Auto off and other pool selections/pauses unchanged.
For an unused weekly window with no established reset, **Ping now** starts the
initial timer; enabling Auto does not invent a reset or send immediately.

The **Gemini 5-hour** and **Claude/GPT 5-hour** cards also have independent daily
schedule checkboxes labeled **06:30**, plus the manual ping button. The default
daily time is **06:30 local**, aiming to start a window with a reset around **11:30**.
Enable each daily schedule separately; weekly Auto never enables it implicitly.
Change each pool's `HH:mm` under **Settings → Providers → Antigravity warm-up**.
Daily settings persist in that pool's `morning` object in `antigravity-warmup.json`,
alongside (not replacing) the weekly settings. Existing files migrate with daily
schedules disabled. Enabling a daily schedule makes no immediate network request.

Daily scheduling uses local calendar days and the system timezone, including DST,
not fixed UTC or 24-hour offsets. It checks due schedules every 30 seconds while
CodexBar is running. A read-only preflight can run up to ten minutes late to allow
startup or a busy process; after that, the day is skipped rather than sending an
afternoon catch-up. Preflight also rechecks the cutoff before starting inference.
Only one daily operation is attempted per pool per local date, persisted before
launch. Restart, clock rollback, time edits, and off/on toggles cannot repeat it.
There is no repeating five-hour timer and no wake-from-sleep service.

A daily ping requires a fresh, full five-hour quota with a reset approximately
five hours away, and nonzero weekly quota. A partially used session, a rounded-full
meter with an earlier concrete reset, or a known still-active window from an earlier
CodexBar ping is skipped. This does not move an already-started provider window.
Weekly/manual and daily pings share one worker: a simultaneous daily/weekly deadline
uses one model call per pool, while a recent successful ping prevents a duplicate.
Post-send verification records the actual provider-reported reset, with a two-minute
clock/rounding tolerance; 11:30 is a target, not a guaranteed reset time.

### Reading the schedule status

The popup and Settings show separate **Weekly auto**, **Next morning ping**, and
**After-reset ping** lines, including explicit off and paused states. Dates and
times are local. A weekly time is the next reset **check**, not an unconditional
model send. A midday time with `~` is an estimate conditional on the next morning
ping succeeding; it becomes an exact reset-plus-one-minute check only after that
morning's quota verification. Enabling it after today's catch-up window waits for
the next eligible morning, rather than sending an afternoon catch-up.

**Last confirmed ping** is recorded only after a successful model response and
quota verification. It survives restart and later monitor failures; a quota check
or an unconfirmed attempt never becomes a success. Older files retain their dated
confirmed morning result when present, without inventing an exact send timestamp.
**Quota checked** freshness and ping history describe different operations. Tiny
Antigravity usage renders as **>99%** remaining (or **<1%** used), rather than
rounding away a ping; the popup percentage tooltip includes the finer reading.
A fully reset meter does not imply that an earlier ping failed.

### One follow-up after the morning reset

Each five-hour card also has **Ping again after morning reset**. Enable the daily
warm-up first, then opt in to this extra ping per pool; Settings has the same
**Enable follow-up** control. It does not enable weekly Auto. Turning off daily
warm-up also disables the follow-up. No network request is made when it is enabled.

Only a successfully verified **daily morning** ping establishes the follow-up
deadline: its actual reported five-hour reset **plus 60 seconds**. A 06:30 start
normally produces an approximately 11:31 follow-up; a delayed 06:37 start instead
targets approximately 11:38. The stored reset is an absolute instant, so later
daily-time or timezone changes do not move an already-established follow-up.
The card and Settings show the actual deadline once available. A skipped, missing,
or unconfirmed morning run does not schedule one; manual/weekly pings do not create
follow-up deadlines. Older saved session-reset data is not treated as proof of a
morning run.

The same known, available weekly quota and fresh, full five-hour preflight applies.
A session already started by normal usage is skipped. The follow-up has a ten-minute
catch-up window after its deadline, checked again after preflight. Its occurrence
is durably claimed before starting the check, so skipped/failed checks, restarts,
and checkbox toggles cannot replay it. There is **no third automatic ping** when
the follow-up's own five-hour window expires. It becomes eligible again only after
a subsequent confirmed daily morning run. Existing schedules migrate with the
new follow-up disabled; credentials, permissions, and credit policy are unchanged.

Warm-up uses the **native agy CLI sign-in**, not CodexBar's selected Google OAuth
account or an already-running desktop app. The quota check used to decide whether
to send is made by the same isolated agy profile as the ping. These readings are
not merged into a potentially different dashboard account's usage. Credentials are
read from the unlocked Linux Secret Service item `service=gemini, username=antigravity`
first, matching native agy. Only when no item/service exists does the reader use
`~/.gemini/antigravity-cli/antigravity-oauth-token`; this fallback file can remain
stale after agy starts using the keyring. Locked, ambiguous, invalid, and unreadable
keyring entries fail closed rather than falling back to a possibly different login.
The lookup has a one-second total budget, never unlocks/prompts/writes, and caches
UI projections for 30 seconds. Execution and consent boundaries reread the source.
A changed credential is verified against Google's immutable account subject before
any quota-consuming operation. The same account keeps its schedules, occurrence
claims, confirmed-ping history, and existing failure pauses. A different account,
authentication method, executable, or ping model still requires confirmation.
Identity verification is asynchronous, bounded to ten seconds, and uses Google's
fixed HTTPS UserInfo endpoint with the private profile's access token. It rejects
redirects and malformed/oversized responses, does not use email as identity, and
stores only a context-bound hash of the verified subject. No raw subject, email,
access token, refresh token, or provider error is persisted. Failed identity reads
retry read-only; they cannot send a ping or clear an uncertain-attempt pause.

Legacy schedules have only a credential fingerprint. They gain an account guard
when that original credential still matches; after an already-changed credential,
they require one explicit confirmation rather than guessing their former account.
Confirm the desired weekly/daily/follow-up selections once for that native sign-in.
Subsequent same-account credential renewals are verified without re-toggling them.

The default `agy` selector prefers `~/.local/bin/agy` when installed. A PATH shim
such as `~/bin/agy` that execs `$HOME/.local/bin/agy` breaks under a temporary HOME.
Explicit executable settings remain authoritative. Existing default-path bindings
migrate only when recomputed using the same current credential and unchanged model;
this does not change any schedule switch, handled occurrence, or pause. Startup
failures identify the failing phase and exit code without exposing raw stderr.

The defaults are `gemini-3.8-flash-medium`, `gemini-4-argon-low`, and
`claude-sonnet-5-5-low`. The explicit model's native effort preset is retained;
no additional `--effort` override is applied. Change models using `antigravityWarmupGeminiModel`,
`antigravityWarmupArgonModel`, `antigravityWarmupThirdPartyModel`, and `antigravityWarmupCLI` in the Linux settings
or the corresponding fields. An unsupported explicit model fails; it is not
silently replaced. The private `/usage` preflight validates the chosen model
before sending. Only the literal `ping` invocation disables slash expansion;
applying that flag to `/usage` would turn it into a model prompt. The prompt is
exactly `ping`, without a requested reply format. Errors identify the failed
stage and exit code, with a fixed model-selection diagnostic where applicable;
raw provider errors and stderr are not persisted. Existing uncertain-attempt
pauses are retained after upgrading and require explicit re-enablement.

The Claude/GPT weekly and five-hour controls share the same third-party model
selection and pool-wide pause. A `model selection rejected` error is not an
exhausted-quota result: run `agy models` under the same native sign-in, choose an
available explicit slug, and save it in Settings. Previously saved selectors are
not silently migrated or replaced. Model errors identify the configured selector
without exposing raw provider diagnostics, and a different pool's monitor failure
cannot overwrite a paused pool's original reason. Changing the selector does not
unpause or retry an uncertain attempt; re-enable the desired schedule explicitly.

Each operation owns its child processes. It checks the agy version and headless
flags, runs native `agy -p /usage` only when credential refresh is needed, rereads the
native keyring/file, and performs the
authoritative preflight in a temporary HOME, XDG directories, and empty working
directory. Only a sufficiently fresh access token is copied to the private profile;
the refresh credential is not copied. Both weekly and five-hour quota must be known
and available for shared Gemini and Claude/GPT; Argon requires its separate weekly
quota only. The model invocation uses `--sandbox`, `--disable-slash-commands`,
deny-all file/command/URL/MCP rules, no approval bypass, and **`useG1Credits: false`**.
There is no purchase, credit-redemption, or banked-reset action. The native settings,
including a user's normal paid-credit preference, are not changed.

agy currently has no `--ephemeral` flag. Its model run's local history and log live
inside the private temporary profile and are removed on completion. This is not a
claim that agy omits its built-in instructions/tools or that Google does not retain
requests. The native read-only credential-refresh command can perform agy's normal
credential/cache maintenance. No conversation is resumed or selected for a ping.

Enabling Auto on a completely unused weekly window does not invent a reset time
from a sliding 100%-available reading; **Ping now** can establish the initial timer.
After a known consumed window resets early, the monitor queues a ping. A newer
window already used by normal activity is skipped. A depleted or unavailable pool
causes only read-only retries. Paid attempts are persisted before execution; an
uncertain result, failed verification, or interrupted attempt pauses automatic
sending rather than repeating it. Schedules survive restart, but CodexBar must be
running to execute them. Disabling Auto cancels future monitoring/sends for that pool.

State is stored in `~/.config/codexbar/antigravity-warmup.json`, with a credential
fingerprint plus a hashed Google-verified account guard and no raw credentials.
The fingerprint detects renewal; the account guard decides whether the existing
consent still applies. This execution/account guard is not a billing-account key
for assigning spending or rollout history. The immutable `sub` identity contract
and UserInfo endpoint are documented in Google's OpenID Connect reference.

Identity regressions run independently with:

```sh
mkdir -p .local/antigravity-identity-tests
(cd .local/antigravity-identity-tests && qmake6 ../../Integrations/Linux/tests/antigravity-identity.pro && make -j4 && ./tst_antigravity_identity)
```

The identity transport tests stub Qt's network manager; scheduler and GUI tests
inject account lookups. None use real credentials or contact Google.

Regression tests use synthetic credentials and fake agy processes:

```sh
mkdir -p .local/antigravity-warmup-tests
cd .local/antigravity-warmup-tests
qmake6 ../../Integrations/Linux/tests/antigravity-warmup.pro
make -j4
./tst_antigravity_warmup
```

The tray suite also verifies that only weekly Antigravity rows expose Auto/Ping,
the two pool switches are independent, and wrapped schedule text fits in its card.
Public command contracts: [headless mode](https://antigravity.google/docs/cli/headless/),
[permissions](https://antigravity.google/docs/cli-permissions), and
[AI-credit fallback](https://antigravity.google/docs/cli/credits/).
