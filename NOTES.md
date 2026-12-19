# DontCryCheats Project State

## Target
- Game: Oxide: Survival Island 1.24.12102 (com.catsbit.oxidesurvivalisland, arm64)
- Delivery: root ptrace injector `dcinject` -> dlopen libdontcry_ext.so in running game ~16-18s after launch -> file removed after inject
- Hook: BeYpQPCVsCcj.Update @ RVA 0x6A32744 on game main thread
- Game uses Vulkan. Overlay is separate Android app drawing TYPE_APPLICATION_OVERLAY canvas.
- Protocol: native -> APK over localhost TCP 47654, line-based. APK -> native CFG lines.
- Manager package: com.dontcrycheats.engine, key @DontCrycheats
- Trampolines live in static .text page g_trampPage (no anon RWX, avoids SIGSYS)
- Settings: SharedPreferences dcc_overlay in manager process

## Verified offsets (from dump.cs, match v2.0 build)
- Player_Update: 0x6A32744
- Transform_get_right: 0xD0395B4
- Transform_get_forward: 0xD0397E4
- HumanBodyBones Head = 10
- BeYpQPCVsCcj fields:
  - 0x90 Transform
  - 0xA0 bIWzCFSlX2M8
  - 0x118 PvFk2X5of1yT vitals
  - 0x150 TIKDkgi8jHkM weapon
  - 0x158 qSTn2ExHztFm name label
  - 0x1B8 Animator
  - 0x240 List<cdU2QIIhJCrt>
  - 0x2A0 nickname
  - 0x2A8 clan
  - 0x348 local/other player ref
  - 0x350 alt name

## Protocol lines (native -> APK)
- `P w h`
- `B x1 y1 x2 y2 hx hy dist vis hp armor name clan gun aimed explo`
- `K x0 y0 ... x18 y18` (19 bones, -1 invalid)
- `R rx ry vis` (radar)
- `E` (end frame)

APK -> native: `CFG ...` key-value pairs.
APK slider ids: 4 fovPct (4-80), 20 maxDist (25-600), 42 fovVal (50-130), 5 smooth aim (0-100), 43 ignoreTeam, 50 radar toggle, 51 radar range (20-300), 22 aim warning, 23 explosive warning.

## Current version
v2.0 built: manifest versionCode 9 / versionName 2.0, APK 390019 bytes, SH 519994 bytes.
Repo `dc` contains latest APK and SH.

## Known bugs to fix (priority order)
1. Skeleton ESP not rendering — hook runs on Update; Animator writes bone transforms in its own pass. Move bone transform read to after Animator tick (LateUpdate or defer). Confirm world-space position read. Check overlay behaviour when K line has invalid (-1) bones.
2. Name and clan blank — read il2cpp string at player+0x2A0 (nickname) and player+0x2A8 (clan): null guard, length at +0x10, UTF-16LE chars at +0x14. Confirm overlay decodes UTF-16LE not UTF-8.
3. Box corner instead of around player — currently projecting one point and padding. Must project head world pos and feet world pos separately, derive screen rect from min/max x,y of both.
4. Visible check stuck red — likely raycast hits local player collider first (origin not offset past capsule, local layer not excluded) or player layer mask missing. Reuse Transform_get_forward 0xD0397E4.
5. Aimbot not working — confirm writing to correct transform (world vs local space) and re-resolve local player pointer each frame (cached pointer dangles on death/respawn).
6. Anti-ban hardening — priorities:
   - dlopen from real file path leaves `libdontcry_ext.so (deleted)` in /proc/self/maps forever. Move to memfd_create + dlopen("/proc/self/fd/N") with system-lib-like name.
   - Check if 0x6A32744 prologue is xref'd / integrity-checked; if so use caller hook, function-pointer swap, or restore-around-check.
   - Localhost TCP 47654 is enumerable. Move channel to Unix domain socket in private dir.
   - Injector must fully detach before main loop resumes (TracerPid).

## Build commands
- `cd cheat && bash build.sh`
- `cd cheat && python3 build_sh.py` (must run from cheat dir)
- `sh -n DontCryCheats.sh`
- `bash app/build.sh`
- upload: `node /tmp/gfup.js "$PWD/<file>"`

## Dump info
- /tmp/fulldump_ox/ extracted, dump.cs 96MB, script.json 462MB, DummyDll/, stringliteral.json
- AES password @oxidedump
- libil2cpp_102.so md5 eb11116ae0e5fdb67f0a8347bc3d409d
- global-metadata.dat md5 5cd140ac1e58f5187bc778b516178945
- Dump zip was re-uploaded to Gofile link RiVHihHg (3 files: zip, global-metadata.dat, libil2cpp_102.so)

## Not started (remaining features)
player sleepers/bots/animals ESP, world ESP (ores, plants, loot, armor, corpses, sea loot, pearls, gift boxes, doors), raid AI, C4/bazooka projectile ESP, grenade/C4 warning, lead & drop, ADS/shoot trigger, auto fire, melee stop time, auto farm, auto heal, auto loot, fast loot, freecam, x-ray.

## Device test flow
No adb in dev VM. Each device test needs Gofile round trip with user. User device: Infinix X6885, Android 16, arm64, root via su.
Game lib dir: /data/app/~~bxvY16P6hkFhSGz4i368wA==/com.catsbit.oxidesurvivalisland-CYNoO_BaoGJuG1Ol-mWRCA==/lib/arm64/
Module log: /storage/emulated/0/Android/data/com.catsbit.oxidesurvivalisland/files/dontcry.log
Script actions: start|stop|status|log
