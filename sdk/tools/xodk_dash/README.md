XODK Dash
=========

The debug dashboard of an OXOS development console: the builds XODK's deploy tool sends, FTP to the drives, the network
settings, and the console's state at a glance, in the look of OXOS's other screens. OXOS installs it as
`C:\OXOS\apps\xodk_dash.xbe`; it also runs as a plain title on stock kernels (the two OXOS-only SITE commands then say so).

```
make dash                                  # at the top of XODK's source tree: build/sdk/xodk/tools/xodk_dash/xodk_dash.xbe
make -C sdk/tools/xodk_dash [iso]           # in the tree, as a sample builds: build/sdk/xodk/tools/xodk_dash/build/xbox/
```

## The screen

720p when the console offers it, else 480p. It is built with XODK's widgets (`xodk::ui`, [`docs/ui.md`](../../docs/ui.md))
in the dash's own theme (flat surfaces in one green on a plain dark background, the text in Vegur Regular, the SDK's
`share/fonts/vegur_regular.otf`), and reads the controllers as gamepad button events (`xodk::input::gamepad`).

- **Header:** the XODK logo and DEBUG DASHBOARD banner, then a panel across the screen with two lines: `FTP: ADDRESS`, the console's own address, and
  `DEBUGGER: NAME.local / ADDRESS`, the debugger's (it has a network card address of its own), `DEBUGGER: SERIAL` without
  its network transport, or `DEBUGGER: DISABLED` when oxos_gdb is not loaded. Until the console has an address, a flashing WAITING
  FOR DHCP... (APPLYING STATIC ADDRESS... for a fixed address) instead. The debugger's address comes from its status line
  in OXOS's extension list (OXOS's extension interface 1.2); with an older kernel the line shows its name from
  `oxos_gdb.ini`, and its `static_ip` when one is set.
- **CONSOLE card** (left, on every tab): FTP SERVER (its IP address, port and clients) and DEBUGGER (IP: its address,
  NOT CONNECTED in grey without one; SERIAL: CONNECTED in green while a PC talks on it, VS Code's serial bridge or gdb,
  in the last 10 seconds, else NOT CONNECTED, or OFF without the serial transport; then GDB NOT ATTACHED or GDB
  ATTACHED: LAN or SERIAL; DEBUGGER (DISABLED) when it is off) with status lamps, the kernel (OXOS and its version on
  OXOS), the MAC address and each drive's free space, or, while files move, the transfers with speed, progress and time
  left. Lamps: green working; amber waiting (for an address, the network or gdb); red an error with its reason under it
  (DHCP TIMED OUT, RETRYING, NO CABLE), back to amber or green when it recovers; dark not there. The dash's version, the
  XODK release it comes with, is at the bottom right.
- **Tabs** (right; LIVE and LOG are the short names at 480p):
  - **TITLES:** a tree, as VS Code's XODK view shows it: each title folder (`xodk_dash.ini`) by its path, the deploy
    folder's with (DEPLOY TARGET) in yellow and open at start; in an open one its subfolders, then its titles' folders,
    then the XBEs directly in it, each A to Z (a development build's with its size and deploy time); in an open folder
    its XBEs, each with the title's name in brackets when the XBE names one. A title folder that cannot be listed (no
    such drive, no such folder) is grey with (UNAVAILABLE) after its path and does not open; it is listed as any other
    once it is there. Up and down move; right opens a folder (or goes into an open one), left closes it (or goes up to the
    folder it is in); A opens or closes a folder, and on an XBE asks (LAUNCH NAME?), then starts it. B on a
    development build's folder, or on an XBE in it, deletes the folder after a red box asks (DELETE FOLDER?, its size
    and path; A yes, B no), and the log says so. B deletes nothing else: only a title's own folder under the deploy
    folder, never an XBE directly in a title folder, a title in another title folder, a title folder, a drive's top
    folder or the dash's own folder (the legend shows DELETE only where B deletes). The list is read again a moment
    after a client stops changing files.
  - **XBOX LIVE:** two panels side by side: the services left, the highlighted service's profiles right. The tab opens
    with the focus on the services, on the active one. Right goes to the profiles, left comes back; the legend follows
    the panel with the focus. While the dash's network is not up, both panels are greyed out, take no press and say
    why in the console card's words (WAITING FOR DHCP, APPLYING STATIC ADDRESS, NO CABLE); the tab comes back, the
    focus on the active service, when the network is up.
    - **XBOX LIVE SERVICE** (left): the Xbox Live service the console signs in to. A sign-in finds its service through
      the console's DNS servers ([`docs/live.md`](../../docs/live.md), "Which service"), so each row is a service, by
      its name alone: Default (the network's own DNS servers, DHCP's), then the services of `xodk_dash.ini`. No
      address is on the screen: Y opens the highlighted service's details (NAME, DNS 1, DNS 2, DOMAIN as the file has
      them, NONE for what is left out, and ACTIVE or NOT ACTIVE; Default's read DEFAULT, and its domain `xbox.com`).
      One radio button a row: green on the active service, the one the console's saved DNS servers are, and an empty
      grey ring on the others. A on another row asks ENABLE XBOX LIVE SERVICE NAME? (a plain question, not a warning);
      yes writes that service's DNS servers into the console's own network settings (Default: the network's own; DHCP
      or the fixed address stays as it is), restarts the dash's network and clears the sign-in tickets the console
      keeps on its hard disk (`xodk::live::ClearKeptTickets`), which name the old service's gateway, so the next
      sign-in of any title goes to the new service; the ACTIVITY LOG says so. The sign-in times, friends and mute
      lists and an accepted invitation kept beside them stay. IP ADDRESS shows the same servers as DNS 1 and DNS 2;
      servers typed there that are no row's show here as CUSTOM DNS SERVERS, without the addresses, with no row green.
      While the console's saved address is STATIC, Default is grey, says NEEDS DHCP at its row's right and cannot be
      enabled (the network gives DNS servers only with DHCP).
    - **REGISTERED GAMERTAGS** (right): the users stored on the console's hard disk that are the highlighted service's, by
      the domain in each profile: a service with a domain in `xodk_dash.ini` lists the profiles holding it, Default
      those of the original Xbox Live (`xbox.com`), and a service without a domain the rest, each with its domain in
      brackets (`TheAngel (insignia.live)`). A row has the gamertag and PASS CODE SET or NO PASS CODE; NO PROFILES when
      there are none. A on a row opens the profile dialog. Down past the list are two actions, ADD and RECOVER, which
      work only while the highlighted service is the active one (else ENABLE NAME TO ADD or TO RECOVER over the
      buttons, by the button highlighted). They are for the service whose domain is `team-assembly.com` alone: for
      another service they are dim and say USE NAME TO ADD or USE NAME TO RECOVER (that service's own dashboard or
      site does it), and for Default they are dim without a line.
    - **The profile dialog** covers the screen, headed GAMERTAG: NAME; B closes it. The D-pad moves between its
      two panes and along the friends, A presses what is highlighted.
      - **PROFILE** (left): gamertag, user ID, domain, the service of that domain when the table has one, realm, pass
        code (SET or NONE), account slot, the last sign-in on this console and whether the record verifies; never the
        account's key or the pass code's inputs. DELETE GAMERTAG works only while the profile's service is the active one
        (else ENABLE NAME TO DELETE). It asks first, then removes the profile from this console
        (`xodk::live::DeleteStoredUser`): its account slots are written over and freed, and its sign-in time, friends
        list and mute list and every kept sign-in ticket are cleared; the account stays at its service.
      - **FRIENDS** (right): for a profile of the active service the dialog signs the profile in (SIGNING IN...,
        LOADING FRIENDS...), lists its friends and keeps the list current; it signs out as it closes. A profile with
        a pass code is asked for it first (ENTER PASS CODE: four presses of the D-pad, X, Y and the triggers). A row
        has the gamertag, a status and its actions: a friend is OFFLINE, ONLINE or PLAYING NAME with REMOVE (asked
        first), a request that came in is REQUEST RECEIVED with ACCEPT and DECLINE, a request that went out REQUEST
        SENT with CANCEL.
        ADD FRIEND under the list asks for a gamertag and sends the request; a refusal is told in words (UNKNOWN
        GAMERTAG, FRIENDS LIST FULL, ALREADY IN FRIENDS LIST, SERVICE NOT REACHABLE). For a profile of another
        service the pane says ENABLE NAME TO MANAGE FRIENDS; a sign-in that fails says why (SIGN-IN FAILED and the
        reason) and offers TRY AGAIN. Live gives a friend's title as an ID, and the name is this console's: the
        certificate of a title in the title folders, else the `TitleMeta.xbx` a title that ran here left under
        `E:\UDATA` or `E:\TDATA`, XODK DASH for the dash itself, else the ID's eight hex digits (PLAYING 4D530004).
        A question or a notice over the dialog stands in the middle of the screen.
    - **ADD** makes a profile at the active service, whose operator approves each account, and which takes a console
      only with a key. It asks DO YOU HAVE A REGISTRATION KEY? (A yes, X no, B leaves). No: one page, REQUEST
      REGISTRATION, with the E-MAIL address typed twice and a REQUEST button; the service answers REQUEST SENT, the
      key is e-mailed when the operator approves, and ADD is used again with it. Yes: one page, CREATE PROFILE, with
      the GAMERTAG and the REGISTRATION KEY (12 characters; the keyboard writes its dashes) and a CREATE button: the
      console is registered at the service with the key (REGISTERING CONSOLE...), then the profile is created, stored
      on the console, listed and highlighted. On a page, up and down move between the rows and the button, A on a row
      types it on the keyboard, B leaves; the button is grey until the texts pass their checks. The line under the
      rows says what a highlighted empty field looks like (NAME@DOMAIN; 12 CHARACTERS, AS E-MAILED), else why the
      first text does not pass (GAMERTAG: NO DOUBLE SPACE; KEY: 7 OF 12 CHARACTERS; ADDRESSES DO NOT MATCH). A wait
      that B cancels shows while the service is asked; a refusal is told in words (REGISTRATION KEY NOT VALID,
      GAMERTAG TAKEN, TOO MANY REQUESTS, TRY LATER; any other as SERVICE REFUSED with its code) and goes back to the
      page with its texts, so another name can be tried with the same key. The ACTIVITY LOG names the gamertag and the
      user ID, never an address or a key.
    - **RECOVER** brings a profile of the active service onto this console, on the same pages. It asks DO YOU HAVE A
      RECOVERY KEY? No: SEND RECOVERY KEY, with the GAMERTAG (the one typed last to start with) and a SEND KEY
      button; the notice reads RECOVERY KEY SENT TO NAME EMAIL whatever the service knows (it never says whether the
      name exists), and the next page follows. Yes: RECOVER PROFILE, with the GAMERTAG and the RECOVERY KEY (10
      digits, valid 15 minutes) and a RECOVER button: the console is registered with them at once, then the profile is
      recovered, stored on the console (in its slot when the console holds that user already), listed and highlighted.
      A wrong key goes back to that page; an expired one to the page that sends a new one.
    - The requests for a registration and for a recovery key, and the console's registration, go to the service's
      sealed registration interface ([`docs/live.md`](../../docs/live.md)): the host is the first DNS server of the
      service's `live_service` line, and its port, paths and public key are built into the dash for the service's
      domain (`live_registration.cpp`).

    At the tab's foot, under both panels, in the warning colour: XBOX LIVE REVIVAL SERVICES REQUIRES DNS REROUTING.
  - **IP ADDRESS:** FTP SERVER: DHCP or STATIC (left and right highlight one, A picks it), and for STATIC the address,
    subnet mask, gateway and two DNS servers. A opens an address on the IPv4 keypad, centred on the screen with the
    row's name and the address as typed over its keys (the keypad writes the dot after three digits, and its dot ends
    a group early): A presses the
    selected key (DEL deletes), X types a dot, the triggers move the caret, START enters the address, and B or BACK
    cancels and leaves it as it was; the legend names each. On DHCP the DNS servers are the network's own, unless a
    Live service set them (XBOX LIVE): then DNS 1 and DNS 2 can be typed here too. A DNS 1 that is a Live service's
    first DNS server has the service's name after it in brackets. With changes pending, APPLY writes them as the console's own
    network settings (the hard disk's network config sector, signed as the dashboard expects, through
    `xodk::network::SaveNetworkSettings`), so titles get them too, and restarts the dash's network; RESET puts back the
    saved ones. Without changes the button is RESTART NETWORK. When oxos_gdb is installed, a DEBUGGER section
    sets the debugger's own address, independently: DHCP or STATIC with one address (written as `static_ip` in
    `C:\OXOS\extensions\oxos_gdb.ini`, every other line kept). The debugger takes it at the next launch, so applying it
    offers to start the dash again.
  - **EXTENSIONS:** OXOS's kernel extensions for this launch, one row each: a lamp (green loaded, amber oxos_gdb loaded
    with no gdb, red failed, dark not on), name, version, state (LOADED, DISABLED, NOT LISTED, FAILED: and why, NOT
    INSTALLED), oxos_gdb's bits in words (NETWORK, SERIAL, WAITS FOR GDB, GDB ATTACHED OVER LAN or SERIAL) and another extension's in hex,
    and a loaded one's address and size. Up and down scroll. On a kernel without the list it shows what
    `C:\OXOS\oxos_extensions.ini` and the extensions folder say. An installed extension has ON and OFF radio buttons
    (left and right highlight one, A picks it). With changes pending, APPLY and RESET appear under the list: APPLY asks
    (RESTART XODK DASH?), then sets `enabled = yes` or `no` in each changed extension's section of `oxos_extensions.ini`
    (adding the section for one no section names; every other line kept) and starts the dash again: the kernel loads extensions before each title and
    unloads them when it ends, never while one runs, because their hooks bind to a title's imports as it loads.
  - **ACTIVITY LOG:** every command and what it did.
  - **EXIT:** OXOS BOOT MANAGER (when OXOS and its Boot Manager are on the console; it can come back to the dash),
    DASHBOARD, REBOOT and POWER OFF, each asked again.

| Button | Does |
|---|---|
| LT, RT | the tab before or after |
| D-pad | moves within the tab (left and right: between two choices or buttons, closing and opening folders on TITLES; in the log, by a page) |
| A | selects: starts a build, picks a choice, opens an address, presses a button, exits |
| B | deletes the selected build's folder in the deploy folder (asked first: A yes, B no); puts an address being edited back as it was |
| START | launches the title disc in the DVD drive; shown only while one is in it |
| BACK | reboots the console at once |

### The DEBUGGER line

It follows oxos_gdb's entry in OXOS's extension list (kernel exports 440 and 441), read every frame:

| oxos_gdb's entry | Lamp | Text | SITE INFO |
|---|---|---|---|
| none, or no INSTALLED | dark | NOT INSTALLED | `debugger=none` |
| INSTALLED, not ENABLED | dark | DEBUGGER (DISABLED), turned on in the EXTENSIONS tab | `debugger=disabled` |
| FAILED | red | FAILED TO LOAD (the reason is in the EXTENSIONS tab and OXOS's logs) | `debugger=failed` |
| LOADED, not ATTACHED | amber | IP:, SERIAL: and GDB NOT ATTACHED | `debugger=installed` |
| LOADED and ATTACHED | green | IP:, SERIAL: and GDB ATTACHED: LAN or SERIAL (its ON_NETWORK and ON_SERIAL bits) | `debugger=connected` |

Without the list (a stock kernel, an older OXOS) the files on C: decide: no `oxos_gdb.xos`, NOT INSTALLED; not turned on,
DISABLED; turned on (or offering the network card's frame interface), INSTALLED in green. Waiting for gdb at a title's
start is the debugger's setting (`wait_for_gdb` in `oxos_gdb.ini`, or gdb's `monitor wait on`), not the dash's.

## Settings: `xodk_dash.ini`

Beside the XBE, read as `D:\xodk_dash.ini` (written with the default when missing: `E:\XODK-DEV` as the deploy folder, then
the drives `C:\`, `E:\` and `F:\`, with `G:\` as a commented line, and the three Xbox Live services below). Other names
are ignored; the network settings are the console's own (IP ADDRESS).

```ini
title_folder1 = E:\XODK-DEV            ; folders of titles, each title in a folder of its own (its XBEs and data),
title_folder2 = F:\Games               ; listed on TITLES in their numbers' order (up to title_folder16)
deploy_folder = title_folder1          ; the one deploy tools put development builds in (a title folder's name or path)
ftp_passive_ports = 12200-12231        ; the FTP server's passive data ports (default: any free one)
ftp_passive_address = 127.0.0.1        ; the address its PASV replies name (default: the console's own)
live_service1 = "XB LIVE",152.42.145.249,1.1.1.1,xb.live            ; the Xbox Live services XBOX LIVE lists after Default,
live_service2 = "Insignia",46.101.64.175,1.1.1.1,insignia.live      ; in their numbers' order (up to live_service16):
live_service3 = "XODK Live",3.150.193.238,1.1.1.1,team-assembly.com ; "NAME",PRIMARY_DNS,SECONDARY_DNS,DOMAIN
```

To add a service, add a line with the next number: `live_service4 = "My Service",192.0.2.10,192.0.2.11`. The name is
the quoted text as written (the quotes may be left out when it holds no comma), spaces around the commas are ignored,
and the second DNS server may be left out. The optional fourth field is the domain the service writes into its
profiles (compared without regard to case), which tells the profiles panel whose a profile is. Numbers may have gaps,
and two services may have one name. A line that is not a service (no address, an address that is not four numbers, a
domain that is not a host name) is ignored and named on the ACTIVITY LOG. A file without any `live_service` line (one
written before them) lists the three above. Default, the network's own DNS servers, is always the first row and is not
in the file.

An XBE directly in a title folder is a title too, listed after the folder's titles' folders: `title_folder3 = C:\` lists
the XBEs in C:'s top folder. Such a title has no folder of its own: its size is the file's, and the dash's screen never
deletes it (B deletes a title's own folder under the deploy folder, nothing else; FTP deletes what it is told to).
A folder with no XBE of its own (in a drive's top folder, `E:\`, most are) shows as a folder to open: the dash reads what
is in it when it is opened, one level at a time, never the whole drive. A title folder whose drive or folder is not
there shows as (UNAVAILABLE) until it is: a deploy to a missing deploy folder makes the folder (on a drive that
exists), and the next reading lists it. Without title folders, `dev_folder` (the first
versions' name) is `title_folder1`; without `deploy_folder`, deploys go to
`title_folder1`. `SITE DEPLOY-FOLDER` (VS Code's Set as Deploy Folder) rewrites `deploy_folder`, every other line kept.
The two FTP settings are for a console behind NAT, as xemu's: `xodk xemu setup` writes them, and xemu forwards those ports
from the PC one to one, so an FTP client on the PC in passive mode (a file manager's `ftp://localhost:12121`) reaches them.

## FTP

- Port 21, any user name and password, up to 8 clients; passive (lwIP's ports 49152-65535) and active; always binary.
- `/` lists the drives that exist (C E F G X Y Z): `/F/games/demo` is `F:\games\demo`.
- Commands: USER PASS SYST FEAT OPTS PWD CWD CDUP TYPE MODE STRU PASV EPSV PORT LIST NLST MLSD MLST RETR STOR APPE REST SIZE
  MDTM DELE MKD RMD RNFR RNTO NOOP ABOR QUIT ALLO SITE.
- **REST** works for RETR and STOR (a STOR after REST writes from that offset); **APPE** appends.
- **ALLO bytes** before a STOR gives the upload's size, for its progress and time left on screen.
- **LIST** lines are ls's: `-rw-rw-rw- 1 xbox xbox          1234 Nov 28 14:05 name`, with the time of day for files from
  the last six months and the year for older ones (UTC). **MLSD**, **MLST**: `type=file;size=1234;modify=YYYYMMDDHHMMSS; name`.
- **RNTO** to another drive copies the file or folder, then deletes the original.

### SITE commands

| Command | Does |
|---|---|
| `SITE LAUNCH PATH` | starts an XBE, or a folder's `default.xbe`; the reply (`200 Launching PATH`) comes first |
| `SITE INFO` | `200 ` and the facts below |
| `SITE TITLES` | the title folders and their titles, one per line between `200-Titles` and `200 End`, fields separated by tabs: `folder PATH deploy\|other available\|unavailable`, then `title FOLDER XBE NAME` for each XBE (an XBE directly in a title folder has that folder as its own) |
| `SITE EXTENSIONS` | OXOS's kernel extensions, one per line between `200-Extensions (reported\|files)` and `200 End`, fields separated by tabs: `NAME FILE STATE NEXT VERSION STATUS`. STATE is this start's (`installed,listed,enabled,loaded` or `failed:REASON`), NEXT is `on` or `off` as `oxos_extensions.ini` says now (the next start's) |
| `SITE EXTENSION NAME ON\|OFF` | turns an installed extension (`oxos_gdb`, the debugger) on or off in `oxos_extensions.ini`, as the EXTENSIONS tab's APPLY does, every other line kept; it takes effect at the next start (`SITE REBOOT`) |
| `SITE DEPLOY-FOLDER PATH` | makes the title folder PATH the deploy folder, in `xodk_dash.ini` and at once |
| `SITE REBOOT`, `SITE POWEROFF` | restarts the console (cold) or switches it off |
| `SITE DASHBOARD` | leaves for the dashboard |
| `SITE FORMAT-EXFAT YES` | OXOS only: the hard disk becomes one exFAT volume, **erasing everything**; the dash starts again from it. Without `YES` it only says what it would do |
| `SITE DELETE-ALL-PARTITIONS YES [SECONDS]` | OXOS only: deletes every partition and reboots; OXOS formats the blank disk after SECONDS |

SITE INFO's facts, on one line, separated by `;` as MLST's are, in this order (no value holds a `;`):

```
200 dash=xodk_dash;version=0.1.8;build=2026-11-28T14:05:31;console=oxos-gdb.local;ip=192.0.2.10;mac=00:50:f2:12:34:56;
kernel=1.0.5838.1;oxos=yes;oxos_version=0.6.1-S;dev_folder=E:\XODK-DEV;dev_folder_ftp=/E/XODK-DEV;debugger=installed;debugger_name=oxos-gdb;
debugger_port=2159;wait_for_gdb=no;clients=1
```

`version` is the XODK release the dash was built from (`git describe` of the tree between releases, `dev` when built
without a version); `kernel` is the version the kernel reports to titles (OXOS reports a stock kernel's); `oxos_version` is OXOS's own
(kernel export 445, a text), empty on other kernels and older OXOS builds; `dev_folder` is the deploy folder; `debugger`
is as in the DEBUGGER table; `console` is the debugger's LAN name (`oxos_gdb.ini`'s `name` with `.local`) when it is
turned on, else empty.

## Discovery: UDP 2161

| Datagram | Answer |
|---|---|
| `OXOS?` | `oxos_ftp MAC IP`, e.g. `oxos_ftp 00:50:f2:12:34:56 192.0.2.10`: the network card's MAC, as OXOS's deploy tool expects (unchanged) |
| `XODK?` | `xodk_dash ` and SITE INFO's facts |

OXOS's debugger's MAC is the console's with bit 0 of the last byte set, so a tool that knows the debugger finds its dash.

## Launches

A launch (the pad, SITE LAUNCH, SITE DASHBOARD) stops the FTP server, the network card, the renderer (GPU) and SDL (with it
the USB host) before the quick reboot, so the next title starts on stopped hardware. If a title cannot start, the dash
starts itself again and its log says so.

## Origin and licence

MIT. The FTP server, its transfers and SITE commands come from OXOS's `apps/oxos_ftp` (with `tools/sdl_screen` and
`tools/nxdk_app.mk`), and the drawing helpers and the logo's OXOS letters from OXOS's trainers menu
(`kernel/extensions/oxos_trainers/app`), all in github.com/kooscode/oxos; their author, the only one, relicensed them under
MIT for XODK on 2026-11-28. Rewritten for XODK's SDK (SDL3, XODK's network, sockets, title and storage APIs). The flat
look is the one of OXOS's Boot Manager, written here from its colours and layout rules. The font is Vegur Regular by Sora
Sagano (CC0-1.0, `THIRD_PARTY.md`).
