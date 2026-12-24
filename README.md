# hatmen: hunt each other in HITMAN World of Assassination

Two players load the same mission. Your opponent appears in your game as one of the guests, wearing
whatever they are wearing and moving exactly as they move. Eliminate them before they find you.
Dying to anything else (a guard, a fall) also loses the round.

## Install (Windows)
You need HITMAN World of Assassination (Steam or Epic), version 3.300.1. Close the game first.

**Easiest:** download [Install.bat](https://github.com/xerneas3318/hatmen/releases/latest/download/Install.bat) and double-click it.
Windows may warn about a file from the internet: choose *More info*, then *Run anyway*.

**Or one command:** open PowerShell from the Start menu and paste:

```powershell
irm https://raw.githubusercontent.com/xerneas3318/hatmen/main/install.ps1 | iex
```

Both find the game, install the mod loader ([ZHMModSDK](https://github.com/OrfeasZ/ZHMModSDK)) and the mod, and ask whether
you want to join the shared match server's network (say no if you host your own matches). Run it again to update.

**By hand (also Linux):** extract ZHMModSDK 4.2.1 and the `mods` folder from [hatmen.zip](https://github.com/xerneas3318/hatmen/releases/latest/download/hatmen.zip) into the game's `Retail` folder, and add a line
`[versus]` to `Retail/mods.ini`. With Proton, set the launch options to `WINEDLLOVERRIDES="dinput8=n,b" %command%`.

**To remove it:** delete `dinput8.dll` from the `Retail` folder. That switches off every mod.

## Play
Press **F5** in the game (the title screen is fine). Nothing connects before you do.

1. **Connection:** enter the server's address and press **Connect**, or press **Host on this PC** and give the
   other player your address.
2. **Create match** and pick a map, or **Join** a match in the list. Several matches can run on one server.
3. When both are in, the player who created the match presses **Start**. Both games load the map; the hunt begins
   after a 5 second countdown.
4. After a round, the same player presses F5 and **Start a new round**, on the same map or another one.

Maps: Paris, Sapienza, Marrakesh, Bangkok, Colorado, Hokkaido (you need to own the map).
Both players start with a silenced pistol, a fiber wire and a coin.

Others must be able to reach the host on TCP port 7777: same home network, the same Tailscale/Headscale network, or
a forwarded port. Only play with people you trust: the connection is not encrypted or password-protected (a Tailscale
network adds both). Playing through Peacock instead of the official servers is recommended while using mods.

## Good to know
- Grabbing your opponent shows them "SOMEONE HAS YOU!". Tap the key to finish faster; after 10 seconds it counts anyway.
- If someone other than you kills your opponent's stand-in, it still counts as your kill.
- Crimes are only noticed for the player who commits them, but a body is a body: guards who find one get suspicious of
  whoever is standing next to it, in both games.
- Two players per match.

## Building
Linux with clang-cl, lld, CMake, Ninja, Rust (`x86_64-pc-windows-msvc`) and an [xwin](https://github.com/Jake-Shadle/xwin) splat in
`~/.local/share/xwin/splat`. Put ZHMModSDK's `DevPkg-ZHMModSDK.zip` in `mods/sdk` and
[DirectX-Headers](https://github.com/microsoft/DirectX-Headers) in `mods/third_party/DirectX-Headers`, then run
`scripts/build-mod.sh Versus`. `scripts/package.sh` makes `hatmen.zip`.

| Folder | What |
|---|---|
| `mods/Versus` | the mod (C++) |
| `versus/server` | the match server and test bots (Rust); `versus/host` links it into the mod |
| `versus/PROTOCOL.md` | network protocol |
| `scripts`, `tools` | testing with two copies of the game on one PC, and Ghidra queries |
