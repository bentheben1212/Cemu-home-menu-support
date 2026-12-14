# CLAUDE.md

Fork of Cemu whose goal is running the **native Cafe OS** (Wii U Menu, HOME Menu, applets, Mii Maker, system
libraries) from a console dump inside Cemu, instead of Cemu's built-in replacements. The user tests on Linux
(NVIDIA, Vulkan) with the CI AppImage and sends `log.txt`.

## Rules

- **Never commit** keys, firmware, system titles, `mlc01` contents or account data (`account.dat`, Mii data,
  `persisid.dat`). Account files hold personal data: don't ask for them, copy them or use them as test data. Work from
  field names and log lines; test data must be synthetic.
- **Explain the plan first** for any new feature and wait for the user's OK. Small follow-up fixes from a log don't
  need a separate plan.
- The user builds nothing locally: push, wait for CI, the user tests the AppImage and sends `log.txt`.
- Ask before code writes to the user's account files in a new way.
- Develop on the `claude/…` branch; update `main` (fast-forward) only when the user asks.
- No model names in commits or code. Commit messages end with the session's attribution lines.

## Build and test

- CI: `.github/workflows/dev_appimage.yml` builds an AppImage for every push to `claude/**` (ccache, ~6 min; a change
  to a widely included header such as `config/CemuConfig.h` or `Account/Account.h` recompiles most files, ~23 min).
  Check runs with `gh api repos/<owner>/<repo>/actions/runs/<id>`.
- Local check (no full build here): `clang++ -std=c++20 -fsyntax-only -w -include src/Common/precompiled.h -Isrc
  -Isrc/Cafe -Isrc/Common -Isrc/gui/interface -Idependencies/Vulkan-Headers/include -Idependencies/ZArchive/include
  -Idependencies/imgui -DFMT_HEADER_ONLY -DENABLE_VULKAN=1 -DENABLE_OPENGL=1 <file>`. It can't catch link errors and
  can't compile wxWidgets GUI files; CI is the first check for those.
- Declare `extern` helper functions at global scope, not inside `namespace coreinit` etc. (that caused a link error).
- The first log line `Init Cemu <hash>` shows which build the user ran; check it before analysing a log.
- Environment variables set by the user don't reliably reach Cemu. Prefer diagnostics that turn on automatically
  (e.g. a short HLE trace started by the code path being debugged) over asking for a variable.
- Debug aids: OSPanic and crash logs name the HLE function or dump the recompiled PPC function, its callers and the
  functions called before an assert (`coreinit.cpp` OSPanic, `ExceptionHandler_posix.cpp`). Disassemble dumped words
  with `llvm-mc --disassemble -triple=powerpc-unknown-linux-gnu`. `PPCInterpreter_startHLETraceLogged(reason, ms,
  lines)` logs OS calls for a while. `CEMU_HLE_TRACE`, `CEMU_HLE_TRACE_TITLE`, `CEMU_TRACE_THREAD` exist too.

## Architecture

**One process at a time.** Cemu runs one title. A title switch (`coreinit_Misc.cpp`, `_BeginTitleSwitch`) ends the
current title and starts the next, like the console's launcher.
- Caller and main app are tracked host-side (`s_callerTitleId`, `s_mainAppTitleId`). Applets (title type
  `00050030`, `SYSTEM_OVERLAY`) never become the main app. A title returning to its caller (e.g. Mii Maker to the Wii
  U Menu) makes the caller the main app again.
- `sysapp.cpp` implements the launch/return calls: `SYSLaunchMenu`, `_SYSSwitchTo*`, `_SYSLaunchMiiStudio(Direct)`,
  `SYSReturnToCaller`, `_SYSReturnToCallerWithStandardResult`, `_SYSGetLauncherArgs`, `_SYSGetMiiStudioArgs`,
  Electronic Manual, eShop, Miiverse.
- **Copy data** (`coreinit_FG.cpp`, `__OSCarryCopyDataToNextTitle`) is carried host-side across a switch and written
  back into the next title's foreground bucket. Standard args (`sys:anchor`, `sys:result`) go through it; the Wii U
  Menu reads its anchor, result and the account slot to load from `_SYSGetLauncherArgs`.
- OSPanic in a title started by another returns to the main app instead of hanging.

**Launch Cafe OS** (`CafeBoot.cpp`, `coreinit_Root.cpp`, File menu and the pinned first game list entry).
- Real sequence: IOSU MCP reads `sys/config/system.xml` (`default_os_id`, `default_title_id`; on the console's SLC), the
  kernel starts `root.rpx` (OS title `00050010-1000400A`, no cos.xml) as the first process. root draws the boot splash,
  plays the boot sound as transition audio, then starts the master title (Wii U Menu) with `OSLaunchTitlel` and stays
  resident (restarts it after a crash, standby, shutdown, reboot). Splash and sound: `splash.z` (44-byte header +
  1280x720 RGBA) and `sound.z` (headerless 48 kHz 16-bit stereo PCM, 10.3 s) in `0005001b-10057000`; root.rpx (1.7 MB)
  seems to carry its own copies and inflates them itself. It fills the transition audio buffer and starts it
  (`AXStartTransitionAudio`), then hands over with `OSSendAppSwitchRequest` and waits for the release message.
  `__OSRootLoadShared(1, ...)` is about the shared fonts (root writes their CRCs to `cos.font0..3`).
- Eco mode runs ecop, `00050010-10066000` (`eco_process.rpx`), instead of the Wii U Menu.
- Cemu: boot survey (`boot:` lines), then runs an extracted `root.rpx` standalone as title `000500101000400A`.
  root's `OSSendAppSwitchRequest` (hand-over) and `OSLaunchTitlel` start the master title through a normal title
  switch; the master title becomes the main app with no caller. Root's boot sound plays once and fades when the master title shows its first frame (Cemu loads the menu faster than the sound lasts). Root draws the splash with the CPU, so Cemu creates its texture from memory and shows it on both screens. Root's other
  kernel calls are logged stubs (`root:` lines, first 16 calls each). Fallback to the default title on OSPanic,
  `OSSendFatalError` or no title after 10 s (watchdog); an HLE trace runs for root's first 10 s. No extracted
  root.rpx: the default title starts directly.
- `NeedsInitialSetup`/`LaunchInitialSetup`: `cafe.initial_launch` 0xFF. On the real mlc01 it only logs "not supported" and
  starts the menu; in the setup sandbox the menu handles it.

**First-time setup** (in progress; plan approved 2026-12-14).
- No separate setup title. The Wii U Menu reads `cafe.initial_launch`, prepares System Settings (`00050010-10047x00`:
  `MCP_GetTitleInfoByTitleAndDeviceType`, `ACPAssignTitlePatch`) and calls `sysapp._SYSLaunchSettingsDirect` with
  `{std args, jump_to, first_boot_kind}` (at 255: jump_to 0x66, kind 0 = finish Delete All Content; set.rpx has
  `SCIFormatSystem`, `SCISetCafeInitialLaunch(255)`). `_SYSLaunchSettings(Direct)` switch to System Settings with a
  host-side request that `_SYSGetSettingsArgs` returns (cleared by other switches, `SYSLaunchMenu`, or 60 s after
  delivery). Setup steps (jump_to >= 0x64) only launch in the setup sandbox; on the real mlc01 they are logged and
  refused. Settings `jump_to` values are listed in `sysapp.cpp`.
- Value meanings: 255 = format pending (confirmed), 0 initial setup, 1 account setup, 2 normal (unconfirmed).
- Delete All Content: System Settings writes `initial_launch` 255, then `MCP_InitializeIvs` (IVS security seed, no-op),
  `MCP_DeleteUserDataWithException`, `UCDeleteSysConfig(cafe, wii_acct)`. On the sandbox they are real (`format:` lines
  list every removed file): usr/ is emptied except entries of any `exceptions.txt` found in the sandbox (wiiubrew: MCP
  keeps what exceptions.txt names; its format is a guess), whole config groups lose their `sys/config/<group>.xml`. A
  missing `initial_launch` reads 0 on the sandbox (2 elsewhere). Outside the sandbox the calls only log.
- Power off / restart: `IM_SetDeviceStateEx` (any call, args logged as `IM:` lines) makes `CafeBoot::RequestReboot`
  end the title and boot Cafe OS again from root (MainWindow `OnRequestCafeReboot`); `PrepareBoot` reloads the ACT
  accounts (`iosuAct_reloadAccounts`).
- First user: Mii Maker has `WiiuSetupScene` / `AccountSetupScene` / `SetUpProfileScene`.
- Console states: at 255 the console still has its accounts and saves (Delete All Content only sets 255 and reboots;
  System Settings 0x66 erases on the next boot). 0 and 1 come after the format (no accounts, no saves).
- No accounts on disk (sandbox after the format, or reset to 0/1): ACT starts with a blank account 80000001 in slot 1
  (default and loaded, no Mii, no name, birthday 0, not committed), like the 3DS's ACT; the Wii U Menu asserts that the
  current slot is 1-12 even at 0/1, so "zero accounts" crashed it. It stays in memory until setup commits it
  (`CommitConsoleAccount` writes account.dat); `CreateConsoleAccount` reuses it. Requests for slot 0 return
  ACCOUNT_NOT_LOADED (102-1011, 0xA071F980), other invalid slots ACCOUNT_NOT_FOUND (102-1001, 0xA071F480). Normal mode
  keeps slot 1 = Cemu's account.
- Setup survey (`CafeBoot::SurveySetupTitles`, `setup survey:` lines): imports of the menu, System Settings, Mii Maker
  and Parental Controls that Cemu doesn't implement, plus config item names. Libraries Cemu registers only when mapped
  are listed as "not checked".
- **Setup sandbox** (`SetupSandbox.cpp`, File > Test first-time setup): a copy of `sys/` and the system saves with the
  accounts (`usr/save/system`, `usr/save/00050010`, `usr/save/00050030`; no games) of mlc01 in the fork's data folder
  (`~/.local/share/Cemu-CafeOS/setup-sandbox/mlc01`, own title list cache, snapshot of `sys/config` and `usr/`). "Start
  setup" restarts Cemu with `--mlc <sandbox>` and launches Cafe OS. `SetupSandbox::GuardWrite` refuses host writes
  outside the sandbox (FSA, UC config, accounts, Mii images, connection profiles) with `sandbox: blocked write` lines.
  Reset sets `initial_launch` (255/0/1/2), can restore the snapshot first, and empties `usr/` for 0 and 1. The real mlc01 is never
  written by setup work.
- Settings: "Fast boot to Wii U Menu" (skips the sequence), "Show system titles in game list" (default off; system
  titles `0005001x`/`00050030` are hidden, the "Launch Cafe OS" entry shows when the Wii U Menu is installed).
- Known gap: root doesn't stay resident (one process at a time), so crash auto-restart, standby and reboot are
  missing. Intended fix: keep root as a suspended background process with the process-suspend system, resumed when the
  master title exits or crashes.

**HOME Menu (HBM).** The real HOME Menu applet runs over the Wii U Menu or a game. The foreground handshake
(`OSSendAppSwitchRequest`, release/acquire) is emulated. Close Software launches the Wii U Menu and discards the
suspended title.

**GamePad View window is the GamePad** (General settings, GUI config `pad_view_is_gamepad`, default off). When on,
the window closed means GamePad off/out of range: `VPAD_SetGamePadConnected` (set by `MainWindow::UpdateGamePadConnection`)
makes `VPADRead(0)` return `VPAD_READ_ERR_NO_CONTROLLER`, the per-process DRC connect callback is called again on
change (checked each vsync in `GX2_Event.cpp`), mic reports not connected, DRC audio is silent and the DRC scan buffer
isn't shown. Not done yet: the Wii U Menu's own disconnect screen and the sync screen.

**Process suspend and remapping** (Linux, `CafeProcess.cpp`, design and audit in `docs/process-suspend-audit.md`).
The title under the HOME Menu stays alive and frozen, as on the console.
- Guest memory is shared memory: every process uses the same guest addresses, and switching remaps them onto the
  process's own memory. Nothing is copied.
- Host C++ state belonging to a title registers with `CAFE_PROCESS_STATE(var)` (`CafeProcessState.h`) and is saved
  and reset on suspend, restored on resume. `CafeStaticVar` (COS) blocks are detached and reattached.
- The GPU thread and its texture/buffer caches stay alive (cache owner ids per process); the suspended title's
  volumes and save mounts stay open under hidden mount points.
- Setting **Options → General settings → "Suspend software in HOME Menu"** (default on). Overrides:
  `CEMU_PROCESS_MEMORY=shared|private`, `CEMU_PROCESS_SUSPEND=1|0`. Off: the title is closed and restarted.
- Any new HLE module with host-side state (heaps, handles, counters) that applets also use must register that state,
  or the applet overwrites it (example: `nn_fp` crashed the resumed Wii U Menu).

**Real system libraries.** `RPLLoader_GetFirmwareLibrary()` loads RPLs from the system libraries title
`mlc01/sys/title/00050010/1000400A`. Table in `src/config/SystemLibraries.h`, shown in **General settings → System
libraries** with Auto / Wii U / Cemu per library:
- `erreula` (needs `erreula.pack`, title `0005001b-10051000`)
- `swkbd` (needs `swkbd.pack`, title `0005001b-1004f000`); typing uses the `nsyskbd` KPR queue (`KPRPutChar` etc.)

Auto uses the real library when the RPL and its resource file exist. Env vars `CEMU_ERREULA` / `CEMU_SWKBD`
(`auto|native|hle`) override and grey out the setting. A new library is one table entry.

**UC config.** `coreinit_MCP.cpp` backs the UC system config (`UCReadSysConfig` etc.) with the console's
`mlc01/sys/config/*.xml` files instead of fixed values.

**Internet connection** (`nn_ac.cpp`, setting "Emulate internet connection", config `emulate_internet_connection`,
default on).
- Console: IOSU's network process (`/dev/ac_main`) keeps up to 6 profiles (`netconf_profile_`, 0x280 bytes, layout in
  wut's `nsysnet/netconfig.h`), the startup id and the compat id; it runs the connection test when connecting.
- Cemu: profiles are saved in `mlc01/sys/config/cemu_netprofiles.bin` (Cemu's own file). Default: profile 1 wired, DHCP,
  automatic DNS, no proxy, startup id 1. Assigned address/mask/gateway/DNS are the host's.
- Connecting with a profile (`Connect`/`ConnectAsync` by id or config, the System Settings path) runs the connection
  test: GET `http://conntest.nintendowifi.net/`, passes only on HTTP 200 with `X-Organization: Nintendo` (`net:` log
  line). Plain `Connect()` (games) only checks the host network. Error codes 103-1101 (no network), 103-1400 (no
  profile), 103-2004/103-2006 (test failed) are Cemu's choice, not confirmed.
- Setting off: no profiles, connecting fails with 103-1101.
- NAT detection (`nn_fp` `DetectNatPropertiesAsync`, after the connection test): a Cemu-internal FPD request (id
  `0xCE01`) answers through the normal async IPC path with mapping 1 (endpoint-independent), filtering 2
  (port-dependent) = NAT type B, third output assumed to be the response time (30 ms). The console probes
  `nncs1/nncs2.app.nintendowifi.net` (UDP 10025/10125); Cemu doesn't. Fails cleanly when the connection is off.
- `nsysnet` WD (Wi-Fi shim: `WDShimInit`, `WDOpen`, `WDScan`, ...) return 0 and write nothing (no access points); their
  arguments are logged since the layouts are unknown.
- System Update in System Settings uses `drmapp` `NupDlStart` / `NupDlIsFinished` / `NupDlGetState`: finishes at
  once, state 0 / return 1 (same as `NupChkGetState`'s "no update needed"); no connection: state 1 / return 0 (guess).
- System update checks (`nn_nim` `NeedsNetworkUpdate`) always report no update. Never download or install system
  titles into mlc01: firmware installation belongs to the System Manager phase and its own data folder.
- Nintendo Network / Pretendo sign-in is out of scope here (last phase).

**Accounts** (`iosu_act.cpp`, `nn_act.cpp`, `Account/Account.cpp`).
- Every account in `mlc01/usr/save/system/act/` gets a slot; slot 1 is the account selected in Cemu.
- `UnloadConsoleAccount` makes `GetSlotNo` return 0 to the Wii U Menu only (opens its user selection). Other titles,
  like the HOME Menu, keep seeing the last account.
- Mii pictures from `UpdateMii` are stored as `cemu_miiimgNN.dat` next to `account.dat` (Cemu's own format; the
  console gets them from the server). `GetMiiImageEx` returns them.
- Add a user: `CreateConsoleAccount` makes an in-memory, uncommitted account in the next slot; `CommitConsoleAccount`
  writes `account.dat`, the images and `persisid.dat`.
- Cemu's account settings **Create** offers "Use the Wii U Menu": starts the menu, which opens its user selection
  after its own startup `LoadConsoleAccount` (`RequestUserSelectionAtStart`).

## Design decisions and why

- **Real Cafe OS components over HLE replacements**, with HLE kept as a fallback (System libraries setting).
- **Remap instead of copying memory** for suspend: copying hundreds of MB per switch is slow; decaf-emu's kernel
  remaps.
- **Keep the GPU thread alive** across suspend instead of restarting it and reading textures back (the readback
  approach was slow and incomplete, removed in `ac6aee5`).
- **Account changes only through the Wii U's own software** (Mii Maker, the menu): Cemu-made Miis are placeholders
  Mii Maker can't find in its database, and editing them crashed Mii Maker.
- **Defensive fallbacks instead of crashes** where guest data is bad (AX voices with invalid sample memory are
  stopped, null message queues fail, null GX2 buffers are ignored), always with a log line.

## Tried and rejected

- Passing the menu's anchor through `SYSGetStandardArgs`: the Wii U Menu never calls it; it reads `_SYSGetLauncherArgs`.
- Handing Mii Maker the account's Mii for every launch: made "add a user" overwrite an existing account. Only for
  `_SYSLaunchMiiStudioDirect` (Edit Mii).
- Reporting "no account" from the Wii U Menu's first startup check: it stops itself (black screen). Apply it after
  its startup `LoadConsoleAccount`.
- Muting AX voices with invalid memory: the voice never finished and stalled the menu's sound. Stop it instead.
- Clearing 32 bytes of Mii Maker's request buffer, a static guest buffer for its Mii: crashes; write only the known
  fields and allocate from the system heap.

## Open work

- New accounts are saved with birthday and gender 0: the menu commits before asking for them; how it passes them later
  is unknown (look for unsupported `nn_act` setters in a log).
- Opening the Wii U Menu directly on "Add a user" (maybe a `_SYSGetLauncherArgs` mode value); currently it opens the
  user selection.
- A valid default Mii for accounts made with "Create in Cemu", added to Mii Maker's database.
- A sound on the NNID screen of "add a user" has no data (address 0); stopped, cause unknown.
- Mii Maker takes ~5 s to return to the caller (Cemu waits, then switches).
- Linking a Nintendo Network ID fails; Pretendo support is a later phase.
- Physical keyboard typing into the real swkbd (fake USB keyboard via `nsyskbd`) and dead-key/accent composition in
  the KPR queue.
- Process suspend is Linux only; other platforms close and restart the title.
- Boot: root resident as a suspended background process, first-time setup (see above), eco
  mode (ecop), checking that the console's `system.xml` `default_title_id` is used. The splash and boot sound work
  (root draws and plays them from its own data, apparently not from `splash.z`/`sound.z`).
