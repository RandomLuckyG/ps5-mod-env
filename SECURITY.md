# Security Policy

## Threat model

`ps5_mod_env` is a **debugging tool that runs with kernel-level privileges on a jailbroken console**. It is meant for a
trusted home network. Understand what that means before exposing it:

- Traffic (HTTP `:9500`, binary stream `:9501`, FTP `:1337`) is **not encrypted**. Anyone who can sniff your LAN can read
  the PIN and everything sent with it. Do not use it on shared or public Wi-Fi, and never forward the ports to the internet.
- Access control is a per-console **6-digit PIN**. Wrong attempts are throttled (see below), which limits online
  guessing, but the PIN is short by design (it has to be typed on a controller-less console). Treat it
  as protection against casual or accidental access, not against a determined attacker on your network.
- Lockout is per client IP (5 wrong PINs lock that address for 60 s), so a noisy host cannot lock out the owner. A global ceiling (30 wrong PINs from anyone within 10 minutes) still bounds guessing from many addresses; while it is active everyone is locked for 60 s. An attacker who can spoof or rotate LAN addresses can still trigger that global lock.
- The PIN is stored in clear text in `/data/ps5_mod_env/config.json` and `pin.log` on the console.
- Request hardening in place: `Host`/`Origin` checks (no DNS-rebinding / cross-site calls), no CORS headers, write
  whitelist limited to `/data/` and `/mnt/usb0/`, game-process lock, atomic uploads.
- `unsafe_mode: true` removes the game-process lock. Leave it off unless you know why you need it.
- Optional features, all OFF by default and switched on only by editing `config.json`: `auth_secret` + `require_challenge` (the PIN stops travelling in clear text; see docs/FIXED_LIMITATIONS.md item 6), `vfs_apply` (the daemon hooks `open` in the running game) and `plugin_hooks` (a plugin the daemon injected may ask the daemon to patch a function to return a constant; requests are validated, limited to 64 per plugin and to the game image, and the game-process lock and write whitelist still apply). The directory `/data/ps5_mod_env/plugin_requests` is world-writable so a game process can create request files; a file for a process without a plugin of this daemon is deleted unanswered.

## Reporting a vulnerability

Please **do not open a public issue** for security bugs. Use GitHub's
[private vulnerability reporting](../../security/advisories/new) for this repository, and include the firmware version,
the endpoint or code path, and a minimal reproduction. You should get a first answer within a week.

## Supported versions

Only the latest release receives fixes.
