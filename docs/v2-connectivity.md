# 14.2 through 14.2J · Networking and connectivity

**14.2J:** two active IPv4 interfaces, preference and failover, routed DNS,
SNTP and HTTP were exercised in isolated QEMU guests. Encrypted Wi-Fi
preferences and opt-in reconnect were tested with synthetic radio events.
See [qualification and commands](#142j-qualification). No drivers changed.

**14.2I:** both isolated x86-64 adapter matrices passed, including default
VirtIO MSI-X and VMXNET3. [Results and reproduction](#142i-qualification)
are for local development media in `build/v2/link/candidate/`, not a release
or a claim of physical device support. The earlier [14.2 baseline](#142-baseline)
remains unchanged in `build/v2/connectivity/candidate/`.

## Desktop

- Click the status area in the top bar, then **Network Manager**, or use
  Alt+Space and type `netman`. A **Link down** report takes priority over
  an address the service has not yet removed. **Link up** means carrier
  (or Wi-Fi association), not internet access. **No gateway** can be
  correct for a local-only network. Older kernels report unknown carrier.
- Search for **Network** in Settings. Check the address, mask, default
  gateway, adapter identity, DNS and Wi-Fi independently. **Configure IPv4**
  opens the same editor as **Configure…** (`I`) in Network Manager.
  **Refresh** reads cached state. Wi-Fi **Rescan** is a separate explicit
  action. Copy details includes interface addresses and MAC; review it
  before sharing. It excludes the Wi-Fi list and passwords.
- **IPv4 Preferences** (`ipconfig`) starts on the preferred adapter. With
  several registered, **Next adapter** (`N`) cycles through them. Save or
  reload a draft before switching. An editor stays on its chosen adapter
  even if the preferred route changes. Check the name and MAC before saving.
  Choose Automatic (`A`), Manual
  (`M`) or Off (`O`). Enter an IPv4 address and numeric prefix, not a
  dotted subnet mask. Gateway and DNS are optional. A gateway must be on
  the configured subnet. A blank DNS field means use DHCP's nameservers in
  Automatic mode, and no nameserver in Manual mode. Ctrl+U clears a field.
  **Review…** or Ctrl+S opens the administrator prompt; Esc cancels.
  Saving changes system-wide settings for the adapter. It is not proof
  that an address has been acquired. Off clears managed IPv4, not the radio.
- Joining open Wi-Fi requires confirmation, initially focused on Cancel.
  The chooser checks the selected name and security again before joining.
  It declines ambiguous matches. **Remember name only** is optional and
  saves the name and security flag only after joining. There is one
  per-user preference in `$HOME/.config/aegis/wifi.preferred` (0600).
  **Forget** removes the record even when the network is no longer listed.
- For secured networks, **Save encrypted Wi-Fi password** is a separate
  opt-in. Choose a strong, distinct unlock phrase (12–95 printable ASCII
  characters). The name remains visible on disk. To join later, select the
  saved row and unlock it. If you lose the phrase, use **Use Wi-Fi password**
  to enter the password manually, or forget the record. There is no recovery
  key, login-password sharing or automatic unlock at boot.
- **Reconnect while Network Manager is open** is off by default and must
  be enabled each time you save or unlock. It retains a derived key in that
  process and retries a lost association after 3, 10 and 30 seconds, without
  scanning. Stop, Forget, choosing a different network, confirming Disconnect
  in that window, or closing the window clears the key. Reconnect requires
  an unambiguous secured match and the unchanged saved record. The current
  radio ABI cannot distinguish another process disconnecting from a loss.
- **Disconnect…** asks for confirmation with Cancel selected. The app
  and driver recheck the current association, not just the row number or
  network name. Disconnect keeps the saved preference; Forget does not
  disconnect. Rescan is unavailable while joined. A failed firmware cleanup
  can leave the radio locally disconnected; refresh status before retrying.
  An older kernel with no association identifier cannot offer Disconnect.

The existing x86-64 AX200 interface is synchronous, generates a new local
MAC at initialization, and only registers a station if there is no wired
`eth0`. Its IPv4 profile now uses the single logical station slot, **not an
SSID or permanent hardware identity**. A manual address follows the station
even across networks or replacement radios. Return to Automatic before
moving to another LAN. Rejoin is limited to the prepared BSSID and channel;
cross-AP roaming and concurrent wired/AX200 operation need driver work.
IPv6 link-local remains on `eth0`; there is no general IPv6 configuration.

## Console and recovery

```sh
ip link
ip addr
ip route
ip route get 198.51.100.80
ip diagnose
ip wifi status
ip wifi list
netprofile show
netprofile dev eth1 show
```

`ip link`, `ip addr`, `ifconfig` and `ip route` enumerate registered adapters.
`ip route get` asks the kernel which interface a new IPv4 flow would use,
without contacting the destination. Connected routes prefer the longest
prefix. For equal prefixes or multiple defaults, lower metric wins, then
lower adapter index. A down link is excluded from wire routes. A surviving
route is for new connections, **not** migration of open TCP streams.
`ip diagnose` checks the preferred adapter, not connectivity. It labels
nameservers as local, on-link, routed or missing a configured route. It
does not contact them, print the MAC or include SSIDs. `ip wifi list` is
an explicit request to print cached names; neither Wi-Fi command scans.
`netprofile show` describes saved settings, not a lease. Omitting `dev`
still targets `eth0`, even when the preferred adapter has changed.

Examples below use documentation addresses. Substitute the correct values
for the local network. Changing an address can interrupt remote access.
Use a local console for recovery.

```sh
netprofile manual 192.0.2.20 24 192.0.2.1 192.0.2.53
netprofile manual 192.0.2.20 24 - 192.0.2.53
netprofile dhcp 192.0.2.53
netprofile off
netprofile dhcp
netprofile dev eth1 dhcp
netprofile dev eth1 metric 25
netprofile dev eth1 metric 100
```

Metrics range from 1 through 65535; 100 is the default. A metric-only
change does not need a new DHCP lease. Each write requires administrative
authorization. To request a fresh lease,
choose Off, verify the address has cleared, then Automatic. A missing
profile defaults to DHCP; malformed or unreadable settings do not. Save
a valid profile to recover. Never treat a missing gateway as a failed
local network or a configured gateway as confirmed internet access.

## Implementation and authority

`/bin/dhcp` remains the sole service applying profiles. The same event
loop tracks up to four independent transactions. Indexed clients bind
their UDP sockets to the device before binding port 68. Unindexed kernels
fall back to the original one-adapter interface. On supported
adapters it checks carrier every 250 ms and reads the profile every two
seconds or on an interface change. Unknown carrier retains the two-second
legacy behavior. A known loss closes the socket, drops the lease and
withdraws the managed IPv4 address, gateway and DNS without deleting the
saved profile. Recovery rereads policy: Automatic starts a new transaction,
Manual reapplies the saved values and Off stays off. A change in generation
between two up readings on the same adapter also forces reconciliation.
The UI no longer asks Vigil to restart DHCP on a carrier-aware Wi-Fi join.
Kernel operations such as gateway ARP can take longer than a polling
interval. The daemon uses monotonic deadlines
for renewal, rebinding and expiry. A temporary renewal failure preserves
the unexpired lease. A NAK or expiry withdraws it. It reapplies changed
ACK options and honors one DNS override without renewing an otherwise
valid lease. `/etc/resolv.conf` is managed by the service. It atomically
replaces the file, including an empty file for no DNS, instead of silently
adding public DNS providers. Only the preferred network supplies resolver
entries. A backup's late ACK cannot override them. Chronos uses a numeric
destination and the kernel route lookup, not the presence of resolver
entries. `service NET_SOCKET TIME` grants only the additional authority
needed to set the clock. It checks for a valid reply, rechecks automatic
time policy and no longer claims success when `clock_settime` fails.
SNTP is not authenticated time; a nonce is not protection from an on-path
attacker. No public DNS or time service was tested.

The desktop editor has `NET_SOCKET`, **not** `INSTALL` or `NET_ADMIN`.
The Settings package now separates `service NET_SOCKET` from `admin POWER`
so an ordinary desktop launch can read the same snapshot as the shell.
`NET_SOCKET` also permits sockets; there is no narrower status-only
capability. Settings gets no network mutation or installation authority.
Network Manager retains its existing Wi-Fi control policy.

The editor sends authorization through a private pipe to a child entering
the fixed `/bin/login --admin-exec` path. The child must exec before using
its own capabilities; the parent remains unprivileged. Only `/bin/netprofile`
is added to the login allowlist, not the GUI. The helper rechecks privileges,
validates the adapter and arguments, and writes only the selected adapter's
file. DHCP never receives installer authority.

Wired profiles use `/etc/aegis/network-<12 lowercase MAC hex>.conf`;
the single wireless station uses `/etc/aegis/network-wifi.conf`. Old
random-MAC records are not guessed or silently migrated. `LNP1` is a
21-byte record: `LNP1`, mode byte (0 DHCP, 1 Manual, 2 Off), then address, mask,
gateway and DNS as four network-order IPv4 values. Zero means unset.
`LNP2` appends a two-byte, nonzero big-endian metric. The default metric
still writes `LNP1`. These records never contain Wi-Fi passwords.
The writer flushes the temporary file, renames it, then flushes the directory.
The last step matters on ext2: an early server trial read the correct
configuration live but the stopped disk lacked the new directory entry.
Failure after rename can mean the new value is visible but durability is
unknown. Reload before retrying.

## 14.2J qualification

Local, unsigned x86-64 media in `build/v2/routed/candidate/`, using
`local-fb1eb28498837277`. This reused the 14.2I development roots and boot
assets, rebuilt the networking programs and the four affected desktop
packages, and checked all 19 owned files against the desktop filesystem.
Both boot trees contain the same kernel. The previous pair is unchanged.

| File | SHA-256 |
| --- | --- |
| `aegis-stripped.elf` | `fb1eb2849883727796c569f20d651622e170613a53d6195a394588fff4ea7a8d` |
| `desktop.iso` | `ebeee23af2b38976753710fae16bec582cc079aff76bb7480d4bcc2a76ee1832` |
| `server.iso` | `2316b4208348cbc6ab0cb501a862a31d2546b1391ae87448fee04f1fe57bacb2` |

### Routed server and dual-adapter desktop

The [routed test](../tools/test-network-routed.py) connects three diskless
QEMU guests with Unix-domain streams, not a tap, bridge, host resolver or
internet connection. A Linux gateway issues independent DHCP leases on
`10.8.1.0/24` (VirtIO) and `10.8.2.0/24` (E1000) and forwards to a second
[Linux guest](../tools/routed_peer.py). That guest answers `bulk.test` on
two DNS addresses, serves HTTP and owns the numeric Chronos destination
**inside the fixture only**. Its fixed 2031 time is distinct from the RTC.
The peer logged the SNTP request and the running LoricaOS `date` reported
2031-01-01. No host time or host network settings were changed.

| State | Source for a new transfer | Resolver |
| --- | --- | --- |
| Both up, equal metric | `eth0` · `10.8.1.15` | `198.51.100.53` |
| `eth0` disconnected | `eth1` · `10.8.2.15` | `198.51.100.54` |
| `eth0` restored | `eth0` | `198.51.100.53` |
| Both disconnected | Host unreachable | Empty file |
| Only `eth1` restored | `eth1` | `198.51.100.54` |
| Both up, `eth1` metric 25 | `eth1` | `198.51.100.54` |
| `eth1` reset to 100 | `eth0` | `198.51.100.53` |

Six distinct 2 MiB GETs and byte-verified PUTs passed (24 MiB payload).
The service guest checked the actual source and resolver on every leg.
The local route to `10.8.1.1` still selected `eth0` at the lower `eth1`
metric. Curl reported unsupported `TCP_KEEPIDLE` and `TCP_KEEPINTVL`
options; these are not long-duration, keepalive or throughput results.

Quick Controls, Network Manager, Settings and IPv4 Preferences passed the
single-adapter pixel test. On two restricted local-only LANs the Network
Manager card changed `eth0` → `eth1` → `eth0` and the editor changed
`eth1` → `eth0` → `eth1`, each returning to its original pixels. Both
ordinary and unplugged-at-boot matrices passed without a NIC and with
VirtIO, E1000, RTL8139 and VMXNET3 (one cycle and one 64 KiB round trip
per NIC). Fresh ext2 server and experimental ext3 desktop installations
passed two disk-only boots, saved Manual and DNS byte checks and cable
recovery. The server also covered Off and a new DHCP acquisition.

```sh
d=build/v2/routed/candidate
(cd "$d" && sha256sum -c SHA256SUMS)
python3 tools/test-network-routed.py "$d/server.iso" --apks build/v2/performance/linux/apk
python3 tools/test-network-panels.py "$d/desktop.iso" --dual
python3 tools/test-network-panels.py "$d/desktop.iso"
python3 tools/test-network.py "$d/desktop.iso" --autologin --link-cycles 1 --transfers 1
python3 tools/test-network.py "$d/desktop.iso" --autologin --link-cycles 1 --transfers 1 --start-down
python3 tools/test-installer.py "$d/server.iso" --network-profile --network-link
python3 tools/test-installer.py "$d/desktop.iso" --desktop --journal --network-profile --network-link
python3 user/tests/network/run.py
```

Use Python 3.12+, `cpio` with `newc`, QEMU 11.0.2 and the four local
Alpine v3.22 `main/x86_64` APKs listed with SHA-256 in the routed test.
`--apks` names the directory containing them. No packages are fetched.
Use `--captures DIR` per guest check and supply `--code` and `--vars`
to the installer for non-default OVMF paths.

### Wireless and platform limits

The [Network Manager](lumen-netman-pass142j.patch) and
[Settings](lumen-settings-pass142j.patch) handoffs apply after 14.2I.
Network Manager uses BearSSL 0.6. `LWF1` stores a 1-byte name length,
32-byte name field, 16-byte random salt, 12-byte random nonce, 64-byte
ciphertext and 16-byte tag after the magic. PBKDF2-HMAC-SHA256 (600,000
rounds) derives an AES-256-GCM key; the header including SSID is authenticated.
The app does not write the key or unlock phrase, and will not use a
password until authentication succeeds. Name-only records still work.
Use the staged component's `make test` with host `BEARSSL`, `GLYPH_SRC`
and `TEST_FONT`. The synthetic test checks an independent crypto vector,
changes to every record byte, wrong unlock phrase, retry, disconnect,
security change and Forget. This is not a physical Wi-Fi test.

Aegis passed 45 guest checks on each of x86-64 and ARM64. The no-network
x86 build, native Pi 5 image and ARM64 network tools built; the latter
were not booted as a complete system. No new driver coverage, firmware,
release pins, publishing or hardware qualification. To compare, boot the
whole prior pair below rather than mixing kernels and packages.

## 14.2I qualification

QEMU 11.0.2, x86-64 `q35`, two vCPUs, 1536 MiB, restricted user networking,
no default gateway. The local HTTP endpoint is a stdio helper, not a host
listener. No external connectivity, DNS resolution or time synchronization
was needed. All image hashes below are SHA-256.

| Local file under `build/v2/link/candidate/` | Digest |
| --- | --- |
| `aegis-stripped.elf` | `479b82fb33a1c90fd2cf75d9f792a86c7fed9a746ab634a9abc0f61f03b2449e` |
| `desktop.iso` | `cda451d5e1874cf095f771c3d7f7e0707f7e7d6c37bd5ea4488bd2a54aff0cc6` |
| `server.iso` | `c7ea19951c8fa0b71d171399b899ecaf1afd3149653c444fec3d2452fbdc0458` |

The two profiles used the same local Aegis binary, `local-479b82fb33a1c90f`.
The build reused the 14.2 development roots and boot assets, rebuilt the
affected programs and used the matching development Glyph and shell. The
app staging tool applies the [Network Manager](lumen-netman-pass142i.patch)
and [Settings](lumen-settings-pass142i.patch) changes after the 14.2 patches.
The four local packages (Settings, Network Manager, shell and dock) matched
their installed Herald digests and all 19 owned files in the desktop root
image. These are unsigned packages, not new distribution pins.

### What changed in Aegis

- **VirtIO:** the TCP handshake could finish in RX before `connect()`
  returned. The syscall then overwrote `CONNECTED` with `CONNECTING`.
  The kernel now publishes the pending socket and connection ID before
  sending, preserves early success or refusal, and rolls back synchronous
  failures. A separate deferred-send case exposed SYN and SYN-ACK retries
  using the *next* sequence number instead of the original one. Both
  directions now reuse the initial sequence, including at wrap. MSI-X
  remains enabled; the fixture still uses a 15-second curl limit.
- **VMXNET3:** only 32 of 64 receive descriptors could start a frame.
  A diagnostic run counted 37 out-of-buffer events and 37 Slirp warnings.
  The driver now posts 96 packet starts plus 32 continuation buffers,
  using two 2048-byte buffers per DMA page. The 64-page RX allocation and
  64-completion poll limit did not increase.
- **Carrier:** syscall 500 op 1 still returns 20 bytes. The former padding
  reports unknown/down/up and an eight-bit transition counter. Reading
  status does not set addresses. The kernel samples between reads and
  clears primary ARP/NDP entries on changes. A complete interruption
  between hardware samples can still go unnoticed.
- **AX200:** op 2 uses the last byte of its 37-byte record as an association
  identifier. A disconnect (op 5) requires `NET_ADMIN` write authority and
  checks the identifier under the driver's radio operation guard. A join
  is not reported as up until association and any required key exchange
  complete. Explicit disconnect, reported association loss and firmware
  errors stop local data traffic. Reading the list never starts a scan.

### Guest checks

Each populated row below represents **three complete link cycles followed
by three numbered 64 KiB GET/PUT round trips** in each boot schedule. Each
down phase required fresh daemon, kernel withdrawal and live Network Manager
messages. Each restore required a fresh up notification, DHCP lease and
local-only UI. The UI remained open without refresh. A down boot additionally
had to show link loss without a lease before the initial link-up.

| Adapter | Normal boot | Initially unplugged |
| --- | --- | --- |
| None | Absent, no lease | Absent, no lease |
| VirtIO, default `rx=msix-irq` | Pass | Pass |
| E1000 | Pass | Pass |
| RTL8139 | Pass | Pass |
| VMXNET3 | Pass | Pass |
| VirtIO, `rx=poll` control | Pass | Pass |

Two complete runs of this matrix on the same ISO verified **60 link cycles
and 60 byte-exact round trips**. The original single-toggle schedules also
passed with two round trips per adapter (16 more). In total, 34 desktop
matrix boots, 76 verified round trips and no QEMU diagnostics. A successful
transfer alone is insufficient: the final harness rejects Slirp send
failures and checks the actual VirtIO RX mode in strict runs. The first
run's logs were also checked for both conditions. Each case uses a fresh
guest; a failed transfer is not retried. Separate server boots with all
four adapters verified console status, withdrawal and reacquisition.

The 1280×800 panel check measured the status text in Quick Controls,
Network Manager, Settings and IPv4 Preferences. Each changed on loss and
returned to exactly its original pixels on restoration. The desktop and
server installers each used a fresh disposable disk, two disk-only UEFI
sign-ins and E1000. Both persisted the exact Manual and resolver records,
then withdrew and reapplied `10.0.2.23/24` without an intervening DHCP
lease. The ext2 server also verified a zero-byte resolver while down, DNS
`10.0.2.3` after restoration, Off surviving a second cycle and Automatic
reacquiring the lease. The graphical installation used experimental ext3.

```sh
d=build/v2/link/candidate
(cd "$d" && sha256sum -c SHA256SUMS)
python3 tools/test-network.py "$d/desktop.iso" --autologin --link-cycles 3 --transfers 3
python3 tools/test-network.py "$d/desktop.iso" --autologin --link-cycles 3 --transfers 3 --start-down
python3 tools/test-network.py "$d/desktop.iso" --autologin --model virtio-net-pci --virtio-poll --link-cycles 3 --transfers 3
python3 tools/test-network.py "$d/desktop.iso" --autologin --model virtio-net-pci --virtio-poll --link-cycles 3 --transfers 3 --start-down
python3 tools/test-network-panels.py "$d/desktop.iso"
# Supply --code and --vars if the local OVMF paths differ.
python3 tools/test-installer.py "$d/desktop.iso" --desktop --journal --network-profile --network-link
python3 tools/test-installer.py "$d/server.iso" --network-profile --network-link
```

Add `--captures DIR` with a different directory for each invocation. Run
without `-O`. For the old transfer comparison omit `--link-cycles` and
use `--transfers 2`. To return to the pre-change comparison, boot the
preserved 14.2 images below, not a mix of the two package sets.

### Remaining qualification

The Aegis x86-64 and ARM64 kernel tests each passed 45 guest checks. The
native Pi 5 image and a no-network x86 kernel built. The ARM64 user
programs were cross-linked, not booted as a combined LoricaOS system.
RTL8169, AX88179 USB, Hyper-V NetVSC and RP1 carrier checks used simulated
registers or notifications. AX200 tests used a simulated firmware ring;
no physical join, radio loss, key removal or over-air departure was verified.
The station can rejoin its prepared BSSID/channel, not roam to another one.
There is no auto-join, saved passphrase, or detection of every silent AP
loss. Test on hardware before promotion, including disconnect/rejoin and
repeated cable cycles. The host's ASan runtime hung; UBSan-only passes
are not ASan passes. Keep the clean release build, routed networks and
long-duration tests separate from these local results.

## 14.2 baseline

The following records the earlier `build/v2/connectivity/candidate/`
pair using the [14.1E](v2-disk-utility.md) kernel `local-72250a9b5b1ec769`.
It predates carrier and disconnect support. The two failed matrices below
are historical, not measurements of 14.2I.

At this checkpoint `tools/stage-v2-apps.py` replayed the [Network Manager](lumen-netman-pass142.patch)
and [Settings](lumen-settings-pass142.patch) patches on the pinned upstream
mirrors after earlier passes. Neither component repository is attached.
Use the matching development Glyph, `lumen-shell` and `citadel-dock` trees.
The local candidate reused the 14.1E development base, rebuilt the changed
user programs and four desktop packages, validated their 19 owned files
and updated their local Herald records. It is not a clean distribution build.
The x86 and ARM builders include the new profile helper and editor. The
ARM64 DHCP, `ip`, `netprofile` and `ipconfig` binaries cross-linked;
no ARM64 ISO or physical hardware was booted for this pass.

```sh
python3 user/tests/network/run.py
python3 user/tests/auth-migration/run.py
python3 tools/test-desktop-packages.py
python3 tools/test-install-media.py
python3 tools/test-release.py

d=build/v2/connectivity/candidate
python3 tools/test-network.py "$d/desktop.iso" --autologin --transfers 2 --captures build/net-normal
python3 tools/test-network.py "$d/desktop.iso" --autologin --transfers 2 --start-down --captures build/net-delayed
python3 tools/test-network.py "$d/desktop.iso" --autologin --model virtio-net-pci --virtio-poll --transfers 2
python3 tools/test-network.py "$d/desktop.iso" --autologin --model virtio-net-pci --virtio-poll --transfers 2 --start-down
# Add --code and --vars if the default OVMF paths differ.
python3 tools/test-installer.py "$d/desktop.iso" --desktop --journal --network-profile
python3 tools/test-installer.py "$d/server.iso" --network-profile
```

Run without `-O`. The installer creates disposable images, attaches a
restricted QEMU E1000 LAN only on installed boots, changes `10.0.2.15/24`
to `10.0.2.23/24` with DNS `10.0.2.3`, verifies the exact saved record and
resolver bytes on the stopped disk, and checks for a manual second boot
without an intervening lease. Both ext3 desktop and default ext2 server
passed. Server diagnostics, Off and DHCP reacquisition passed. Separate
desktop checks covered Quick Controls, both configuration launch paths,
cancel and rejected authorization. The Wi-Fi chooser was tested with
synthetic lists, not a physical radio.

The matrix cycles the virtual link and uses only a restricted QEMU user
network and local stdio fixture. Two numbered 65,536-byte downloads per
adapter must each be uploaded byte-for-byte. A failure stops that case,
not the matrix; there are no silent retries. No default gateway is expected.

| Adapter | Normal boot | Link initially down |
| --- | --- | --- |
| None | Correctly absent | Correctly absent |
| E1000 | 2/2 verified | 2/2 verified |
| RTL8139 | 2/2 verified | 2/2 verified |
| VMXNET3 | 2/2, Slirp warnings | 2/2, Slirp warnings |
| VirtIO default (`rx=msix-irq`) | Lease, first GET timed out | Lease, first GET timed out |
| VirtIO control (`rx=poll`) | 2/2 verified | 2/2 verified |

**Both default matrix commands exited nonzero.** With VirtIO the helper
started but closed without a request after 15.010 and 15.004 seconds.
The previous image also showed intermittent first-request timeouts.
`--virtio-poll` changes only the virtual device's MSI-X vector count and
requires `rx=poll` in the guest log. Its passing runs narrow the next
comparison; they do not establish a cause or change the default. VMXNET3
returned identical data but QEMU reported `Slirp: Failed to send packet`.
Neither physical carrier detection nor a driver fix is claimed.
